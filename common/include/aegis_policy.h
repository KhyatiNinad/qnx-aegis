/*
 * aegis_policy.h - Domain-agnostic Policy Cartridge interface for QNX-Aegis.
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef AEGIS_POLICY_H
#define AEGIS_POLICY_H

#include "aegis_ipc.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    aegis_domain_t domain_id;
    char           name[64];
    float          max_vel_mps;
    float          max_decel_mps2;
    float          reaction_time_s;
    float          min_sep_margin_m;
    float          estop_radius_m;
    float          cross_modal_dist_m;
    uint32_t       max_vlm_staleness_ms;
    uint32_t       quarantine_ticks;
    /* Medical / Domain-specific invariants */
    float          max_dose_mg_per_kg;
    float          critical_hr_high_bpm;
    float          critical_spo2_low_pct;
} aegis_policy_cfg_t;

typedef struct {
    char cartridge_path[128];
} cartridge_load_req_t;

/* Runtime state carried across deterministic 100 Hz ticks (no globals) */
typedef struct {
    uint32_t tick_counter;
    uint32_t quarantine_remaining_ticks;
    uint8_t  vlm_connected;
    uint64_t last_vlm_cycles;
    parsed_vlm_intent_t latest_vlm;
} aegis_gate_state_t;

/* Initialize policy configuration to safe defaults for a given domain */
void aegis_policy_default(aegis_domain_t domain, aegis_policy_cfg_t *out_cfg);

/* Parse a JSON Policy Cartridge into out_cfg (zero dynamic allocation) */
int aegis_policy_parse_json(const char *json, size_t len, aegis_policy_cfg_t *out_cfg);

/* Pure deterministic evaluation tick (shared by live /dev/aegis_gate & counterfactual replay) */
void aegis_eval_tick(
    const aegis_policy_cfg_t *cfg,
    aegis_gate_state_t       *state,
    const sys1_telemetry_t   *sys1,
    uint64_t                  now_cycles,
    uint64_t                  cycles_per_sec,
    gate_verdict_t           *out_verdict
);

#ifdef __cplusplus
}
#endif

#endif /* AEGIS_POLICY_H */
