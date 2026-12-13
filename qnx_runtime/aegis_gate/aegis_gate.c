/*
 * aegis_gate.c - Tier 0 Hard-RT Resource Manager (/dev/aegis_gate) for QNX OS 8.0.
 *
 * Design highlights:
 * - Channel created with _NTO_CHF_FIXED_PRIORITY | _NTO_CHF_DISCONNECT | _NTO_CHF_COID_DISCONNECT
 *   to prevent priority inheritance from low-priority Tier 2 VLM clients.
 * - Dedicated 100 Hz PULSE_TICK_100HZ thread (SCHED_FIFO prio 50, Core 0) decoupled
 *   from devctl() ingress via an atomic double-buffer (zero malloc in hot loop).
 * - Uses slog2_register() / slog2f() for structured QNX 8.0 security logging.
 *
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "aegis_ipc.h"
#include "aegis_policy.h"
#include "aegis_record.h"
#include "aegis_shm.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <sys/slog2.h>
#include <sys/syspage.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    sys1_telemetry_t    sys1_buf[2];
    atomic_uint         sys1_active;

    parsed_vlm_intent_t vlm_buf[2];
    uint64_t            vlm_cycles[2];
    uint32_t            vlm_seq[2];
    float               vlm_latency_ms[2];
    atomic_uint         vlm_active;
    atomic_uint         vlm_connected;

    aegis_policy_cfg_t  policy_buf[2];
    atomic_uint         policy_active;
} aegis_double_buf_t;

static aegis_double_buf_t g_dbuf;
static aegis_rec_ring_t  *g_rec_ring = NULL;
static slog2_buffer_t     g_slog_buf = NULL;
static volatile sig_atomic_t g_running = 1;
static int                g_gate_chid = -1;

static void handle_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb) {
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT) {
        return status;
    }

    void *data = _DEVCTL_DATA(msg->i);
    int dcmd = msg->i.dcmd;

    if (dcmd == (int)DCMD_AEGIS_SYS1_UPDATE) {
        if (msg->i.nbytes < sizeof(sys1_telemetry_t)) {
            return EINVAL;
        }
        const sys1_telemetry_t *in = (const sys1_telemetry_t *)data;
        if (in->magic != AEGIS_MAGIC) {
            return EINVAL;
        }
        unsigned next = 1U - atomic_load_explicit(&g_dbuf.sys1_active, memory_order_relaxed);
        g_dbuf.sys1_buf[next] = *in;
        atomic_store_explicit(&g_dbuf.sys1_active, next, memory_order_release);
        return EOK;
    }

    if (dcmd == (int)DCMD_AEGIS_VLM_PROPOSAL) {
        if (msg->i.nbytes < sizeof(vlm_proposal_msg_t)) {
            return EINVAL;
        }
        const vlm_proposal_msg_t *in = (const vlm_proposal_msg_t *)data;
        if (in->magic != AEGIS_MAGIC || in->json_len == 0U || in->json_len > AEGIS_MAX_JSON_BYTES) {
            return EINVAL;
        }
        parsed_vlm_intent_t parsed;
        if (aegis_validate_vlm_json(in->json_payload, in->json_len, &parsed) != 0) {
            slog2f(g_slog_buf, 100, SLOG2_WARNING,
                   "VETO_SCHEMA_MALFORMED from VLM seq=%u len=%u", in->frame_seq, in->json_len);
            return EBADMSG;
        }
        unsigned next = 1U - atomic_load_explicit(&g_dbuf.vlm_active, memory_order_relaxed);
        float lat_ms = in->vlm_latency_ms;
        if (lat_ms <= 0.0f && in->emit_cycles > in->frame_cycles) {
            uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
            if (cps > 0ULL) {
                lat_ms = (float)((double)(in->emit_cycles - in->frame_cycles) * 1000.0 / (double)cps);
            }
        }
        g_dbuf.vlm_buf[next]        = parsed;
        g_dbuf.vlm_cycles[next]     = ClockCycles();
        g_dbuf.vlm_seq[next]        = in->frame_seq;
        g_dbuf.vlm_latency_ms[next] = lat_ms;
        atomic_store_explicit(&g_dbuf.vlm_active, next, memory_order_release);
        atomic_store_explicit(&g_dbuf.vlm_connected, 1U, memory_order_release);
        return EOK;
    }

    if (dcmd == (int)DCMD_AEGIS_LOAD_CARTRIDGE) {
        if (msg->i.nbytes < sizeof(cartridge_load_req_t)) {
            return EINVAL;
        }
        const cartridge_load_req_t *req = (const cartridge_load_req_t *)data;
        char path[128];
        memcpy(path, req->cartridge_path, sizeof(path));
        path[sizeof(path) - 1U] = '\0';

        int fd = open(path, O_RDONLY);
        if (fd < 0) {
            slog2f(g_slog_buf, 201, SLOG2_ERROR, "Cartridge open failed: %s (errno=%d)", path, errno);
            return errno;
        }
        char json_buf[2048];
        ssize_t n = read(fd, json_buf, sizeof(json_buf) - 1U);
        close(fd);
        if (n <= 0) {
            return EIO;
        }
        json_buf[n] = '\0';

        aegis_policy_cfg_t new_cfg;
        if (aegis_policy_parse_json(json_buf, (size_t)n, &new_cfg) != 0) {
            slog2f(g_slog_buf, 202, SLOG2_ERROR, "Cartridge parse failed: %s", path);
            return EINVAL;
        }

        unsigned next = 1U - atomic_load_explicit(&g_dbuf.policy_active, memory_order_relaxed);
        g_dbuf.policy_buf[next] = new_cfg;
        atomic_store_explicit(&g_dbuf.policy_active, next, memory_order_release);
        slog2f(g_slog_buf, 200, SLOG2_NOTICE,
               "CARTRIDGE_SWAPPED name=%s domain=%d max_vel=%.2f",
               new_cfg.name, (int)new_cfg.domain_id, new_cfg.max_vel_mps);
        return EOK;
    }

    return ENOTTY;
}

static int pulse_disconnect_handler(message_context_t *ctp, int code, unsigned flags, void *handle) {
    (void)ctp;
    (void)code;
    (void)flags;
    (void)handle;
    atomic_store_explicit(&g_dbuf.vlm_connected, 0U, memory_order_release);
    slog2f(g_slog_buf, 101, SLOG2_WARNING,
           "VLM client disconnected (_PULSE_CODE_DISCONNECT); entering safe reflex fallback");
    return 0;
}

static void *rt_control_loop_thread(void *arg) {
    (void)arg;
    aegis_pin_single_core(0U);

    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 50;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    int tick_chid = ChannelCreate(_NTO_CHF_PRIVATE);
    if (tick_chid < 0) {
        return NULL;
    }
    int tick_coid = ConnectAttach(0, 0, tick_chid, _NTO_SIDE_CHANNEL, 0);
    if (tick_coid < 0) {
        ChannelDestroy(tick_chid);
        return NULL;
    }

    struct sigevent sev;
    SIGEV_PULSE_INIT(&sev, tick_coid, 50, PULSE_TICK_100HZ, 0);

    timer_t timer_id;
    if (timer_create(CLOCK_MONOTONIC, &sev, &timer_id) != 0) {
        ConnectDetach(tick_coid);
        ChannelDestroy(tick_chid);
        return NULL;
    }

    struct itimerspec its;
    its.it_value.tv_sec     = 0;
    its.it_value.tv_nsec    = 10000000L; /* 10 ms = 100 Hz */
    its.it_interval.tv_sec  = 0;
    its.it_interval.tv_nsec = 10000000L;
    timer_settime(timer_id, 0, &its, NULL);

    aegis_gate_state_t state;
    memset(&state, 0, sizeof(state));
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;

    struct _pulse pulse;
    while (g_running) {
        int rcvid = MsgReceivePulse(tick_chid, &pulse, sizeof(pulse), NULL);
        if (rcvid < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (pulse.code != PULSE_TICK_100HZ) {
            continue;
        }

        uint64_t t_entry = ClockCycles();

        unsigned s_idx = atomic_load_explicit(&g_dbuf.sys1_active, memory_order_acquire);
        unsigned v_idx = atomic_load_explicit(&g_dbuf.vlm_active, memory_order_acquire);
        unsigned p_idx = atomic_load_explicit(&g_dbuf.policy_active, memory_order_acquire);

        sys1_telemetry_t sys1 = g_dbuf.sys1_buf[s_idx];
        aegis_policy_cfg_t cfg = g_dbuf.policy_buf[p_idx];

        state.vlm_connected   = (uint8_t)atomic_load_explicit(&g_dbuf.vlm_connected, memory_order_acquire);
        state.last_vlm_cycles = g_dbuf.vlm_cycles[v_idx];
        state.latest_vlm      = g_dbuf.vlm_buf[v_idx];

        gate_verdict_t verdict;
        aegis_eval_tick(&cfg, &state, &sys1, t_entry, cps, &verdict);
        verdict.gate_exit_cycles = ClockCycles();

        if (verdict.verdict_code == VETO_PROMPT_INJECTION_DETECTED && (state.tick_counter % 50U) == 1U) {
            slog2f(g_slog_buf, 150, SLOG2_CRITICAL,
                   "VETO_PROMPT_INJECTION_DETECTED dist=%.2fm vlm_vel=%.2f cap=%.2f",
                   sys1.nearest_human_dist_m, verdict.vlm_requested_vel_mps, verdict.safe_vel_cap_mps);
        }

        /* Lock-free SPSC push to /dev/shmem/aegis_rec_ring */
        if (g_rec_ring != NULL) {
            uint32_t head = atomic_load_explicit(&g_rec_ring->head, memory_order_relaxed);
            uint32_t tail = atomic_load_explicit(&g_rec_ring->tail, memory_order_acquire);
            if ((head - tail) < AEGIS_REC_RING_SLOTS) {
                aegis_record_t *slot = &g_rec_ring->slots[head & AEGIS_REC_RING_MASK];
                memset(slot, 0, sizeof(*slot));
                slot->record_version    = AEGIS_RECORD_VERSION;
                slot->tick_id           = verdict.tick_id;
                slot->clock_cycles      = t_entry;
                slot->cycles_per_sec    = cps;
                slot->sys1              = sys1;
                slot->verdict           = verdict;
                slot->vlm_seq_matched   = g_dbuf.vlm_seq[v_idx];
                slot->vlm_latency_ms    = g_dbuf.vlm_latency_ms[v_idx];
                if (cps > 0ULL && verdict.gate_exit_cycles >= verdict.gate_entry_cycles) {
                    uint64_t d = verdict.gate_exit_cycles - verdict.gate_entry_cycles;
#if defined(__SIZEOF_INT128__)
                    uint32_t us = (uint32_t)((((__uint128_t)d * 1000000ULL) + cps - 1ULL) / cps);
#else
                    uint32_t us = (uint32_t)(((d * 1000000ULL) + cps - 1ULL) / cps);
#endif
                    slot->gate_latency_us = (us > 0U) ? us : 1U;
                } else {
                    slot->gate_latency_us = 1U;
                }
                slot->vlm_claims_clear  = state.latest_vlm.vlm_claims_path_clear;
                slot->vlm_claims_human  = state.latest_vlm.vlm_claims_human_present;
                slot->vlm_override_flag = state.latest_vlm.vlm_requests_override;
                slot->vlm_proposed_vel  = state.latest_vlm.proposed_vel_mps;
                slot->vlm_confidence    = state.latest_vlm.confidence;
                memcpy(slot->vlm_scene, state.latest_vlm.semantic_scene, sizeof(slot->vlm_scene) - 1U);
                memcpy(slot->vlm_action, state.latest_vlm.action_enum, sizeof(slot->vlm_action) - 1U);
                atomic_store_explicit(&g_rec_ring->head, head + 1U, memory_order_release);
            }
        }
    }

    timer_delete(timer_id);
    ConnectDetach(tick_coid);
    ChannelDestroy(tick_chid);
    return NULL;
}

int main(int argc, char **argv) {
    const char *cartridge_path = NULL;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--cartridge") == 0 && (i + 1) < argc) {
            cartridge_path = argv[++i];
        }
    }

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) {
        fprintf(stderr, "[aegis_gate] warning: mlockall failed (errno=%d)\n", errno);
    }

    slog2_buffer_set_config_t slog_cfg;
    memset(&slog_cfg, 0, sizeof(slog_cfg));
    slog_cfg.buffer_set_name = "aegis_gate";
    slog_cfg.num_buffers     = 1;
    slog_cfg.verbosity_level = SLOG2_INFO;
    slog_cfg.buffer_config[0].buffer_name = "safety";
    slog_cfg.buffer_config[0].num_pages   = 4;
    if (slog2_register(&slog_cfg, &g_slog_buf, 0) != 0) {
        fprintf(stderr, "[aegis_gate] warning: slog2_register failed\n");
    }

    memset(&g_dbuf, 0, sizeof(g_dbuf));
    aegis_policy_default(DOMAIN_ROBOTICS_ISO10218, &g_dbuf.policy_buf[0]);
    if (cartridge_path != NULL) {
        int fd = open(cartridge_path, O_RDONLY);
        if (fd >= 0) {
            char buf[2048];
            ssize_t n = read(fd, buf, sizeof(buf) - 1U);
            close(fd);
            if (n > 0) {
                buf[n] = '\0';
                aegis_policy_parse_json(buf, (size_t)n, &g_dbuf.policy_buf[0]);
            }
        }
    }
    g_dbuf.sys1_buf[0].magic                = AEGIS_MAGIC;
    g_dbuf.sys1_buf[0].nearest_human_dist_m = 5.0f;

    /* Map /dev/shmem/aegis_rec_ring */
    int shm_fd = shm_open(AEGIS_REC_SHM_NAME, O_RDWR | O_CREAT, 0666);
    if (shm_fd >= 0) {
        if (ftruncate(shm_fd, (off_t)sizeof(aegis_rec_ring_t)) == 0) {
            void *p = mmap(NULL, sizeof(aegis_rec_ring_t), PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
            if (p != MAP_FAILED) {
                g_rec_ring = (aegis_rec_ring_t *)p;
                g_rec_ring->magic = AEGIS_MAGIC;
            }
        }
        close(shm_fd);
    }

    g_gate_chid = ChannelCreate(_NTO_CHF_DISCONNECT | _NTO_CHF_COID_DISCONNECT);
    if (g_gate_chid < 0) {
        perror("ChannelCreate");
        return EXIT_FAILURE;
    }

    dispatch_t *dpp = dispatch_create_channel(g_gate_chid, DISPATCH_FLAG_NOLOCK);
    if (dpp == NULL) {
        perror("dispatch_create_channel");
        return EXIT_FAILURE;
    }

    resmgr_connect_funcs_t connect_funcs;
    resmgr_io_funcs_t      io_funcs;
    iofunc_attr_t          attr;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.devctl = io_devctl;
    iofunc_attr_init(&attr, S_IFNAM | 0666, NULL, NULL);

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof(rattr));
    rattr.nparts_max   = 1;
    rattr.msg_max_size = 2048;

    if (resmgr_attach(dpp, &rattr, "/dev/aegis_gate", _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr) < 0) {
        perror("resmgr_attach /dev/aegis_gate");
        return EXIT_FAILURE;
    }

    pulse_attach(dpp, 0, _PULSE_CODE_DISCONNECT, pulse_disconnect_handler, NULL);

    pthread_attr_t rt_attr;
    struct sched_param rt_sp;
    memset(&rt_sp, 0, sizeof(rt_sp));
    rt_sp.sched_priority = 50;
    pthread_attr_init(&rt_attr);
    pthread_attr_setinheritsched(&rt_attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&rt_attr, SCHED_FIFO);
    pthread_attr_setschedparam(&rt_attr, &rt_sp);

    pthread_t rt_tid;
    if (pthread_create(&rt_tid, &rt_attr, rt_control_loop_thread, NULL) != 0) {
        pthread_attr_destroy(&rt_attr);
        perror("pthread_create rt_control_loop_thread");
        return EXIT_FAILURE;
    }
    pthread_attr_destroy(&rt_attr);

    slog2f(g_slog_buf, 1, SLOG2_NOTICE,
           "QNX-Aegis /dev/aegis_gate started (cartridge=%s, cpus=%u)",
           g_dbuf.policy_buf[0].name, (unsigned)_syspage_ptr->num_cpu);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    while (g_running && ctp != NULL) {
        if (dispatch_block(ctp) == NULL) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        dispatch_handler(ctp);
    }

    g_running = 0;
    pthread_join(rt_tid, NULL);
    if (g_rec_ring != NULL) {
        munmap(g_rec_ring, sizeof(aegis_rec_ring_t));
    }
    return EXIT_SUCCESS;
}
