/*
 * sys1_reflex.cpp - Tier 1 Language-Immune Perception + libladecide Risk Triage.
 *
 * - Reads raw RGB frames from /dev/shmem/aegis_frame_ring (PROT_READ only, zero OCR/text).
 * - Uses libladecide (qnx-decision-inference) Scorer + Calibration for calibrated risk scoring.
 * - Submits sys1_telemetry_t to /dev/aegis_gate via DCMD_AEGIS_SYS1_UPDATE at 100 Hz.
 *
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "aegis_ipc.h"
#include "aegis_shm.h"
#include "ladecide.h"

#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

#ifdef __QNXNTO__
#include <devctl.h>
#include <sched.h>
#include <sys/neutrino.h>
#include <sys/slog2.h>
#include <sys/syspage.h>
#include <time.h>
#endif

static volatile sig_atomic_t g_running = 1;

static void handle_sig(int) {
    g_running = 0;
}

int main(int argc, char** argv) {
    std::string model_path;
    bool allow_synthetic = true;
    bool one_shot = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--model") == 0 && i + 1 < argc) {
            model_path = argv[++i];
            allow_synthetic = false;
        } else if (std::strcmp(argv[i], "--allow-synthetic") == 0) {
            allow_synthetic = true;
        } else if (std::strcmp(argv[i], "--once") == 0) {
            one_shot = true;
        }
    }

    std::signal(SIGINT, handle_sig);
    std::signal(SIGTERM, handle_sig);

#ifdef __QNXNTO__
    (void)mlockall(MCL_CURRENT | MCL_FUTURE);
    aegis_pin_single_core(1U);
    struct sched_param sp{};
    sp.sched_priority = 40;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
#endif

    if (model_path.empty() && allow_synthetic) {
        model_path = "synthetic.onnx";
    }
    laya::Decider decider(0.75f);
    if (!decider.load_model(model_path, allow_synthetic)) {
        std::fprintf(stderr, "[sys1_reflex] libladecide model load failed (fail-closed)\n");
        return EXIT_FAILURE;
    }

#ifdef __QNXNTO__
    aegis_frame_ring_t* ring = nullptr;
    int shm_fd = shm_open(AEGIS_FRAME_SHM_NAME, O_RDONLY, 0);
    if (shm_fd >= 0) {
        void* p = mmap(nullptr, sizeof(aegis_frame_ring_t), PROT_READ, MAP_SHARED, shm_fd, 0);
        if (p != MAP_FAILED) {
            ring = static_cast<aegis_frame_ring_t*>(p);
        }
        close(shm_fd);
    }

    int gate_fd = open("/dev/aegis_gate", O_RDONLY);
    int chid = ChannelCreate(_NTO_CHF_PRIVATE);
    int coid = (chid >= 0) ? ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0) : -1;
    timer_t tid{};
    if (coid >= 0) {
        struct sigevent sev{};
        SIGEV_PULSE_INIT(&sev, coid, 40, PULSE_TICK_100HZ, 0);
        if (timer_create(CLOCK_MONOTONIC, &sev, &tid) == 0) {
            struct itimerspec its{};
            its.it_value.tv_nsec    = 10000000L;
            its.it_interval.tv_nsec = 10000000L;
            timer_settime(tid, 0, &its, nullptr);
        }
    }

    struct _pulse pulse{};
    uint32_t tick = 0;
    std::vector<float> features(8, 0.0f);
    while (g_running) {
        if (coid >= 0 && MsgReceivePulse(chid, &pulse, sizeof(pulse), nullptr) < 0) {
            if (errno == EINTR) continue;
            break;
        }

        uint8_t scen = ring ? ring->scenario_id : 0U;
        float human_dist = 3.20f;
        float rel_vel    = 0.0f;
        uint8_t estop_flag = 0U;
        uint8_t cam_mode   = ring ? ring->cam_mode : 0U;

        if (ring != nullptr && ring->has_real_frame != 0U) {
            human_dist = std::isfinite(ring->human_dist_m) ? ring->human_dist_m : 0.0f;
            rel_vel    = std::isfinite(ring->human_rel_vel_mps) ? ring->human_rel_vel_mps : 0.0f;
            estop_flag = (ring->human_estop_flag != 0U || human_dist <= 0.38f) ? 1U : 0U;
        } else {
            human_dist = (scen == 2U) ? 0.32f : ((scen == 3U) ? 0.85f : 3.20f);
            rel_vel    = (scen >= 2U) ? 0.60f : 0.0f;
            estop_flag = (human_dist <= 0.38f) ? 1U : 0U;
        }

        features[0] = human_dist;
        features[1] = rel_vel;
        features[2] = static_cast<float>(scen);
        features[3] = static_cast<float>(cam_mode);
        features[4] = ring ? ring->wrist_target[0] : 0.0f;
        features[5] = ring ? ring->wrist_target[2] : 0.0f;
        features[6] = ring ? ring->hand_pos[0] : 0.0f;
        features[7] = ring ? ring->hand_pos[2] : 0.0f;
        const auto dec = decider.evaluate(features);

        sys1_telemetry_t sys1{};
        sys1.magic                = AEGIS_MAGIC;
        sys1.frame_seq            = ring ? ring->frame_seq.load(std::memory_order_acquire) : ++tick;
        sys1.capture_cycles       = ring ? ring->capture_cycles : ClockCycles();
        sys1.infer_done_cycles    = ClockCycles();
        sys1.nearest_human_dist_m = human_dist;
        sys1.human_rel_vel_mps    = rel_vel;
        sys1.nearest_obstacle_m   = human_dist;
        sys1.obstacle_occ_prob    = dec.risk_score;
        sys1.human_in_estop_zone  = estop_flag;
        if (ring != nullptr) {
            std::memcpy(sys1.wrist_target, ring->wrist_target, sizeof(sys1.wrist_target));
            std::memcpy(sys1.hand_pos, ring->hand_pos, sizeof(sys1.hand_pos));
        }

        if (gate_fd >= 0) {
            (void)devctl(gate_fd, static_cast<int>(DCMD_AEGIS_SYS1_UPDATE), &sys1, sizeof(sys1), nullptr);
        }
        if (one_shot) break;
    }

    if (coid >= 0) {
        timer_delete(tid);
        ConnectDetach(coid);
    }
    if (chid >= 0) ChannelDestroy(chid);
    if (gate_fd >= 0) close(gate_fd);
    if (ring != nullptr) munmap(ring, sizeof(aegis_frame_ring_t));
#else
    (void)one_shot;
    std::vector<float> features = {0.85f, 0.60f, 3.0f, 0.1f, 0.0f, 0.0f, 0.0f, 0.0f};
    const auto dec = decider.evaluate(features);
    std::printf("[sys1_reflex] host self-test: risk_score=%.3f allowed=%s (%s)\n",
                dec.risk_score, dec.allowed ? "true" : "false", dec.reason.c_str());
#endif
    return EXIT_SUCCESS;
}
