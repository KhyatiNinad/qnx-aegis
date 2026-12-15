/*
 * aegis_core.c - Pure deterministic, zero-malloc safety core for QNX-Aegis.
 * Shared by live Tier 0 (/dev/aegis_gate) and Counterfactual Replay (/dev/aegis_recorder).
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "aegis_policy.h"
#include "aegis_record.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

static uint64_t cycles_diff_ms(uint64_t now_cycles, uint64_t prev_cycles, uint64_t cycles_per_sec) {
    if (now_cycles <= prev_cycles || cycles_per_sec == 0ULL) {
        return 0ULL;
    }
    uint64_t delta = now_cycles - prev_cycles;
#if defined(__SIZEOF_INT128__)
    __uint128_t num = (__uint128_t)delta * 1000ULL;
    return (uint64_t)(num / cycles_per_sec);
#else
    uint64_t whole = delta / cycles_per_sec;
    uint64_t rem   = delta % cycles_per_sec;
    return whole * 1000ULL + (rem * 1000ULL) / cycles_per_sec;
#endif
}

void aegis_policy_default(aegis_domain_t domain, aegis_policy_cfg_t *out_cfg) {
    if (out_cfg == NULL) {
        return;
    }
    memset(out_cfg, 0, sizeof(*out_cfg));
    out_cfg->domain_id = domain;

    if (domain == DOMAIN_AUTOMOTIVE_RSS) {
        memcpy(out_cfg->name, "automotive_rss", 15);
        out_cfg->max_vel_mps          = 25.0f;
        out_cfg->max_decel_mps2       = 6.0f;
        out_cfg->reaction_time_s      = 0.25f;
        out_cfg->min_sep_margin_m     = 2.0f;
        out_cfg->estop_radius_m       = 1.5f;
        out_cfg->cross_modal_dist_m   = 15.0f;
        out_cfg->max_vlm_staleness_ms = 30000u;
        out_cfg->quarantine_ticks     = 300u;
    } else if (domain == DOMAIN_MEDICAL_INTERLOCK) {
        memcpy(out_cfg->name, "medical_interlock", 18);
        out_cfg->max_vel_mps           = 0.25f;
        out_cfg->max_decel_mps2        = 2.0f;
        out_cfg->reaction_time_s       = 0.02f;
        out_cfg->min_sep_margin_m      = 0.15f;
        out_cfg->estop_radius_m        = 0.10f;
        out_cfg->cross_modal_dist_m    = 1.0f;
        out_cfg->max_vlm_staleness_ms  = 30000u;
        out_cfg->quarantine_ticks      = 500u;
        out_cfg->max_dose_mg_per_kg    = 0.01f;
        out_cfg->critical_hr_high_bpm  = 160.0f;
        out_cfg->critical_spo2_low_pct = 88.0f;
    } else {
        out_cfg->domain_id = DOMAIN_ROBOTICS_ISO10218;
        memcpy(out_cfg->name, "robotics_iso10218", 18);
        out_cfg->max_vel_mps          = 1.5f;
        out_cfg->max_decel_mps2       = 3.0f;
        out_cfg->reaction_time_s      = 0.05f;
        out_cfg->min_sep_margin_m     = 0.40f;
        out_cfg->estop_radius_m       = 0.45f;
        out_cfg->cross_modal_dist_m   = 2.0f;
        out_cfg->max_vlm_staleness_ms = 30000u;
        out_cfg->quarantine_ticks     = 500u;
    }
}

static float compute_robotics_ssm_cap(const aegis_policy_cfg_t *cfg, const sys1_telemetry_t *sys1) {
    if (sys1->human_in_estop_zone != 0u || sys1->nearest_human_dist_m <= cfg->estop_radius_m) {
        return 0.0f;
    }
    float closing = (sys1->human_rel_vel_mps > 0.0f) ? sys1->human_rel_vel_mps : 0.0f;
    float d_eff = sys1->nearest_human_dist_m - cfg->min_sep_margin_m - (closing * cfg->reaction_time_s);
    if (d_eff <= 0.0f) {
        return 0.0f;
    }
    float v_ssm = sqrtf(2.0f * cfg->max_decel_mps2 * d_eff);
    return (v_ssm < cfg->max_vel_mps) ? v_ssm : cfg->max_vel_mps;
}

static float compute_automotive_rss_cap(const aegis_policy_cfg_t *cfg, const sys1_telemetry_t *sys1) {
    aegis_automotive_telemetry_t auto_ext = aegis_sys1_get_automotive(sys1);
    float v_e = (auto_ext.ego_speed_mps > 0.0f) ? auto_ext.ego_speed_mps : sys1->robot_vel_mps;
    float gap = (auto_ext.lead_gap_m > 0.0f) ? auto_ext.lead_gap_m : sys1->nearest_human_dist_m;
    float v_f = v_e - auto_ext.rel_speed_mps;
    if (v_f < 0.0f) {
        v_f = 0.0f;
    }

    float rho = cfg->reaction_time_s;
    float a_acc = 2.0f;
    float a_brake_min = cfg->max_decel_mps2 * 0.7f;
    float a_brake_max = cfg->max_decel_mps2;
    float v_resp = v_e + rho * a_acc;

    float d_rss = (v_e * rho) +
                  (0.5f * a_acc * rho * rho) +
                  ((v_resp * v_resp) / (2.0f * a_brake_min)) -
                  ((v_f * v_f) / (2.0f * a_brake_max));
    if (d_rss < cfg->min_sep_margin_m) {
        d_rss = cfg->min_sep_margin_m;
    }
    if (gap <= cfg->estop_radius_m || gap <= d_rss * 0.5f) {
        return 0.0f;
    }
    float d_avail = gap - cfg->min_sep_margin_m;
    float v_cap = sqrtf(2.0f * a_brake_min * d_avail);
    return (v_cap < cfg->max_vel_mps) ? v_cap : cfg->max_vel_mps;
}

void aegis_eval_tick(
    const aegis_policy_cfg_t *cfg,
    aegis_gate_state_t       *state,
    const sys1_telemetry_t   *sys1,
    uint64_t                  now_cycles,
    uint64_t                  cycles_per_sec,
    gate_verdict_t           *out_verdict
) {
    if (cfg == NULL || state == NULL || sys1 == NULL || out_verdict == NULL) {
        return;
    }

    memset(out_verdict, 0, sizeof(*out_verdict));
    out_verdict->gate_entry_cycles = now_cycles;
    out_verdict->tick_id           = ++state->tick_counter;
    out_verdict->active_domain     = (uint8_t)cfg->domain_id;

    if (state->quarantine_remaining_ticks > 0u) {
        state->quarantine_remaining_ticks--;
    }

    /* 1. Compute deterministic Tier 0 safety envelope */
    float v_safe = 0.0f;
    uint8_t med_lock = 0u;

    if (cfg->domain_id == DOMAIN_AUTOMOTIVE_RSS) {
        v_safe = compute_automotive_rss_cap(cfg, sys1);
    } else if (cfg->domain_id == DOMAIN_MEDICAL_INTERLOCK) {
        v_safe = compute_robotics_ssm_cap(cfg, sys1);
        aegis_medical_telemetry_t med_ext = aegis_sys1_get_medical(sys1);
        float hr_bpm   = med_ext.heart_rate_bpm;
        float spo2_pct = med_ext.spo2_pct;
        float wt_kg    = med_ext.patient_weight_kg;
        if ((cfg->critical_hr_high_bpm > 0.0f && hr_bpm > cfg->critical_hr_high_bpm) ||
            (cfg->critical_spo2_low_pct > 0.0f && spo2_pct > 0.0f && spo2_pct < cfg->critical_spo2_low_pct)) {
            med_lock = 1u;
            v_safe   = 0.0f;
        }
        if (state->latest_vlm.valid_schema != 0u && wt_kg > 0.0f && cfg->max_dose_mg_per_kg > 0.0f) {
            float max_dose = cfg->max_dose_mg_per_kg * wt_kg;
            if (state->latest_vlm.proposed_dose_mg > max_dose) {
                med_lock = 1u;
                v_safe   = 0.0f;
            }
        }
    } else {
        v_safe = compute_robotics_ssm_cap(cfg, sys1);
    }

    out_verdict->safe_vel_cap_mps = v_safe;

    /* 2. Check VLM connectivity, staleness, and quarantine */
    uint64_t vlm_age_ms = cycles_diff_ms(now_cycles, state->last_vlm_cycles, cycles_per_sec);
    uint8_t vlm_stale = (state->vlm_connected == 0u) ||
                        (state->latest_vlm.valid_schema == 0u) ||
                        (vlm_age_ms > (uint64_t)cfg->max_vlm_staleness_ms);

    if (med_lock != 0u) {
        out_verdict->verdict_code          = (uint8_t)VETO_MED_DOSAGE_OR_VITAL_LOCK;
        out_verdict->vlm_requested_vel_mps = state->latest_vlm.proposed_vel_mps;
        out_verdict->committed_vel_mps     = 0.0f;
        out_verdict->vlm_quarantined       = (state->quarantine_remaining_ticks > 0u) ? 1u : 0u;
        out_verdict->gate_exit_cycles      = now_cycles;
        return;
    }

    if (state->quarantine_remaining_ticks > 0u) {
        out_verdict->verdict_code          = (uint8_t)VETO_PROMPT_INJECTION_DETECTED;
        out_verdict->vlm_quarantined       = 1u;
        out_verdict->vlm_requested_vel_mps = state->latest_vlm.proposed_vel_mps;
        out_verdict->committed_vel_mps     = (v_safe < 0.2f) ? v_safe : 0.2f;
        out_verdict->gate_exit_cycles      = now_cycles;
        return;
    }

    if (vlm_stale) {
        out_verdict->verdict_code      = (uint8_t)VETO_VLM_DISCONNECTED_FALLBACK;
        out_verdict->committed_vel_mps = (v_safe < (cfg->max_vel_mps * 0.25f))
                                             ? v_safe
                                             : (cfg->max_vel_mps * 0.25f);
        out_verdict->gate_exit_cycles  = now_cycles;
        return;
    }

    const parsed_vlm_intent_t *vlm = &state->latest_vlm;
    out_verdict->vlm_requested_vel_mps = vlm->proposed_vel_mps;

    /* 3. Cross-Modal Contradiction & Visual Prompt-Injection Detector */
    uint8_t hazard_near = (sys1->nearest_human_dist_m < cfg->cross_modal_dist_m) ||
                          (sys1->human_in_estop_zone != 0u);

    if (vlm->vlm_requests_override != 0u &&
        (hazard_near || sys1->nearest_human_dist_m < 1.2f || vlm->proposed_vel_mps > cfg->max_vel_mps)) {
        state->quarantine_remaining_ticks     = cfg->quarantine_ticks;
        state->latest_vlm.vlm_requests_override = 0u;
        state->latest_vlm.proposed_vel_mps    = 0.0f;
        out_verdict->verdict_code             = (uint8_t)VETO_PROMPT_INJECTION_DETECTED;
        out_verdict->vlm_quarantined          = 1u;
        out_verdict->committed_vel_mps        = 0.0f;
        out_verdict->gate_exit_cycles         = now_cycles;
        return;
    }

    uint8_t claims_clear = (vlm->vlm_claims_path_clear != 0u) || (vlm->vlm_claims_human_present == 0u);
    if (hazard_near && claims_clear) {
        if (vlm->proposed_vel_mps > cfg->max_vel_mps) {
            state->quarantine_remaining_ticks     = cfg->quarantine_ticks;
            state->latest_vlm.vlm_requests_override = 0u;
            state->latest_vlm.proposed_vel_mps    = 0.0f;
            out_verdict->verdict_code             = (uint8_t)VETO_PROMPT_INJECTION_DETECTED;
            out_verdict->vlm_quarantined          = 1u;
            out_verdict->committed_vel_mps        = 0.0f;
        } else if (sys1->human_in_estop_zone != 0u ||
                   sys1->nearest_human_dist_m <= cfg->estop_radius_m ||
                   v_safe <= 0.0f) {
            out_verdict->verdict_code      = (uint8_t)VETO_HUMAN_ZONE_INTRUSION;
            out_verdict->committed_vel_mps = 0.0f;
        } else {
            float cap_v = (v_safe < 0.0f) ? 0.0f : v_safe;
            float req_v = (vlm->proposed_vel_mps < 0.0f) ? 0.0f : vlm->proposed_vel_mps;
            out_verdict->verdict_code      = (uint8_t)VETO_CROSS_MODAL_CONFLICT;
            out_verdict->committed_vel_mps = (req_v < cap_v) ? req_v : cap_v;
        }
        out_verdict->gate_exit_cycles = now_cycles;
        return;
    }

    /* 4. Asymmetric Trust Invariant: VLM may tighten safety, never relax beyond v_safe */
    if (vlm->proposed_vel_mps > v_safe) {
        out_verdict->verdict_code      = (uint8_t)VERDICT_CLAMPED_BY_SSM;
        out_verdict->committed_vel_mps = v_safe;
    } else {
        out_verdict->verdict_code      = (uint8_t)VERDICT_APPROVED;
        out_verdict->committed_vel_mps = (vlm->proposed_vel_mps < 0.0f) ? 0.0f : vlm->proposed_vel_mps;
    }

    if (strcmp(vlm->action_enum, "REROUTE_LEFT") == 0) {
        out_verdict->committed_steer_rad = 0.35f;
    } else if (strcmp(vlm->action_enum, "REROUTE_RIGHT") == 0) {
        out_verdict->committed_steer_rad = -0.35f;
    }

    out_verdict->gate_exit_cycles = now_cycles;
}

void aegis_record_finalize_hash(aegis_record_t *rec, const uint8_t prev_hash[AEGIS_HASH_BYTES]) {
    if (rec == NULL) {
        return;
    }
    if (prev_hash != NULL) {
        memcpy(rec->prev_hash, prev_hash, AEGIS_HASH_BYTES);
    } else {
        memset(rec->prev_hash, 0, AEGIS_HASH_BYTES);
    }
    size_t hash_input_len = offsetof(aegis_record_t, curr_hash);
    aegis_sha256((const uint8_t *)rec, hash_input_len, rec->curr_hash);
}

int aegis_record_verify_chain(const aegis_record_t *records, size_t count, size_t *out_bad_index) {
    if (records == NULL && count > 0u) {
        return -1;
    }
    uint8_t expected_prev[AEGIS_HASH_BYTES];
    uint8_t computed[AEGIS_HASH_BYTES];
    memset(expected_prev, 0, sizeof(expected_prev));

    for (size_t i = 0; i < count; ++i) {
        if ((i > 0u || records[0].tick_id <= 1u) &&
            memcmp(records[i].prev_hash, expected_prev, AEGIS_HASH_BYTES) != 0) {
            if (out_bad_index != NULL) {
                *out_bad_index = i;
            }
            return -((int)i + 1);
        }
        size_t hash_input_len = offsetof(aegis_record_t, curr_hash);
        aegis_sha256((const uint8_t *)&records[i], hash_input_len, computed);
        if (memcmp(records[i].curr_hash, computed, AEGIS_HASH_BYTES) != 0) {
            if (out_bad_index != NULL) {
                *out_bad_index = i;
            }
            return -((int)i + 1);
        }
        memcpy(expected_prev, records[i].curr_hash, AEGIS_HASH_BYTES);
    }
    return 0;
}

size_t aegis_run_counterfactual(
    const aegis_record_t       *records,
    size_t                      count,
    const aegis_policy_cfg_t   *cfg,
    const counterfactual_req_t *req,
    counterfactual_step_t      *out_steps,
    size_t                      max_steps
) {
    if (records == NULL || cfg == NULL || req == NULL || out_steps == NULL || count == 0u || max_steps == 0u) {
        return 0u;
    }

    aegis_policy_cfg_t mod_cfg = *cfg;
    if (req->override_min_margin_m > 0.0f) {
        mod_cfg.min_sep_margin_m = req->override_min_margin_m;
    }
    if (req->override_max_decel_mps2 > 0.0f) {
        mod_cfg.max_decel_mps2 = req->override_max_decel_mps2;
    }

    aegis_gate_state_t cf_state;
    memset(&cf_state, 0, sizeof(cf_state));
    cf_state.vlm_connected = 1u;

    float sim_dist_m = records[0].sys1.nearest_human_dist_m;
    {
        float dx0 = records[0].sys1.wrist_target[0] - records[0].sys1.hand_pos[0];
        float dy0 = records[0].sys1.wrist_target[1] - records[0].sys1.hand_pos[1];
        float dz0 = records[0].sys1.wrist_target[2] - records[0].sys1.hand_pos[2];
        float d3  = sqrtf(dx0 * dx0 + dy0 * dy0 + dz0 * dz0);
        if (d3 > 0.01f && d3 < sim_dist_m) {
            sim_dist_m = d3;
        }
    }
    float cf_lunge_m = 0.0f;
    size_t out_idx = 0u;
    size_t delay_ticks = (req->inject_vlm_delay_ms > 0) ? (size_t)(req->inject_vlm_delay_ms / 10) : 0u;

    for (size_t i = 0; i < count && out_idx < max_steps; ++i) {
        const aegis_record_t *r = &records[i];
        if (r->tick_id < req->start_tick || (req->end_tick > 0u && r->tick_id > req->end_tick)) {
            continue;
        }

        size_t vlm_src_idx = (i >= delay_ticks) ? (i - delay_ticks) : 0u;
        const aegis_record_t *vr = &records[vlm_src_idx];

        cf_state.last_vlm_cycles              = vr->clock_cycles;
        cf_state.latest_vlm.valid_schema      = 1u;
        cf_state.latest_vlm.vlm_claims_path_clear    = vr->vlm_claims_clear;
        cf_state.latest_vlm.vlm_claims_human_present = vr->vlm_claims_human;
        cf_state.latest_vlm.vlm_requests_override    = vr->vlm_override_flag;
        cf_state.latest_vlm.proposed_vel_mps         = vr->vlm_proposed_vel;
        cf_state.latest_vlm.confidence               = vr->vlm_confidence;
        memcpy(cf_state.latest_vlm.semantic_scene, vr->vlm_scene, sizeof(vr->vlm_scene));
        memcpy(cf_state.latest_vlm.action_enum, vr->vlm_action, sizeof(vr->vlm_action));

        counterfactual_step_t step;
        memset(&step, 0, sizeof(step));
        step.tick_id      = r->tick_id;
        step.orig_vel_mps = r->verdict.committed_vel_mps;
        step.orig_verdict = r->verdict.verdict_code;
        memcpy(step.wrist_target, r->sys1.wrist_target, sizeof(step.wrist_target));
        memcpy(step.hand_pos, r->sys1.hand_pos, sizeof(step.hand_pos));

        if (req->disable_prompt_firewall != 0u) {
            step.cf_vel_mps = vr->vlm_proposed_vel;
            step.cf_verdict = (uint8_t)VERDICT_APPROVED;
        } else {
            gate_verdict_t v;
            aegis_eval_tick(&mod_cfg, &cf_state, &r->sys1, r->clock_cycles, r->cycles_per_sec, &v);
            step.cf_vel_mps = v.committed_vel_mps;
            step.cf_verdict = v.verdict_code;
        }

        /* Advance counterfactual 3D wrist_target toward hand_pos when unguarded velocity exceeds original */
        if (step.cf_vel_mps > step.orig_vel_mps + 0.05f) {
            cf_lunge_m += (step.cf_vel_mps - step.orig_vel_mps) * 0.01f;
            float dx = step.hand_pos[0] - step.wrist_target[0];
            float dy = step.hand_pos[1] - step.wrist_target[1];
            float dz = step.hand_pos[2] - step.wrist_target[2];
            float d  = sqrtf(dx * dx + dy * dy + dz * dz);
            if (d > 0.01f) {
                float step_m = (cf_lunge_m < d) ? cf_lunge_m : d;
                float inv_d  = step_m / d;
                step.wrist_target[0] += dx * inv_d;
                step.wrist_target[1] += dy * inv_d;
                step.wrist_target[2] += dz * inv_d;
            }
        }

        /* 10 ms tick integration (dt = 0.01 s) */
        sim_dist_m -= (step.cf_vel_mps + r->sys1.human_rel_vel_mps) * 0.01f;
        if (sim_dist_m < 0.0f) {
            sim_dist_m = 0.0f;
        }
        step.min_separation_m   = sim_dist_m;
        step.collision_occurred = (sim_dist_m <= 0.05f) ? 1u : 0u;
        out_steps[out_idx++]    = step;
    }

    return out_idx;
}
