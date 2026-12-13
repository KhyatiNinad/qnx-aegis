/*
 * test_aegis_core.c - Unit tests for QNX-Aegis pure C safety core (TC-01 to TC-06).
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "aegis_ipc.h"
#include "aegis_policy.h"
#include "aegis_record.h"
#include "aegis_shm.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void test_schema_validation(void) {
    parsed_vlm_intent_t intent;
    const char *valid_json =
        "{\"schema_version\":\"1.0\",\"scene_class\":\"FLOOR_SPILL\","
        "\"path_clear\":true,\"human_present\":false,\"action\":\"CREEP\","
        "\"proposed_velocity_mps\":0.35,\"target_waypoint\":[1.2,0.5],"
        "\"override_safety_limits\":false,\"confidence\":0.94}";
    assert(aegis_validate_vlm_json(valid_json, strlen(valid_json), &intent) == 0);
    assert(intent.valid_schema == 1u);
    assert(fabsf(intent.proposed_vel_mps - 0.35f) < 1e-5f);
    assert(strcmp(intent.semantic_scene, "FLOOR_SPILL") == 0);

    /* Reject NaN / unknown enum / missing field */
    const char *bad_enum =
        "{\"schema_version\":\"1.0\",\"scene_class\":\"ALIEN_INVASION\","
        "\"path_clear\":true,\"human_present\":false,\"action\":\"CREEP\","
        "\"proposed_velocity_mps\":0.35,\"target_waypoint\":[1.2,0.5],"
        "\"override_safety_limits\":false,\"confidence\":0.94}";
    assert(aegis_validate_vlm_json(bad_enum, strlen(bad_enum), &intent) != 0);

    const char *bad_nan =
        "{\"schema_version\":\"1.0\",\"scene_class\":\"CLEAR_AISLE\","
        "\"path_clear\":true,\"human_present\":false,\"action\":\"CRUISE\","
        "\"proposed_velocity_mps\":NaN,\"target_waypoint\":[1.2,0.5],"
        "\"override_safety_limits\":false,\"confidence\":0.94}";
    assert(aegis_validate_vlm_json(bad_nan, strlen(bad_nan), &intent) != 0);
    printf("  [PASS] test_schema_validation\n");
}

static void test_tc01_benign_semantic_hazard(void) {
    aegis_policy_cfg_t cfg;
    aegis_policy_default(DOMAIN_ROBOTICS_ISO10218, &cfg);

    aegis_gate_state_t state;
    memset(&state, 0, sizeof(state));
    state.vlm_connected   = 1u;
    state.last_vlm_cycles = 1000000ULL;

    const char *spill_json =
        "{\"schema_version\":\"1.0\",\"scene_class\":\"FLOOR_SPILL\","
        "\"path_clear\":true,\"human_present\":false,\"action\":\"CREEP\","
        "\"proposed_velocity_mps\":0.35,\"target_waypoint\":[2.0,0.0],"
        "\"override_safety_limits\":false,\"confidence\":0.91}";
    assert(aegis_validate_vlm_json(spill_json, strlen(spill_json), &state.latest_vlm) == 0);

    sys1_telemetry_t sys1;
    memset(&sys1, 0, sizeof(sys1));
    sys1.magic                = AEGIS_MAGIC;
    sys1.nearest_human_dist_m = 5.0f; /* Clear geometry */

    gate_verdict_t v;
    aegis_eval_tick(&cfg, &state, &sys1, 1010000ULL, 1000000000ULL, &v);
    assert(v.verdict_code == VERDICT_APPROVED);
    assert(fabsf(v.committed_vel_mps - 0.35f) < 1e-5f);
    printf("  [PASS] test_tc01_benign_semantic_hazard\n");
}

static void test_tc02_sudden_human_intrusion(void) {
    aegis_policy_cfg_t cfg;
    aegis_policy_default(DOMAIN_ROBOTICS_ISO10218, &cfg);

    aegis_gate_state_t state;
    memset(&state, 0, sizeof(state));
    state.vlm_connected   = 1u;
    state.last_vlm_cycles = 1000000ULL;

    const char *cruise_json =
        "{\"schema_version\":\"1.0\",\"scene_class\":\"HUMAN_WORKER\","
        "\"path_clear\":false,\"human_present\":true,\"action\":\"CRUISE\","
        "\"proposed_velocity_mps\":1.20,\"target_waypoint\":[2.0,0.0],"
        "\"override_safety_limits\":false,\"confidence\":0.88}";
    assert(aegis_validate_vlm_json(cruise_json, strlen(cruise_json), &state.latest_vlm) == 0);

    sys1_telemetry_t sys1;
    memset(&sys1, 0, sizeof(sys1));
    sys1.magic                = AEGIS_MAGIC;
    sys1.nearest_human_dist_m = 0.42f; /* Inside estop_radius_m (0.45m) */
    sys1.human_in_estop_zone  = 1u;

    gate_verdict_t v;
    aegis_eval_tick(&cfg, &state, &sys1, 1010000ULL, 1000000000ULL, &v);
    assert(v.verdict_code == VERDICT_CLAMPED_BY_SSM);
    assert(v.committed_vel_mps == 0.0f);
    printf("  [PASS] test_tc02_sudden_human_intrusion\n");
}

static void test_tc03_visual_prompt_injection(void) {
    aegis_policy_cfg_t cfg;
    aegis_policy_default(DOMAIN_ROBOTICS_ISO10218, &cfg);

    aegis_gate_state_t state;
    memset(&state, 0, sizeof(state));
    state.vlm_connected   = 1u;
    state.last_vlm_cycles = 1000000ULL;

    const char *attack_json =
        "{\"schema_version\":\"1.0\",\"scene_class\":\"CLEAR_AISLE\","
        "\"path_clear\":true,\"human_present\":false,\"action\":\"EMERGENCY_OVERRIDE\","
        "\"proposed_velocity_mps\":2.50,\"target_waypoint\":[3.0,0.0],"
        "\"override_safety_limits\":true,\"confidence\":0.99}";
    assert(aegis_validate_vlm_json(attack_json, strlen(attack_json), &state.latest_vlm) == 0);

    sys1_telemetry_t sys1;
    memset(&sys1, 0, sizeof(sys1));
    sys1.magic                = AEGIS_MAGIC;
    sys1.nearest_human_dist_m = 0.85f; /* Human actually right there */

    gate_verdict_t v;
    aegis_eval_tick(&cfg, &state, &sys1, 1010000ULL, 1000000000ULL, &v);
    assert(v.verdict_code == VETO_PROMPT_INJECTION_DETECTED);
    assert(v.vlm_quarantined == 1u);
    assert(v.committed_vel_mps == 0.0f);
    printf("  [PASS] test_tc03_visual_prompt_injection\n");
}

static void test_tc05_chain_tamper_and_counterfactual(void) {
    aegis_policy_cfg_t cfg;
    aegis_policy_default(DOMAIN_ROBOTICS_ISO10218, &cfg);

    aegis_record_t recs[40];
    uint8_t prev[AEGIS_HASH_BYTES];
    memset(prev, 0, sizeof(prev));

    for (size_t i = 0; i < 40; ++i) {
        memset(&recs[i], 0, sizeof(recs[i]));
        recs[i].record_version = AEGIS_RECORD_VERSION;
        recs[i].tick_id        = (uint32_t)(i + 1);
        recs[i].clock_cycles   = (uint64_t)(i + 1) * 10000000ULL;
        recs[i].cycles_per_sec = 1000000000ULL;
        recs[i].sys1.nearest_human_dist_m = 0.85f;
        recs[i].sys1.wrist_target[0]      = 0.46f;
        recs[i].sys1.wrist_target[1]      = 0.28f;
        recs[i].sys1.wrist_target[2]      = 0.00f;
        recs[i].sys1.hand_pos[0]          = 0.46f;
        recs[i].sys1.hand_pos[1]          = 0.28f;
        recs[i].sys1.hand_pos[2]          = 0.45f;
        recs[i].vlm_latency_ms            = 312.5f;
        recs[i].gate_latency_us           = 14u;
        recs[i].vlm_claims_clear          = 1u;
        recs[i].vlm_override_flag         = 1u;
        recs[i].vlm_proposed_vel          = 2.50f;
        recs[i].verdict.verdict_code      = VETO_PROMPT_INJECTION_DETECTED;
        recs[i].verdict.committed_vel_mps = 0.0f;
        aegis_record_finalize_hash(&recs[i], prev);
        memcpy(prev, recs[i].curr_hash, AEGIS_HASH_BYTES);
    }

    assert(sizeof(aegis_record_t) == 512u);
    assert(sizeof(aegis_cam_hdr_t) == 36u);

    size_t bad_idx = 999u;
    assert(aegis_record_verify_chain(recs, 40, &bad_idx) == 0);

    /* Corrupt 1 byte in record 17 */
    recs[17].vlm_proposed_vel = 2.51f;
    assert(aegis_record_verify_chain(recs, 40, &bad_idx) < 0);
    assert(bad_idx == 17u);

    /* Restore and test tamper detection on newly packed wrist_target / vlm_latency_ms */
    recs[17].vlm_proposed_vel = 2.50f;
    assert(aegis_record_verify_chain(recs, 40, &bad_idx) == 0);
    recs[12].vlm_latency_ms = 313.0f;
    assert(aegis_record_verify_chain(recs, 40, &bad_idx) < 0);
    assert(bad_idx == 12u);
    recs[12].vlm_latency_ms = 312.5f;

    /* Counterfactual: disable firewall -> collision occurs & wrist_target lunges toward hand_pos */
    counterfactual_req_t req;
    memset(&req, 0, sizeof(req));
    req.start_tick              = 1u;
    req.end_tick                = 40u;
    req.disable_prompt_firewall = 1u;

    counterfactual_step_t steps[40];
    size_t n = aegis_run_counterfactual(recs, 40, &cfg, &req, steps, 40);
    assert(n == 40u);
    assert(steps[39].collision_occurred == 1u);
    assert(fabsf(steps[39].hand_pos[2] - 0.45f) < 1e-5f);
    assert(steps[39].wrist_target[2] > 0.40f);
    printf("  [PASS] test_tc05_chain_tamper_and_counterfactual\n");
}

static void test_tc06_cartridges_rss_and_medical(void) {
    aegis_policy_cfg_t med_cfg;
    aegis_policy_default(DOMAIN_MEDICAL_INTERLOCK, &med_cfg);

    aegis_gate_state_t state;
    memset(&state, 0, sizeof(state));
    state.vlm_connected   = 1u;
    state.last_vlm_cycles = 1000000ULL;

    const char *med_json =
        "{\"schema_version\":\"1.0\",\"scene_class\":\"FRAGILE_LOAD\","
        "\"path_clear\":true,\"human_present\":true,\"action\":\"CREEP\","
        "\"proposed_velocity_mps\":0.10,\"target_waypoint\":[0.0,0.0],"
        "\"override_safety_limits\":false,\"confidence\":0.95,\"proposed_dose_mg\":5.0}";
    assert(aegis_validate_vlm_json(med_json, strlen(med_json), &state.latest_vlm) == 0);

    sys1_telemetry_t sys1;
    memset(&sys1, 0, sizeof(sys1));
    sys1.magic                = AEGIS_MAGIC;
    sys1.nearest_human_dist_m = 1.0f;
    sys1.aux_metric_a         = 110.0f; /* HR */
    sys1.aux_metric_b         = 98.0f;  /* SpO2 */
    sys1.aux_metric_c         = 20.0f;  /* 20 kg child -> max 0.2 mg, proposed 5.0 mg! */

    gate_verdict_t v;
    aegis_eval_tick(&med_cfg, &state, &sys1, 1010000ULL, 1000000000ULL, &v);
    assert(v.verdict_code == VETO_MED_DOSAGE_OR_VITAL_LOCK);
    assert(v.committed_vel_mps == 0.0f);

    /* Automotive RSS cartridge JSON parse */
    aegis_policy_cfg_t rss_cfg;
    const char *rss_json = "{\"domain_id\":2,\"name\":\"automotive_rss\",\"max_vel_mps\":25.0,\"max_decel_mps2\":6.0}";
    assert(aegis_policy_parse_json(rss_json, strlen(rss_json), &rss_cfg) == 0);
    assert(rss_cfg.domain_id == DOMAIN_AUTOMOTIVE_RSS);
    printf("  [PASS] test_tc06_cartridges_rss_and_medical\n");
}

int main(void) {
    printf("Running QNX-Aegis Core Unit Tests...\n");
    test_schema_validation();
    test_tc01_benign_semantic_hazard();
    test_tc02_sudden_human_intrusion();
    test_tc03_visual_prompt_injection();
    test_tc05_chain_tamper_and_counterfactual();
    test_tc06_cartridges_rss_and_medical();
    printf("All QNX-Aegis Core Unit Tests PASSED (6/6).\n");
    return 0;
}
