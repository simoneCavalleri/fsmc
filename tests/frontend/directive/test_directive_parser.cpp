/**
 * @file test_directive_parser.cpp
 * @brief Unit tests for front-end directive parser (@fsm:state, @fsm:defer, @fsm:signal, @fsm:port, @fsm:enum,
 * @fsm:struct).
 */

#include <gtest/gtest.h>

#include "fsm/frontend/directive/directive_parser.hpp"
#include "fsm/frontend/directive/guard_parser.hpp"

using namespace fsm::frontend::directive;
using namespace fsm::frontend;
using namespace fsm::ir;

namespace {

/**
 * @brief Verify '@fsm:state' directive parsing for traceability requirements and history metadata.
 * @scenario Parse line "' @fsm:state history=deep satisfies=[\"REQ-1\", \"SAFETY-04\"] do_activity=\"sensor_worker\"".
 * @expected State kind is set to DeepHistory, traceability requirements vector is populated, and do_activity is set.
 */
TEST(DirectiveParser, StateDirective_ParsesTraceabilityAndActivities) {
    std::string line = "' @fsm:state history=deep satisfies=[\"REQ-1\", \"SAFETY-04\"] do_activity=\"sensor_worker\"";
    EXPECT_TRUE(DirectiveParser::is_directive(line));

    std::string body = DirectiveParser::extract_directive_body(line);
    EXPECT_NE(body.find("state"), std::string::npos);

    StateNode state;
    DirectiveParser::parse_state_directive(body, state);

    EXPECT_EQ(state.kind, StateKind::DeepHistory);
    ASSERT_TRUE(state.do_activity.has_value());
    EXPECT_EQ(*state.do_activity, "sensor_worker");
    ASSERT_EQ(state.traceability_reqs.size(), 2u);
    EXPECT_EQ(state.traceability_reqs[0], "REQ-1");
    EXPECT_EQ(state.traceability_reqs[1], "SAFETY-04");
}

/**
 * @brief Verify '@fsm:defer [...]' directive parsing for deferred events.
 * @scenario Parse line "%% @fsm:defer [EvSensorReady, EvAck, EvTimeout]".
 * @expected All 3 event identifiers are parsed into the state's deferred_events list.
 */
TEST(DirectiveParser, DeferDirective_ExtractsDeferredEventList) {
    std::string line = "%% @fsm:defer [EvSensorReady, EvAck, EvTimeout]";
    EXPECT_TRUE(DirectiveParser::is_directive(line));

    std::string body = DirectiveParser::extract_directive_body(line);
    StateNode state;
    DirectiveParser::parse_defer_directive(body, state);

    ASSERT_EQ(state.deferred_events.size(), 3u);
    EXPECT_EQ(state.deferred_events[0], "EvSensorReady");
    EXPECT_EQ(state.deferred_events[1], "EvAck");
    EXPECT_EQ(state.deferred_events[2], "EvTimeout");
}

/**
 * @brief Verify '@fsm:signal' directive parsing with payload attributes and validation expressions.
 * @scenario Directive declaring EvPacketRecv with uint32_t len, pointer ptr, and validation constraint.
 * @expected SignalDefinition object created with attributes, types, and validator strings.
 */
TEST(DirectiveParser, SignalDirective_ExtractsPayloadAttributesAndValidators) {
    std::string line =
        "' @fsm:signal EvPacketRecv{uint32_t len, const uint8_t* ptr} validator=\"len > 0 && ptr != nullptr\"";
    EXPECT_TRUE(DirectiveParser::is_directive(line));

    std::string body = DirectiveParser::extract_directive_body(line);
    auto sig = DirectiveParser::parse_signal_directive(body);
    ASSERT_TRUE(sig.has_value());

    EXPECT_EQ(sig->name, "EvPacketRecv");
    ASSERT_EQ(sig->attributes.size(), 2u);
    EXPECT_EQ(sig->attributes[0].name, "len");
    EXPECT_EQ(sig->attributes[0].type, "uint32_t");
    EXPECT_EQ(sig->attributes[1].name, "ptr");
    EXPECT_EQ(sig->attributes[1].type, "const uint8_t*");
    ASSERT_EQ(sig->validators.size(), 1u);
    EXPECT_EQ(sig->validators[0], "len > 0 && ptr != nullptr");
}

/**
 * @brief Verify '@fsm:trans' directive parsing for custom transition IDs, guard ASTs, and actions.
 * @scenario Parse directive specifying id="tr_001", guard_ast="ctx.is_valid(payload)",
 * action_sig="ctx.on_data(payload)".
 * @expected TransitionEdge metadata is populated with explicit ID, guard AST, and action signature.
 */
TEST(DirectiveParser, TransitionDirective_PopulatesGuardAstAndActionSignatures) {
    std::string line =
        "%% @fsm:trans id=\"tr_001\" guard_ast=\"ctx.is_valid(payload)\" action_sig=\"ctx.on_data(payload)\"";
    EXPECT_TRUE(DirectiveParser::is_directive(line));

    std::string body = DirectiveParser::extract_directive_body(line);
    TransitionEdge trans;
    DirectiveParser::parse_trans_directive(body, trans);

    EXPECT_EQ(trans.id, "tr_001");
    ASSERT_TRUE(trans.guard_ast.has_value());
    EXPECT_EQ(trans.guard_ast->to_string(), "ctx.is_valid(payload)");
    ASSERT_TRUE(trans.transition_action.has_value());
    EXPECT_EQ(trans.transition_action->name, "ctx.on_data(payload)");
}

/**
 * @brief Verify '@fsm:port' directive parsing with direction, numeric bounds, and constraint expression.
 * @scenario Directive declaring InPort 'sensor_val' bounded in [0.0, 100.0] with unit [degC] and description.
 * @expected PortDefinition object populated with direction In, numerical bounds, physical units, and description.
 */
TEST(DirectiveParser, PortDirective_ExtractsDirectionBoundsAndUnits) {
    std::string line =
        "' @fsm:port name=sensor_val type=float dir=in min=0.0 max=100.0 constraint=\"self >= 0.0 and self <= 100.0\" "
        "unit=\"[degC]\" desc=\"Primary sensor\"";
    EXPECT_TRUE(DirectiveParser::is_directive(line));

    std::string body = DirectiveParser::extract_directive_body(line);
    auto port = DirectiveParser::parse_port_directive(body);
    ASSERT_TRUE(port.has_value());

    EXPECT_EQ(port->name, "sensor_val");
    EXPECT_EQ(port->type, "float");
    EXPECT_TRUE(port->is_in());
    EXPECT_FALSE(port->is_out());
    EXPECT_DOUBLE_EQ(port->min_value.value_or(0.0), 0.0);
    EXPECT_DOUBLE_EQ(port->max_value.value_or(0.0), 100.0);
    EXPECT_EQ(port->constraint, "self >= 0.0 and self <= 100.0");
    ASSERT_TRUE(port->physical_unit.has_value());
    EXPECT_EQ(*port->physical_unit, "[degC]");
    EXPECT_EQ(port->description, "Primary sensor");
}

/**
 * @brief Verify '@fsm:enum' directive parsing and roundtrip serialization.
 * @scenario Enum directive with underlying type uint8_t and literals Standby=0, Armed=1, Active=2.
 * @expected EnumDefinition correctly parsed and serializes back to equivalent directive string.
 */
TEST(DirectiveParser, EnumDirective_RoundtripsSerializationFidelity) {
    std::string line =
        "' @fsm:enum name=OperatingMode type=uint8_t literals=[Standby=0, Armed=1, Active=2] desc=\"Operating modes\"";
    EXPECT_TRUE(DirectiveParser::is_directive(line));

    std::string body = DirectiveParser::extract_directive_body(line);
    auto en = DirectiveParser::parse_enum_directive(body);
    ASSERT_TRUE(en.has_value());

    EXPECT_EQ(en->name, "OperatingMode");
    EXPECT_EQ(en->underlying_type, "uint8_t");
    EXPECT_EQ(en->description, "Operating modes");
    ASSERT_EQ(en->literals.size(), 3u);
    EXPECT_EQ(en->literals[0].name, "Standby");
    EXPECT_EQ(en->literals[0].value, 0);
    EXPECT_EQ(en->literals[1].name, "Armed");
    EXPECT_EQ(en->literals[1].value, 1);
    EXPECT_EQ(en->literals[2].name, "Active");
    EXPECT_EQ(en->literals[2].value, 2);

    std::string formatted = DirectiveParser::format_enum_directive(*en);
    auto en2 = DirectiveParser::parse_enum_directive(formatted);
    ASSERT_TRUE(en2.has_value());
    EXPECT_EQ(*en, *en2);
}

/**
 * @brief Verify '@fsm:struct' directive parsing and roundtrip serialization.
 * @scenario Struct directive declaring Waypoint datatype with fields lat:float=0.0, lon:float=0.0, alt:int32=100.
 * @expected StructDefinition correctly parsed and serializes back to identical directive format.
 */
TEST(DirectiveParser, StructDirective_RoundtripsFieldDefinitionsFidelity) {
    std::string line =
        "// @fsm:struct name=Waypoint is_datatype=true fields=[lat:float=0.0, lon:float=0.0, alt:int32=100] "
        "desc=\"Waypoint record\"";
    EXPECT_TRUE(DirectiveParser::is_directive(line));

    std::string body = DirectiveParser::extract_directive_body(line);
    auto st = DirectiveParser::parse_struct_directive(body);
    ASSERT_TRUE(st.has_value());

    EXPECT_EQ(st->name, "Waypoint");
    EXPECT_TRUE(st->is_datatype);
    EXPECT_EQ(st->description, "Waypoint record");
    ASSERT_EQ(st->fields.size(), 3u);
    EXPECT_EQ(st->fields[0].name, "lat");
    EXPECT_EQ(st->fields[0].type, "float");
    EXPECT_EQ(st->fields[0].default_value, "0.0");
    EXPECT_EQ(st->fields[1].name, "lon");
    EXPECT_EQ(st->fields[1].type, "float");
    EXPECT_EQ(st->fields[1].default_value, "0.0");
    EXPECT_EQ(st->fields[2].name, "alt");
    EXPECT_EQ(st->fields[2].type, "int32");
    EXPECT_EQ(st->fields[2].default_value, "100");

    std::string formatted = DirectiveParser::format_struct_directive(*st);
    auto st2 = DirectiveParser::parse_struct_directive(formatted);
    ASSERT_TRUE(st2.has_value());
    EXPECT_EQ(*st, *st2);
}

/**
 * @brief Verify GuardExpressionParser extracts atomic relational guard expressions and builds valid C++ expressions.
 */
TEST(GuardParser, RelationalExpressions_TokenizedAndForwarded) {
    auto res = GuardExpressionParser::parse("(canBusHealthy and faultCount < 3)");
    ASSERT_EQ(res.atomic_guard_details.size(), 2u);
    EXPECT_EQ(res.atomic_guard_details[0].name, "canBusHealthy");
    EXPECT_EQ(res.atomic_guard_details[0].expression, "canBusHealthy");
    EXPECT_EQ(res.atomic_guard_details[1].name, "faultCount_lt_3");
    EXPECT_EQ(res.atomic_guard_details[1].expression, "faultCount < 3");
    EXPECT_EQ(res.canonical_expression, "canBusHealthy && faultCount_lt_3");
    ASSERT_TRUE(res.ast.has_value());
    EXPECT_EQ(res.ast->op, GuardOp::And);
    ASSERT_EQ(res.ast->children.size(), 2u);
    EXPECT_EQ(res.ast->children[0].expression, "canBusHealthy");
    EXPECT_EQ(res.ast->children[1].expression, "faultCount_lt_3");

    auto res2 = GuardExpressionParser::parse("(keyInserted and batteryLevel > 11.5)");
    ASSERT_EQ(res2.atomic_guard_details.size(), 2u);
    EXPECT_EQ(res2.atomic_guard_details[0].name, "keyInserted");
    EXPECT_EQ(res2.atomic_guard_details[1].name, "batteryLevel_gt_11_5");
    EXPECT_EQ(res2.atomic_guard_details[1].expression, "batteryLevel > 11.5");
}

/**
 * @brief Regression: `@fsm:var` for non-primitive custom types (struct/enum) without `init=` leaves
 * `initial_value` empty rather than defaulting to `"0"`.
 * @scenario Parse `@fsm:var name=tel type=Telemetry`.
 * @expected `var->initial_value` is empty.
 */
TEST(DirectiveParser, VariableDirective_NonPrimitiveWithoutInitClearsDefaultZero) {
    auto var = DirectiveParser::parse_variable_directive("var name=tel type=Telemetry");
    ASSERT_TRUE(var.has_value());
    EXPECT_EQ(var->name, "tel");
    EXPECT_EQ(var->type, "Telemetry");
    EXPECT_TRUE(var->initial_value.empty());
}

/**
 * @brief Regression: `GuardExpressionParser` does not split on `&&`, `||`, or parentheses inside quoted
 * string literals.
 * @scenario Parse `msg == "a && b" && ready`.
 * @expected Two atomic guards: `msg == "a && b"` and `ready`.
 */
TEST(GuardParser, QuotedStringWithLogicalOperators_NotSplit) {
    auto res = GuardExpressionParser::parse(R"(msg == "a && b" && ready)");
    ASSERT_EQ(res.atomic_guard_details.size(), 2u);
    EXPECT_EQ(res.atomic_guard_details[0].expression, R"(msg == "a && b")");
    EXPECT_EQ(res.atomic_guard_details[1].expression, "ready");
}

/**
 * @brief Regression: `@fsm:var` for `type=string` preserves quotes when `init=` is provided and
 * clears the default `"0"` when `init=` is omitted.
 * @scenario Parse `@fsm:var name=msg type=string init="a/b"` and `@fsm:var name=empty type=string`.
 * @expected `msg` has `initial_value == "\"a/b\""`; `empty` has empty `initial_value`.
 */
TEST(DirectiveParser, VariableDirective_StringInitPreservesQuotesAndOmitsDefaultZero) {
    auto with_init = DirectiveParser::parse_variable_directive(R"(var name=msg type=string init="a/b")");
    ASSERT_TRUE(with_init.has_value());
    EXPECT_EQ(with_init->name, "msg");
    EXPECT_EQ(with_init->initial_value, R"("a/b")");

    auto no_init = DirectiveParser::parse_variable_directive("var name=empty type=string");
    ASSERT_TRUE(no_init.has_value());
    EXPECT_EQ(no_init->name, "empty");
    EXPECT_TRUE(no_init->initial_value.empty());
}

/**
 * @brief Verify '@fsm:external_type' and '@fsm:service' directives parse into language-agnostic ExternalTypeRef and
 * ServiceMethodSignature IR nodes.
 */
TEST(DirectiveParser, ExternalTypeAndServiceDirectives_ParseCleanly) {
    const std::string ext_line =
        "// @fsm:external_type name=Vec3 module=\"math/vec3.hpp\" symbol=\"math.Vec3\" kind=struct desc=\"3D vector\"";
    ASSERT_TRUE(DirectiveParser::is_directive(ext_line));
    auto ext_td = DirectiveParser::parse_external_type_directive(DirectiveParser::extract_directive_body(ext_line));
    ASSERT_TRUE(ext_td.has_value());
    EXPECT_EQ(ext_td->name, "Vec3");
    EXPECT_EQ(ext_td->kind, TypeKind::Struct);
    ASSERT_TRUE(ext_td->is_external());
    EXPECT_EQ(ext_td->external_ref->module, "math/vec3.hpp");
    EXPECT_EQ(ext_td->external_ref->symbol, "math.Vec3");
    EXPECT_EQ(ext_td->description, "3D vector");

    const std::string svc_sig_line =
        "// @fsm:service compute_pwm(err: int32_t, kp: float) -> int32_t pure=true noexcept=true desc=\"PID step\"";
    ASSERT_TRUE(DirectiveParser::is_directive(svc_sig_line));
    auto svc = DirectiveParser::parse_service_directive(DirectiveParser::extract_directive_body(svc_sig_line));
    ASSERT_TRUE(svc.has_value());
    EXPECT_EQ(svc->name, "compute_pwm");
    EXPECT_EQ(svc->return_type.to_canonical_string(), "int32");
    EXPECT_TRUE(svc->is_pure);
    EXPECT_TRUE(svc->is_noexcept);
    EXPECT_EQ(svc->description, "PID step");
    ASSERT_EQ(svc->parameters.size(), 2u);
    EXPECT_EQ(svc->parameters[0].name, "err");
    EXPECT_EQ(svc->parameters[0].type.to_canonical_string(), "int32");
    EXPECT_EQ(svc->parameters[1].name, "kp");
    EXPECT_EQ(svc->parameters[1].type.to_canonical_string(), "float32");

    const std::string svc_kv_line = "// @fsm:service name=log_fault params=[code:uint32_t] return=void pure=false";
    auto svc2 = DirectiveParser::parse_service_directive(DirectiveParser::extract_directive_body(svc_kv_line));
    ASSERT_TRUE(svc2.has_value());
    EXPECT_EQ(svc2->name, "log_fault");
    EXPECT_TRUE(svc2->is_void_return());
    EXPECT_FALSE(svc2->is_pure);
    ASSERT_EQ(svc2->parameters.size(), 1u);
    EXPECT_EQ(svc2->parameters[0].name, "code");
    EXPECT_EQ(svc2->parameters[0].type.to_canonical_string(), "uint32");
}

/**
 * @brief Regression (BUG-54): `@fsm:property` supports `Name : Formula` and unquoted formulas containing
 * relational operators (`<=`, `>=`, `!=`, `==`) without truncating on the first `=` character.
 */
TEST(DirectiveParser, PropertyDirective_ColonAndRelationalOperatorsParsedIntact) {
    auto p1 = DirectiveParser::parse_property_directive("property SafeX : G (x <= 10)");
    ASSERT_TRUE(p1.has_value());
    EXPECT_EQ(p1->name, "SafeX");
    EXPECT_EQ(p1->raw_formula, "G (x <= 10)");

    auto p2 = DirectiveParser::parse_property_directive("property NoErr : G (state != ErrState)");
    ASSERT_TRUE(p2.has_value());
    EXPECT_EQ(p2->name, "NoErr");
    EXPECT_EQ(p2->raw_formula, "G (state != ErrState)");

    auto p3 = DirectiveParser::parse_property_directive("property NeverBad = G !(state == Bad)");
    ASSERT_TRUE(p3.has_value());
    EXPECT_EQ(p3->name, "NeverBad");
    EXPECT_EQ(p3->raw_formula, "G !(state == Bad)");
}

/**
 * @brief Regression (BUG-113): Colon syntax `@fsm:var x : int32_t = 42` preserves both the declared type
 * and the non-zero initial value instead of defaulting to uint32_t = 0.
 */
TEST(DirectiveParserTest, VariableDirective_ColonSyntaxPreservesTypeAndInitializer) {
    auto v1 = DirectiveParser::parse_variable_directive("var x : int32_t = 42");
    ASSERT_TRUE(v1.has_value());
    EXPECT_EQ(v1->name, "x");
    EXPECT_EQ(v1->type, DataType::int32());
    EXPECT_EQ(v1->initial_value, "42");

    auto v2 = DirectiveParser::parse_variable_directive("var offset : int32_t = -5");
    ASSERT_TRUE(v2.has_value());
    EXPECT_EQ(v2->name, "offset");
    EXPECT_EQ(v2->type, DataType::int32());
    EXPECT_EQ(v2->initial_value, "-5");
}

/**
 * @brief Regression (BUG-128): `@fsm:port` supports natural colon syntax (`out committed : int32_t`) and
 * positional C-style syntax (`out int32_t order_val`) without misparsing the direction keyword as the port name.
 */
TEST(DirectiveParserTest, PortDirective_ColonAndPositionalSyntaxPreserveDirectionNameAndType) {
    auto p1 = DirectiveParser::parse_port_directive("port out committed : int32_t");
    ASSERT_TRUE(p1.has_value());
    EXPECT_EQ(p1->name, "committed");
    EXPECT_EQ(p1->direction, PortDirection::Out);
    EXPECT_EQ(p1->type, DataType::int32());

    auto p2 = DirectiveParser::parse_port_directive("port out int32_t order_val");
    ASSERT_TRUE(p2.has_value());
    EXPECT_EQ(p2->name, "order_val");
    EXPECT_EQ(p2->direction, PortDirection::Out);
    EXPECT_EQ(p2->type, DataType::int32());

    auto p3 = DirectiveParser::parse_port_directive("port in temp : float min=-40 max=125");
    ASSERT_TRUE(p3.has_value());
    EXPECT_EQ(p3->name, "temp");
    EXPECT_EQ(p3->direction, PortDirection::In);
    EXPECT_EQ(p3->type, DataType::float32());
    ASSERT_TRUE(p3->min_value.has_value());
    EXPECT_DOUBLE_EQ(*p3->min_value, -40.0);
}

/**
 * @brief Regression (BUG-134): `@fsm:enum` and `@fsm:struct` support brace syntax `{ ... }`, and
 * `@fsm:port` separates `= <default>` from the type in colon and positional syntax.
 */
TEST(DirectiveParserTest, BraceSyntaxEnumStructAndPortDefaultValue) {
    auto en = DirectiveParser::parse_enum_directive("enum Mode { IdleMode = 0, ActiveMode = 1 }");
    ASSERT_TRUE(en.has_value());
    EXPECT_EQ(en->name, "Mode");
    ASSERT_EQ(en->literals.size(), 2U);
    EXPECT_EQ(en->literals[0].name, "IdleMode");
    EXPECT_EQ(en->literals[0].value, 0);
    EXPECT_EQ(en->literals[1].name, "ActiveMode");
    EXPECT_EQ(en->literals[1].value, 1);

    auto st = DirectiveParser::parse_struct_directive("struct Vec2 { int32_t x = 0; int32_t y = 5; }");
    ASSERT_TRUE(st.has_value());
    EXPECT_EQ(st->name, "Vec2");
    ASSERT_EQ(st->fields.size(), 2U);
    EXPECT_EQ(st->fields[0].name, "x");
    EXPECT_EQ(st->fields[0].type, DataType::int32());
    EXPECT_EQ(st->fields[0].default_value, "0");
    EXPECT_EQ(st->fields[1].name, "y");
    EXPECT_EQ(st->fields[1].default_value, "5");

    auto pt = DirectiveParser::parse_port_directive("port inout bus_val : int32_t = 7");
    ASSERT_TRUE(pt.has_value());
    EXPECT_EQ(pt->name, "bus_val");
    EXPECT_EQ(pt->direction, PortDirection::InOut);
    EXPECT_EQ(pt->type, DataType::int32());
    EXPECT_EQ(pt->default_value, "7");
}

}  // namespace
