/*
 * aegis_record.h - 512-byte SHA-256 hash-chained flight record & counterfactual replay contract.
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef AEGIS_RECORD_H
#define AEGIS_RECORD_H

#include "aegis_ipc.h"
#include "aegis_policy.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AEGIS_RECORD_VERSION 0x00010000U

/* Fixed 512-Byte Cache-Aligned Black-Box Flight Record */
typedef struct {
    uint64_t         clock_cycles;         /* QNX ClockCycles() */
    uint64_t         cycles_per_sec;       /* SYSPAGE_ENTRY(qtime)->cycles_per_sec */
    uint32_t         record_version;       /* AEGIS_RECORD_VERSION */
    uint32_t         tick_id;
    sys1_telemetry_t sys1;                 /* 96 bytes: Exact Tier 1 truth at tick_id */
    gate_verdict_t   verdict;              /* 40 bytes: Exact Tier 0 decision & latency */
    float            vlm_proposed_vel;
    float            vlm_confidence;
    uint32_t         vlm_seq_matched;      /* Latest VLM frame_seq used */
    float            vlm_latency_ms;       /* VLM inference latency (ms) */
    uint32_t         gate_latency_us;      /* Tier 0 evaluation latency (us) */
    uint8_t          vlm_claims_clear;
    uint8_t          vlm_claims_human;
    uint8_t          vlm_override_flag;
    uint8_t          rt_core_load_pct;     /* Sampled RT core utilization */
    uint8_t          ai_core_load_pct;     /* Sampled AI core utilization */
    char             vlm_scene[32];
    char             vlm_action[24];
    uint8_t          reserved_hdr[15];     /* Aligns curr_hash boundary cleanly */
    uint8_t          prev_hash[AEGIS_HASH_BYTES]; /* SHA-256 of record[n-1] */
    uint8_t          curr_hash[AEGIS_HASH_BYTES]; /* SHA-256(prev_hash || bytes[0..offset(curr_hash)]) */
    uint8_t          padding[192];         /* Padded to exact 512 bytes */
} aegis_record_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(aegis_record_t) == 512, "aegis_record_t must be exactly 512 bytes");
#endif

typedef struct {
    char     trace_filename[128];
    uint32_t start_tick;
    uint32_t end_tick;
    /* Counterfactual Perturbations */
    int32_t  inject_vlm_delay_ms;        /* Shifts VLM proposals forward by N ms */
    float    override_min_margin_m;      /* e.g. tighten d_min from 0.4m to 1.2m */
    float    override_max_decel_mps2;    /* e.g. simulate wet floor: 1.5 m/s^2 */
    uint8_t  disable_prompt_firewall;    /* "What if QNX-Aegis were OFF?" collision proof */
    char     override_cartridge[64];     /* Optional alternative policy cartridge */
} counterfactual_req_t;

typedef struct {
    uint32_t tick_id;
    float    orig_vel_mps;
    float    cf_vel_mps;
    uint8_t  orig_verdict;
    uint8_t  cf_verdict;
    float    min_separation_m;
    uint8_t  collision_occurred;
    float    wrist_target[3];
    float    hand_pos[3];
} counterfactual_step_t;

/* Compute and store curr_hash = SHA256(prev_hash || record[0..offsetof(curr_hash)]) */
void aegis_record_finalize_hash(aegis_record_t *rec, const uint8_t prev_hash[AEGIS_HASH_BYTES]);

/* Verify a contiguous array of N records; returns 0 on OK, or -(1 + bad_index) on tamper */
int aegis_record_verify_chain(const aegis_record_t *records, size_t count, size_t *out_bad_index);

/* Run deterministic counterfactual simulation over recorded frames */
size_t aegis_run_counterfactual(
    const aegis_record_t    *records,
    size_t                   count,
    const aegis_policy_cfg_t *cfg,
    const counterfactual_req_t *req,
    counterfactual_step_t   *out_steps,
    size_t                   max_steps
);

#ifdef __cplusplus
}
#endif

#endif /* AEGIS_RECORD_H */
