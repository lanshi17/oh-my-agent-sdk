// Strict JSON validation for the domain wire models.
module;

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

module oh_my_agent_sdk.domain.models;

import cppan.json;
import cppan.wire;
import oh_my_agent_sdk.domain.errors;

namespace oh_my_agent_sdk::domain {
namespace {

using cppan::Json;

constexpr std::int64_t kMaxSafeInteger = 9007199254740991LL;

[[noreturn]] void invalid(const std::string& message) {
  throw ValidationError(message);
}

template <typename T, typename Validate>
[[nodiscard]] Result<T> validating(Validate&& validate) {
  try {
    return validate();
  } catch (const ValidationError& error) {
    return cppan::unexpected(PortError{"ValidationError", error.what()});
  }
}

template <typename T>
[[nodiscard]] T value_of(Result<T> result) {
  if (!result.has_value()) throw ValidationError(result.error().message);
  return std::move(*result);
}

[[nodiscard]] const Json& require_object(const Json& value,
                                         const char* context) {
  if (!value.is_object()) invalid(std::string(context) + " requires a JSON object");
  return value;
}

[[nodiscard]] std::string required_string(const Json& object, std::string_view field,
                                          const char* context) {
  const Json* value = object.find(field);
  if (value == nullptr) {
    invalid(std::string(context) + " requires " + std::string(field));
  }
  if (!value->is_string()) {
    invalid(std::string(context) + " requires a string " + std::string(field));
  }
  return value->as_string();
}

[[nodiscard]] std::optional<std::string> optional_string(const Json& object,
                                                         std::string_view field,
                                                         const char* context) {
  const Json* value = object.find(field);
  if (value == nullptr || value->is_null()) return std::nullopt;
  if (!value->is_string()) {
    invalid(std::string(context) + " requires a string " + std::string(field));
  }
  return value->as_string();
}

[[nodiscard]] std::optional<std::string> optional_string_omitting_null(
    const Json& object, std::string_view field, const char* context) {
  const Json* value = object.find(field);
  if (value == nullptr) return std::nullopt;
  if (value->is_null()) {
    invalid("optional command result fields must be omitted instead of null");
  }
  if (!value->is_string()) {
    invalid(std::string(context) + " requires a string " + std::string(field));
  }
  return value->as_string();
}

[[nodiscard]] std::optional<std::int64_t> optional_safe_integer_omitting_null(
    const Json& object, std::string_view field, const char* context) {
  const Json* value = object.find(field);
  if (value == nullptr) return std::nullopt;
  if (value->is_null()) {
    invalid("optional command result fields must be omitted instead of null");
  }
  if (!value->is_integer()) {
    invalid(std::string(context) + " requires an integer " + std::string(field));
  }
  const std::int64_t parsed = value->as_int();
  if (parsed < 0 || parsed > kMaxSafeInteger) {
    invalid(std::string(context) + " " + std::string(field) + " is out of range");
  }
  return parsed;
}

[[nodiscard]] std::vector<std::string> string_list(const Json& object,
                                                   std::string_view field,
                                                   const char* context) {
  const Json* value = object.find(field);
  if (value == nullptr) {
    invalid(std::string(context) + " requires " + std::string(field));
  }
  if (!value->is_array()) {
    invalid(std::string(context) + " requires an array " + std::string(field));
  }
  std::vector<std::string> items;
  items.reserve(value->as_array().size());
  for (const Json& item : value->as_array()) {
    if (!item.is_string()) {
      invalid(std::string(context) + " " + std::string(field) + " entries must be strings");
    }
    items.push_back(item.as_string());
  }
  return items;
}

// Python `str.isspace()`: Unicode whitespace, including the C0 separators
// 0x1C..0x1F and the Unicode space/line/paragraph separators.
[[nodiscard]] bool is_python_whitespace(std::uint32_t codepoint) {
  if (codepoint >= 0x09 && codepoint <= 0x0D) return true;
  if (codepoint >= 0x1C && codepoint <= 0x20) return true;
  if (codepoint == 0x85 || codepoint == 0xA0 || codepoint == 0x1680) return true;
  if (codepoint >= 0x2000 && codepoint <= 0x200A) return true;
  return codepoint == 0x2028 || codepoint == 0x2029 || codepoint == 0x202F ||
         codepoint == 0x205F || codepoint == 0x3000;
}

[[nodiscard]] bool is_blank(std::string_view text) {
  std::size_t index = 0;
  while (index < text.size()) {
    const auto lead = static_cast<unsigned char>(text[index]);
    std::uint32_t codepoint = 0;
    std::size_t width = 0;
    if (lead < 0x80) {
      codepoint = lead;
      width = 1;
    } else if ((lead & 0xE0) == 0xC0) {
      codepoint = lead & 0x1F;
      width = 2;
    } else if ((lead & 0xF0) == 0xE0) {
      codepoint = lead & 0x0F;
      width = 3;
    } else if ((lead & 0xF8) == 0xF0) {
      codepoint = lead & 0x07;
      width = 4;
    } else {
      return false;
    }
    if (index + width > text.size()) return false;
    for (std::size_t offset = 1; offset < width; ++offset) {
      const auto continuation = static_cast<unsigned char>(text[index + offset]);
      if ((continuation & 0xC0) != 0x80) return false;
      codepoint = (codepoint << 6) | (continuation & 0x3F);
    }
    if (!is_python_whitespace(codepoint)) return false;
    index += width;
  }
  return true;
}

[[nodiscard]] Json value_object(const Json::Object& fields) {
  return Json::object(fields);
}

[[nodiscard]] Json array_of_strings(const std::vector<std::string>& values) {
  Json::Array items;
  items.reserve(values.size());
  for (const std::string& value : values) {
    items.push_back(Json::string(value));
  }
  return Json::array(std::move(items));
}

[[nodiscard]] ApprovalOutcome parse_approval_outcome(std::string_view value) {
  if (value == "allowed-once") return ApprovalOutcome::AllowedOnce;
  if (value == "rejected") return ApprovalOutcome::Rejected;
  if (value == "cancelled") return ApprovalOutcome::Cancelled;
  invalid("approval outcome must be allowed-once, rejected or cancelled");
}

[[nodiscard]] std::string_view approval_outcome_wire(ApprovalOutcome outcome) {
  switch (outcome) {
    case ApprovalOutcome::AllowedOnce:
      return "allowed-once";
    case ApprovalOutcome::Rejected:
      return "rejected";
    case ApprovalOutcome::Cancelled:
      return "cancelled";
  }
  return "rejected";
}

}  // namespace

Result<ServerInfo> ServerInfo::from_json(const JsonValue& value) {
  return validating<ServerInfo>([&] {
    const Json& object = require_object(value, "initialize serverInfo");
    ServerInfo info;
    info.name = optional_string(object, "name", "serverInfo");
    info.version = optional_string(object, "version", "serverInfo");
    return info;
  });
}

JsonValue ServerInfo::to_json() const {
  Json::Object fields;
  if (name.has_value()) fields.emplace_back("name", Json::string(*name));
  if (version.has_value()) fields.emplace_back("version", Json::string(*version));
  return value_object(fields);
}

Result<InitializeResponse> InitializeResponse::from_json(const JsonValue& value) {
  return validating<InitializeResponse>([&] {
    const Json& object = require_object(value, "initialize response");
    const Json* server_info_field = object.find("serverInfo");
    if (server_info_field == nullptr || server_info_field->is_null()) {
      return InitializeResponse{};
    }
    return InitializeResponse{value_of(ServerInfo::from_json(*server_info_field))};
  });
}

JsonValue InitializeResponse::to_json() const {
  Json::Object fields;
  if (server_info.has_value()) {
    fields.emplace_back("serverInfo", server_info->to_json());
  }
  return value_object(fields);
}

Result<CommandSuccessResult> CommandSuccessResult::from_json(const JsonValue& value) {
  return validating<CommandSuccessResult>([&] {
    const Json& object = require_object(value, "command result");
    const std::string kind = required_string(object, "kind", "command result");
    if (kind != "success") invalid("command result requires kind success or error");
    CommandSuccessResult result;
    result.text = optional_string_omitting_null(object, "text", "command result");
    result.source_event_seq =
        optional_safe_integer_omitting_null(object, "sourceEventSeq", "command result");
    return result;
  });
}

JsonValue CommandSuccessResult::to_json() const {
  Json::Object fields;
  fields.emplace_back("kind", Json::string("success"));
  if (text.has_value()) fields.emplace_back("text", Json::string(*text));
  if (source_event_seq.has_value()) {
    fields.emplace_back("sourceEventSeq", Json::integer(*source_event_seq));
  }
  return value_object(fields);
}

Result<CommandErrorResult> CommandErrorResult::from_json(const JsonValue& value) {
  return validating<CommandErrorResult>([&] {
    const Json& object = require_object(value, "command result");
    const std::string kind = required_string(object, "kind", "command result");
    if (kind != "error") invalid("command result requires kind success or error");
    const Json* text_field = object.find("text");
    if (text_field == nullptr) invalid("command error result requires text");
    if (!text_field->is_string()) invalid("command error result requires a string text");
    const std::string text = text_field->as_string();
    if (is_blank(text)) invalid("command error text must not be blank");
    return CommandErrorResult{text};
  });
}

JsonValue CommandErrorResult::to_json() const {
  Json::Object fields;
  fields.emplace_back("kind", Json::string("error"));
  fields.emplace_back("text", Json::string(text));
  return value_object(fields);
}

Result<CommandResult> command_result_from_json(const JsonValue& value) {
  return validating<CommandResult>([&] {
    const Json& object = require_object(value, "command result");
    const std::string kind = required_string(object, "kind", "command result");
    if (kind == "success") {
      return CommandResult{value_of(CommandSuccessResult::from_json(object))};
    }
    if (kind == "error") {
      return CommandResult{value_of(CommandErrorResult::from_json(object))};
    }
    invalid("command result requires kind success or error");
  });
}

JsonValue command_result_to_json(const CommandResult& result) {
  return std::visit([](const auto& value) { return value.to_json(); }, result);
}

Result<CommandExecution> CommandExecution::from_json(const JsonValue& value) {
  return validating<CommandExecution>([&] {
    const Json& object = require_object(value, "command execution");
    const std::string command_id = required_string(object, "commandId", "command execution");
    if (command_id.empty()) invalid("command execution requires a non-empty commandId");
    const Json* result_field = object.find("result");
    if (result_field == nullptr) invalid("command execution requires a result");
    return CommandExecution{command_id,
                            value_of(command_result_from_json(*result_field))};
  });
}

JsonValue CommandExecution::to_json() const {
  Json::Object fields;
  fields.emplace_back("commandId", Json::string(command_id));
  fields.emplace_back("result", command_result_to_json(result));
  return value_object(fields);
}

Result<ApprovalRequestParams> ApprovalRequestParams::from_json(const JsonValue& value) {
  return validating<ApprovalRequestParams>([&] {
    const Json& object = require_object(value, "approval/request");
    ApprovalRequestParams params;
    params.session_id = required_string(object, "sessionId", "approval/request");
    params.tool_name = required_string(object, "toolName", "approval/request");
    params.call_id = optional_string(object, "callId", "approval/request");
    params.reason = optional_string(object, "reason", "approval/request");
    return params;
  });
}

JsonValue ApprovalRequestParams::to_json() const {
  Json::Object fields;
  fields.emplace_back("sessionId", Json::string(session_id));
  fields.emplace_back("toolName", Json::string(tool_name));
  if (call_id.has_value()) fields.emplace_back("callId", Json::string(*call_id));
  if (reason.has_value()) fields.emplace_back("reason", Json::string(*reason));
  return value_object(fields);
}

Result<ApprovalRequestResult> ApprovalRequestResult::from_json(const JsonValue& value) {
  return validating<ApprovalRequestResult>([&] {
    const Json& object = require_object(value, "approval result");
    const std::string outcome = required_string(object, "outcome", "approval result");
    return ApprovalRequestResult{parse_approval_outcome(outcome)};
  });
}

JsonValue ApprovalRequestResult::to_json() const {
  Json::Object fields;
  fields.emplace_back("outcome", Json::string(std::string(approval_outcome_wire(outcome))));
  return value_object(fields);
}

Result<UserQuestionRequest> UserQuestionRequest::from_json(const JsonValue& value) {
  return validating<UserQuestionRequest>([&] {
    const Json& object = require_object(value, "user-question/ask");
    UserQuestionRequest request;
    request.request_id = required_string(object, "requestId", "user-question/ask");
    if (request.request_id.empty()) {
      invalid("user-question request requires a non-empty requestId");
    }
    request.session_id = required_string(object, "sessionId", "user-question/ask");
    const Json* questions = object.find("questions");
    if (questions == nullptr || !questions->is_array()) {
      invalid("user-question/ask requires an array questions");
    }
    if (questions->as_array().empty()) {
      invalid("user-question request requires questions");
    }
    for (const Json& question : questions->as_array()) {
      if (!question.is_object()) {
        invalid("user-question/ask questions entries must be objects");
      }
      request.questions.push_back(question);
    }
    return request;
  });
}

JsonValue UserQuestionRequest::to_json() const {
  Json::Array items;
  items.reserve(questions.size());
  for (const JsonObject& question : questions) items.push_back(question);
  Json::Object fields;
  fields.emplace_back("requestId", Json::string(request_id));
  fields.emplace_back("sessionId", Json::string(session_id));
  fields.emplace_back("questions", Json::array(std::move(items)));
  return value_object(fields);
}

Result<UserQuestionAnswerItem> UserQuestionAnswerItem::from_json(
    const JsonValue& value) {
  return validating<UserQuestionAnswerItem>([&] {
    const Json& object = require_object(value, "answer item");
    UserQuestionAnswerItem item;
    item.id = required_string(object, "id", "answer item");
    item.selected = string_list(object, "selected", "answer item");
    item.custom = optional_string(object, "custom", "answer item");
    return item;
  });
}

JsonValue UserQuestionAnswerItem::to_json() const {
  Json::Object fields;
  fields.emplace_back("id", Json::string(id));
  fields.emplace_back("selected", array_of_strings(selected));
  if (custom.has_value()) fields.emplace_back("custom", Json::string(*custom));
  return value_object(fields);
}

Result<UserQuestionAnswer> UserQuestionAnswer::from_json(const JsonValue& value) {
  return validating<UserQuestionAnswer>([&] {
    const Json& object = require_object(value, "user-question answer");
    const Json* answers = object.find("answers");
    if (answers == nullptr || !answers->is_array()) {
      invalid("user-question answer requires answers");
    }
    UserQuestionAnswer answer;
    answer.answers.reserve(answers->as_array().size());
    for (const Json& item : answers->as_array()) {
      answer.answers.push_back(value_of(UserQuestionAnswerItem::from_json(item)));
    }
    return answer;
  });
}

JsonValue UserQuestionAnswer::to_json() const {
  Json::Array items;
  items.reserve(answers.size());
  for (const UserQuestionAnswerItem& item : answers) items.push_back(item.to_json());
  Json::Object fields;
  fields.emplace_back("answers", Json::array(std::move(items)));
  return value_object(fields);
}

}  // namespace oh_my_agent_sdk::domain
