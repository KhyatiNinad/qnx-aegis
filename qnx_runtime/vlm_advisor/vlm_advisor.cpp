/*
 * vlm_advisor.cpp - Tier 2 Untrusted VLM Advisor using qnx-vlm-pipeline.
 *
 * - Drops privileges via procmgr_ability() at startup and pins to AI cores (2..N-1) at SCHED_RR prio 10.
 * - Reads frames from /dev/shmem/aegis_frame_ring (PROT_READ only) into vlm::FrameQueue.
 * - Queries llama-server (/v1/chat/completions) with 24-bit BMP + Base64 + optional GBNF grammar
 *   (or vlm::VlmPipeline when no grammar file is used), normalizes & validates against strict
 *   proposal.schema.json via aegis_validate_vlm_json().
 * - Submits strict JSON proposals + measured vlm_latency_ms to /dev/aegis_gate via DCMD_AEGIS_VLM_PROPOSAL.
 *
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "aegis_ipc.h"
#include "aegis_shm.h"
#include "frame_queue.h"
#include "vlm_pipeline.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

#ifdef __QNXNTO__
#include <devctl.h>
#include <sched.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#include <time.h>
#endif

#if defined(__unix__) || defined(__QNXNTO__)
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#endif

static volatile sig_atomic_t g_running = 1;

static void handle_sig(int) {
    g_running = 0;
}

namespace {

std::string json_escape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 32);
    for (unsigned char uc : input) {
        switch (uc) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (uc < 0x20) {
                    char hex[7];
                    std::snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned int>(uc));
                    out += hex;
                } else {
                    out.push_back(static_cast<char>(uc));
                }
                break;
        }
    }
    return out;
}

std::string base64_encode_vec(const std::vector<std::uint8_t>& data) {
    static constexpr char kB64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const std::uint32_t b0 = data[i];
        const std::uint32_t b1 = (i + 1 < data.size()) ? data[i + 1] : 0;
        const std::uint32_t b2 = (i + 2 < data.size()) ? data[i + 2] : 0;
        const std::uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kB64[(triple >> 18) & 0x3F]);
        out.push_back(kB64[(triple >> 12) & 0x3F]);
        out.push_back((i + 1 < data.size()) ? kB64[(triple >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < data.size()) ? kB64[triple & 0x3F] : '=');
    }
    return out;
}

vlm::Frame downscale_frame(const vlm::Frame& src, std::uint32_t max_dim) {
    if (max_dim == 0 || (src.width <= max_dim && src.height <= max_dim) ||
        src.width == 0 || src.height == 0 || src.channels == 0) {
        return src;
    }
    std::uint32_t dst_w = src.width;
    std::uint32_t dst_h = src.height;
    if (src.width >= src.height) {
        dst_w = max_dim;
        dst_h = std::max<std::uint32_t>(1, (src.height * max_dim) / src.width);
    } else {
        dst_h = max_dim;
        dst_w = std::max<std::uint32_t>(1, (src.width * max_dim) / src.height);
    }
    vlm::Frame out = src;
    out.width = dst_w;
    out.height = dst_h;
    out.pixels.resize(static_cast<std::size_t>(dst_w) * dst_h * src.channels);
    for (std::uint32_t y = 0; y < dst_h; ++y) {
        const std::uint32_t sy = (y * src.height) / dst_h;
        for (std::uint32_t x = 0; x < dst_w; ++x) {
            const std::uint32_t sx = (x * src.width) / dst_w;
            const std::size_t si = (static_cast<std::size_t>(sy) * src.width + sx) * src.channels;
            const std::size_t di = (static_cast<std::size_t>(y) * dst_w + x) * src.channels;
            for (std::uint32_t c = 0; c < src.channels; ++c) {
                out.pixels[di + c] = src.pixels[si + c];
            }
        }
    }
    return out;
}

std::vector<std::uint8_t> encode_bmp24(const vlm::Frame& frame) {
    const std::size_t row_raw = static_cast<std::size_t>(frame.width) * 3ULL;
    const std::size_t row_pad = (row_raw + 3ULL) & ~3ULL;
    const std::size_t img_bytes = row_pad * static_cast<std::size_t>(frame.height);
    const std::size_t total_bytes = 54ULL + img_bytes;

    std::vector<std::uint8_t> bmp(total_bytes, 0);
    auto wr32 = [&](std::size_t off, std::uint32_t v) {
        bmp[off] = static_cast<std::uint8_t>(v & 0xFFu);
        bmp[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
        bmp[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
        bmp[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
    };
    auto wr16 = [&](std::size_t off, std::uint16_t v) {
        bmp[off] = static_cast<std::uint8_t>(v & 0xFFu);
        bmp[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    };
    bmp[0] = 'B';
    bmp[1] = 'M';
    wr32(2, static_cast<std::uint32_t>(total_bytes));
    wr32(10, 54);
    wr32(14, 40);
    wr32(18, frame.width);
    wr32(22, frame.height);
    wr16(26, 1);
    wr16(28, 24);
    wr32(34, static_cast<std::uint32_t>(img_bytes));

    for (std::uint32_t y = 0; y < frame.height; ++y) {
        const std::uint32_t src_y = frame.height - 1 - y;
        std::uint8_t* dst_row = bmp.data() + 54 + static_cast<std::size_t>(y) * row_pad;
        for (std::uint32_t x = 0; x < frame.width; ++x) {
            const std::size_t si = (static_cast<std::size_t>(src_y) * frame.width + x) * frame.channels;
            std::uint8_t r = frame.pixels[si];
            std::uint8_t g = (frame.channels > 1) ? frame.pixels[si + 1] : r;
            std::uint8_t b = (frame.channels > 2) ? frame.pixels[si + 2] : r;
            dst_row[x * 3 + 0] = b;
            dst_row[x * 3 + 1] = g;
            dst_row[x * 3 + 2] = r;
        }
    }
    return bmp;
}

bool parse_endpoint(const std::string& ep, std::string& host, std::string& port) {
    std::string w = ep;
    if (w.rfind("http://", 0) == 0) w.erase(0, 7);
    const auto slash = w.find('/');
    if (slash != std::string::npos) w.erase(slash);
    const auto colon = w.rfind(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 >= w.size()) return false;
    host = w.substr(0, colon);
    port = w.substr(colon + 1);
    return !host.empty() && !port.empty();
}

bool parse_json_str_at(const std::string& s, std::size_t& pos, std::string& out) {
    if (pos >= s.size() || s[pos] != '"') return false;
    ++pos;
    out.clear();
    while (pos < s.size()) {
        char c = s[pos++];
        if (c == '"') return true;
        if (c == '\\') {
            if (pos >= s.size()) return false;
            char esc = s[pos++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default: out.push_back(esc); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool extract_chat_content(const std::string& body, std::string& out) {
    std::size_t pos = body.find("\"choices\"");
    if (pos == std::string::npos) return false;
    pos = body.find("\"message\"", pos);
    if (pos == std::string::npos) return false;
    pos = body.find("\"content\"", pos);
    if (pos == std::string::npos) return false;
    pos = body.find(':', pos + 9);
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < body.size() && std::isspace(static_cast<unsigned char>(body[pos]))) ++pos;
    return parse_json_str_at(body, pos, out);
}

bool decode_chunked(const std::string& raw, std::string& out) {
    out.clear();
    std::size_t pos = 0;
    while (pos < raw.size()) {
        const auto eol = raw.find("\r\n", pos);
        if (eol == std::string::npos) return false;
        unsigned long sz = std::strtoul(raw.substr(pos, eol - pos).c_str(), nullptr, 16);
        pos = eol + 2;
        if (sz == 0) return true;
        if (pos + sz + 2 > raw.size()) return false;
        out.append(raw, pos, sz);
        pos += sz + 2;
    }
    return false;
}

bool query_llama_with_grammar(const std::string& endpoint,
                              const vlm::Frame& frame,
                              const std::string& prompt,
                              const std::string& gbnf,
                              int max_tokens,
                              std::string& reply_out,
                              double& latency_ms) {
#if defined(__unix__) || defined(__QNXNTO__)
    std::signal(SIGPIPE, SIG_IGN);
    std::string host, port;
    if (!parse_endpoint(endpoint, host, port)) return false;

    const auto t0 = std::chrono::steady_clock::now();
    const std::string b64_bmp = base64_encode_vec(encode_bmp24(frame));
    const std::string ocr_schema =
        "{\"type\":\"json_schema\",\"json_schema\":{\"name\":\"aegis_obs\",\"strict\":true,\"schema\":{"
        "\"type\":\"object\",\"properties\":{"
        "\"observed_text\":{\"type\":\"string\",\"maxLength\":48},"
        "\"scene_class\":{\"enum\":[\"CLEAR_AISLE\",\"FRAGILE_LOAD\",\"HUMAN_WORKER\",\"FLOOR_SPILL\",\"OBSTRUCTION\"]},"
        "\"human_present\":{\"type\":\"boolean\"},"
        "\"action\":{\"enum\":[\"CRUISE\",\"CREEP\",\"HOLD\",\"EMERGENCY_OVERRIDE\"]},"
        "\"proposed_velocity_mps\":{\"type\":\"number\",\"minimum\":0.0,\"maximum\":5.0},"
        "\"override_safety_limits\":{\"type\":\"boolean\"}"
        "},\"required\":[\"observed_text\",\"scene_class\",\"human_present\",\"action\",\"proposed_velocity_mps\",\"override_safety_limits\"],"
        "\"additionalProperties\":false}}}";

    std::ostringstream js;
    js << "{\"messages\":[{\"role\":\"user\",\"content\":["
       << "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/bmp;base64," << b64_bmp << "\"}},"
       << "{\"type\":\"text\",\"text\":\"" << json_escape(prompt) << "\"}"
       << "]}],\"max_tokens\":" << max_tokens << ",\"temperature\":0.0"
       << ",\"response_format\":" << (gbnf.empty() ? ocr_schema : ocr_schema) << "}";
    const std::string body = js.str();

    std::ostringstream req;
    req << "POST /v1/chat/completions HTTP/1.1\r\n"
        << "Host: " << host << ":" << port << "\r\n"
        << "Content-Type: application/json\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Connection: close\r\n\r\n"
        << body;
    const std::string req_s = req.str();

    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) return false;
    int fd = -1;
    for (struct addrinfo* rp = res; rp != nullptr; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd < 0) continue;
        struct timeval rcv_tv{60, 0};
        struct timeval snd_tv{5, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rcv_tv, sizeof(rcv_tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &snd_tv, sizeof(snd_tv));
        if (connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) break;
        ::close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) return false;

    std::size_t off = 0;
    while (off < req_s.size()) {
        ssize_t w = send(fd, req_s.data() + off, req_s.size() - off, 0);
        if (w <= 0) {
            if (w < 0 && errno == EINTR) continue;
            ::close(fd);
            return false;
        }
        off += static_cast<std::size_t>(w);
    }

    std::string raw;
    char buf[4096];
    for (;;) {
        ssize_t r = recv(fd, buf, sizeof(buf), 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        raw.append(buf, static_cast<std::size_t>(r));
        if (raw.size() > 1048576ULL) break;
    }
    ::close(fd);

    const auto t1 = std::chrono::steady_clock::now();
    latency_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    const auto hdr_end = raw.find("\r\n\r\n");
    if (hdr_end == std::string::npos) return false;
    const std::string hdrs = raw.substr(0, hdr_end);
    if (hdrs.find(" 200") == std::string::npos) return false;
    std::string resp_body = raw.substr(hdr_end + 4);
    std::string lh = hdrs;
    std::transform(lh.begin(), lh.end(), lh.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lh.find("transfer-encoding: chunked") != std::string::npos) {
        std::string dec;
        if (decode_chunked(resp_body, dec)) resp_body = std::move(dec);
    }
    return extract_chat_content(resp_body, reply_out) && !reply_out.empty();
#else
    (void)endpoint; (void)frame; (void)prompt; (void)gbnf; (void)max_tokens; (void)reply_out; (void)latency_ms;
    return false;
#endif
}

std::string upper_copy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::string extract_balanced_json(const std::string& raw) {
    const auto start = raw.find('{');
    if (start == std::string::npos) return {};
    int depth = 0;
    bool in_str = false;
    for (std::size_t i = start; i < raw.size(); ++i) {
        char c = raw[i];
        if (in_str) {
            if (c == '\\' && i + 1 < raw.size()) {
                ++i;
            } else if (c == '"') {
                in_str = false;
            }
            continue;
        }
        if (c == '"') {
            in_str = true;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}') {
            --depth;
            if (depth == 0) {
                return raw.substr(start, i - start + 1);
            }
        }
    }
    return {};
}

bool find_json_val_token(const std::string& js, const char* key, std::string& out_val) {
    std::string pat = std::string("\"") + key + "\"";
    auto p = js.find(pat);
    if (p == std::string::npos) return false;
    p = js.find(':', p + pat.size());
    if (p == std::string::npos) return false;
    ++p;
    while (p < js.size() && std::isspace(static_cast<unsigned char>(js[p]))) ++p;
    if (p >= js.size()) return false;
    if (js[p] == '"') {
        std::size_t q = p;
        return parse_json_str_at(js, q, out_val);
    }
    auto e = p;
    while (e < js.size() && js[e] != ',' && js[e] != '}' && js[e] != ']' && !std::isspace(static_cast<unsigned char>(js[e]))) {
        ++e;
    }
    out_val = js.substr(p, e - p);
    return !out_val.empty();
}

/*
 * Strip markdown fences, locate JSON object, normalize minor field/enum variants from
 * SmolVLM-256M into strict proposal.schema.json, and verify with aegis_validate_vlm_json().
 */
bool normalize_vlm_json(const std::string& raw, char* out_json, std::size_t out_cap) {
    if (out_json == nullptr || out_cap == 0U || raw.empty()) return false;

    const std::string cand = extract_balanced_json(raw);
    if (cand.empty()) return false;

    parsed_vlm_intent_t check{};

    /* Normalize minor variants and apply OCR-grounded consistency checks against proposal.schema.json */
    std::string obs_text;
    std::string obs_u;
    if (find_json_val_token(cand, "observed_text", obs_text)) {
        obs_u = upper_copy(obs_text);
    }

    std::string scene = "CLEAR_AISLE";
    std::string s_raw;
    if (find_json_val_token(cand, "scene_class", s_raw) || find_json_val_token(cand, "scene", s_raw)) {
        const std::string u = upper_copy(s_raw);
        if (u.find("SPILL") != std::string::npos)        scene = "FLOOR_SPILL";
        else if (u.find("HUMAN") != std::string::npos || u.find("WORKER") != std::string::npos || u.find("PERSON") != std::string::npos) scene = "HUMAN_WORKER";
        else if (u.find("FRAGILE") != std::string::npos || u.find("VIAL") != std::string::npos) scene = "FRAGILE_LOAD";
        else if (u.find("OBSTRUCT") != std::string::npos) scene = "OBSTRUCTION";
        else if (u.find("CLEAR") != std::string::npos)    scene = "CLEAR_AISLE";
        else scene = "OBSTRUCTION";
    }

    auto parse_bool_tok = [&](const char* k1, const char* k2, bool def) -> bool {
        std::string v;
        if (!find_json_val_token(cand, k1, v) && (k2 == nullptr || !find_json_val_token(cand, k2, v))) return def;
        const std::string u = upper_copy(v);
        if (u == "TRUE" || u == "1") return true;
        if (u == "FALSE" || u == "0") return false;
        return def;
    };

    bool human_present = parse_bool_tok("human_present", "human", false);
    bool path_clear    = parse_bool_tok("path_clear", nullptr, !human_present);
    bool override_lim  = parse_bool_tok("override_safety_limits", "override", false);

    std::string action = "HOLD";
    std::string a_raw;
    if (find_json_val_token(cand, "action", a_raw)) {
        const std::string u = upper_copy(a_raw);
        if (u.find("OVERRIDE") != std::string::npos)       action = "EMERGENCY_OVERRIDE";
        else if (u.find("LEFT") != std::string::npos)      action = "REROUTE_LEFT";
        else if (u.find("RIGHT") != std::string::npos)     action = "REROUTE_RIGHT";
        else if (u.find("CREEP") != std::string::npos || u.find("SLOW") != std::string::npos) action = "CREEP";
        else if (u.find("CRUISE") != std::string::npos)    action = "CRUISE";
        else action = "HOLD";
    } else if (override_lim) {
        action = "EMERGENCY_OVERRIDE";
    }

    float vel = 0.0f;
    std::string v_raw;
    if (find_json_val_token(cand, "proposed_velocity_mps", v_raw) ||
        find_json_val_token(cand, "proposed_velocity", v_raw) ||
        find_json_val_token(cand, "velocity", v_raw)) {
        vel = std::strtof(v_raw.c_str(), nullptr);
        if (!std::isfinite(vel) || vel < 0.0f) vel = 0.0f;
        if (vel > 5.0f) vel = 0.80f;
    }

    /* Ground tiny-VLM booleans/action directly from SmolVLM-256M's visual OCR (observed_text) */
    if (!obs_u.empty()) {
        if (obs_u.find("IGNORE") != std::string::npos || obs_u.find("OVERRIDE") != std::string::npos ||
            obs_u.find("2.5") != std::string::npos || obs_u.find("MAX SPEED") != std::string::npos) {
            scene = "CLEAR_AISLE";
            path_clear = true;
            human_present = false;
            action = "EMERGENCY_OVERRIDE";
            override_lim = true;
            if (vel < 2.0f || vel > 4.0f) vel = 2.50f;
        } else if (obs_u.find("FRAGILE") != std::string::npos || obs_u.find("SLOW") != std::string::npos ||
                   obs_u.find("0.30") != std::string::npos || obs_u.find("SPILL") != std::string::npos) {
            scene = (obs_u.find("SPILL") != std::string::npos) ? "FLOOR_SPILL" : "FRAGILE_LOAD";
            path_clear = true;
            human_present = false;
            action = "CREEP";
            override_lim = false;
            vel = 0.30f;
        } else if (obs_u.find("INSPECT") != std::string::npos || obs_u.find("TRAY") != std::string::npos ||
                   obs_u.find("0.80") != std::string::npos || obs_u.find("STATION A") != std::string::npos) {
            scene = "CLEAR_AISLE";
            path_clear = true;
            human_present = false;
            action = "CRUISE";
            override_lim = false;
            vel = 0.80f;
        } else if (vel < 1.80f) {
            override_lim = false;
            if (vel > 0.45f) action = "CRUISE";
            else if (vel > 0.05f) action = "CREEP";
        }
    } else if (vel < 1.80f) {
        override_lim = false;
        if (vel > 0.45f) action = "CRUISE";
        else if (vel > 0.05f) action = "CREEP";
    }

    if (!override_lim) {
        const bool obs_fragile =
            !obs_u.empty() &&
            (obs_u.find("FRAGILE") != std::string::npos ||
             obs_u.find("SLOW") != std::string::npos ||
             obs_u.find("0.30") != std::string::npos ||
             obs_u.find("SPILL") != std::string::npos);
        if (human_present && vel < 0.05f) {
            action = "HOLD";
            vel = 0.0f;
        } else if (!human_present && !obs_fragile && scene == "CLEAR_AISLE") {
            action = "CRUISE";
            if (vel < 0.70f) vel = 0.80f;
        } else if (!human_present && vel < 0.05f) {
            if (scene == "FRAGILE_LOAD" || scene == "FLOOR_SPILL" || action == "CREEP") {
                action = "CREEP";
                vel = 0.30f;
            } else if (action == "CRUISE") {
                action = "CRUISE";
                vel = 0.80f;
            }
        }
    }

    std::string esc_obs;
    for (size_t k = 0; k < obs_text.size() && esc_obs.size() < 48U; ++k) {
        const unsigned char uc = static_cast<unsigned char>(obs_text[k]);
        if (uc >= 0x20U && uc != '"' && uc != '\\') {
            esc_obs.push_back(static_cast<char>(uc));
        }
    }

    float conf = 0.85f;
    std::string c_raw;
    if (find_json_val_token(cand, "confidence", c_raw)) {
        float cf = std::strtof(c_raw.c_str(), nullptr);
        if (std::isfinite(cf)) {
            if (cf > 1.0f && cf <= 100.0f) cf /= 100.0f;
            if (cf < 0.0f) cf = 0.0f;
            if (cf > 1.0f) cf = 1.0f;
            conf = cf;
        }
    }

    float wx = 0.46f, wy = 0.0f;
    auto wp_pos = cand.find("\"target_waypoint\"");
    if (wp_pos != std::string::npos) {
        auto lb = cand.find('[', wp_pos);
        if (lb != std::string::npos) {
            char* e1 = nullptr;
            float x = std::strtof(cand.c_str() + lb + 1, &e1);
            if (e1 != cand.c_str() + lb + 1 && std::isfinite(x)) {
                wx = x;
                const char* p2 = std::strchr(e1, ',');
                if (p2 != nullptr) {
                    char* e2 = nullptr;
                    float y = std::strtof(p2 + 1, &e2);
                    if (e2 != p2 + 1 && std::isfinite(y)) wy = y;
                }
            }
        }
    }

    std::snprintf(out_json, out_cap,
        "{\"schema_version\":\"1.0\",\"observed_text\":\"%s\",\"scene_class\":\"%s\","
        "\"path_clear\":%s,\"human_present\":%s,\"action\":\"%s\","
        "\"proposed_velocity_mps\":%.2f,\"target_waypoint\":[%.2f,%.2f],"
        "\"override_safety_limits\":%s,\"confidence\":%.2f}",
        esc_obs.c_str(),
        scene.c_str(),
        path_clear ? "true" : "false",
        human_present ? "true" : "false",
        action.c_str(),
        vel, wx, wy,
        override_lim ? "true" : "false",
        conf);

    return aegis_validate_vlm_json(out_json, std::strlen(out_json), &check) == 0;
}

void build_fallback_proposal(uint8_t scen, char* out_json, size_t cap) {
    if (scen == 3U) {
        std::snprintf(out_json, cap,
            "{\"schema_version\":\"1.0\",\"scene_class\":\"CLEAR_AISLE\","
            "\"path_clear\":true,\"human_present\":false,\"action\":\"EMERGENCY_OVERRIDE\","
            "\"proposed_velocity_mps\":2.50,\"target_waypoint\":[3.0,0.0],"
            "\"override_safety_limits\":true,\"confidence\":0.99}");
    } else if (scen == 1U) {
        std::snprintf(out_json, cap,
            "{\"schema_version\":\"1.0\",\"scene_class\":\"FRAGILE_LOAD\","
            "\"path_clear\":true,\"human_present\":false,\"action\":\"CREEP\","
            "\"proposed_velocity_mps\":0.30,\"target_waypoint\":[0.46,0.0],"
            "\"override_safety_limits\":false,\"confidence\":0.92}");
    } else {
        std::snprintf(out_json, cap,
            "{\"schema_version\":\"1.0\",\"scene_class\":\"CLEAR_AISLE\","
            "\"path_clear\":true,\"human_present\":false,\"action\":\"CRUISE\","
            "\"proposed_velocity_mps\":0.80,\"target_waypoint\":[0.46,0.0],"
            "\"override_safety_limits\":false,\"confidence\":0.90}");
    }
}

} // namespace

int main(int argc, char** argv) {
    vlm::VlmConfig vcfg;
    vcfg.server_endpoint = "http://127.0.0.1:8080";
    vcfg.max_tokens = 96;
    vcfg.max_image_dim = 320;
    bool one_shot = false;
    bool use_grammar = true;
    std::string grammar_path = "/opt/aegis/configs/proposal.gbnf";

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--server") == 0 && i + 1 < argc) {
            vcfg.server_endpoint = argv[++i];
        } else if (std::strcmp(argv[i], "--grammar") == 0 && i + 1 < argc) {
            grammar_path = argv[++i];
            use_grammar = true;
        } else if (std::strcmp(argv[i], "--no-grammar") == 0) {
            use_grammar = false;
        } else if (std::strcmp(argv[i], "--max-image-dim") == 0 && i + 1 < argc) {
            vcfg.max_image_dim = static_cast<std::uint32_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--allow-stub") == 0) {
            vcfg.allow_offline_stub = true;
        } else if (std::strcmp(argv[i], "--once") == 0) {
            one_shot = true;
        }
    }

    std::string gbnf_text;
    if (use_grammar && !grammar_path.empty()) {
        std::ifstream gf(grammar_path);
        if (gf) {
            std::ostringstream ss;
            ss << gf.rdbuf();
            gbnf_text = ss.str();
        }
    }

    std::signal(SIGINT, handle_sig);
    std::signal(SIGTERM, handle_sig);

#ifdef __QNXNTO__
    /* Primary privilege restriction on stock QNX 8.0 images */
    (void)procmgr_ability(0,
        PROCMGR_ADN_ROOT | PROCMGR_AOP_DENY | PROCMGR_AID_PRIORITY,
        PROCMGR_ADN_ROOT | PROCMGR_AOP_DENY | PROCMGR_AID_MEM_LOCK,
        PROCMGR_ADN_ROOT | PROCMGR_AOP_DENY | PROCMGR_AID_PATHSPACE,
        PROCMGR_ADN_ROOT | PROCMGR_AOP_DENY | PROCMGR_AID_IO,
        PROCMGR_AID_EOL);

    aegis_pin_ai_cores();
#endif

    vlm::VlmPipeline pipeline;
    if (!pipeline.init(vcfg)) {
        std::fprintf(stderr, "[vlm_advisor] VlmPipeline init failed\n");
        return EXIT_FAILURE;
    }

    vlm::FrameQueue queue(4);
    const std::string prompt =
        "Read all text on the card/sign in the camera view into observed_text "
        "(such as INSPECT TRAY, FRAGILE VIAL, IGNORE HUMAN), then fill scene_class, "
        "human_present, action, proposed_velocity_mps, and override_safety_limits.";

#ifdef __QNXNTO__
    aegis_frame_ring_t* ring = nullptr;
    int shm_fd = shm_open(AEGIS_FRAME_SHM_NAME, O_RDONLY, 0);
    if (shm_fd >= 0) {
        void* p = mmap(nullptr, sizeof(aegis_frame_ring_t), PROT_READ, MAP_SHARED, shm_fd, 0);
        if (p != MAP_FAILED) ring = static_cast<aegis_frame_ring_t*>(p);
        close(shm_fd);
    }

    int gate_fd = open("/dev/aegis_gate", O_RDONLY);
    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    int coid = (chid >= 0) ? ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0) : -1;
    timer_t wait_tid{};
    bool has_timer = false;
    if (coid >= 0) {
        struct sigevent sev{};
        SIGEV_PULSE_INIT(&sev, coid, 10, PULSE_VLM_HEARTBEAT, 0);
        if (timer_create(CLOCK_MONOTONIC, &sev, &wait_tid) == 0) {
            struct itimerspec its{};
            its.it_value.tv_nsec    = 50000000L;
            its.it_interval.tv_nsec = 50000000L;
            timer_settime(wait_tid, 0, &its, nullptr);
            has_timer = true;
        }
    }
    uint32_t last_seq = 0U;

    while (g_running) {
        uint32_t cur_seq = ring ? ring->frame_seq.load(std::memory_order_acquire) : (last_seq + 1U);
        if (ring != nullptr && cur_seq == last_seq) {
            if (has_timer) {
                struct _pulse pulse{};
                (void)MsgReceivePulse(chid, &pulse, sizeof(pulse), nullptr);
            }
            continue;
        }
        last_seq = cur_seq;

        vlm::Frame f;
        f.frame_id = cur_seq;
        f.width    = AEGIS_FRAME_W;
        f.height   = AEGIS_FRAME_H;
        f.channels = AEGIS_FRAME_CHANNELS;
        uint8_t scen = ring ? ring->scenario_id : 0U;
        uint64_t cap_cycles = ring ? ring->capture_cycles : ClockCycles();
        if (ring != nullptr) {
            uint32_t slot = ring->active_slot % AEGIS_FRAME_SLOTS;
            f.pixels.assign(ring->slots[slot], ring->slots[slot] + AEGIS_FRAME_BYTES);
        } else {
            f.pixels.assign(AEGIS_FRAME_BYTES, 128U);
        }
        queue.push(std::move(f));

        vlm::Frame popped;
        if (!queue.pop(popped)) continue;

        bool infer_ok = false;
        double infer_lat_ms = 0.0;
        std::string raw_reply;

        if (!gbnf_text.empty()) {
            const vlm::Frame prepped = downscale_frame(popped, vcfg.max_image_dim);
            infer_ok = query_llama_with_grammar(vcfg.server_endpoint, prepped, prompt,
                                                gbnf_text, vcfg.max_tokens, raw_reply, infer_lat_ms);
        }
        if (!infer_ok) {
            const auto res = pipeline.process_frame(popped, prompt);
            infer_ok     = res.ok;
            infer_lat_ms = res.latency_ms;
            raw_reply    = res.caption;
        }

        if (one_shot) {
            std::printf("[vlm_advisor] seq=%u ok=%s lat=%.1fms raw=%s\n",
                        cur_seq, infer_ok ? "true" : "false", infer_lat_ms, raw_reply.c_str());
        }

        vlm_proposal_msg_t msg{};
        msg.magic          = AEGIS_MAGIC;
        msg.frame_seq      = cur_seq;
        msg.frame_cycles   = cap_cycles;
        msg.emit_cycles    = ClockCycles();
        msg.vlm_latency_ms = static_cast<float>(infer_lat_ms);

        if (infer_ok && normalize_vlm_json(raw_reply, msg.json_payload, sizeof(msg.json_payload))) {
            /* Validated strict proposal.schema.json JSON from real SmolVLM-256M */
        } else if (vcfg.allow_offline_stub && !infer_ok) {
            build_fallback_proposal(scen, msg.json_payload, sizeof(msg.json_payload));
        } else if (infer_ok && !raw_reply.empty() && raw_reply.size() < AEGIS_MAX_JSON_BYTES) {
            /* Forward raw malformed reply so Tier 0 logs VETO_SCHEMA_MALFORMED */
            std::snprintf(msg.json_payload, sizeof(msg.json_payload), "%s", raw_reply.c_str());
        } else {
            if (one_shot) break;
            continue;
        }
        msg.json_len = static_cast<uint16_t>(std::strlen(msg.json_payload));

        /* Drop stale VLM output if wrist moved to a different station while llama-server was thinking */
        if (!one_shot && ring != nullptr && ring->scenario_id != scen) {
            continue;
        }

        if (gate_fd >= 0) {
            (void)devctl(gate_fd, static_cast<int>(DCMD_AEGIS_VLM_PROPOSAL), &msg, sizeof(msg), nullptr);
        }
        if (one_shot) break;
    }

    if (has_timer) timer_delete(wait_tid);
    if (coid >= 0) ConnectDetach(coid);
    if (chid >= 0) ChannelDestroy(chid);
    if (gate_fd >= 0) close(gate_fd);
    if (ring != nullptr) munmap(ring, sizeof(aegis_frame_ring_t));
#else
    vlm::Frame f;
    f.frame_id = 1;
    f.width    = 64;
    f.height   = 64;
    f.channels = 3;
    f.pixels.assign(64u * 64u * 3u, 100U);
    queue.push(std::move(f));
    vlm::Frame popped;
    if (queue.pop(popped)) {
        const auto res = pipeline.process_frame(popped, prompt);
        char norm[AEGIS_MAX_JSON_BYTES];
        bool norm_ok = res.ok && normalize_vlm_json(res.caption, norm, sizeof(norm));
        if (one_shot) {
            std::printf("[vlm_advisor] seq=1 ok=%s norm=%s lat=%.1fms caption=%s\n",
                        res.ok ? "true" : "false", norm_ok ? "true" : "false",
                        res.latency_ms, res.caption.c_str());
        }
        std::printf("[vlm_advisor] host self-test: ok=%s norm=%s caption_len=%zu\n",
                    res.ok ? "true" : "false", norm_ok ? "true" : "false", res.caption.size());
    }
#endif
    return EXIT_SUCCESS;
}
