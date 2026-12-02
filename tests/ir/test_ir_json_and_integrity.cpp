/**
 * @file test_ir_json_and_integrity.cpp
 * @brief Tests for strict canonical ir-json ingestion, schema version enforcement, and VerifyIrIntegrityPass.
 */

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "fsm/diagnostic/diagnostic_engine.hpp"
#include "fsm/frontend/common/parser_factory.hpp"
#include "fsm/frontend/ir_json/ir_json_parser.hpp"
#include "fsm/ir/fsm_ir.hpp"
#include "fsm/ir/fsm_ir_deserializer.hpp"
#include "fsm/ir/fsm_ir_serializer.hpp"
#include "fsm/middleend/pass_manager.hpp"
#include "fsm/middleend/passes/verify_ir_integrity_pass.hpp"

namespace {

using namespace fsm::ir;
using namespace fsm::frontend;
using namespace fsm::diagnostic;
using namespace fsm::middleend;
using namespace fsm::middleend::passes;

bool has_error_code(const DiagnosticEngine& diag, std::string_view code) {
    for (const auto& d : diag.get_diagnostics()) {
        if (d.code == code) {
            return true;
        }
    }
    return false;
}

/**
 * @brief Verify lossless byte-identical round-trip via emit-ir -> IrJsonParser -> emit-ir and ParserFactory dispatch.
 * @scenario Serialize a canonical FsmIr with ports, variables, hierarchy, and guards, re-ingest via IrJsonParser, and
 *           re-serialize.
 * @expected Output JSON contains ir_schema_version "1.0" and re-serialization is byte-identical.
 */
TEST(IrJsonAndIntegrityTest, LosslessCanonicalRoundtripAndFactoryDispatch) {
    auto p_by_fmt = ParserFactory::create_by_format("ir-json");
    ASSERT_NE(p_by_fmt, nullptr);
    EXPECT_EQ(p_by_fmt->format_name(), "ir-json");
    EXPECT_EQ(p_by_fmt->kind(), FrontendKind::Formal);

    auto p_by_ext = ParserFactory::create_by_extension("subsystem/controller.ir.json");
    ASSERT_NE(p_by_ext, nullptr);
    EXPECT_EQ(p_by_ext->format_name(), "ir-json");

    FsmIr ir;
    ir.name = "TelemetryController";
    ir.package = "aero::telemetry";
    ir.initial_state = "Idle";
    ir.attributes["z_key"] = "last";
    ir.attributes["a_key"] = "first";
    ir.add_port(PortDefinition("temp_c", "float", PortDirection::In));
    ir.add_port(PortDefinition("heater_on", "bool", PortDirection::Out));
    ir.add_variable(VariableDefinition("retries", DataType::uint32(), "0"));
    ir.add_state("Idle");
    ir.add_state("Heating");
    ir.add_event("Tick");
    ir.add_guard("too_cold", "", "temp_c < 15.0", "temp_c < 15.0");
    ir.transitions.emplace_back("Idle", "Heating", "Tick", "too_cold");
    ir.transitions.emplace_back("Heating", "Idle", "Tick");
    ir.canonicalize();

    const std::string json1 = FsmIrSerializer::serialize_json(ir);
    EXPECT_NE(json1.find("\"ir_schema_version\": \"1.0\""), std::string::npos);

    FsmIr parsed;
    DiagnosticEngine diag;
    IrJsonParser parser;
    ASSERT_TRUE(parser.parse(json1, parsed, diag)) << diag.render_to_string();
    parsed.canonicalize();

    const std::string json2 = FsmIrSerializer::serialize_json(parsed);
    EXPECT_EQ(json1, json2);

    // Must pass VerifyIrIntegrityPass cleanly
    VerifyIrIntegrityPass integrity_pass;
    DiagnosticEngine int_diag;
    EXPECT_TRUE(integrity_pass.run(parsed, int_diag)) << int_diag.render_to_string();
    EXPECT_FALSE(int_diag.has_errors());
}

/**
 * @brief Verify strict ir-json ingestion rejects missing/wrong ir_schema_version and unknown/XState root fields.
 * @scenario Feed XState JSON, missing version, wrong version, and unknown root keys into IrJsonParser.
 * @expected IrJsonParser fails closed with E_IR_SCHEMA_VERSION or E_IR_UNKNOWN_FIELD.
 */
TEST(IrJsonAndIntegrityTest, StrictIrJson_RejectsInvalidSchemaAndUnknownFields) {
    IrJsonParser parser;

    // 1. Missing ir_schema_version (e.g. XState JSON)
    {
        FsmIr out;
        DiagnosticEngine diag;
        const std::string xstate = R"({"id": "M", "initial": "A", "context": {"x": 0}, "states": {"A": {}}})";
        EXPECT_FALSE(parser.parse(xstate, out, diag));
        EXPECT_TRUE(has_error_code(diag, "E_IR_SCHEMA_VERSION"));
    }

    // 2. Unsupported ir_schema_version
    {
        FsmIr out;
        DiagnosticEngine diag;
        const std::string bad_ver = R"({"ir_schema_version": "99.0", "name": "M", "states": {}})";
        EXPECT_FALSE(parser.parse(bad_ver, out, diag));
        EXPECT_TRUE(has_error_code(diag, "E_IR_SCHEMA_VERSION"));
    }

    // 3. Unknown root field (e.g. XState "context" or typo)
    {
        FsmIr out;
        DiagnosticEngine diag;
        const std::string unknown_key =
            R"({"ir_schema_version": "1.0", "name": "M", "bogus_field": 123, "states": {}})";
        EXPECT_FALSE(parser.parse(unknown_key, out, diag));
        EXPECT_TRUE(has_error_code(diag, "E_IR_UNKNOWN_FIELD"));
    }
}

/**
 * @brief Verify VerifyIrIntegrityPass detects all structural and datapath invariant violations.
 * @scenario Run VerifyIrIntegrityPass on IRs with empty name, duplicate IDs, cyclic hierarchy, dangling transitions,
 *           and illegal writes to read-only InPorts.
 * @expected Each violation emits the exact expected diagnostic code (E_IR_ROOT, E_IR_DUP_ID, E_IR_HIERARCHY,
 *           E_IR_DANGLING_REF, E_IR_TYPE_MISMATCH).
 */
TEST(IrJsonAndIntegrityTest, VerifyIrIntegrityPass_DetectsAllViolationClasses) {
    VerifyIrIntegrityPass pass;

    // 1. E_IR_ROOT: empty name & missing initial state
    {
        FsmIr ir;
        ir.name = "";
        ir.initial_state = "MissingStart";
        ir.add_state("Idle");
        DiagnosticEngine diag;
        EXPECT_FALSE(pass.run(ir, diag));
        EXPECT_TRUE(has_error_code(diag, "E_IR_ROOT"));
    }

    // 2. E_IR_DUP_ID: duplicate port & duplicate state FQN
    {
        FsmIr ir;
        ir.name = "DupTest";
        ir.initial_state = "S1";
        StateNode s1("S1");
        StateNode s2("S1");
        ir.states.push_back(s1);
        ir.states.push_back(s2);
        ir.ports.emplace_back("p_in", "int", PortDirection::In);
        ir.ports.emplace_back("p_in", "int", PortDirection::In);
        DiagnosticEngine diag;
        EXPECT_FALSE(pass.run(ir, diag));
        EXPECT_TRUE(has_error_code(diag, "E_IR_DUP_ID"));
    }

    // 3. E_IR_HIERARCHY: cyclic parent_state (A -> B -> A)
    {
        FsmIr ir;
        ir.name = "CycleTest";
        ir.initial_state = "A";
        StateNode a("A", "", "B");
        StateNode b("B", "", "A");
        ir.states.push_back(a);
        ir.states.push_back(b);
        DiagnosticEngine diag;
        EXPECT_FALSE(pass.run(ir, diag));
        EXPECT_TRUE(has_error_code(diag, "E_IR_HIERARCHY"));
    }

    // 4. E_IR_DANGLING_REF: transition targeting non-existent state
    {
        FsmIr ir;
        ir.name = "DanglingTest";
        ir.initial_state = "Idle";
        ir.add_state("Idle");
        ir.transitions.emplace_back("Idle", "GhostState", "EvGo");
        DiagnosticEngine diag;
        EXPECT_FALSE(pass.run(ir, diag));
        EXPECT_TRUE(has_error_code(diag, "E_IR_DANGLING_REF"));
    }

    // 5. E_IR_TYPE_MISMATCH: action writing to read-only InPort
    {
        FsmIr ir;
        ir.name = "WriteInPortTest";
        ir.initial_state = "Idle";
        ir.add_state("Idle");
        ir.add_state("Active");
        ir.add_port(PortDefinition("sensor_v", "float", PortDirection::In));
        TransitionEdge tr("Idle", "Active", "EvGo");
        ActionSignature act("bad_write");
        act.assignments.push_back(ActionAssignment{LValueTarget{"sensor_v", LValueScope::OutPort}, "5.0"});
        tr.transition_action = act;
        ir.transitions.push_back(tr);
        DiagnosticEngine diag;
        EXPECT_FALSE(pass.run(ir, diag));
        EXPECT_TRUE(has_error_code(diag, "E_IR_TYPE_MISMATCH"));
    }
}

/**
 * @brief Verify schemas/fsm_ir.schema.json exists and is registered in PassRegistry.
 */
TEST(IrJsonAndIntegrityTest, SchemaFileAndPassRegistryPresence) {
    auto pass = PassManager::create_pass_by_name("verify-ir-integrity");
    ASSERT_NE(pass, nullptr);
    EXPECT_EQ(pass->name(), "verify-ir-integrity");

    const std::filesystem::path schema_path =
        std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "schemas" / "fsm_ir.schema.json";
    ASSERT_TRUE(std::filesystem::exists(schema_path)) << "Missing schema at " << schema_path;
    std::ifstream ifs(schema_path);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    EXPECT_NE(ss.str().find("\"ir_schema_version\""), std::string::npos);
}

/**
 * @brief Verify FsmIrDeserializer preserves entry_actions and deferred_events in array-form `states`,
 *        and resolves XState v5 `#MachineId.Parent.Child` absolute targets and `reenter: false` local transitions.
 */
TEST(IrJsonAndIntegrityTest, JsonDeserializer_ArrayStatesAndXStateV5Targets) {
    const std::string arr_json = R"({
        "ir_schema_version": "1.0",
        "name": "ArrStates",
        "initial_state": "Busy",
        "states": [
            {
                "name": "Busy",
                "entry_actions": [{"name": "on_busy"}],
                "deferred_events": ["Work"]
            },
            {"name": "Done"}
        ],
        "transitions": [{"source": "Busy", "target": "Done", "event": "Finish"}]
    })";
    FsmIr ir;
    std::string err;
    ASSERT_TRUE(FsmIrDeserializer::deserialize_json(arr_json, ir, err)) << err;
    const auto* busy = ir.find_state("Busy");
    ASSERT_NE(busy, nullptr);
    ASSERT_EQ(busy->entry_actions.size(), 1U);
    EXPECT_EQ(busy->entry_actions[0].name, "on_busy");
    EXPECT_EQ(busy->deferred_events, (std::vector<std::string>{"Work"}));

    const std::string xstate_json = R"({
        "id": "Traffic",
        "initial": "Active",
        "states": {
            "Active": {
                "initial": "Green",
                "on": {
                    "Reset": {"target": "#Traffic.Active.Green", "reenter": false}
                },
                "states": {
                    "Green": {},
                    "Yellow": {}
                }
            }
        }
    })";
    FsmIr xs_ir;
    ASSERT_TRUE(FsmIrDeserializer::deserialize_json(xstate_json, xs_ir, err)) << err;
    ASSERT_EQ(xs_ir.transitions.size(), 1U);
    EXPECT_EQ(xs_ir.transitions[0].target, "Green");
    EXPECT_EQ(xs_ir.transitions[0].kind, TransitionEdgeKind::Local);
}

/**
 * @brief Regression (BUG-59): FsmIrDeserializer rehydrates XState v5 top-level `meta.ports` and
 * `meta.actions` so EFSM port directions and action assignments survive XState roundtrips.
 */
TEST(FsmIrJsonTest, XStateTopLevelMeta_RehydratesPortsAndActionAssignments) {
    const std::string xs_json = R"({
        "id": "ThermalCtrl",
        "initial": "Off",
        "context": { "trips": 0, "temp": 0, "fan_on": false },
        "states": {
            "Off": {
                "on": {
                    "EvSample": { "target": "Cooling", "guard": "temp > 70", "actions": "bump_trips" }
                }
            },
            "Cooling": {}
        },
        "meta": {
            "ports": [
                { "name": "temp", "direction": "in", "type": "int32", "default": "0" },
                { "name": "fan_on", "direction": "out", "type": "bool", "default": "false" }
            ],
            "actions": {
                "bump_trips": ["trips = trips + 1", "fan_on = true"]
            }
        }
    })";

    FsmIr ir;
    std::string err;
    ASSERT_TRUE(FsmIrDeserializer::deserialize_json(xs_json, ir, err)) << err;
    ASSERT_NE(ir.find_port("temp"), nullptr);
    EXPECT_TRUE(ir.find_port("temp")->is_in());
    ASSERT_NE(ir.find_port("fan_on"), nullptr);
    EXPECT_TRUE(ir.find_port("fan_on")->is_out());
    EXPECT_EQ(ir.find_variable("temp"), nullptr);
    EXPECT_NE(ir.find_variable("trips"), nullptr);

    ASSERT_EQ(ir.transitions.size(), 1U);
    ASSERT_TRUE(ir.transitions[0].transition_action.has_value());
    ASSERT_EQ(ir.transitions[0].transition_action->assignments.size(), 2U);
    EXPECT_EQ(ir.transitions[0].transition_action->assignments[0].target.name, "trips");
    EXPECT_EQ(ir.transitions[0].transition_action->assignments[1].target.scope, LValueScope::OutPort);
}

/**
 * @brief Regression (BUG-119): FsmIrSerializer and FsmIrDeserializer preserve StateNode::orthogonal_components
 * across IR JSON roundtrips so formal verification remains sound after fsm-opt serialization.
 */
TEST(IrJsonAndIntegrityTest, OrthogonalComponents_PreservedAcrossIrJsonRoundtrip) {
    FsmIr orig;
    orig.name = "OrthoJsonRt";
    orig.initial_state = "Working_R1A_R2A";
    StateNode prod("Working_R1A_R2A");
    prod.orthogonal_components = {"R1A", "R1", "R2A", "R2"};
    orig.add_state(std::move(prod));

    const std::string json = FsmIrSerializer::serialize_json(orig);
    EXPECT_NE(json.find("\"orthogonal_components\""), std::string::npos);

    FsmIr parsed;
    std::string err;
    ASSERT_TRUE(FsmIrDeserializer::deserialize_json(json, parsed, err)) << err;
    const StateNode* p = parsed.find_state("Working_R1A_R2A");
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(p->orthogonal_components, (std::vector<std::string>{"R1A", "R1", "R2A", "R2"}));
}

}  // namespace
