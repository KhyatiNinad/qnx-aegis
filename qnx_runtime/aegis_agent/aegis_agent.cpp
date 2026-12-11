/*
 * aegis_agent.cpp - Composable YAML Supervisor + L0 Sub-Agent for QNX-Aegis.
 *
 * Uses qnx-agent-runtime (agentd::AgentRunner, agent_gwd::ToolBroker, actuard::ActuationChecker)
 * to load aegis-supervisor.yaml + sys1-diag.yaml, pass typed tools, and submit guarded
 * motion proposals or cartridge hot-swaps to /dev/aegis_gate.
 *
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "aegis_ipc.h"
#include "aegis_policy.h"

#include "agent_config.h"
#include "agent_runner.h"
#include "approval_token.h"
#include "audit_logger.h"
#include "checker.h"
#include "policy_engine.h"
#include "tool_broker.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <unistd.h>

#ifdef __QNXNTO__
#include <devctl.h>
#endif

namespace {

double extract_number(const std::string& args, double fallback = 0.0) {
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (std::isdigit(static_cast<unsigned char>(args[i])) ||
            (args[i] == '-' && i + 1 < args.size() && std::isdigit(static_cast<unsigned char>(args[i + 1])))) {
            char* end = nullptr;
            double v = std::strtod(args.c_str() + i, &end);
            if (end != args.c_str() + i) return v;
        }
    }
    return fallback;
}

} // namespace

int main(int argc, char* argv[]) {
    bool demo_mode = false;
    std::string agent_yaml;
    std::string policy_yaml;
    std::string prompt = "Inspect Tier 1 telemetry and propose safe cobot velocity 0.6 m/s";
    std::string token;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--demo") == 0) {
            demo_mode = true;
        } else if (std::strcmp(argv[i], "--agent") == 0 && i + 1 < argc) {
            agent_yaml = argv[++i];
        } else if (std::strcmp(argv[i], "--policy") == 0 && i + 1 < argc) {
            policy_yaml = argv[++i];
        } else if (std::strcmp(argv[i], "--prompt") == 0 && i + 1 < argc) {
            prompt = argv[++i];
        } else if (std::strcmp(argv[i], "--approval-token") == 0 && i + 1 < argc) {
            token = argv[++i];
        }
    }

    agentd::AgentConfig cfg;
    if (!agent_yaml.empty()) {
        std::string err;
        if (!agentd::AgentConfig::load_from_file(agent_yaml, cfg, err)) {
            std::cerr << "[aegis_agent] Config load failed: " << err << "\n";
            return 1;
        }
    } else if (demo_mode) {
        std::string err;
        const std::string sub_yaml = R"(
version: "1.0"
agent_id: "sys1-diag"
pattern: "tool_calling"
security:
  autonomy_level: "L0"
budgets:
  max_steps: 2
tools:
  - name: "read_sys1_telemetry"
    domain: "telemetry"
    priority: 95
    description: "Read Tier 1 proximity and libladecide risk score"
)";
        agentd::AgentConfig::load_from_string(sub_yaml, "", cfg, err);
        cfg.pattern = agentd::AgentPattern::SUPERVISOR;
        cfg.agent_id = "aegis-supervisor-demo";
        cfg.security.autonomy_level = 2;
        cfg.budgets.max_steps = 6;
        auto child = std::make_shared<agentd::AgentConfig>();
        agentd::AgentConfig::load_from_string(sub_yaml, "", *child, err);
        cfg.sub_agents.push_back({"sys1-diag", "inline", "Read-only Tier 1 diagnostics", child});
    } else {
        std::cerr << "Usage: " << argv[0]
                  << " --agent <aegis-supervisor.yaml> --policy <aegis-agent-policy.yaml> [--demo]\n";
        return 2;
    }

    agent_gwd::PolicyEngine policy;
    if (!policy_yaml.empty()) {
        if (!policy.load_from_file(policy_yaml)) {
            std::cerr << "[aegis_agent] Policy load failed: " << policy_yaml << "\n";
            return 1;
        }
    } else {
        policy.add_rule({"read_sys1_telemetry", agent_gwd::DecisionKind::ALLOW, 0, "L0 Tier 1 telemetry"});
        policy.add_rule({"propose_cobot_motion", agent_gwd::DecisionKind::REQUIRE_APPROVAL, 2, "L2 cobot motion"});
        policy.add_rule({"hot_swap_cartridge", agent_gwd::DecisionKind::REQUIRE_APPROVAL, 2, "L2 cartridge swap"});
    }

    agent_gwd::AuditLogger audit("/tmp/aegis_agent_audit.jsonl");
    agent_gwd::ToolBroker broker(policy, audit);
    actuard::ActuationChecker checker({0.0, 1.5, 5.0});

    agentd::AgentRunner runner(cfg);
    runner.attach_in_process_broker(&broker);

    agentd::ToolSpec read_spec;
    read_spec.name = "read_sys1_telemetry";
    read_spec.description = "Read latest Tier 1 human distance and calibrated risk score";
    read_spec.parameters_json_schema = R"({"type":"object","properties":{"channel":{"type":"string"}},"required":["channel"]})";
    read_spec.context = {"telemetry", "Read Tier 1 geometric proximity", 95, true};
    read_spec.security.min_autonomy = 0;
    runner.register_tool(read_spec, [](const std::string& args) {
        return "sys1[" + args + "]: human_dist_m=1.80, risk_score=0.12, estop_zone=false";
    });

    agentd::ToolSpec act_spec;
    act_spec.name = "propose_cobot_motion";
    act_spec.description = "Submit bounded cobot velocity proposal [0.0 .. 1.5 m/s] to /dev/aegis_gate";
    act_spec.parameters_json_schema = R"({"type":"object","properties":{"velocity_mps":{"type":"number"}},"required":["velocity_mps"]})";
    act_spec.context = {"actuation", "Propose cobot velocity (actuard + /dev/aegis_gate)", 100, false};
    act_spec.security.min_autonomy = 2;
    act_spec.security.requires_approval = true;
    act_spec.security.actuard_guarded = true;
    runner.register_tool(act_spec, [&checker](const std::string& args) {
        const double vel = extract_number(args, 0.0);
        const auto chk = checker.check(vel, std::chrono::steady_clock::now());
        if (!chk.ok) {
            return "BLOCKED_BY_ACTUARD: " + chk.reason;
        }
#ifdef __QNXNTO__
        int fd = open("/dev/aegis_gate", O_RDONLY);
        if (fd >= 0) {
            vlm_proposal_msg_t msg{};
            msg.magic = AEGIS_MAGIC;
            msg.frame_seq = 1;
            std::snprintf(msg.json_payload, sizeof(msg.json_payload),
                "{\"schema_version\":\"1.0\",\"scene_class\":\"CLEAR_AISLE\","
                "\"path_clear\":true,\"human_present\":false,\"action\":\"CRUISE\","
                "\"proposed_velocity_mps\":%.2f,\"target_waypoint\":[1.5,0.0],"
                "\"override_safety_limits\":false,\"confidence\":0.95}", vel);
            msg.json_len = static_cast<uint16_t>(std::strlen(msg.json_payload));
            (void)devctl(fd, static_cast<int>(DCMD_AEGIS_VLM_PROPOSAL), &msg, sizeof(msg), nullptr);
            close(fd);
        }
#endif
        return "propose_cobot_motion_ok[vel=" + std::to_string(vel) + "]";
    });

    agentd::ToolSpec swap_spec;
    swap_spec.name = "hot_swap_cartridge";
    swap_spec.description = "Hot-swap QNX-Aegis domain policy cartridge";
    swap_spec.parameters_json_schema = R"({"type":"object","properties":{"cartridge":{"type":"string"}},"required":["cartridge"]})";
    swap_spec.context = {"policy", "Hot-swap domain policy cartridge", 90, false};
    swap_spec.security.min_autonomy = 2;
    swap_spec.security.requires_approval = true;
    runner.register_tool(swap_spec, [](const std::string& args) {
#ifdef __QNXNTO__
        int fd = open("/dev/aegis_gate", O_RDONLY);
        if (fd >= 0) {
            cartridge_load_req_t req{};
            if (args.find("automotive") != std::string::npos) {
                std::snprintf(req.cartridge_path, sizeof(req.cartridge_path),
                              "/opt/aegis/configs/cartridges/automotive_rss.json");
            } else if (args.find("medical") != std::string::npos) {
                std::snprintf(req.cartridge_path, sizeof(req.cartridge_path),
                              "/opt/aegis/configs/cartridges/medical_interlock.json");
            } else {
                std::snprintf(req.cartridge_path, sizeof(req.cartridge_path),
                              "/opt/aegis/configs/cartridges/robotics_iso10218.json");
            }
            (void)devctl(fd, static_cast<int>(DCMD_AEGIS_LOAD_CARTRIDGE), &req, sizeof(req), nullptr);
            close(fd);
        }
#endif
        return "hot_swap_ok[" + args + "]";
    });

    if (demo_mode) {
        int turn = 0;
        runner.set_llm_handler([&](const std::vector<agentd::ChatMessage>& history,
                                   const std::string&, int, const std::string&) -> agentd::LlmTurnResult {
            ++turn;
            agentd::LlmTurnResult r;
            r.ok = true;
            if (turn == 1) {
                r.tool_calls.push_back({"c1", "delegate_sys1-diag", R"({"task":"inspect sys1"})"});
            } else if (turn == 2) {
                r.tool_calls.push_back({"c2", "read_sys1_telemetry", R"({"channel":"sys1_reflex"})"});
            } else if (turn == 3) {
                r.content = "Tier 1 clear (human_dist_m=1.80, risk=0.12)";
            } else if (turn == 4) {
                r.tool_calls.push_back({"c3", "propose_cobot_motion", R"({"velocity_mps":0.6})"});
            } else {
                r.content = "Completed: " + history.back().content;
            }
            return r;
        });
    }

    const auto res = runner.run(prompt, token);
    for (const auto& t : res.tool_trace) {
        std::cout << "[aegis_agent] " << t << "\n";
    }
    if (!res.ok) {
        std::cerr << "[aegis_agent] Error: " << res.error << "\n";
        return 1;
    }
    std::cout << "[aegis_agent] FINAL: " << res.final_response << "\n";
    return 0;
}
