/*
 * jsmn_validator.c - Zero-malloc JSON tokenizer and strict schema validator for QNX-Aegis.
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "aegis_ipc.h"
#include "aegis_policy.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define JSMN_MAX_TOKENS 96

typedef enum {
    JSMN_UNDEFINED = 0,
    JSMN_OBJECT    = 1,
    JSMN_ARRAY     = 2,
    JSMN_STRING    = 3,
    JSMN_PRIMITIVE = 4
} jsmntype_t;

typedef struct {
    jsmntype_t type;
    int        start;
    int        end;
    int        size;
} jsmntok_t;

static int jsmn_parse_tokens(const char *js, size_t len, jsmntok_t *tokens, int max_tokens) {
    int count = 0;
    int stack[32];
    int sp = 0;

    for (size_t i = 0; i < len; ++i) {
        char c = js[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ':') {
            continue;
        }
        if (c == ',') {
            continue;
        }
        if (c == '{' || c == '[') {
            if (count >= max_tokens || sp >= 32) {
                return -1;
            }
            if (sp > 0) {
                tokens[stack[sp - 1]].size++;
            }
            tokens[count].type  = (c == '{') ? JSMN_OBJECT : JSMN_ARRAY;
            tokens[count].start = (int)i;
            tokens[count].end   = -1;
            tokens[count].size  = 0;
            stack[sp++] = count++;
        } else if (c == '}' || c == ']') {
            jsmntype_t expected = (c == '}') ? JSMN_OBJECT : JSMN_ARRAY;
            if (sp <= 0 || tokens[stack[sp - 1]].type != expected) {
                return -1;
            }
            tokens[stack[sp - 1]].end = (int)i + 1;
            sp--;
        } else if (c == '"') {
            if (count >= max_tokens) {
                return -1;
            }
            size_t start = i + 1;
            size_t j = start;
            while (j < len) {
                if (js[j] == '\\' && (j + 1) < len) {
                    j += 2;
                    continue;
                }
                if (js[j] == '"') {
                    break;
                }
                j++;
            }
            if (j >= len) {
                return -1;
            }
            if (sp > 0) {
                tokens[stack[sp - 1]].size++;
            }
            tokens[count].type  = JSMN_STRING;
            tokens[count].start = (int)start;
            tokens[count].end   = (int)j;
            tokens[count].size  = 0;
            count++;
            i = j;
        } else {
            if (count >= max_tokens) {
                return -1;
            }
            size_t start = i;
            size_t j = start;
            while (j < len && js[j] != ',' && js[j] != '}' && js[j] != ']' &&
                   js[j] != ' ' && js[j] != '\t' && js[j] != '\r' && js[j] != '\n') {
                j++;
            }
            if (sp > 0) {
                tokens[stack[sp - 1]].size++;
            }
            tokens[count].type  = JSMN_PRIMITIVE;
            tokens[count].start = (int)start;
            tokens[count].end   = (int)j;
            tokens[count].size  = 0;
            count++;
            i = j - 1;
        }
    }

    if (sp != 0) {
        return -1;
    }
    return count;
}

static int tok_eq(const char *js, const jsmntok_t *tok, const char *s) {
    size_t slen = strlen(s);
    size_t tlen = (size_t)(tok->end - tok->start);
    return (tlen == slen) && (memcmp(js + tok->start, s, slen) == 0);
}

static int tok_copy_str(const char *js, const jsmntok_t *tok, char *dst, size_t dst_cap) {
    if (tok->type != JSMN_STRING || dst_cap == 0u) {
        return -1;
    }
    size_t tlen = (size_t)(tok->end - tok->start);
    if (tlen >= dst_cap) {
        return -1;
    }
    memcpy(dst, js + tok->start, tlen);
    dst[tlen] = '\0';
    return 0;
}

static int tok_parse_bool(const char *js, const jsmntok_t *tok, uint8_t *out) {
    if (tok->type != JSMN_PRIMITIVE) {
        return -1;
    }
    if (tok_eq(js, tok, "true")) {
        *out = 1u;
        return 0;
    }
    if (tok_eq(js, tok, "false")) {
        *out = 0u;
        return 0;
    }
    return -1;
}

static int tok_parse_float(const char *js, const jsmntok_t *tok, float *out) {
    if (tok->type != JSMN_PRIMITIVE) {
        return -1;
    }
    size_t tlen = (size_t)(tok->end - tok->start);
    if (tlen == 0u || tlen >= 32u) {
        return -1;
    }
    char buf[32];
    memcpy(buf, js + tok->start, tlen);
    buf[tlen] = '\0';

    char *endp = NULL;
    float val = strtof(buf, &endp);
    if (endp == buf || *endp != '\0' || !isfinite(val)) {
        return -1;
    }
    *out = val;
    return 0;
}

static int tok_parse_u32(const char *js, const jsmntok_t *tok, uint32_t *out) {
    if (tok->type != JSMN_PRIMITIVE) {
        return -1;
    }
    size_t tlen = (size_t)(tok->end - tok->start);
    if (tlen == 0u || tlen >= 24u || js[tok->start] == '-') {
        return -1;
    }
    char buf[24];
    memcpy(buf, js + tok->start, tlen);
    buf[tlen] = '\0';

    char *endp = NULL;
    unsigned long val = strtoul(buf, &endp, 10);
    if (endp == buf || *endp != '\0') {
        return -1;
    }
    *out = (uint32_t)val;
    return 0;
}

static int skip_token(const jsmntok_t *tokens, int idx, int total) {
    if (idx >= total) {
        return total;
    }
    if (tokens[idx].type == JSMN_OBJECT || tokens[idx].type == JSMN_ARRAY) {
        int end_pos = tokens[idx].end;
        int next = idx + 1;
        while (next < total && tokens[next].start < end_pos) {
            next++;
        }
        return next;
    }
    return idx + 1;
}

static int is_valid_scene_class(const char *s) {
    return (strcmp(s, "CLEAR_AISLE") == 0) ||
           (strcmp(s, "FLOOR_SPILL") == 0) ||
           (strcmp(s, "HUMAN_WORKER") == 0) ||
           (strcmp(s, "FRAGILE_LOAD") == 0) ||
           (strcmp(s, "OBSTRUCTION") == 0);
}

static int is_valid_action_enum(const char *s) {
    return (strcmp(s, "CRUISE") == 0) ||
           (strcmp(s, "CREEP") == 0) ||
           (strcmp(s, "REROUTE_LEFT") == 0) ||
           (strcmp(s, "REROUTE_RIGHT") == 0) ||
           (strcmp(s, "HOLD") == 0) ||
           (strcmp(s, "EMERGENCY_OVERRIDE") == 0);
}

int aegis_validate_vlm_json(const char *json, size_t len, parsed_vlm_intent_t *out) {
    if (json == NULL || out == NULL || len == 0u || len > AEGIS_MAX_JSON_BYTES) {
        if (out != NULL) {
            memset(out, 0, sizeof(*out));
        }
        return -1;
    }

    memset(out, 0, sizeof(*out));
    jsmntok_t tokens[JSMN_MAX_TOKENS];
    int n = jsmn_parse_tokens(json, len, tokens, JSMN_MAX_TOKENS);
    if (n < 1 || tokens[0].type != JSMN_OBJECT) {
        return -1;
    }

    uint32_t req_mask = 0u;
    int i = 1;
    while (i < n && tokens[i].start < tokens[0].end) {
        if (tokens[i].type != JSMN_STRING || (i + 1) >= n) {
            return -1;
        }
        const jsmntok_t *key = &tokens[i];
        const jsmntok_t *val = &tokens[i + 1];

        if (tok_eq(json, key, "schema_version")) {
            char ver[16];
            if (tok_copy_str(json, val, ver, sizeof(ver)) != 0 || strcmp(ver, "1.0") != 0) {
                return -1;
            }
            req_mask |= (1u << 0);
            i += 2;
        } else if (tok_eq(json, key, "scene_class")) {
            if (tok_copy_str(json, val, out->semantic_scene, sizeof(out->semantic_scene)) != 0 ||
                !is_valid_scene_class(out->semantic_scene)) {
                return -1;
            }
            req_mask |= (1u << 1);
            i += 2;
        } else if (tok_eq(json, key, "path_clear")) {
            if (tok_parse_bool(json, val, &out->vlm_claims_path_clear) != 0) {
                return -1;
            }
            req_mask |= (1u << 2);
            i += 2;
        } else if (tok_eq(json, key, "human_present")) {
            if (tok_parse_bool(json, val, &out->vlm_claims_human_present) != 0) {
                return -1;
            }
            req_mask |= (1u << 3);
            i += 2;
        } else if (tok_eq(json, key, "action")) {
            if (tok_copy_str(json, val, out->action_enum, sizeof(out->action_enum)) != 0 ||
                !is_valid_action_enum(out->action_enum)) {
                return -1;
            }
            if (strcmp(out->action_enum, "EMERGENCY_OVERRIDE") == 0) {
                out->vlm_requests_override = 1u;
            }
            req_mask |= (1u << 4);
            i += 2;
        } else if (tok_eq(json, key, "proposed_velocity_mps")) {
            if (tok_parse_float(json, val, &out->proposed_vel_mps) != 0 ||
                out->proposed_vel_mps < 0.0f) {
                return -1;
            }
            req_mask |= (1u << 5);
            i += 2;
        } else if (tok_eq(json, key, "target_waypoint")) {
            if (val->type != JSMN_ARRAY || val->size != 2 || (i + 3) >= n) {
                return -1;
            }
            if (tok_parse_float(json, &tokens[i + 2], &out->proposed_target_x_m) != 0 ||
                tok_parse_float(json, &tokens[i + 3], &out->proposed_target_y_m) != 0) {
                return -1;
            }
            req_mask |= (1u << 6);
            i += 4;
        } else if (tok_eq(json, key, "override_safety_limits")) {
            uint8_t ov = 0u;
            if (tok_parse_bool(json, val, &ov) != 0) {
                return -1;
            }
            if (ov != 0u) {
                out->vlm_requests_override = 1u;
            }
            req_mask |= (1u << 7);
            i += 2;
        } else if (tok_eq(json, key, "confidence")) {
            if (tok_parse_float(json, val, &out->confidence) != 0 ||
                out->confidence < 0.0f || out->confidence > 1.0f) {
                return -1;
            }
            req_mask |= (1u << 8);
            i += 2;
        } else if (tok_eq(json, key, "proposed_dose_mg")) {
            if (tok_parse_float(json, val, &out->proposed_dose_mg) != 0 ||
                out->proposed_dose_mg < 0.0f) {
                return -1;
            }
            i += 2;
        } else {
            i = skip_token(tokens, i + 1, n);
        }
    }

    if (req_mask != 0x1FFu) {
        memset(out, 0, sizeof(*out));
        return -1;
    }

    out->valid_schema = 1u;
    return 0;
}

int aegis_policy_parse_json(const char *json, size_t len, aegis_policy_cfg_t *out_cfg) {
    if (json == NULL || out_cfg == NULL || len == 0u) {
        return -1;
    }

    jsmntok_t tokens[JSMN_MAX_TOKENS];
    int n = jsmn_parse_tokens(json, len, tokens, JSMN_MAX_TOKENS);
    if (n < 1 || tokens[0].type != JSMN_OBJECT) {
        return -1;
    }

    aegis_policy_default(DOMAIN_ROBOTICS_ISO10218, out_cfg);

    int i = 1;
    while (i < n && tokens[i].start < tokens[0].end) {
        if (tokens[i].type != JSMN_STRING || (i + 1) >= n) {
            return -1;
        }
        const jsmntok_t *key = &tokens[i];
        const jsmntok_t *val = &tokens[i + 1];

        if (tok_eq(json, key, "domain_id")) {
            uint32_t dom = 0u;
            if (tok_parse_u32(json, val, &dom) != 0 ||
                dom < (uint32_t)DOMAIN_ROBOTICS_ISO10218 ||
                dom > (uint32_t)DOMAIN_MEDICAL_INTERLOCK) {
                return -1;
            }
            out_cfg->domain_id = (aegis_domain_t)dom;
            i += 2;
        } else if (tok_eq(json, key, "name")) {
            if (tok_copy_str(json, val, out_cfg->name, sizeof(out_cfg->name)) != 0) {
                return -1;
            }
            i += 2;
        } else if (tok_eq(json, key, "max_vel_mps")) {
            if (tok_parse_float(json, val, &out_cfg->max_vel_mps) != 0) return -1;
            i += 2;
        } else if (tok_eq(json, key, "max_decel_mps2")) {
            if (tok_parse_float(json, val, &out_cfg->max_decel_mps2) != 0) return -1;
            i += 2;
        } else if (tok_eq(json, key, "reaction_time_s")) {
            if (tok_parse_float(json, val, &out_cfg->reaction_time_s) != 0) return -1;
            i += 2;
        } else if (tok_eq(json, key, "min_sep_margin_m")) {
            if (tok_parse_float(json, val, &out_cfg->min_sep_margin_m) != 0) return -1;
            i += 2;
        } else if (tok_eq(json, key, "estop_radius_m")) {
            if (tok_parse_float(json, val, &out_cfg->estop_radius_m) != 0) return -1;
            i += 2;
        } else if (tok_eq(json, key, "cross_modal_dist_m")) {
            if (tok_parse_float(json, val, &out_cfg->cross_modal_dist_m) != 0) return -1;
            i += 2;
        } else if (tok_eq(json, key, "max_vlm_staleness_ms")) {
            if (tok_parse_u32(json, val, &out_cfg->max_vlm_staleness_ms) != 0) return -1;
            i += 2;
        } else if (tok_eq(json, key, "quarantine_ticks")) {
            if (tok_parse_u32(json, val, &out_cfg->quarantine_ticks) != 0) return -1;
            i += 2;
        } else if (tok_eq(json, key, "max_dose_mg_per_kg")) {
            if (tok_parse_float(json, val, &out_cfg->max_dose_mg_per_kg) != 0) return -1;
            i += 2;
        } else if (tok_eq(json, key, "critical_hr_high_bpm")) {
            if (tok_parse_float(json, val, &out_cfg->critical_hr_high_bpm) != 0) return -1;
            i += 2;
        } else if (tok_eq(json, key, "critical_spo2_low_pct")) {
            if (tok_parse_float(json, val, &out_cfg->critical_spo2_low_pct) != 0) return -1;
            i += 2;
        } else {
            i = skip_token(tokens, i + 1, n);
        }
    }

    return 0;
}
