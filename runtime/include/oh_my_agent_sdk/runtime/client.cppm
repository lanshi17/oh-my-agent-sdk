// Runtime interface: synchronous JSON-RPC client over a dsh stdio subprocess.
module;

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <variant>
#include <vector>

export module oh_my_agent_sdk.runtime.client;

import oh_my_agent_sdk.domain.errors;
import cppan.json;
import oh_my_agent_sdk.domain.models;

export namespace oh_my_agent_sdk::runtime {

using domain::InitializeResponse;
using domain::IncomingRequest;
using domain::JsonObject;
using domain::JsonValue;
using domain::Notification;
using domain::ResumeSessionOptions;
using domain::UserQuestionRequest;

/// Cooperative cancellation signal passed to user-question handlers.
class CancellationToken {
 public:
  CancellationToken() : state_(std::make_shared<State>()) {}

  void set() noexcept {
    try {
      {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->set = true;
      }
      state_->cv.notify_all();
    } catch (...) {
    }
  }
  [[nodiscard]] bool is_set() const noexcept {
    try {
      std::lock_guard<std::mutex> lock(state_->mutex);
      return state_->set;
    } catch (...) {
      return false;
    }
  }
  /// Block until cancelled or the timeout expires; returns whether cancelled.
  [[nodiscard]] bool wait_for(double timeout_seconds) const {
    std::unique_lock<std::mutex> lock(state_->mutex);
    const auto duration = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(timeout_seconds > 0.0 ? timeout_seconds : 0.0));
    return state_->cv.wait_for(lock, duration, [&] { return state_->set; });
  }

 private:
  struct State {
    mutable std::mutex mutex;
    std::condition_variable cv;
    bool set = false;
  };
  std::shared_ptr<State> state_;
};

using NotificationCallback = std::function<void(const Notification&)>;
using NotificationFilter = std::function<bool(const Notification&)>;
/// Receives each runtime stderr line (already formatted with process id).
using LogHandler = std::function<void(const std::string&)>;
/// Return the wire answer object (for example `UserQuestionAnswer::to_json()`).
using UserQuestionHandler =
    std::function<JsonValue(const UserQuestionRequest&, CancellationToken&)>;

/// Configuration for launching a dsh-compatible SDK runtime.
struct HarnessConfig {
  std::optional<std::string> dsh_bin;
  std::string profile = "sdk";
  std::vector<std::string> patches;
  std::optional<std::string> dsh_home;
  std::optional<std::string> cwd;
  std::map<std::string, std::string> env;
  double initialize_timeout_seconds = 30.0;
  std::optional<double> request_timeout_seconds;
  std::optional<double> shutdown_timeout_seconds = 1.0;
  UserQuestionHandler on_user_question;
  LogHandler on_log;
  /// Base launcher argv overriding dsh_bin/PATH while keeping profile/patches.
  std::optional<std::vector<std::string>> runtime_command;
};

class NotificationSubscription;

/// Options for one raw JSON-RPC request.
struct RequestOptions {
  std::optional<double> timeout_seconds;
  NotificationCallback on_notification;
  NotificationFilter notification_filter;
  NotificationSubscription* notification_subscription = nullptr;
};

/// Options for `session/prompt`.
struct PromptOptions {
  NotificationCallback on_notification;
  NotificationSubscription* notification_subscription = nullptr;
  std::optional<std::string> time_zone;
};

/// Parameters for `initialize`.
struct InitializeOptions {
  std::string cwd;
  std::string provider;
  std::string model;
  std::optional<std::string> reasoning_effort;
  std::optional<std::int64_t> max_tokens;
  bool approval_requests = false;
};

/// Launcher's saved default model route.
struct SavedRoute {
  std::string provider;
  std::string model;
};

/// Accepted prompt receipt returned by `session/query`.
struct PromptReceipt {
  std::string message_id;
};

/// `session/query` routes an input to a prompt receipt or native command result.
using QueryResponse = std::variant<PromptReceipt, domain::CommandExecution>;

namespace detail {
struct ClientState;
struct NotificationQueue;
}  // namespace detail

/// Subscription to matching runtime notifications with an independent queue.
class NotificationSubscription {
 public:
  NotificationSubscription(NotificationSubscription&& other) noexcept;
  NotificationSubscription& operator=(NotificationSubscription&& other) noexcept;
  NotificationSubscription(const NotificationSubscription&) = delete;
  NotificationSubscription& operator=(const NotificationSubscription&) = delete;
  ~NotificationSubscription();

  /// Read one notification; a timeout stops only this local wait.
  Notification next(std::optional<double> timeout_seconds = std::nullopt);
  /// Deliver all currently queued notifications to the callback.
  void drain(const NotificationCallback& on_notification);
  /// Stop receiving future notifications. Idempotent.
  void close() noexcept;

 private:
  friend struct detail::ClientState;
  NotificationSubscription(
      std::shared_ptr<detail::ClientState> state, std::string subscription_id,
      std::shared_ptr<detail::NotificationQueue> notifications);

  std::shared_ptr<detail::ClientState> state_;
  std::string subscription_id_;
  std::shared_ptr<detail::NotificationQueue> notifications_;
  std::atomic<bool> closed_{false};
};

/// Synchronous JSON-RPC client for the SDK runtime over stdio.
class HarnessClient {
 public:
  explicit HarnessClient(
      HarnessConfig config = {},
      std::optional<std::vector<std::string>> launch_args = std::nullopt);
  ~HarnessClient();

  HarnessClient(const HarnessClient&) = delete;
  HarnessClient& operator=(const HarnessClient&) = delete;
  HarnessClient(HarnessClient&&) = delete;
  HarnessClient& operator=(HarnessClient&&) = delete;

  [[nodiscard]] const HarnessConfig& config() const noexcept;

  /// Start the runtime subprocess. Idempotent while already running.
  void start();
  /// Close the runtime after a bounded opportunity to flush durable state.
  /// Idempotent and safe before `start()`.
  void close() noexcept;

  /// Initialize the runtime; `approval_requests` enables approval/request reception.
  InitializeResponse initialize(const InitializeOptions& options);

  /// Queue one prompt without command routing and return its message id.
  std::string session_prompt(
      const std::string& session_id,
      const std::vector<JsonObject>& content_blocks,
      const PromptOptions& options = {});

  /// Restore history; an explicit permission preset replaces saved permissions.
  void resume_session(
      const std::string& session_id,
      std::optional<ResumeSessionOptions> options = std::nullopt);

  /// Route text through native input routing.
  QueryResponse session_query(
      const std::string& session_id, const std::string& input,
      const std::optional<std::string>& time_zone = std::nullopt);
  /// Route content blocks through native input routing.
  QueryResponse session_query(
      const std::string& session_id,
      const std::vector<JsonObject>& content_blocks,
      const std::optional<std::string>& time_zone = std::nullopt);

  /// Read the effective directory, recovering a missing directory to the Session origin.
  std::string get_working_directory(const std::string& session_id);
  /// Enter an absolute or Session-relative directory.
  std::string set_working_directory(
      const std::string& session_id, const std::string& path);

  /// Send one request and return its JSON object response.
  JsonValue request(
      const std::string& method,
      const JsonValue& params = JsonValue::null(),
      const RequestOptions& options = {});

  /// Send a notification (no response expected).
  void notify(
      const std::string& method,
      const JsonValue& params = JsonValue::null());

  /// Block for the next unmatched runtime notification.
  Notification next_notification();

  /// Subscribe to all notifications, optionally filtered by a predicate.
  NotificationSubscription subscribe_notifications(
      NotificationFilter notification_filter = {});
  /// Subscribe to a session and descendants discovered from subagent lifecycle edges.
  NotificationSubscription subscribe_session_notifications(
      const std::string& session_id);

  /// Block for the next runtime-to-client request.
  IncomingRequest next_request();
  /// Answer a runtime request.
  void respond(const JsonValue& request_id, const JsonValue& result);
  /// Answer a runtime request with a JSON-RPC error.
  void respond_error(
      const JsonValue& request_id, std::int64_t code,
      const std::string& message,
      const JsonValue& data = JsonValue::null());

  /// Return the launcher's saved default `(provider, model)` route, when available.
  std::optional<SavedRoute> saved_route(
      double timeout_seconds = 30.0);

  /// Update the per-request deadline used by subsequent operations.
  void set_request_timeout(std::optional<double> timeout_seconds);
  /// Number of in-flight runtime requests (diagnostics).
  [[nodiscard]] std::size_t pending_request_count() const;
  /// Number of active notification subscriptions (diagnostics).
  [[nodiscard]] std::size_t active_subscription_count() const;
  /// Number of queued unmatched global notifications (diagnostics).
  [[nodiscard]] std::size_t pending_notification_count() const;
  /// Process id of the running runtime, or 0 when not running.
  [[nodiscard]] long process_id() const;
  /// Whether the runtime subprocess is currently running.
  [[nodiscard]] bool is_running() const;

 private:
  std::shared_ptr<detail::ClientState> state_;
};

}  // namespace oh_my_agent_sdk::runtime
