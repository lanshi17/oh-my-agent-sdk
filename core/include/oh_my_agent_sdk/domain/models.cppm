// Domain wire models and strict validation mirrored from the Python SDK.
module;

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

export module oh_my_agent_sdk.domain.models;

import cppan.wire;
import cppan.json;
import oh_my_agent_sdk.domain.errors;

export namespace oh_my_agent_sdk::domain {

using JsonScalar = cppan::Json;
using JsonValue = cppan::Json;
using JsonObject = cppan::Json;

using cppan::PortError;
using cppan::Result;

/// Options applied before a restored session resumes execution.
struct ResumeSessionOptions {
  std::optional<std::string> permission_mode;
};

/// One runtime notification with its JSON object payload.
struct Notification {
  std::string method;
  JsonObject payload;
};

/// One runtime-to-client JSON-RPC request.
struct IncomingRequest {
  JsonValue id;
  std::string method;
  JsonObject payload;
};

/// Runtime identity reported during initialization.
struct ServerInfo {
  std::optional<std::string> name;
  std::optional<std::string> version;

  [[nodiscard]] static Result<ServerInfo> from_json(const JsonValue& value);
  [[nodiscard]] JsonValue to_json() const;
};

/// Decoded initialize response.
struct InitializeResponse {
  std::optional<ServerInfo> server_info;

  [[nodiscard]] static Result<InitializeResponse> from_json(const JsonValue& value);
  [[nodiscard]] JsonValue to_json() const;
};

/// Successful handler result, optionally linked to a Session event.
struct CommandSuccessResult {
  std::optional<std::string> text;
  std::optional<std::int64_t> source_event_seq;

  [[nodiscard]] static Result<CommandSuccessResult> from_json(const JsonValue& value);
  [[nodiscard]] JsonValue to_json() const;
};

/// A command handler's reported failure.
struct CommandErrorResult {
  std::string text;

  [[nodiscard]] static Result<CommandErrorResult> from_json(const JsonValue& value);
  [[nodiscard]] JsonValue to_json() const;
};

using CommandResult = std::variant<CommandSuccessResult, CommandErrorResult>;

[[nodiscard]] Result<CommandResult> command_result_from_json(const JsonValue& value);
[[nodiscard]] JsonValue command_result_to_json(const CommandResult& result);

/// Settled command result and the id pairing its command/run and command/done events.
struct CommandExecution {
  std::string command_id;
  CommandResult result;

  [[nodiscard]] static Result<CommandExecution> from_json(const JsonValue& value);
  [[nodiscard]] JsonValue to_json() const;
};

/// One-operation approval decision; allowed-once is the only grant.
enum class ApprovalOutcome {
  AllowedOnce,
  Rejected,
  Cancelled,
};

/// Server-to-client approval/request payload after explicit handshake opt-in.
struct ApprovalRequestParams {
  std::string session_id;
  std::string tool_name;
  std::optional<std::string> call_id;
  std::optional<std::string> reason;

  [[nodiscard]] static Result<ApprovalRequestParams> from_json(const JsonValue& value);
  [[nodiscard]] JsonValue to_json() const;
};

/// One-operation decision; allowed-once is the only grant.
struct ApprovalRequestResult {
  ApprovalOutcome outcome;

  [[nodiscard]] static Result<ApprovalRequestResult> from_json(const JsonValue& value);
  [[nodiscard]] JsonValue to_json() const;
};

/// Runtime question batch; questions retain their options, detail and presentation intent.
struct UserQuestionRequest {
  std::string request_id;
  std::string session_id;
  std::vector<JsonObject> questions;

  [[nodiscard]] static Result<UserQuestionRequest> from_json(const JsonValue& value);
  [[nodiscard]] JsonValue to_json() const;
};

/// Answer to one original question id, using selected labels or custom text.
struct UserQuestionAnswerItem {
  std::string id;
  std::vector<std::string> selected;
  std::optional<std::string> custom;

  [[nodiscard]] static Result<UserQuestionAnswerItem> from_json(const JsonValue& value);
  [[nodiscard]] JsonValue to_json() const;
};

/// One answer per original question; an empty batch is not an implicit approval.
struct UserQuestionAnswer {
  std::vector<UserQuestionAnswerItem> answers;

  [[nodiscard]] static Result<UserQuestionAnswer> from_json(const JsonValue& value);
  [[nodiscard]] JsonValue to_json() const;
};

}  // namespace oh_my_agent_sdk::domain
