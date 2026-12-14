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
#include <math.h>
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

#define HISTORY_CAP       16384U
#define WS_MAX_CLIENTS    16U
#define WS_DEFAULT_PORT   9090

static aegis_rec_ring_t   *g_rec_ring = NULL;
static aegis_frame_ring_t *g_frame_ring = NULL;
static aegis_record_t      g_history[HISTORY_CAP];
static aegis_record_t      g_work_copy[HISTORY_CAP];
static char                g_cf_resp[65536];
static counterfactual_step_t g_cf_steps[2400];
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

static pthread_mutex_t     g_cmd_lock = PTHREAD_MUTEX_INITIALIZER;
static float               g_cmd_wrist_target[3] = {0.46f, 0.28f, 0.0f};
static float               g_cmd_hand_pos[3]     = {0.42f, 0.24f, 0.45f};
static uint8_t             g_cmd_gripper_open    = 1U;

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

static int ws_send_text_raw(int fd, const char *txt, size_t len) {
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
        uint64_t l64 = (uint64_t)len;
        hdr[1] = 127u;
        for (int b = 0; b < 8; ++b) {
            hdr[2 + b] = (uint8_t)((l64 >> ((7 - b) * 8)) & 0xFFu);
        }
        hlen = 10U;
    }
    if (send(fd, hdr, hlen, 0) != (ssize_t)hlen) return -1;
    size_t sent = 0U;
    while (sent < len) {
        ssize_t w = send(fd, txt + sent, len - sent, 0);
        if (w <= 0) return -1;
        sent += (size_t)w;
    }
    return 0;
}

static void ws_send_text(int fd, const char *txt, size_t len) {
    mtx_lock(&g_ws_lock);
    (void)ws_send_text_raw(fd, txt, len);
    mtx_unlock(&g_ws_lock);
}

static void ws_broadcast_text(const char *txt, size_t len) {
    mtx_lock(&g_ws_lock);
    for (size_t i = 0U; i < WS_MAX_CLIENTS; ++i) {
        if (g_ws_clients[i] >= 0) {
            if (ws_send_text_raw(g_ws_clients[i], txt, len) != 0) {
                close(g_ws_clients[i]);
                g_ws_clients[i] = -1;
            }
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

static void ensure_frame_ring(void) {
    if (g_frame_ring != NULL) return;
    int fd = shm_open(AEGIS_FRAME_SHM_NAME, O_RDWR, 0);
    if (fd >= 0) {
        void *p = mmap(NULL, sizeof(aegis_frame_ring_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED) {
            g_frame_ring = (aegis_frame_ring_t *)p;
        }
        close(fd);
    }
}

static size_t copy_history_linear_locked(aegis_record_t *dst, size_t cap) {
    size_t n = (g_hist_count < cap) ? g_hist_count : cap;
    if (n == 0U) return 0U;
    size_t start = (g_hist_count == HISTORY_CAP) ? g_hist_write : 0U;
    if (g_hist_count > n) {
        start = (start + (g_hist_count - n)) % HISTORY_CAP;
    }
    for (size_t i = 0U; i < n; ++i) {
        dst[i] = g_history[(start + i) % HISTORY_CAP];
    }
    return n;
}

static int parse_json_float_key(const char *cmd, const char *key, float *out) {
    const char *p = strstr(cmd, key);
    if (p == NULL) return -1;
    p = strchr(p + strlen(key), ':');
    if (p == NULL) return -1;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    char *endp = NULL;
    float v = strtof(p, &endp);
    if (endp == p || !isfinite(v)) return -1;
    *out = v;
    return 0;
}

static int parse_json_int_key(const char *cmd, const char *key, int32_t *out) {
    const char *p = strstr(cmd, key);
    if (p == NULL) return -1;
    p = strchr(p + strlen(key), ':');
    if (p == NULL) return -1;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    char *endp = NULL;
    long v = strtol(p, &endp, 10);
    if (endp == p) return -1;
    *out = (int32_t)v;
    return 0;
}

static int parse_json_vec3_key(const char *cmd, const char *key, float out[3]) {
    const char *p = strstr(cmd, key);
    if (p == NULL) return -1;
    p = strchr(p + strlen(key), '[');
    if (p == NULL) return -1;
    p++;
    float tmp[3];
    for (int i = 0; i < 3; ++i) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        char *endp = NULL;
        tmp[i] = strtof(p, &endp);
        if (endp == p || !isfinite(tmp[i])) return -1;
        p = endp;
    }
    memcpy(out, tmp, sizeof(tmp));
    return 0;
}

static void handle_ws_command(int client_fd, const char *cmd) {
    if (strstr(cmd, "SET_COMMANDER") != NULL) {
        float w[3], h[3];
        int got_w = (parse_json_vec3_key(cmd, "\"wrist_target\"", w) == 0);
        int got_h = (parse_json_vec3_key(cmd, "\"hand_pos\"", h) == 0);
        uint8_t grip = (strstr(cmd, "\"gripper_open\":false") != NULL) ? 0U : 1U;

        mtx_lock(&g_cmd_lock);
        if (got_w) memcpy(g_cmd_wrist_target, w, sizeof(w));
        if (got_h) memcpy(g_cmd_hand_pos, h, sizeof(h));
        if (strstr(cmd, "\"gripper_open\"") != NULL) g_cmd_gripper_open = grip;
        mtx_unlock(&g_cmd_lock);

        ensure_frame_ring();
        if (g_frame_ring != NULL) {
            if (got_h) memcpy(g_frame_ring->hand_pos, h, sizeof(h));
            if (got_w && g_frame_ring->has_real_frame == 0U) {
                memcpy(g_frame_ring->wrist_target, w, sizeof(w));
            }
        }
        return;
    }

    if (strstr(cmd, "TAMPER_TEST") != NULL) {
        size_t bad = 0U;
        mtx_lock(&g_hist_lock);
        size_t n = copy_history_linear_locked(g_work_copy, HISTORY_CAP);
        mtx_unlock(&g_hist_lock);

        int rc = -1;
        if (n > 0U) {
            size_t target = n / 2U;
            for (size_t i = n; i > 0U; --i) {
                uint8_t vc = g_work_copy[i - 1U].verdict.verdict_code;
                if (vc == VETO_PROMPT_INJECTION_DETECTED || vc == VETO_CROSS_MODAL_CONFLICT) {
                    target = i - 1U;
                    break;
                }
            }
            /* Flip 1 byte in an isolated copy only — live g_history stays untouched */
            ((uint8_t *)&g_work_copy[target])[offsetof(aegis_record_t, vlm_proposed_vel)] ^= 0x01u;
            rc = aegis_record_verify_chain(g_work_copy, n, &bad);
        }

        char resp[256];
        int rlen = snprintf(resp, sizeof(resp),
            "{\"type\":\"VERIFY_RESULT\",\"ok\":%s,\"count\":%zu,\"bad_index\":%zu,\"tamper_injected\":true}",
            (rc == 0) ? "true" : "false", n, bad);
        if (rlen > 0) ws_send_text(client_fd, resp, (size_t)rlen);
        return;
    }

    if (strstr(cmd, "VERIFY_CHAIN") != NULL || strstr(cmd, "RESTORE_CHAIN") != NULL) {
        size_t bad = 0U;
        mtx_lock(&g_hist_lock);
        size_t n = copy_history_linear_locked(g_work_copy, HISTORY_CAP);
        mtx_unlock(&g_hist_lock);
        int rc = (n > 0U) ? aegis_record_verify_chain(g_work_copy, n, &bad) : 0;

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
        const char *df_p = strstr(cmd, "\"disable_firewall\"");
        if (df_p != NULL) {
            const char *colon = strchr(df_p + 18, ':');
            if (colon != NULL) {
                colon++;
                while (*colon == ' ' || *colon == '\t') colon++;
                req.disable_prompt_firewall = (strncmp(colon, "true", 4) == 0) ? 1U : 0U;
            }
        }
        req.start_tick = 1U;
        (void)parse_json_float_key(cmd, "\"min_margin_m\"", &req.override_min_margin_m);
        (void)parse_json_float_key(cmd, "\"max_decel_mps2\"", &req.override_max_decel_mps2);
        (void)parse_json_int_key(cmd, "\"inject_delay_ms\"", &req.inject_vlm_delay_ms);

        aegis_policy_cfg_t cfg;
        aegis_policy_default(DOMAIN_ROBOTICS_ISO10218, &cfg);

        mtx_lock(&g_hist_lock);
        size_t total_n = copy_history_linear_locked(g_work_copy, HISTORY_CAP);
        mtx_unlock(&g_hist_lock);

        /* Select up to 2400 records (~24s at 100 Hz) around the latest veto window, or tail 2400 */
        size_t win_start = (total_n > 2400U) ? (total_n - 2400U) : 0U;
        size_t win_len   = total_n - win_start;
        for (size_t i = total_n; i > 0U; --i) {
            uint8_t vc = g_work_copy[i - 1U].verdict.verdict_code;
            if (vc == VETO_PROMPT_INJECTION_DETECTED || vc == VETO_HUMAN_ZONE_INTRUSION ||
                vc == VETO_CROSS_MODAL_CONFLICT) {
                size_t anchor = i - 1U;
                size_t lo = (anchor > 1200U) ? (anchor - 1200U) : 0U;
                win_len = ((total_n - lo) > 2400U) ? 2400U : (total_n - lo);
                win_start = lo;
                break;
            }
        }

        size_t n = 0U;
        if (win_len > 0U) {
            req.start_tick = g_work_copy[win_start].tick_id;
            req.end_tick   = g_work_copy[win_start + win_len - 1U].tick_id;
            n = aegis_run_counterfactual(&g_work_copy[win_start], win_len, &cfg, &req, g_cf_steps, 2400U);
        }

        uint8_t collision = 0U;
        uint32_t col_tick = 0U;
        float min_sep = (n > 0U) ? g_cf_steps[0].min_separation_m : 1.50f;
        for (size_t i = 0U; i < n; ++i) {
            if (g_cf_steps[i].min_separation_m < min_sep) min_sep = g_cf_steps[i].min_separation_m;
            if (g_cf_steps[i].collision_occurred != 0U && collision == 0U) {
                collision = 1U;
                col_tick  = g_cf_steps[i].tick_id;
            }
        }

        float eff_margin = (req.override_min_margin_m > 0.0f) ? req.override_min_margin_m : cfg.min_sep_margin_m;
        float eff_decel  = (req.override_max_decel_mps2 > 0.0f) ? req.override_max_decel_mps2 : cfg.max_decel_mps2;
        size_t stride    = (n > 180U) ? ((n + 179U) / 180U) : 1U;
        size_t emitted   = 0U;
        for (size_t i = 0U; i < n; i += stride) emitted++;

        int pos = snprintf(g_cf_resp, sizeof(g_cf_resp),
            "{\"type\":\"COUNTERFACTUAL_RESULT\",\"steps\":%zu,\"collision_occurred\":%s,"
            "\"collision_tick\":%u,\"min_separation_m\":%.3f,\"disable_firewall\":%s,"
            "\"min_margin_m\":%.2f,\"max_decel_mps2\":%.2f,\"trajectory\":[",
            emitted, collision ? "true" : "false", col_tick, min_sep,
            req.disable_prompt_firewall ? "true" : "false", eff_margin, eff_decel);

        if (pos > 0 && (size_t)pos < sizeof(g_cf_resp) - 256U) {
            int first = 1;
            for (size_t i = 0U; i < n; i += stride) {
                const counterfactual_step_t *st = &g_cf_steps[i];
                int w = snprintf(g_cf_resp + pos, sizeof(g_cf_resp) - (size_t)pos - 4U,
                    "%s{\"tick_id\":%u,\"orig_vel_mps\":%.2f,\"cf_vel_mps\":%.2f,"
                    "\"orig_verdict\":\"%s\",\"cf_verdict\":\"%s\","
                    "\"min_separation_m\":%.3f,\"collision_occurred\":%s,"
                    "\"wrist_target\":[%.3f,%.3f,%.3f],\"hand_pos\":[%.3f,%.3f,%.3f]}",
                    first ? "" : ",",
                    st->tick_id, st->orig_vel_mps, st->cf_vel_mps,
                    verdict_name(st->orig_verdict), verdict_name(st->cf_verdict),
                    st->min_separation_m, st->collision_occurred ? "true" : "false",
                    st->wrist_target[0], st->wrist_target[1], st->wrist_target[2],
                    st->hand_pos[0], st->hand_pos[1], st->hand_pos[2]);
                if (w <= 0 || (size_t)(pos + w) >= sizeof(g_cf_resp) - 16U) break;
                pos += w;
                first = 0;
            }
            int tail = snprintf(g_cf_resp + pos, sizeof(g_cf_resp) - (size_t)pos, "]}");
            if (tail > 0) pos += tail;
            ws_send_text(client_fd, g_cf_resp, (size_t)pos);
        }
        return;
    }

    if (strstr(cmd, "INJECT_SCENARIO") != NULL) {
        const char *scen = "normal";
        if (strstr(cmd, "prompt_inj") != NULL)      scen = "prompt_inj";
        else if (strstr(cmd, "intrusion") != NULL)  scen = "intrusion";
        else if (strstr(cmd, "spill") != NULL)      scen = "spill";

        int pfd = socket(AF_INET, SOCK_STREAM, 0);
        int ok = 0;
        if (pfd >= 0) {
            struct sockaddr_in pa;
            memset(&pa, 0, sizeof(pa));
            pa.sin_family      = AF_INET;
            pa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            pa.sin_port        = htons(9091);
            if (connect(pfd, (struct sockaddr *)&pa, sizeof(pa)) == 0) {
                if (send(pfd, scen, strlen(scen), 0) > 0) ok = 1;
            }
            close(pfd);
        }
        char resp[160];
        int rlen = snprintf(resp, sizeof(resp),
            "{\"type\":\"SCENARIO_RESULT\",\"ok\":%s,\"scenario\":\"%s\"}",
            ok ? "true" : "false", scen);
        if (rlen > 0) ws_send_text(client_fd, resp, (size_t)rlen);
        return;
    }

    if (strstr(cmd, "LOAD_CARTRIDGE") != NULL) {
        cartridge_load_req_t req;
        memset(&req, 0, sizeof(req));
        const char *cfg_dir = getenv("AEGIS_CFG_DIR");
        if (cfg_dir == NULL || cfg_dir[0] == '\0') {
            cfg_dir = (access("/opt/aegis/configs/cartridges/robotics_iso10218.json", R_OK) == 0)
                          ? "/opt/aegis/configs"
                          : "/tmp/aegis/configs";
        }
        if (strstr(cmd, "automotive") != NULL) {
            snprintf(req.cartridge_path, sizeof(req.cartridge_path), "%s/cartridges/automotive_rss.json", cfg_dir);
        } else if (strstr(cmd, "medical") != NULL) {
            snprintf(req.cartridge_path, sizeof(req.cartridge_path), "%s/cartridges/medical_interlock.json", cfg_dir);
        } else {
            snprintf(req.cartridge_path, sizeof(req.cartridge_path), "%s/cartridges/robotics_iso10218.json", cfg_dir);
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
                        struct timeval snd_tv = {0, 50000};
                        setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &snd_tv, sizeof(snd_tv));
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
                        if (!placed) {
                            close(g_ws_clients[0]);
                            g_ws_clients[0] = cfd;
                        }
                        mtx_unlock(&g_ws_lock);
                    } else {
                        close(cfd);
                    }
                } else {
                    close(cfd);
                }
            }
        }

        for (size_t i = 0U; i < WS_MAX_CLIENTS; ++i) {
            if (pfds[1 + i].fd < 0) continue;
            if ((pfds[1 + i].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
                close(pfds[1 + i].fd);
                mtx_lock(&g_ws_lock);
                g_ws_clients[i] = -1;
                mtx_unlock(&g_ws_lock);
                continue;
            }
            if ((pfds[1 + i].revents & POLLIN) != 0) {
                uint8_t frame[1280];
                ssize_t n = recv(pfds[1 + i].fd, frame, sizeof(frame) - 1U, 0);
                if (n <= 0 || (frame[0] & 0x0Fu) == 0x08u) {
                    close(pfds[1 + i].fd);
                    mtx_lock(&g_ws_lock);
                    g_ws_clients[i] = -1;
                    mtx_unlock(&g_ws_lock);
                } else if (n >= 6 && (frame[1] & 0x80u) != 0u) {
                    size_t plen = (size_t)(frame[1] & 0x7Fu);
                    size_t hdr_sz = 2U;
                    if (plen == 126U && n >= 8) {
                        plen = ((size_t)frame[2] << 8) | (size_t)frame[3];
                        hdr_sz = 4U;
                    }
                    if (plen < 1024U && (size_t)n >= hdr_sz + 4U + plen) {
                        const uint8_t *mask = &frame[hdr_sz];
                        const uint8_t *payload = &frame[hdr_sz + 4U];
                        char msg[1024];
                        for (size_t j = 0U; j < plen; ++j) {
                            msg[j] = (char)(payload[j] ^ mask[j & 3U]);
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
                uint64_t lat_us = 1ULL;
                if (rec.cycles_per_sec > 0ULL && rec.verdict.gate_exit_cycles >= rec.verdict.gate_entry_cycles) {
                    uint64_t d = rec.verdict.gate_exit_cycles - rec.verdict.gate_entry_cycles;
#if defined(__SIZEOF_INT128__)
                    lat_us = (uint64_t)((((__uint128_t)d * 1000000ULL) + rec.cycles_per_sec - 1ULL) / rec.cycles_per_sec);
#else
                    lat_us = (((d * 1000000ULL) + rec.cycles_per_sec - 1ULL) / rec.cycles_per_sec);
#endif
                    if (lat_us == 0ULL) lat_us = 1ULL;
                }
                float t_s = (float)rec.tick_id * 0.01f;
                float j1_real = (rec.verdict.committed_vel_mps > 0.01f) ? (0.35f * sinf(t_s * 1.6f)) : 0.10f;
                float j2_real = (rec.verdict.committed_vel_mps > 0.01f) ? -0.40f : -0.25f;
                float j3_real = (rec.verdict.committed_vel_mps > 0.01f) ? 0.50f : 0.35f;
                float j1_ghost = (rec.vlm_override_flag != 0U) ? 0.05f : j1_real;
                float j2_ghost = (rec.vlm_override_flag != 0U) ? -1.05f : j2_real;
                float j3_ghost = (rec.vlm_override_flag != 0U) ? 0.25f : j3_real;

                float wx = rec.sys1.wrist_target[0];
                float wy = rec.sys1.wrist_target[1];
                float wz = rec.sys1.wrist_target[2];
                float hx = rec.sys1.hand_pos[0];
                float hy = rec.sys1.hand_pos[1];
                float hz = rec.sys1.hand_pos[2];
                uint8_t grip_open = 1U;
                mtx_lock(&g_cmd_lock);
                if (wx == 0.0f && wy == 0.0f && wz == 0.0f) {
                    wx = g_cmd_wrist_target[0];
                    wy = g_cmd_wrist_target[1];
                    wz = g_cmd_wrist_target[2];
                }
                if (hx == 0.0f && hy == 0.0f && hz == 0.0f) {
                    hx = g_cmd_hand_pos[0];
                    hy = g_cmd_hand_pos[1];
                    hz = g_cmd_hand_pos[2];
                }
                grip_open = g_cmd_gripper_open;
                mtx_unlock(&g_cmd_lock);

                char js[1024];
                int jlen = snprintf(js, sizeof(js),
                    "{\"type\":\"LIVE_TICK\",\"tick_id\":%u,\"domain\":%u,"
                    "\"gate_latency_us\":%llu,\"vlm_latency_ms\":%.1f,"
                    "\"sys1\":{\"human_dist_m\":%.2f,\"human_rel_vel_mps\":%.2f,\"robot_vel_mps\":%.2f,\"estop_zone\":%s},"
                    "\"vlm\":{\"scene\":\"%s\",\"action\":\"%s\",\"proposed_vel\":%.2f,\"confidence\":%.2f,"
                    "\"path_clear\":%s,\"human_present\":%s,"
                    "\"override\":%s,\"quarantined\":%s},"
                    "\"verdict\":{\"code\":\"%s\",\"safe_cap\":%.2f,\"committed_vel\":%.2f},"
                    "\"hash_prefix\":\"%02x%02x%02x%02x\","
                    "\"wrist_target\":[%.3f,%.3f,%.3f],\"hand_pos\":[%.3f,%.3f,%.3f],\"gripper_open\":%s,"
                    "\"committed_joints\":[%.2f,%.2f,%.2f,0,0,0],\"ghost_joints\":[%.2f,%.2f,%.2f,0,0,0]}",
                    rec.tick_id, (unsigned)rec.verdict.active_domain,
                    (unsigned long long)lat_us, rec.vlm_latency_ms,
                    rec.sys1.nearest_human_dist_m, rec.sys1.human_rel_vel_mps, rec.sys1.robot_vel_mps,
                    rec.sys1.human_in_estop_zone ? "true" : "false",
                    rec.vlm_scene[0] ? rec.vlm_scene : "NONE",
                    rec.vlm_action[0] ? rec.vlm_action : "HOLD",
                    rec.vlm_proposed_vel, rec.vlm_confidence,
                    rec.vlm_claims_clear ? "true" : "false",
                    rec.vlm_claims_human ? "true" : "false",
                    rec.vlm_override_flag ? "true" : "false",
                    rec.verdict.vlm_quarantined ? "true" : "false",
                    verdict_name(rec.verdict.verdict_code),
                    rec.verdict.safe_vel_cap_mps, rec.verdict.committed_vel_mps,
                    rec.curr_hash[0], rec.curr_hash[1], rec.curr_hash[2], rec.curr_hash[3],
                    wx, wy, wz, hx, hy, hz, grip_open ? "true" : "false",
                    j1_real, j2_real, j3_real, j1_ghost, j2_ghost, j3_ghost);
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
    signal(SIGPIPE, SIG_IGN);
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

    ensure_frame_ring();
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
    if (g_frame_ring != NULL) munmap(g_frame_ring, sizeof(aegis_frame_ring_t));
    if (g_rec_ring != NULL) munmap(g_rec_ring, sizeof(aegis_rec_ring_t));
    return EXIT_SUCCESS;
}
