// Domain-layer behavior tests for the C++ mirror.
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cppan/json.hpp"
#include "oh_my_agent_sdk/domain/errors.hpp"
#include "oh_my_agent_sdk/domain/models.hpp"
#include "oh_my_agent_sdk/domain/runs.hpp"

namespace {

using cppan::Json;
using oh_my_agent_sdk::domain::ApprovalOutcome;
using oh_my_agent_sdk::domain::ApprovalRequestParams;
using oh_my_agent_sdk::domain::ApprovalRequestResult;
using oh_my_agent_sdk::domain::CommandErrorResult;
using oh_my_agent_sdk::domain::CommandExecution;
using oh_my_agent_sdk::domain::CommandResult;
using oh_my_agent_sdk::domain::CommandSuccessResult;
using oh_my_agent_sdk::domain::HarnessError;
using oh_my_agent_sdk::domain::InitializeResponse;
using oh_my_agent_sdk::domain::JsonObject;
using oh_my_agent_sdk::domain::Notification;
using oh_my_agent_sdk::domain::PortError;
using oh_my_agent_sdk::domain::ReceiptKind;
using oh_my_agent_sdk::domain::RunActivity;
using oh_my_agent_sdk::domain::RunResult;
using oh_my_agent_sdk::domain::ServerInfo;
using oh_my_agent_sdk::domain::SdkProtocolError;
using oh_my_agent_sdk::domain::TransportClosedError;
using oh_my_agent_sdk::domain::UserQuestionAnswer;
using oh_my_agent_sdk::domain::UserQuestionAnswerItem;
using oh_my_agent_sdk::domain::UserQuestionRequest;
using oh_my_agent_sdk::domain::JsonRpcError;
using oh_my_agent_sdk::domain::ValidationError;

int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
  }
}

template <typename T>
void expect_error(const oh_my_agent_sdk::domain::Result<T>& result,
                  std::string_view type, std::string_view message) {
  expect(!result.has_value(), message);
  if (!result.has_value()) {
    expect(result.error().type == type,
           std::string(message) + " (type was " + result.error().type + ")");
  }
}

Json parse(std::string_view text) { return cppan::parse(text); }

Notification notification(std::string_view method, std::string_view payload) {
  return Notification{std::string(method), parse(payload)};
}

void test_errors() {
  try {
    throw SdkProtocolError("protocol failure");
  } catch (const HarnessError& error) {
    expect(std::string(error.what()) == "protocol failure", "SdkProtocolError message");
  }
  try {
    throw TransportClosedError("closed");
  } catch (const HarnessError&) {
    expect(true, "TransportClosedError derives from HarnessError");
  }
  try {
    throw ValidationError("invalid");
  } catch (const HarnessError&) {
    expect(true, "ValidationError derives from HarnessError");
  }
  JsonRpcError rpc(std::nullopt, "failure", parse(R"({"detail":1})"));
  expect(!rpc.code().has_value(), "JsonRpcError null code");
  expect(rpc.message() == "failure", "JsonRpcError message");
  expect(rpc.data() == parse(R"({"detail":1})"), "JsonRpcError data");
  JsonRpcError coded(-32602, "bad params");
  expect(coded.code() == -32602, "JsonRpcError integer code");
}

void test_wire_models() {
  auto server = ServerInfo::from_json(parse(R"({"name":"dsh","version":"1.2"})"));
  expect(server.has_value(), "ServerInfo parses");
  if (server) {
    expect(server->name == "dsh" && server->version == "1.2", "ServerInfo fields");
    expect(server->to_json() == parse(R"({"name":"dsh","version":"1.2"})"),
           "ServerInfo round trip");
  }
  auto initialize = InitializeResponse::from_json(parse(R"({})"));
  expect(initialize.has_value() && !initialize->server_info.has_value(),
         "InitializeResponse missing serverInfo");
  auto bad_initialize = InitializeResponse::from_json(parse(R"({"serverInfo":[]})"));
  expect_error(bad_initialize, "ValidationError",
               "InitializeResponse rejects non-object serverInfo");

  auto success = CommandExecution::from_json(
      parse(R"({"commandId":"command-1","result":{"kind":"success","text":"Compacted.","sourceEventSeq":0}})"));
  expect(success.has_value(), "CommandExecution success parses");
  if (success) {
    expect(success->command_id == "command-1", "CommandExecution commandId");
    const auto* value = std::get_if<CommandSuccessResult>(&success->result);
    expect(value != nullptr && value->text == "Compacted." &&
               value->source_event_seq == 0,
           "CommandSuccessResult fields");
    expect(success->to_json() ==
               parse(R"({"commandId":"command-1","result":{"kind":"success","text":"Compacted.","sourceEventSeq":0}})"),
           "CommandExecution success round trip");
  }
  auto max_seq = CommandSuccessResult::from_json(
      parse(R"({"kind":"success","sourceEventSeq":9007199254740991})"));
  expect(max_seq.has_value() && max_seq->source_event_seq == 9007199254740991LL,
         "sourceEventSeq max safe integer");
  auto error_result = CommandExecution::from_json(
      parse(R"({"commandId":"c","result":{"kind":"error","text":"  busy\t"}})"));
  expect(error_result.has_value(), "CommandExecution error parses");
  if (error_result) {
    const auto* value = std::get_if<CommandErrorResult>(&error_result->result);
    expect(value != nullptr && value->text == "  busy\t", "CommandErrorResult preserves text");
  }

  const std::vector<std::string> invalid_executions = {
      R"({})",
      R"({"commandId":"command-1"})",
      R"({"commandId":"","result":{"kind":"success"}})",
      R"({"commandId":"command-1","result":{"kind":"unknown"}})",
      R"({"commandId":"command-1","result":{"kind":"error"}})",
      R"({"commandId":"command-1","result":{"kind":"error","text":""}})",
      R"({"commandId":"command-1","result":{"kind":"error","text":" \t\n"}})",
      R"({"commandId":"command-1","result":{"kind":"error","text":"　"}})",
      R"({"commandId":"command-1","result":{"kind":"success","text":null}})",
      R"({"commandId":"command-1","result":{"kind":"success","sourceEventSeq":null}})",
      R"({"commandId":"command-1","result":{"kind":"success","sourceEventSeq":"4"}})",
      R"({"commandId":"command-1","result":{"kind":"success","sourceEventSeq":true}})",
      R"({"commandId":"command-1","result":{"kind":"success","sourceEventSeq":-1}})",
      R"({"commandId":"command-1","result":{"kind":"success","sourceEventSeq":9007199254740992}})",
  };
  for (const std::string& execution : invalid_executions) {
    expect_error(CommandExecution::from_json(parse(execution)), "ValidationError",
                 "rejects malformed execution: " + execution);
  }

  auto approval = ApprovalRequestParams::from_json(
      parse(R"({"sessionId":"s","toolName":"bash"})"));
  expect(approval.has_value() && approval->session_id == "s" &&
             approval->tool_name == "bash" && !approval->call_id.has_value(),
         "ApprovalRequestParams optional fields");
  auto approval_outcome = ApprovalRequestResult::from_json(
      parse(R"({"outcome":"allowed-once"})"));
  expect(approval_outcome.has_value() &&
             approval_outcome->outcome == ApprovalOutcome::AllowedOnce,
         "ApprovalRequestResult outcome");
  auto bad_outcome = ApprovalRequestResult::from_json(parse(R"({"outcome":"always"})"));
  expect_error(bad_outcome, "ValidationError", "ApprovalRequestResult rejects unknown outcome");

  auto request = UserQuestionRequest::from_json(parse(
      R"({"requestId":"r","sessionId":"s","questions":[{"id":"q1","options":["a","b"]}]})"));
  expect(request.has_value() && request->questions.size() == 1,
         "UserQuestionRequest parses");
  expect_error(UserQuestionRequest::from_json(
                   parse(R"({"requestId":"","sessionId":"s","questions":[{}]})")),
               "ValidationError", "UserQuestionRequest rejects empty requestId");
  expect_error(UserQuestionRequest::from_json(
                   parse(R"({"requestId":"r","sessionId":"s","questions":[]})")),
               "ValidationError", "UserQuestionRequest rejects empty questions");
  expect_error(UserQuestionRequest::from_json(
                   parse(R"({"requestId":"r","sessionId":"s","questions":["x"]})")),
               "ValidationError", "UserQuestionRequest rejects non-object question");

  auto answer = UserQuestionAnswer::from_json(parse(
      R"({"answers":[{"id":"q1","selected":["a"],"custom":"extra"},{"id":"q2","selected":[]}]})"));
  expect(answer.has_value() && answer->answers.size() == 2 &&
             answer->answers[0].custom == "extra" &&
             !answer->answers[1].custom.has_value(),
         "UserQuestionAnswer parses");
  if (answer) {
    expect(answer->to_json() ==
               parse(R"({"answers":[{"id":"q1","selected":["a"],"custom":"extra"},{"id":"q2","selected":[]}]})"),
           "UserQuestionAnswer round trip");
  }
  auto empty_answer = UserQuestionAnswer::from_json(parse(R"({"answers":[]})"));
  expect(empty_answer.has_value() && empty_answer->answers.empty(),
         "UserQuestionAnswer accepts empty batch");
}

void test_projection_helpers() {
  auto events = parse(R"([
    {"type":"assistant/message","data":{"message":{"content":[
      {"type":"text","text":"hello"},{"type":"tool_use","id":"1"},{"type":"text","text":" world"}
    ]}}},
    {"type":"turn/end","data":{"reason":{"kind":"stop"}}}
  ])");
  auto response = oh_my_agent_sdk::domain::final_response(
      std::span<const JsonObject>(events.as_array()));
  expect(response.has_value() && *response == "hello world", "final_response projection");
  auto reason = oh_my_agent_sdk::domain::finish_reason(
      std::span<const JsonObject>(events.as_array()));
  expect(reason.has_value() && *reason == std::optional<std::string>{"stop"},
         "finish_reason projection");

  auto malformed = parse(R"([{"type":"turn/end","data":{}}])");
  expect_error(oh_my_agent_sdk::domain::finish_reason(
                   std::span<const JsonObject>(malformed.as_array())),
               "SdkProtocolError", "finish_reason rejects malformed reason");
}

void test_prompt_activity() {
  RunActivity activity("session-1", ReceiptKind::Prompt, "input-1");
  expect(!activity.record(notification("session.status", R"({"status":"idle"})")),
         "prompt ignores notifications before receipt");
  expect(!activity.record(notification(
             "session.event",
             R"({"sessionId":"session-1","event":{"type":"agent/inbox/spliced","data":{"inserted":[{"id":"other"}]}}})")),
         "prompt ignores inbox receipt with another id");
  expect(!activity.received(), "prompt not received before matching receipt");
  expect(!activity.record(notification(
             "session.query.completed",
             R"({"sessionId":"session-1","finalResponse":"x","finishReason":"stop"})")),
         "query.completed is always ignored");

  expect(activity.record(notification(
             "session.event",
             R"({"sessionId":"session-1","event":{"type":"agent/inbox/spliced","data":{"inserted":[{"id":"input-1"}]}}})")),
         "prompt accepts matching inbox receipt");
  expect(activity.received(), "prompt received after receipt");
  expect(activity.events().size() == 1 &&
             activity.notifications().size() == 1,
         "receipt is recorded as notification and event");

  bool saw_current_notification = false;
  bool saw_current_event = false;
  auto callback = [&](const Notification& noticed) {
    saw_current_notification = noticed.method == "session.event";
    saw_current_event = activity.events().size() == 2;
  };
  expect(activity.record(
             notification(
                 "session.event",
                 R"({"sessionId":"session-1","event":{"type":"assistant/message","data":{"message":{"content":[{"type":"text","text":"answer"}]}}}})"),
             callback),
         "prompt records assistant message");
  expect(saw_current_notification, "callback sees notification");
  expect(!saw_current_event, "callback runs before event append");
  expect(activity.record(notification(
             "session.event",
             R"({"sessionId":"session-1","event":{"type":"turn/end","data":{"reason":{"kind":"completed"}}}})")),
         "prompt records turn end");

  auto result = activity.result();
  expect(result.has_value(), "prompt result succeeds");
  if (result) {
    expect(result->session_id == "session-1", "prompt result session id");
    expect(result->final_response == "answer", "prompt result final response");
    expect(result->finish_reason == std::optional<std::string>{"completed"},
           "prompt result finish reason");
    expect(result->events.size() == 3 && result->notifications.size() == 3,
           "prompt result carries events and notifications");
  }
}

void test_command_activity() {
  RunActivity activity("session-2", ReceiptKind::Command, "command-1");
  expect(!activity.record(notification(
             "session.event",
             R"({"sessionId":"session-2","event":{"type":"command/run","data":{"commandId":"other"}}})")),
         "command rejects run with another id");
  expect(activity.record(notification(
             "session.event",
             R"({"sessionId":"session-2","event":{"type":"command/run","data":{"commandId":"command-1"}}})")),
         "command accepts matching run event");
  expect(activity.received() && !activity.command_done(),
         "command received without completion");

  auto completed = parse(R"({"finalResponse":"done","finishReason":null})");
  expect_error(activity.result(&completed), "SdkProtocolError",
               "command completion requires lifecycle done event");

  expect(activity.record(notification(
             "session.event",
             R"({"sessionId":"session-2","event":{"type":"command/done","data":{"commandId":"wrong"}}})")),
         "command records done event with another id");
  expect(!activity.command_done(), "wrong done id does not complete command");
  expect(activity.record(notification(
             "session.event",
             R"({"sessionId":"session-2","event":{"type":"command/done","data":{"commandId":"command-1"}}})")),
         "command records matching done");
  expect(activity.command_done(), "command_done set by matching done");

  // A late notification with a different session does not add its event.
  expect(activity.record(notification(
             "session.event",
             R"({"sessionId":"other","event":{"type":"command/done","data":{"commandId":"command-1"}}})")),
         "command records later notifications even from another session");
  expect(activity.events().size() == 3,
         "other-session event is not appended");
  expect(activity.notifications().size() == 4,
         "notifications still include other-session event");

  auto result = activity.result(&completed);
  expect(result.has_value(), "command completed result succeeds");
  if (result) {
    expect(result->final_response == "done", "command completed finalResponse");
    expect(!result->finish_reason.has_value(),
           "command completed finishReason null becomes nullopt");
  }

  auto missing_final = parse(R"({"finishReason":"completed"})");
  expect_error(activity.result(&missing_final), "KeyError",
               "completed result requires finalResponse");
  auto non_string_final =
      parse(R"({"finalResponse":1,"finishReason":"completed"})");
  expect_error(activity.result(&non_string_final), "TypeError",
               "completed finalResponse must be a string");
}

}  // namespace

int main() {
  test_errors();
  test_wire_models();
  test_projection_helpers();
  test_prompt_activity();
  test_command_activity();
  if (failures != 0) {
    std::cerr << failures << " test(s) failed\n";
    return 1;
  }
  std::cout << "all domain tests passed\n";
  return 0;
}
