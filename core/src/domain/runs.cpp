// Pure run-domain semantics mirrored from the Python SDK.
module;

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

module oh_my_agent_sdk.domain.runs;

import cppan.json;
import cppan.wire;
import oh_my_agent_sdk.domain.models;
import oh_my_agent_sdk_domain_runs.port;

namespace oh_my_agent_sdk::domain {
namespace {

using cppan::Json;

[[nodiscard]] const Json* field(const Json& object, std::string_view key) {
  if (!object.is_object()) return nullptr;
  return object.find(key);
}

[[nodiscard]] bool text_equals(const Json* value, std::string_view expected) {
  return value != nullptr && value->is_string() &&
         value->as_string() == expected;
}

[[nodiscard]] bool has_type(const Json& object, std::string_view expected) {
  return text_equals(field(object, "type"), expected);
}

[[nodiscard]] bool is_inbox_receipt(const Notification& notification,
                                    std::string_view session_id,
                                    std::string_view message_id) {
  if (notification.method != "session.event" ||
      !text_equals(field(notification.payload, "sessionId"), session_id)) {
    return false;
  }
  const Json* event = field(notification.payload, "event");
  if (event == nullptr || !event->is_object() ||
      !has_type(*event, "agent/inbox/spliced")) {
    return false;
  }
  const Json* data = field(*event, "data");
  const Json* inserted =
      data != nullptr && data->is_object() ? field(*data, "inserted") : nullptr;
  if (inserted == nullptr || !inserted->is_array()) return false;
  for (const Json& message : inserted->as_array()) {
    if (message.is_object() &&
        text_equals(field(message, "id"), message_id)) {
      return true;
    }
  }
  return false;
}

[[nodiscard]] bool is_command_event(const Notification& notification,
                                    std::string_view session_id,
                                    std::string_view command_id,
                                    std::string_view event_type) {
  if (notification.method != "session.event" ||
      !text_equals(field(notification.payload, "sessionId"), session_id)) {
    return false;
  }
  const Json* event = field(notification.payload, "event");
  if (event == nullptr || !event->is_object() ||
      !has_type(*event, event_type)) {
    return false;
  }
  const Json* data = field(*event, "data");
  return data != nullptr && data->is_object() &&
         text_equals(field(*data, "commandId"), command_id);
}

}  // namespace

RunActivity::RunActivity(std::string session_id, ReceiptKind receipt_kind,
                         std::string receipt_id)
    : session_id_(std::move(session_id)),
      receipt_kind_(receipt_kind),
      receipt_id_(std::move(receipt_id)) {}

bool RunActivity::record(
    const Notification& notification,
    const std::function<void(const Notification&)>& on_notification) {
  if (notification.method == "session.query.completed") return false;
  if (!received_) {
    if (receipt_kind_ == ReceiptKind::Prompt) {
      if (!is_inbox_receipt(notification, session_id_, receipt_id_)) {
        return false;
      }
    } else if (!is_command_event(notification, session_id_, receipt_id_,
                                 "command/run")) {
      return false;
    }
    received_ = true;
  }

  const Json* event = nullptr;
  if (notification.method == "session.event" &&
      text_equals(field(notification.payload, "sessionId"), session_id_)) {
    const Json* candidate = field(notification.payload, "event");
    if (candidate != nullptr && candidate->is_object()) event = candidate;
  }
  if (receipt_kind_ == ReceiptKind::Command && event != nullptr &&
      has_type(*event, "command/done")) {
    const Json* data = field(*event, "data");
    if (data != nullptr && data->is_object() &&
        text_equals(field(*data, "commandId"), receipt_id_)) {
      command_done_ = true;
    }
  }
  notifications_.push_back(notification);
  if (on_notification) on_notification(notification);
  if (event != nullptr) events_.push_back(*event);
  return true;
}

Result<RunResult> RunActivity::result(const JsonObject* completed) const {
  if (completed != nullptr && !command_done_) {
    return cppan::unexpected(PortError{
        "SdkProtocolError",
        "Command completion is missing matching lifecycle events"});
  }
  std::string response;
  std::optional<std::string> reason;
  if (completed != nullptr) {
    if (!completed->is_object()) {
      return cppan::unexpected(
          PortError{"TypeError", "completed must be a JSON object"});
    }
    const Json* final_response_field = field(*completed, "finalResponse");
    if (final_response_field == nullptr) {
      return cppan::unexpected(PortError{"KeyError", "finalResponse"});
    }
    if (!final_response_field->is_string()) {
      return cppan::unexpected(
          PortError{"TypeError", "completed finalResponse must be a string"});
    }
    response = final_response_field->as_string();
    const Json* finish_reason_field = field(*completed, "finishReason");
    if (finish_reason_field == nullptr) {
      return cppan::unexpected(PortError{"KeyError", "finishReason"});
    }
    if (!finish_reason_field->is_null()) {
      if (!finish_reason_field->is_string()) {
        return cppan::unexpected(
            PortError{"TypeError", "completed finishReason must be a string"});
      }
      reason = finish_reason_field->as_string();
    }
  } else {
    auto response_result =
        final_response(std::span<const JsonObject>(events_));
    if (!response_result) return cppan::unexpected(response_result.error());
    response = std::move(*response_result);
    auto reason_result = finish_reason(std::span<const JsonObject>(events_));
    if (!reason_result) return cppan::unexpected(reason_result.error());
    reason = std::move(*reason_result);
  }
  return RunResult{session_id_, std::move(response), std::move(reason), events_,
                   notifications_};
}

Result<std::string> final_response(std::span<const JsonObject> events) {
  cppan::Json::Array items;
  items.reserve(events.size());
  for (const JsonObject& event : events) items.push_back(event);
  return oh_my_agent_sdk_domain_runs::final_response(
      cppan::Json::array(std::move(items)));
}

Result<std::optional<std::string>> finish_reason(
    std::span<const JsonObject> events) {
  cppan::Json::Array items;
  items.reserve(events.size());
  for (const JsonObject& event : events) items.push_back(event);
  return oh_my_agent_sdk_domain_runs::finish_reason(
      cppan::Json::array(std::move(items)));
}

}  // namespace oh_my_agent_sdk::domain
