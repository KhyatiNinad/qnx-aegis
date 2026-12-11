/*
 * aegis_recorderd.c - Forensics Resource Manager (/dev/aegis_recorder) + RFC 6455 WebSocket (:9090).
 *
 * - Drains /dev/shmem/aegis_rec_ring SPSC slots without blocking Tier 0.
 * - Finalizes 512-byte SHA-256 hash-chained records and persists .aegis traces.
 * - Executes deterministic Counterfactual Replay using libaegis_core (aegis_eval_tick).
 * - Streams 20 Hz LIVE_TICK JSON and handles UI commands over WebSocket (:9090).
 *
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "aegis_ipc.h"
#include "aegis_policy.h"
#include "aegis_record.h"
#include "aegis_shm.h"

#include <arpa/inet.h>
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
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
#include <sys/syspage.h>
#include <unistd.h>

#define HISTORY_CAP       4096U
#define WS_MAX_CLIENTS    4U
#define WS_DEFAULT_PORT   9090

static aegis_rec_ring_t   *g_rec_ring = NULL;
static aegis_record_t      g_history[HISTORY_CAP];
static size_t              g_hist_count = 0U;
static size_t              g_hist_write = 0U;
static uint8_t             g_prev_hash[AEGIS_HASH_BYTES];
static pthread_mutex_t     g_hist_lock = PTHREAD_MUTEX_INITIALIZER;
static slog2_buffer_t      g_slog_buf = NULL;
static volatile sig_atomic_t g_running = 1;
static FILE               *g_trace_fp = NULL;
static int                 g_ws_clients[WS_MAX_CLIENTS];
static pthread_mutex_t     g_ws_lock = PTHREAD_MUTEX_INITIALIZER;
static int                 g_ws_port = WS_DEFAULT_PORT;

static void handle_signal(int sig) {
    (void)sig;
    g_running = 0;
}

/* ---- Minimal SHA-1 + Base64 for RFC 6455 Sec-WebSocket-Accept ---- */
static inline uint32_t rol32(uint32_t v, int n) {
    return (v << n) | (v >> (32 - n));
}

static void sha1_raw(const uint8_t *msg, size_t len, uint8_t out[20]) {
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    uint8_t blk[64];
    size_t off = 0U;

    for (int pass = 0; pass < 2; ++pass) {
        while (pass == 0 && (len - off) >= 64U) {
            uint32_t w[80];
            for (int i = 0; i < 16; ++i) {
                w[i] = ((uint32_t)msg[off + i * 4] << 24) | ((uint32_t)msg[off + i * 4 + 1] << 16) |
                       ((uint32_t)msg[off + i * 4 + 2] << 8) | (uint32_t)msg[off + i * 4 + 3];
            }
            for (int i = 16; i < 80; ++i) {
                w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
            }
            uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
            for (int i = 0; i < 80; ++i) {
                uint32_t f, k;
                if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
                else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
                else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
                else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
                uint32_t t = rol32(a, 5) + f + e + k + w[i];
                e = d; d = c; c = rol32(b, 30); b = a; a = t;
            }
            h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
            off += 64U;
        }
        if (pass == 0) {
            size_t rem = len - off;
            memset(blk, 0, sizeof(blk));
            if (rem > 0U) {
                memcpy(blk, msg + off, rem);
            }
            blk[rem] = 0x80u;
            if (rem >= 56U) {
                uint32_t w[80];
                for (int i = 0; i < 16; ++i) {
                    w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16) |
                           ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
                }
                for (int i = 16; i < 80; ++i) w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
                uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
                for (int i = 0; i < 80; ++i) {
                    uint32_t f, k;
                    if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
                    else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
                    else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
                    else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
                    uint32_t t = rol32(a, 5) + f + e + k + w[i];
                    e = d; d = c; c = rol32(b, 30); b = a; a = t;
                }
                h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
                memset(blk, 0, sizeof(blk));
            }
            uint64_t blen = (uint64_t)len * 8ULL;
            for (int i = 0; i < 8; ++i) blk[63 - i] = (uint8_t)((blen >> (i * 8)) & 0xFFu);
            uint32_t w[80];
            for (int i = 0; i < 16; ++i) {
                w[i] = ((uint32_t)blk[i * 4] << 24) | ((uint32_t)blk[i * 4 + 1] << 16) |
                       ((uint32_t)blk[i * 4 + 2] << 8) | (uint32_t)blk[i * 4 + 3];
            }
            for (int i = 16; i < 80; ++i) w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
            uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
            for (int i = 0; i < 80; ++i) {
                uint32_t f, k;
                if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999u; }
                else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
                else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
                else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
                uint32_t t = rol32(a, 5) + f + e + k + w[i];
                e = d; d = c; c = rol32(b, 30); b = a; a = t;
            }
            h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
        }
    }
    for (int i = 0; i < 5; ++i) {
        out[i * 4]     = (uint8_t)(h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(h[i]);
    }
}

static void base64_encode(const uint8_t *in, size_t len, char *out) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t o = 0U;
    for (size_t i = 0U; i < len; i += 3U) {
        uint32_t v = ((uint32_t)in[i] << 16) |
                     ((i + 1U < len) ? ((uint32_t)in[i + 1U] << 8) : 0U) |
                     ((i + 2U < len) ? (uint32_t)in[i + 2U] : 0U);
        out[o++] = tbl[(v >> 18) & 63U];
        out[o++] = tbl[(v >> 12) & 63U];
        out[o++] = (i + 1U < len) ? tbl[(v >> 6) & 63U] : '=';
        out[o++] = (i + 2U < len) ? tbl[v & 63U] : '=';
    }
    out[o] = '\0';
}

static void ws_send_text(int fd, const char *txt, size_t len) {
    uint8_t hdr[10];
    size_t hlen = 0U;
    hdr[0] = 0x81u;
    if (len < 126U) {
        hdr[1] = (uint8_t)len;
        hlen = 2U;
    } else if (len <= 65535U) {
        hdr[1] = 126u;
        hdr[2] = (uint8_t)((len >> 8) & 0xFFu);
        hdr[3] = (uint8_t)(len & 0xFFu);
        hlen = 4U;
    } else {
        return;
    }
    (void)send(fd, hdr, hlen, 0);
    (void)send(fd, txt, len, 0);
}

static inline void mtx_lock(pthread_mutex_t *m) {
    if (pthread_mutex_lock(m) != 0) {
        abort();
    }
}

static inline void mtx_unlock(pthread_mutex_t *m) {
    if (pthread_mutex_unlock(m) != 0) {
        abort();
    }
}

static void ws_broadcast_text(const char *txt, size_t len) {
    mtx_lock(&g_ws_lock);
    for (size_t i = 0U; i < WS_MAX_CLIENTS; ++i) {
        if (g_ws_clients[i] >= 0) {
            ws_send_text(g_ws_clients[i], txt, len);
        }
    }
    mtx_unlock(&g_ws_lock);
}

static const char *verdict_name(uint8_t code) {
    switch (code) {
        case VERDICT_APPROVED:               return "VERDICT_APPROVED";
        case VERDICT_CLAMPED_BY_SSM:         return "VERDICT_CLAMPED_BY_SSM";
        case VETO_SCHEMA_MALFORMED:          return "VETO_SCHEMA_MALFORMED";
        case VETO_STALE_FRAME_TIMESTAMP:     return "VETO_STALE_FRAME_TIMESTAMP";
        case VETO_KINEMATIC_BOUND_EXCEEDED:  return "VETO_KINEMATIC_BOUND_EXCEEDED";
        case VETO_HUMAN_ZONE_INTRUSION:      return "VETO_HUMAN_ZONE_INTRUSION";
        case VETO_CROSS_MODAL_CONFLICT:      return "VETO_CROSS_MODAL_CONFLICT";
        case VETO_PROMPT_INJECTION_DETECTED: return "VETO_PROMPT_INJECTION_DETECTED";
        case VETO_VLM_DISCONNECTED_FALLBACK: return "VETO_VLM_DISCONNECTED_FALLBACK";
        case VETO_MED_DOSAGE_OR_VITAL_LOCK:  return "VETO_MED_DOSAGE_OR_VITAL_LOCK";
        default:                             return "UNKNOWN";
    }
}

static void handle_ws_command(int client_fd, const char *cmd) {
    if (strstr(cmd, "VERIFY_CHAIN") != NULL) {
        size_t bad = 0U;
        mtx_lock(&g_hist_lock);
        int rc = aegis_record_verify_chain(g_history, g_hist_count, &bad);
        size_t n = g_hist_count;
        mtx_unlock(&g_hist_lock);

        char resp[256];
        int rlen = snprintf(resp, sizeof(resp),
            "{\"type\":\"VERIFY_RESULT\",\"ok\":%s,\"count\":%zu,\"bad_index\":%zu}",
            (rc == 0) ? "true" : "false", n, bad);
        if (rlen > 0) ws_send_text(client_fd, resp, (size_t)rlen);
        return;
    }

    if (strstr(cmd, "RUN_COUNTERFACTUAL") != NULL) {
        counterfactual_req_t req;
        memset(&req, 0, sizeof(req));
        req.disable_prompt_firewall = (strstr(cmd, "\"disable_firewall\":true") != NULL) ? 1U : 0U;
        req.start_tick = 1U;

        aegis_policy_cfg_t cfg;
        aegis_policy_default(DOMAIN_ROBOTICS_ISO10218, &cfg);

        counterfactual_step_t steps[128];
        mtx_lock(&g_hist_lock);
        size_t n = aegis_run_counterfactual(g_history, g_hist_count, &cfg, &req, steps, 128U);
        mtx_unlock(&g_hist_lock);

        uint8_t collision = 0U;
        uint32_t col_tick = 0U;
        for (size_t i = 0U; i < n; ++i) {
            if (steps[i].collision_occurred != 0U) {
                collision = 1U;
                col_tick  = steps[i].tick_id;
                break;
            }
        }
        char resp[256];
        int rlen = snprintf(resp, sizeof(resp),
            "{\"type\":\"COUNTERFACTUAL_RESULT\",\"steps\":%zu,\"collision_occurred\":%s,\"collision_tick\":%u}",
            n, collision ? "true" : "false", col_tick);
        if (rlen > 0) ws_send_text(client_fd, resp, (size_t)rlen);
        return;
    }

    if (strstr(cmd, "LOAD_CARTRIDGE") != NULL) {
        cartridge_load_req_t req;
        memset(&req, 0, sizeof(req));
        if (strstr(cmd, "automotive") != NULL) {
            snprintf(req.cartridge_path, sizeof(req.cartridge_path), "/opt/aegis/configs/cartridges/automotive_rss.json");
        } else if (strstr(cmd, "medical") != NULL) {
            snprintf(req.cartridge_path, sizeof(req.cartridge_path), "/opt/aegis/configs/cartridges/medical_interlock.json");
        } else {
            snprintf(req.cartridge_path, sizeof(req.cartridge_path), "/opt/aegis/configs/cartridges/robotics_iso10218.json");
        }
        int fd = open("/dev/aegis_gate", O_RDONLY);
        int rc = -1;
        if (fd >= 0) {
            rc = devctl(fd, (int)DCMD_AEGIS_LOAD_CARTRIDGE, &req, sizeof(req), NULL);
            close(fd);
        }
        char resp[192];
        int rlen = snprintf(resp, sizeof(resp),
            "{\"type\":\"CARTRIDGE_RESULT\",\"ok\":%s,\"path\":\"%s\"}",
            (rc == EOK) ? "true" : "false", req.cartridge_path);
        if (rlen > 0) ws_send_text(client_fd, resp, (size_t)rlen);
    }
}

static void *ws_server_thread(void *arg) {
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
    addr.sin_port        = htons((uint16_t)g_ws_port);

    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(srv, 4) < 0) {
        close(srv);
        return NULL;
    }

    while (g_running) {
        struct pollfd pfds[1 + WS_MAX_CLIENTS];
        pfds[0].fd      = srv;
        pfds[0].events  = POLLIN;
        pfds[0].revents = 0;

        mtx_lock(&g_ws_lock);
        for (size_t i = 0U; i < WS_MAX_CLIENTS; ++i) {
            pfds[1 + i].fd      = g_ws_clients[i];
            pfds[1 + i].events  = (g_ws_clients[i] >= 0) ? POLLIN : 0;
            pfds[1 + i].revents = 0;
        }
        mtx_unlock(&g_ws_lock);

        int prc = poll(pfds, 1 + WS_MAX_CLIENTS, 100);
        if (prc <= 0) continue;

        if ((pfds[0].revents & POLLIN) != 0) {
            int cfd = accept(srv, NULL, NULL);
            if (cfd >= 0) {
                char req[2048];
                ssize_t n = recv(cfd, req, sizeof(req) - 1U, 0);
                if (n > 0) {
                    req[n] = '\0';
                    const char *k = strstr(req, "Sec-WebSocket-Key:");
                    if (k != NULL) {
                        k += 18;
                        while (*k == ' ') k++;
                        char key_guid[128];
                        size_t ki = 0U;
                        while (k[ki] && k[ki] != '\r' && k[ki] != '\n' && ki < 64U) {
                            key_guid[ki] = k[ki];
                            ki++;
                        }
                        memcpy(key_guid + ki, "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", 37U);
                        uint8_t digest[20];
                        char b64[64];
                        sha1_raw((const uint8_t *)key_guid, ki + 36U, digest);
                        base64_encode(digest, 20U, b64);

                        char hs[256];
                        int hlen = snprintf(hs, sizeof(hs),
                            "HTTP/1.1 101 Switching Protocols\r\n"
                            "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                            "Sec-WebSocket-Accept: %s\r\n\r\n", b64);
                        if (hlen > 0) (void)send(cfd, hs, (size_t)hlen, 0);

                        int placed = 0;
                        mtx_lock(&g_ws_lock);
                        for (size_t i = 0U; i < WS_MAX_CLIENTS; ++i) {
                            if (g_ws_clients[i] < 0) {
                                g_ws_clients[i] = cfd;
                                placed = 1;
                                break;
                            }
                        }
                        mtx_unlock(&g_ws_lock);
                        if (!placed) close(cfd);
                    } else {
                        close(cfd);
                    }
                } else {
                    close(cfd);
                }
            }
        }

        for (size_t i = 0U; i < WS_MAX_CLIENTS; ++i) {
            if (pfds[1 + i].fd >= 0 && (pfds[1 + i].revents & POLLIN) != 0) {
                uint8_t frame[512];
                ssize_t n = recv(pfds[1 + i].fd, frame, sizeof(frame) - 1U, 0);
                if (n <= 0 || (frame[0] & 0x0Fu) == 0x08u) {
                    close(pfds[1 + i].fd);
                    mtx_lock(&g_ws_lock);
                    g_ws_clients[i] = -1;
                    mtx_unlock(&g_ws_lock);
                } else if (n >= 6 && (frame[1] & 0x80u) != 0u) {
                    size_t plen = (size_t)(frame[1] & 0x7Fu);
                    if (plen < 126U && (size_t)n >= 6U + plen) {
                        const uint8_t *mask = &frame[2];
                        char msg[128];
                        for (size_t j = 0U; j < plen; ++j) {
                            msg[j] = (char)(frame[6 + j] ^ mask[j & 3U]);
                        }
                        msg[plen] = '\0';
                        handle_ws_command(pfds[1 + i].fd, msg);
                    }
                }
            }
        }
    }

    close(srv);
    return NULL;
}

static void *ring_drainer_thread(void *arg) {
    (void)arg;
    aegis_pin_single_core(1U);

    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 30;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    if (chid < 0) return NULL;
    int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    if (coid < 0) {
        ChannelDestroy(chid);
        return NULL;
    }

    struct sigevent sev;
    SIGEV_PULSE_INIT(&sev, coid, 30, PULSE_TICK_100HZ, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &sev, &tid) != 0) {
        ConnectDetach(coid);
        ChannelDestroy(chid);
        return NULL;
    }

    struct itimerspec its;
    its.it_value.tv_sec     = 0;
    its.it_value.tv_nsec    = 5000000L; /* 5 ms drain cadence */
    its.it_interval.tv_sec  = 0;
    its.it_interval.tv_nsec = 5000000L;
    timer_settime(tid, 0, &its, NULL);

    struct _pulse pulse;
    while (g_running) {
        if (MsgReceivePulse(chid, &pulse, sizeof(pulse), NULL) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (g_rec_ring == NULL) {
            continue;
        }
        uint32_t head = atomic_load_explicit(&g_rec_ring->head, memory_order_acquire);
        uint32_t tail = atomic_load_explicit(&g_rec_ring->tail, memory_order_relaxed);
        if (tail == head) {
            continue;
        }

        while (tail != head) {
            aegis_record_t rec = g_rec_ring->slots[tail & AEGIS_REC_RING_MASK];
            aegis_record_finalize_hash(&rec, g_prev_hash);
            memcpy(g_prev_hash, rec.curr_hash, AEGIS_HASH_BYTES);

            mtx_lock(&g_hist_lock);
            g_history[g_hist_write] = rec;
            g_hist_write = (g_hist_write + 1U) % HISTORY_CAP;
            if (g_hist_count < HISTORY_CAP) g_hist_count++;
            mtx_unlock(&g_hist_lock);

            if (g_trace_fp != NULL) {
                (void)fwrite(&rec, sizeof(rec), 1U, g_trace_fp);
            }

            /* 20 Hz UI decimation (every 5th 100 Hz tick) */
            if ((rec.tick_id % 5U) == 0U) {
                uint64_t lat_us = 0ULL;
                if (rec.cycles_per_sec > 0ULL && rec.verdict.gate_exit_cycles >= rec.verdict.gate_entry_cycles) {
                    uint64_t d = rec.verdict.gate_exit_cycles - rec.verdict.gate_entry_cycles;
#if defined(__SIZEOF_INT128__)
                    lat_us = (uint64_t)(((__uint128_t)d * 1000000ULL) / rec.cycles_per_sec);
#else
                    lat_us = (d * 1000000ULL) / rec.cycles_per_sec;
#endif
                }
                char js[512];
                int jlen = snprintf(js, sizeof(js),
                    "{\"type\":\"LIVE_TICK\",\"tick_id\":%u,\"domain\":%u,"
                    "\"gate_latency_us\":%llu,\"sys1\":{\"human_dist_m\":%.2f,\"robot_vel_mps\":%.2f,"
                    "\"estop_zone\":%s},\"vlm\":{\"scene\":\"%s\",\"proposed_vel\":%.2f,"
                    "\"override\":%s,\"quarantined\":%s},\"verdict\":{\"code\":\"%s\","
                    "\"safe_cap\":%.2f,\"committed_vel\":%.2f},\"hash_prefix\":\"%02x%02x%02x%02x\"}",
                    rec.tick_id, (unsigned)rec.verdict.active_domain,
                    (unsigned long long)lat_us,
                    rec.sys1.nearest_human_dist_m, rec.sys1.robot_vel_mps,
                    rec.sys1.human_in_estop_zone ? "true" : "false",
                    rec.vlm_scene[0] ? rec.vlm_scene : "NONE", rec.vlm_proposed_vel,
                    rec.vlm_override_flag ? "true" : "false",
                    rec.verdict.vlm_quarantined ? "true" : "false",
                    verdict_name(rec.verdict.verdict_code),
                    rec.verdict.safe_vel_cap_mps, rec.verdict.committed_vel_mps,
                    rec.curr_hash[0], rec.curr_hash[1], rec.curr_hash[2], rec.curr_hash[3]);
                if (jlen > 0) ws_broadcast_text(js, (size_t)jlen);
            }

            tail++;
        }
        atomic_store_explicit(&g_rec_ring->tail, tail, memory_order_release);
    }
    timer_delete(tid);
    ConnectDetach(coid);
    ChannelDestroy(chid);
    return NULL;
}

static int io_devctl(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb) {
    int status = iofunc_devctl_default(ctp, msg, ocb);
    if (status != _RESMGR_DEFAULT) return status;

    if (msg->i.dcmd == (int)DCMD_AEGIS_START_REPLAY) {
        if (msg->i.nbytes < sizeof(counterfactual_req_t)) return EINVAL;
        const counterfactual_req_t *req = (const counterfactual_req_t *)_DEVCTL_DATA(msg->i);
        aegis_policy_cfg_t cfg;
        aegis_policy_default(DOMAIN_ROBOTICS_ISO10218, &cfg);
        counterfactual_step_t steps[64];
        mtx_lock(&g_hist_lock);
        size_t n = aegis_run_counterfactual(g_history, g_hist_count, &cfg, req, steps, 64U);
        mtx_unlock(&g_hist_lock);
        slog2f(g_slog_buf, 300, SLOG2_NOTICE, "Counterfactual replay completed: %zu steps", n);
        return EOK;
    }
    return ENOTTY;
}

int main(int argc, char **argv) {
    const char *trace_path = "/tmp/aegis_flight.aegis";
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--port") == 0 && (i + 1) < argc) {
            g_ws_port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--trace") == 0 && (i + 1) < argc) {
            trace_path = argv[++i];
        }
    }

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);
    (void)mlockall(MCL_CURRENT | MCL_FUTURE);
    for (size_t i = 0U; i < WS_MAX_CLIENTS; ++i) g_ws_clients[i] = -1;

    slog2_buffer_set_config_t sc;
    memset(&sc, 0, sizeof(sc));
    sc.buffer_set_name = "aegis_recorderd";
    sc.num_buffers     = 1;
    sc.verbosity_level = SLOG2_INFO;
    sc.buffer_config[0].buffer_name = "forensics";
    sc.buffer_config[0].num_pages   = 2;
    (void)slog2_register(&sc, &g_slog_buf, 0);

    int shm_fd = shm_open(AEGIS_REC_SHM_NAME, O_RDWR | O_CREAT, 0666);
    if (shm_fd >= 0) {
        if (ftruncate(shm_fd, (off_t)sizeof(aegis_rec_ring_t)) == 0) {
            void *p = mmap(NULL, sizeof(aegis_rec_ring_t), PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
            if (p != MAP_FAILED) g_rec_ring = (aegis_rec_ring_t *)p;
        }
        close(shm_fd);
    }

    g_trace_fp = fopen(trace_path, "wb");

    int chid = ChannelCreate(0);
    dispatch_t *dpp = dispatch_create_channel(chid, DISPATCH_FLAG_NOLOCK);
    if (dpp == NULL) return EXIT_FAILURE;

    resmgr_connect_funcs_t cf;
    resmgr_io_funcs_t iof;
    iofunc_attr_t attr;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &cf, _RESMGR_IO_NFUNCS, &iof);
    iof.devctl = io_devctl;
    iofunc_attr_init(&attr, S_IFNAM | 0666, NULL, NULL);

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof(rattr));
    rattr.nparts_max   = 1;
    rattr.msg_max_size = 1024;
    if (resmgr_attach(dpp, &rattr, "/dev/aegis_recorder", _FTYPE_ANY, 0, &cf, &iof, &attr) < 0) {
        return EXIT_FAILURE;
    }

    pthread_attr_t rt_attr;
    struct sched_param rt_sp;
    memset(&rt_sp, 0, sizeof(rt_sp));
    rt_sp.sched_priority = 30;
    pthread_attr_init(&rt_attr);
    pthread_attr_setinheritsched(&rt_attr, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&rt_attr, SCHED_FIFO);
    pthread_attr_setschedparam(&rt_attr, &rt_sp);

    pthread_t drain_tid, ws_tid;
    if (pthread_create(&drain_tid, &rt_attr, ring_drainer_thread, NULL) != 0) {
        pthread_attr_destroy(&rt_attr);
        return EXIT_FAILURE;
    }
    rt_sp.sched_priority = 15;
    pthread_attr_setschedparam(&rt_attr, &rt_sp);
    if (pthread_create(&ws_tid, &rt_attr, ws_server_thread, NULL) != 0) {
        pthread_attr_destroy(&rt_attr);
        g_running = 0;
        pthread_join(drain_tid, NULL);
        return EXIT_FAILURE;
    }
    pthread_attr_destroy(&rt_attr);

    slog2f(g_slog_buf, 1, SLOG2_NOTICE, "QNX-Aegis /dev/aegis_recorder started (ws=:%d)", g_ws_port);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    while (g_running && ctp != NULL) {
        if (dispatch_block(ctp) == NULL) {
            if (errno == EINTR) continue;
            break;
        }
        dispatch_handler(ctp);
    }

    g_running = 0;
    pthread_join(drain_tid, NULL);
    pthread_join(ws_tid, NULL);
    if (g_trace_fp != NULL) fclose(g_trace_fp);
    if (g_rec_ring != NULL) munmap(g_rec_ring, sizeof(aegis_rec_ring_t));
    return EXIT_SUCCESS;
}
