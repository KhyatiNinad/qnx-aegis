/*
 * aegis_ipc.h - Shared IPC contracts, pulse codes, and devctl commands for QNX-Aegis.
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef AEGIS_IPC_H
#define AEGIS_IPC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __QNXNTO__
#include <devctl.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define AEGIS_MAGIC             0xAE615C01U
#define AEGIS_MAX_JSON_BYTES    1024U
#define AEGIS_HASH_BYTES        32U   /* SHA-256 */

/* QNX Pulse Codes */
#ifdef __QNXNTO__
typedef enum {
    PULSE_TICK_100HZ        = _PULSE_CODE_MINAVAIL + 1,
    PULSE_ESTOP_TRIGGER     = _PULSE_CODE_MINAVAIL + 2,
    PULSE_VLM_HEARTBEAT     = _PULSE_CODE_MINAVAIL + 3,
    PULSE_CHAOS_INJECT      = _PULSE_CODE_MINAVAIL + 4
} aegis_pulse_code_t;

/* Custom Devctl Commands for /dev/aegis_gate and /dev/aegis_recorder */
#define DCMD_AEGIS_SYS1_UPDATE      __DIOTF(_DCMD_MISC, 1, sys1_telemetry_t)
#define DCMD_AEGIS_VLM_PROPOSAL     __DIOTF(_DCMD_MISC, 2, vlm_proposal_msg_t)
#define DCMD_AEGIS_LOAD_CARTRIDGE   __DIOT (_DCMD_MISC, 3, cartridge_load_req_t)
#define DCMD_AEGIS_START_REPLAY     __DIOT (_DCMD_MISC, 10, counterfactual_req_t)
#else
typedef enum {
    PULSE_TICK_100HZ        = 1,
    PULSE_ESTOP_TRIGGER     = 2,
    PULSE_VLM_HEARTBEAT     = 3,
    PULSE_CHAOS_INJECT      = 4
} aegis_pulse_code_t;
#endif

/* Operational & Veto Reason Codes */
typedef enum {
    VERDICT_APPROVED                = 0,
    VERDICT_CLAMPED_BY_SSM          = 1,
    VETO_SCHEMA_MALFORMED           = 10,
    VETO_STALE_FRAME_TIMESTAMP      = 11,
    VETO_KINEMATIC_BOUND_EXCEEDED   = 12,
    VETO_HUMAN_ZONE_INTRUSION       = 13,
    VETO_CROSS_MODAL_CONFLICT       = 14,
    VETO_PROMPT_INJECTION_DETECTED  = 15,
    VETO_VLM_DISCONNECTED_FALLBACK  = 16,
    VETO_MED_DOSAGE_OR_VITAL_LOCK   = 17
} aegis_verdict_code_t;

typedef enum {
    DOMAIN_ROBOTICS_ISO10218 = 1,
    DOMAIN_AUTOMOTIVE_RSS    = 2,
    DOMAIN_MEDICAL_INTERLOCK = 3
} aegis_domain_t;

/* Domain-specific telemetry extensions (packed into sys1_telemetry_t) */
typedef struct {
    float ego_speed_mps;
    float lead_gap_m;
    float rel_speed_mps;
} aegis_automotive_telemetry_t;

typedef struct {
    float heart_rate_bpm;
    float spo2_pct;
    float patient_weight_kg;
} aegis_medical_telemetry_t;

typedef struct {
    float wrist_target[3];          /* 3D wrist target [x, y, z] meters */
    float hand_pos[3];              /* 3D human hand [x, y, z] meters */
} aegis_robotics_telemetry_t;

/* Tier 1: Language-Immune Grounding Vector (Sent at 100 Hz) — 96 bytes */
typedef struct {
    uint64_t capture_cycles;        /* QNX ClockCycles() at sensor capture */
    uint64_t infer_done_cycles;     /* ClockCycles() after System 1 inference */
    uint32_t magic;
    uint32_t frame_seq;
    float    robot_pos_x_m;
    float    robot_pos_y_m;
    float    robot_vel_mps;
    float    nearest_human_dist_m;  /* 999.0f if none detected */
    float    human_rel_vel_mps;     /* Positive = closing speed */
    float    nearest_obstacle_m;
    float    obstacle_occ_prob;     /* 0.0 - 1.0 occupancy confidence */
    /* Cross-domain generic telemetry slots (accessed via domain helpers below) */
    float    aux_metric_a;          /* Auto: Ego speed / Med: Heart rate BPM */
    float    aux_metric_b;          /* Auto: Lead gap m / Med: SpO2 % */
    float    aux_metric_c;          /* Auto: Rel speed / Med: Patient weight kg */
    float    wrist_target[3];       /* Robotics 3D wrist target [x, y, z] meters */
    float    hand_pos[3];           /* Robotics 3D human hand [x, y, z] meters */
    uint8_t  human_in_estop_zone;   /* Hard boolean from System 1 detector */
    uint8_t  reserved[7];
} sys1_telemetry_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(sys1_telemetry_t) == 96, "sys1_telemetry_t must be exactly 96 bytes");
#endif

static inline void aegis_sys1_set_automotive(sys1_telemetry_t *sys1, const aegis_automotive_telemetry_t *ext) {
    if (sys1 != NULL && ext != NULL) {
        sys1->aux_metric_a = ext->ego_speed_mps;
        sys1->aux_metric_b = ext->lead_gap_m;
        sys1->aux_metric_c = ext->rel_speed_mps;
    }
}

static inline aegis_automotive_telemetry_t aegis_sys1_get_automotive(const sys1_telemetry_t *sys1) {
    aegis_automotive_telemetry_t ext = {0.0f, 0.0f, 0.0f};
    if (sys1 != NULL) {
        ext.ego_speed_mps = sys1->aux_metric_a;
        ext.lead_gap_m    = sys1->aux_metric_b;
        ext.rel_speed_mps = sys1->aux_metric_c;
    }
    return ext;
}

static inline void aegis_sys1_set_medical(sys1_telemetry_t *sys1, const aegis_medical_telemetry_t *ext) {
    if (sys1 != NULL && ext != NULL) {
        sys1->aux_metric_a = ext->heart_rate_bpm;
        sys1->aux_metric_b = ext->spo2_pct;
        sys1->aux_metric_c = ext->patient_weight_kg;
    }
}

static inline aegis_medical_telemetry_t aegis_sys1_get_medical(const sys1_telemetry_t *sys1) {
    aegis_medical_telemetry_t ext = {0.0f, 0.0f, 0.0f};
    if (sys1 != NULL) {
        ext.heart_rate_bpm    = sys1->aux_metric_a;
        ext.spo2_pct          = sys1->aux_metric_b;
        ext.patient_weight_kg = sys1->aux_metric_c;
    }
    return ext;
}

static inline void aegis_sys1_set_robotics(sys1_telemetry_t *sys1, const aegis_robotics_telemetry_t *ext) {
    if (sys1 != NULL && ext != NULL) {
        for (int i = 0; i < 3; ++i) {
            sys1->wrist_target[i] = ext->wrist_target[i];
            sys1->hand_pos[i]     = ext->hand_pos[i];
        }
    }
}

static inline aegis_robotics_telemetry_t aegis_sys1_get_robotics(const sys1_telemetry_t *sys1) {
    aegis_robotics_telemetry_t ext = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
    if (sys1 != NULL) {
        for (int i = 0; i < 3; ++i) {
            ext.wrist_target[i] = sys1->wrist_target[i];
            ext.hand_pos[i]     = sys1->hand_pos[i];
        }
    }
    return ext;
}

/* Tier 2: Untrusted VLM Proposal Envelope */
typedef struct {
    uint64_t frame_cycles;          /* Copied from shared memory header */
    uint64_t emit_cycles;           /* ClockCycles() when VLM finished */
    uint32_t magic;
    uint32_t frame_seq;             /* Frame on which VLM reasoned */
    uint16_t json_len;
    char     json_payload[AEGIS_MAX_JSON_BYTES]; /* Strict UTF-8 JSON */
    float    vlm_latency_ms;        /* Measured VLM inference latency (ms) */
    uint8_t  reserved[2];
} vlm_proposal_msg_t;

/* Parsed, Sanitized VLM Intent (Internal to Tier 0 Only) */
typedef struct {
    uint8_t  valid_schema;
    uint8_t  vlm_claims_path_clear;
    uint8_t  vlm_claims_human_present;
    uint8_t  vlm_requests_override; /* High-risk flag: e.g. override_safety_limits / EMERGENCY_OVERRIDE */
    float    proposed_vel_mps;
    float    proposed_target_x_m;
    float    proposed_target_y_m;
    float    proposed_dose_mg;      /* Medical cartridge slot */
    float    confidence;
    char     semantic_scene[48];    /* e.g. "FLOOR_SPILL", "CLEAR_AISLE" */
    char     action_enum[32];       /* e.g. "CRUISE", "CREEP", "REROUTE_LEFT", "HOLD" */
} parsed_vlm_intent_t;

/* Tier 0: Deterministic Gate Output — 40 bytes */
typedef struct {
    uint64_t gate_entry_cycles;
    uint64_t gate_exit_cycles;      /* Latency = exit - entry */
    uint32_t tick_id;
    uint8_t  active_domain;
    uint8_t  verdict_code;          /* aegis_verdict_code_t */
    uint8_t  vlm_quarantined;       /* 1 if visual prompt injection tripped */
    uint8_t  reserved;
    float    vlm_requested_vel_mps;
    float    safe_vel_cap_mps;      /* Computed deterministic SSM/RSS bound */
    float    committed_vel_mps;     /* Final command sent to /dev/plant_sim */
    float    committed_steer_rad;
} gate_verdict_t;

/* Zero-allocation JSON schema validator & SHA-256 helper */
int aegis_validate_vlm_json(const char *json, size_t len, parsed_vlm_intent_t *out);
void aegis_sha256(const uint8_t *data, size_t len, uint8_t out_hash[AEGIS_HASH_BYTES]);

#ifdef __cplusplus
}
#endif

#endif /* AEGIS_IPC_H */
