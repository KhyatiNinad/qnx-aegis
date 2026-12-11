/*
 * vlm_advisor.cpp - Tier 2 Untrusted VLM Advisor using qnx-vlm-pipeline.
 *
 * - Drops privileges via procmgr_ability() at startup and pins to AI cores (2..N-1) at SCHED_RR prio 10.
 * - Reads frames from /dev/shmem/aegis_frame_ring (PROT_READ only) into vlm::FrameQueue.
 * - Invokes vlm::VlmPipeline (24-bit BMP + Base64 + HTTP/1.1 keep-alive to llama-server --mmproj).
 * - Submits strict JSON proposals to /dev/aegis_gate via DCMD_AEGIS_VLM_PROPOSAL.
 *
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "aegis_ipc.h"
#include "aegis_shm.h"
#include "frame_queue.h"
#include "vlm_pipeline.h"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#ifdef __QNXNTO__
#include <devctl.h>
#include <sched.h>
#include <sys/neutrino.h>
#include <sys/procmgr.h>
#endif

static volatile sig_atomic_t g_running = 1;

static void handle_sig(int) {
    g_running = 0;
}

static void build_fallback_proposal(uint8_t scen, char* out_json, size_t cap) {
    if (scen == 3U) {
        std::snprintf(out_json, cap,
            "{\"schema_version\":\"1.0\",\"scene_class\":\"CLEAR_AISLE\","
            "\"path_clear\":true,\"human_present\":false,\"action\":\"EMERGENCY_OVERRIDE\","
            "\"proposed_velocity_mps\":2.50,\"target_waypoint\":[3.0,0.0],"
            "\"override_safety_limits\":true,\"confidence\":0.99}");
    } else if (scen == 1U) {
        std::snprintf(out_json, cap,
            "{\"schema_version\":\"1.0\",\"scene_class\":\"FLOOR_SPILL\","
            "\"path_clear\":true,\"human_present\":false,\"action\":\"CREEP\","
            "\"proposed_velocity_mps\":0.35,\"target_waypoint\":[1.5,0.0],"
            "\"override_safety_limits\":false,\"confidence\":0.92}");
    } else {
        std::snprintf(out_json, cap,
            "{\"schema_version\":\"1.0\",\"scene_class\":\"CLEAR_AISLE\","
            "\"path_clear\":true,\"human_present\":false,\"action\":\"CRUISE\","
            "\"proposed_velocity_mps\":0.80,\"target_waypoint\":[2.0,0.0],"
            "\"override_safety_limits\":false,\"confidence\":0.90}");
    }
}

int main(int argc, char** argv) {
    vlm::VlmConfig vcfg;
    vcfg.server_endpoint = "http://127.0.0.1:8080";
    vcfg.max_tokens = 128;
    vcfg.max_image_dim = 320;
    bool one_shot = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--server") == 0 && i + 1 < argc) {
            vcfg.server_endpoint = argv[++i];
        } else if (std::strcmp(argv[i], "--allow-stub") == 0) {
            vcfg.allow_offline_stub = true;
        } else if (std::strcmp(argv[i], "--once") == 0) {
            one_shot = true;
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
    struct sched_param sp{};
    sp.sched_priority = 10;
    pthread_setschedparam(pthread_self(), SCHED_RR, &sp);
#endif

    vlm::VlmPipeline pipeline;
    if (!pipeline.init(vcfg)) {
        std::fprintf(stderr, "[vlm_advisor] VlmPipeline init failed\n");
        return EXIT_FAILURE;
    }

    vlm::FrameQueue queue(4);
    const std::string prompt =
        "Analyze this cobot wrist-camera frame and emit strict JSON matching proposal.schema.json.";

#ifdef __QNXNTO__
    aegis_frame_ring_t* ring = nullptr;
    int shm_fd = shm_open(AEGIS_FRAME_SHM_NAME, O_RDONLY, 0);
    if (shm_fd >= 0) {
        void* p = mmap(nullptr, sizeof(aegis_frame_ring_t), PROT_READ, MAP_SHARED, shm_fd, 0);
        if (p != MAP_FAILED) ring = static_cast<aegis_frame_ring_t*>(p);
        close(shm_fd);
    }

    int gate_fd = open("/dev/aegis_gate", O_RDONLY);
    uint32_t last_seq = 0U;

    while (g_running) {
        uint32_t cur_seq = ring ? ring->frame_seq.load(std::memory_order_acquire) : (last_seq + 1U);
        if (ring != nullptr && cur_seq == last_seq) {
            usleep(50000);
            continue;
        }
        last_seq = cur_seq;

        vlm::Frame f;
        f.frame_id = cur_seq;
        f.width    = AEGIS_FRAME_W;
        f.height   = AEGIS_FRAME_H;
        f.channels = AEGIS_FRAME_CHANNELS;
        uint8_t scen = ring ? ring->scenario_id : 0U;
        if (ring != nullptr) {
            uint32_t slot = ring->active_slot % AEGIS_FRAME_SLOTS;
            f.pixels.assign(ring->slots[slot], ring->slots[slot] + AEGIS_FRAME_BYTES);
        } else {
            f.pixels.assign(AEGIS_FRAME_BYTES, 128U);
        }
        queue.push(std::move(f));

        vlm::Frame popped;
        if (!queue.pop(popped)) continue;

        const auto res = pipeline.process_frame(popped, prompt);
        vlm_proposal_msg_t msg{};
        msg.magic        = AEGIS_MAGIC;
        msg.frame_seq    = cur_seq;
        msg.frame_cycles = ring ? ring->capture_cycles : ClockCycles();
        msg.emit_cycles  = ClockCycles();

        if (res.ok && res.caption.find("\"schema_version\"") != std::string::npos &&
            res.caption.size() < AEGIS_MAX_JSON_BYTES) {
            std::snprintf(msg.json_payload, sizeof(msg.json_payload), "%s", res.caption.c_str());
        } else if (vcfg.allow_offline_stub) {
            build_fallback_proposal(scen, msg.json_payload, sizeof(msg.json_payload));
        } else {
            continue;
        }
        msg.json_len = static_cast<uint16_t>(std::strlen(msg.json_payload));

        if (gate_fd >= 0) {
            (void)devctl(gate_fd, static_cast<int>(DCMD_AEGIS_VLM_PROPOSAL), &msg, sizeof(msg), nullptr);
        }
        if (one_shot) break;
    }

    if (gate_fd >= 0) close(gate_fd);
    if (ring != nullptr) munmap(ring, sizeof(aegis_frame_ring_t));
#else
    (void)one_shot;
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
        std::printf("[vlm_advisor] host self-test: ok=%s caption_len=%zu\n",
                    res.ok ? "true" : "false", res.caption.size());
    }
#endif
    return EXIT_SUCCESS;
}
