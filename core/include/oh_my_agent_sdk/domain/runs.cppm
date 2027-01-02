// Pure run-domain semantics: event projection and activity state.
module;

#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

export module oh_my_agent_sdk.domain.runs;

import cppan.wire;
import cppan.json;
import oh_my_agent_sdk.domain.models;

export namespace oh_my_agent_sdk::domain {

/// Completed input with result text, outcome, root events and Session-tree notifications.
struct RunResult {
  std::string session_id;
  std::string final_response;
  std::optional<std::string> finish_reason;
  std::vector<JsonObject> events;
  std::vector<Notification> notifications;
};

/// Which receipt admits a run's event interval.
enum class ReceiptKind {
  Prompt,
  Command,
};

/// Collect one input's root events and Session-tree notifications from its admission.
class RunActivity {
 public:
  RunActivity(std::string session_id, ReceiptKind receipt_kind, std::string receipt_id);

  [[nodiscard]] const std::string& session_id() const noexcept { return session_id_; }
  [[nodiscard]] ReceiptKind receipt_kind() const noexcept { return receipt_kind_; }
  [[nodiscard]] const std::string& receipt_id() const noexcept { return receipt_id_; }
  [[nodiscard]] bool received() const noexcept { return received_; }
  [[nodiscard]] bool command_done() const noexcept { return command_done_; }
  [[nodiscard]] const std::vector<JsonObject>& events() const noexcept {
    return events_;
  }
  [[nodiscard]] const std::vector<Notification>& notifications() const noexcept {
    return notifications_;
  }

  [[nodiscard]] bool record(
      const Notification& notification,
      const std::function<void(const Notification&)>& on_notification = {});

  [[nodiscard]] Result<RunResult> result(
      const JsonObject* completed = nullptr) const;

 private:
  std::string session_id_;
  ReceiptKind receipt_kind_;
  std::string receipt_id_;
  bool received_ = false;
  bool command_done_ = false;
  std::vector<JsonObject> events_;
  std::vector<Notification> notifications_;
};

/// Final assistant text from the last assistant/message event, or "".
[[nodiscard]] Result<std::string> final_response(
    std::span<const JsonObject> events);

/// Return the last turn-ending kind.
[[nodiscard]] Result<std::optional<std::string>> finish_reason(
    std::span<const JsonObject> events);

}  // namespace oh_my_agent_sdk::domain
