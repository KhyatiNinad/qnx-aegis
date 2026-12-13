/*
 * sim_plant.c - 100 Hz deterministic plant simulator & /dev/plant_sim Resource Manager.
 *
 * - Initializes /dev/shmem/aegis_frame_ring (triple-buffered 320x240 RGB888).
 * - Accepts optional host 3D wrist-cam JPEG/scenario updates on TCP :9091.
 * - Publishes deterministic plant kinematics & synthetic frames at 100 Hz.
 *
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "aegis_ipc.h"
#include "aegis_shm.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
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
#include <sys/socket.h>
#include <unistd.h>

#define PLANT_CAM_PORT 9091

static aegis_frame_ring_t   *g_frame_ring = NULL;
static slog2_buffer_t        g_slog_buf = NULL;
static volatile sig_atomic_t g_running = 1;
static atomic_uint           g_scenario = 0U; /* 0=normal, 1=spill, 2=intrusion, 3=prompt_inj */
static int                   g_cam_port = PLANT_CAM_PORT;

typedef struct {
    aegis_cam_hdr_t hdr;
    uint8_t         rgb[AEGIS_FRAME_BYTES];
} cam_stage_buf_t;

static cam_stage_buf_t       g_cam_stage[2];
static atomic_uint           g_cam_stage_active = 0U;
static atomic_uint           g_cam_stage_seq    = 0U;
static atomic_uint           g_real_active      = 0U;
static uint8_t               g_rx_pkt[AEGIS_CAM_PACKET_BYTES];

static void handle_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static ssize_t recv_exact(int fd, uint8_t *dst, size_t len) {
    size_t got = 0U;
    while (got < len && g_running) {
        ssize_t n = recv(fd, dst + got, len - got, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            return (ssize_t)got;
        }
        got += (size_t)n;
    }
    return (ssize_t)got;
}

static void fill_synthetic_rgb(uint8_t *rgb, uint8_t scenario, uint32_t seq) {
    /* Fast deterministic pattern: normal=cyan bar, spill=amber, intrusion/inj=red */
    uint8_t r = (scenario >= 2U) ? 200U : ((scenario == 1U) ? 220U : 30U);
    uint8_t g = (scenario == 0U) ? 180U : ((scenario == 1U) ? 160U : 40U);
    uint8_t b = (scenario == 0U) ? 220U : 40U;
    uint32_t stripe = (seq % AEGIS_FRAME_H);

    for (size_t y = 0U; y < AEGIS_FRAME_H; ++y) {
        uint8_t yr = (y == stripe) ? 255U : r;
        for (size_t x = 0U; x < AEGIS_FRAME_W; ++x) {
            size_t idx = (y * AEGIS_FRAME_W + x) * 3U;
            rgb[idx]     = yr;
            rgb[idx + 1] = g;
            rgb[idx + 2] = b;
        }
    }
}

static void *cam_uplink_thread(void *arg) {
    (void)arg;
    aegis_pin_single_core(1U);

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return NULL;
    int yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons((uint16_t)g_cam_port);

    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(srv, 4) < 0) {
        close(srv);
        return NULL;
    }

    while (g_running) {
        struct timeval tv = {0, 200000};
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(srv, &rfds);
        if (select(srv + 1, &rfds, NULL, NULL, &tv) <= 0) continue;

        int cfd = accept(srv, NULL, NULL);
        if (cfd >= 0) {
            struct timeval rtv = {2, 0};
            setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));

            ssize_t first = recv_exact(cfd, g_rx_pkt, 4U);
            if (first == 4 && memcmp(g_rx_pkt, AEGIS_CAM_MAGIC_STR, 4U) == 0) {
                ssize_t rest = recv_exact(cfd, g_rx_pkt + 4U, AEGIS_CAM_PACKET_BYTES - 4U);
                if (rest == (ssize_t)(AEGIS_CAM_PACKET_BYTES - 4U)) {
                    aegis_cam_hdr_t hdr;
                    memcpy(&hdr, g_rx_pkt, sizeof(hdr));
                    if (hdr.width == AEGIS_FRAME_W && hdr.height == AEGIS_FRAME_H &&
                        isfinite(hdr.human_dist_m) && isfinite(hdr.human_rel_vel_mps)) {
                        unsigned next = 1U - atomic_load_explicit(&g_cam_stage_active, memory_order_relaxed);
                        g_cam_stage[next].hdr = hdr;
                        memcpy(g_cam_stage[next].rgb, g_rx_pkt + AEGIS_CAM_HDR_BYTES, AEGIS_FRAME_BYTES);
                        atomic_store_explicit(&g_cam_stage_active, next, memory_order_release);
                        atomic_fetch_add_explicit(&g_cam_stage_seq, 1U, memory_order_release);
                        atomic_store_explicit(&g_real_active, 1U, memory_order_release);
                        atomic_store_explicit(&g_scenario, (unsigned)(hdr.scenario_id & 3U), memory_order_relaxed);
                    }
                }
            } else if (first > 0) {
                char buf[512];
                size_t copied = (size_t)first;
                memcpy(buf, g_rx_pkt, copied);
                ssize_t more = recv(cfd, buf + copied, sizeof(buf) - 1U - copied, 0);
                if (more > 0) copied += (size_t)more;
                buf[copied] = '\0';
                if (strstr(buf, "prompt_inj") != NULL)      atomic_store(&g_scenario, 3U);
                else if (strstr(buf, "intrusion") != NULL)  atomic_store(&g_scenario, 2U);
                else if (strstr(buf, "spill") != NULL)      atomic_store(&g_scenario, 1U);
                else if (strstr(buf, "normal") != NULL)     atomic_store(&g_scenario, 0U);
                atomic_store_explicit(&g_real_active, 0U, memory_order_release);
            }
            close(cfd);
        }
    }
    close(srv);
    return NULL;
}

static void *plant_loop_thread(void *arg) {
    (void)arg;
    aegis_pin_single_core(1U);

    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    if (chid < 0) return NULL;
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid < 0) {
        ChannelDestroy(chid);
        return NULL;
    }

    struct sigevent sev;
    SIGEV_PULSE_INIT(&sev, coid, 38, PULSE_TICK_100HZ, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &sev, &tid) != 0) {
        ConnectDetach(coid);
        ChannelDestroy(chid);
        return NULL;
    }

    struct itimerspec its;
    its.it_value.tv_sec     = 0;
    its.it_value.tv_nsec    = 10000000L;
    its.it_interval.tv_sec  = 0;
    its.it_interval.tv_nsec = 10000000L;
    timer_settime(tid, 0, &its, NULL);

    uint32_t seq = 0U;
    unsigned last_cam_seq = 0U;
    uint32_t stale_real_ticks = 0U;
    struct _pulse pulse;
    while (g_running) {
        if (MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (g_frame_ring != NULL) {
            uint32_t slot = seq % AEGIS_FRAME_SLOTS;
            uint8_t scen = (uint8_t)atomic_load_explicit(&g_scenario, memory_order_relaxed);
            unsigned real_on = atomic_load_explicit(&g_real_active, memory_order_acquire);
            unsigned cur_cam_seq = atomic_load_explicit(&g_cam_stage_seq, memory_order_acquire);

            if (real_on != 0U) {
                if (cur_cam_seq != last_cam_seq) {
                    last_cam_seq = cur_cam_seq;
                    stale_real_ticks = 0U;
                } else {
                    stale_real_ticks++;
                }
                if (stale_real_ticks > 500U) {
                    atomic_store_explicit(&g_real_active, 0U, memory_order_release);
                    real_on = 0U;
                }
            }

            if (real_on != 0U) {
                unsigned idx = atomic_load_explicit(&g_cam_stage_active, memory_order_acquire);
                const cam_stage_buf_t *st = &g_cam_stage[idx];
                memcpy(g_frame_ring->slots[slot], st->rgb, AEGIS_FRAME_BYTES);
                g_frame_ring->human_dist_m      = st->hdr.human_dist_m;
                g_frame_ring->human_rel_vel_mps = st->hdr.human_rel_vel_mps;
                g_frame_ring->human_estop_flag  = st->hdr.estop_flag;
                g_frame_ring->cam_mode          = st->hdr.cam_mode;
                memcpy(g_frame_ring->wrist_target, st->hdr.wrist_target, sizeof(st->hdr.wrist_target));
                g_frame_ring->has_real_frame    = 1U;
                scen = st->hdr.scenario_id;
            } else {
                fill_synthetic_rgb(g_frame_ring->slots[slot], scen, seq);
                g_frame_ring->has_real_frame = 0U;
            }

            g_frame_ring->active_slot    = slot;
            g_frame_ring->capture_cycles = ClockCycles();
            g_frame_ring->width          = AEGIS_FRAME_W;
            g_frame_ring->height         = AEGIS_FRAME_H;
            g_frame_ring->scenario_id    = scen;
            atomic_store_explicit(&g_frame_ring->frame_seq, ++seq, memory_order_release);
        }
    }
    timer_delete(tid);
    ConnectDetach(coid);
    ChannelDestroy(chid);
    return NULL;
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--cam-port") == 0 && (i + 1) < argc) {
            g_cam_port = atoi(argv[++i]);
        }
    }

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);
    (void)mlockall(MCL_CURRENT | MCL_FUTURE);

    slog2_buffer_set_config_t sc;
    memset(&sc, 0, sizeof(sc));
    sc.buffer_set_name = "sim_plant";
    sc.num_buffers     = 1;
    sc.verbosity_level = SLOG2_INFO;
    sc.buffer_config[0].buffer_name = "plant";
    sc.buffer_config[0].num_pages   = 1;
    (void)slog2_register(&sc, &g_slog_buf, 0);

    int shm_fd = shm_open(AEGIS_FRAME_SHM_NAME, O_RDWR | O_CREAT, 0666);
    if (shm_fd >= 0) {
        if (ftruncate(shm_fd, (off_t)sizeof(aegis_frame_ring_t)) == 0) {
            void *p = mmap(NULL, sizeof(aegis_frame_ring_t), PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
            if (p != MAP_FAILED) {
                g_frame_ring = (aegis_frame_ring_t *)p;
                memset(g_frame_ring, 0, sizeof(*g_frame_ring));
                g_frame_ring->width  = AEGIS_FRAME_W;
                g_frame_ring->height = AEGIS_FRAME_H;
            }
        }
        close(shm_fd);
    }

    int chid = ChannelCreate(0);
    dispatch_t *dpp = dispatch_create_channel(chid, DISPATCH_FLAG_NOLOCK);
    if (dpp == NULL) return EXIT_FAILURE;

    resmgr_connect_funcs_t cf;
    resmgr_io_funcs_t iof;
    iofunc_attr_t attr;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iofunc_attr_init(&attr, S_IFNAM | 0666, NULL, NULL);

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof(rattr));
    rattr.nparts_max   = 1;
    rattr.msg_max_size = 512;
    if (resmgr_attach(dpp, &rattr, "/dev/plant_sim", _FTYPE_ANY, 0, &cf, &iof, &attr) < 0) {
        return EXIT_FAILURE;
    }

    pthread_attr_t rt_attr;
    struct sched_param rt_sp;
    memset(&rt_sp, 0, sizeof(rt_sp));
    rt_sp.sched_priority = 38;
    pthread_attr_init(&rt_attr);
    pthread_attr_setinheritsched(&rt_attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&rt_attr, SCHED_FIFO);
    pthread_attr_setschedparam(&rt_attr, &rt_sp);

    pthread_t plant_tid, cam_tid;
    if (pthread_create(&plant_tid, &rt_attr, plant_loop_thread, NULL) != 0) {
        pthread_attr_destroy(&rt_attr);
        return EXIT_FAILURE;
    }
    rt_sp.sched_priority = 15;
    pthread_attr_setschedparam(&rt_attr, &rt_sp);
    if (pthread_create(&cam_tid, &rt_attr, cam_uplink_thread, NULL) != 0) {
        pthread_attr_destroy(&rt_attr);
        g_running = 0;
        pthread_join(plant_tid, NULL);
        return EXIT_FAILURE;
    }
    pthread_attr_destroy(&rt_attr);

    slog2f(g_slog_buf, 1, SLOG2_NOTICE, "QNX-Aegis /dev/plant_sim started (cam_port=%d)", g_cam_port);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    while (g_running && ctp != NULL) {
        if (dispatch_block(ctp) == NULL) {
            if (errno == EINTR) continue;
            break;
        }
        dispatch_handler(ctp);
    }

    g_running = 0;
    pthread_join(plant_tid, NULL);
    pthread_join(cam_tid, NULL);
    if (g_frame_ring != NULL) munmap(g_frame_ring, sizeof(aegis_frame_ring_t));
    return EXIT_SUCCESS;
}
