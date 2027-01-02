// Orchestration service: high-level harness and session lifecycle.
module;

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

export module oh_my_agent_sdk.service.harness;

import oh_my_agent_sdk.domain.models;
import cppan.json;
import oh_my_agent_sdk.domain.runs;
import oh_my_agent_sdk.runtime.client;

export namespace oh_my_agent_sdk::service {

using domain::JsonObject;
using domain::Notification;
using domain::ResumeSessionOptions;
using domain::RunResult;
using runtime::NotificationCallback;
using runtime::UserQuestionHandler;

namespace detail {
struct AgentHarnessState;
}

/// Configuration for launching a local dsh-compatible SDK runtime.
struct AgentHarnessConfig {
  std::optional<std::string> provider;
  std::optional<std::string> model;
  std::optional<std::string> reasoning_effort;
  std::optional<std::int64_t> max_tokens;
  std::optional<std::string> cwd;
  std::optional<std::string> runtime_cwd;
  std::optional<std::string> dsh_bin;
  std::string profile = "sdk";
  std::vector<std::string> patches;
  std::optional<std::string> dsh_home;
  std::map<std::string, std::string> env;
  double initialize_timeout_seconds = 30.0;
  std::optional<double> request_timeout_seconds;
  std::optional<double> shutdown_timeout_seconds = 1.0;
  std::optional<std::string> base_url;
  std::optional<std::string> api_key;
  UserQuestionHandler on_user_question;
  runtime::LogHandler on_log;
  std::optional<std::vector<std::string>> runtime_command;
  bool approval_requests = false;
};

/// Options for one high-level run.
struct RunOptions {
  std::optional<std::string> session_id;
  NotificationCallback on_notification;
  std::optional<std::string> time_zone;
};

class AgentHarness;
class Session;

/// One Session handle bound to an AgentHarness.
class Session {
 public:
  [[nodiscard]] AgentHarness& harness() noexcept;
  [[nodiscard]] const AgentHarness& harness() const noexcept;
  [[nodiscard]] const std::string& id() const noexcept { return id_; }

  /// Read the effective directory, recovering a missing directory to the Session origin.
  std::string get_working_directory();
  /// Change the effective directory while existing processes retain their own directories.
  std::string set_working_directory(const std::string& path);

  /// Run text or content blocks to completion through native input routing.
  RunResult run(const std::string& input, const RunOptions& options = {});
  RunResult run(
      const std::vector<JsonObject>& content_blocks,
      const RunOptions& options = {});

 private:
  friend class AgentHarness;
  Session(std::shared_ptr<AgentHarness> harness, std::string session_id);

  std::shared_ptr<AgentHarness> harness_;
  std::string id_;
};

/// Reusable synchronous SDK for running dsh-pi agent turns.
class AgentHarness {
 public:
  static constexpr std::string_view DEFAULT_PROVIDER = "deepseek-official";
  static constexpr std::string_view DEFAULT_MODEL = "deepseek-flash";

  explicit AgentHarness(
      AgentHarnessConfig config = {},
      std::optional<std::vector<std::string>> launch_args = std::nullopt);
  ~AgentHarness();

  AgentHarness(const AgentHarness&) = delete;
  AgentHarness& operator=(const AgentHarness&) = delete;
  AgentHarness(AgentHarness&&) = delete;
  AgentHarness& operator=(AgentHarness&&) = delete;

  [[nodiscard]] const AgentHarnessConfig& config() const noexcept;
  [[nodiscard]] runtime::HarnessClient& client() noexcept;
  [[nodiscard]] const runtime::HarnessClient& client() const noexcept;

  /// Start the runtime lazily and initialize it. Idempotent while initialized.
  void start();
  /// Close the runtime subprocess and reset lazy initialization.
  void close() noexcept;

  /// Start a new Session with a generated id when omitted or empty.
  Session start_session(std::optional<std::string> session_id = std::nullopt);
  /// Restore persisted history without sending input.
  Session resume_session(
      const std::string& session_id,
      std::optional<ResumeSessionOptions> options = std::nullopt);

  /// Run input to completion on a fresh or named Session.
  RunResult run(const std::string& input, const RunOptions& options = {});
  RunResult run(
      const std::vector<JsonObject>& content_blocks,
      const RunOptions& options = {});

 private:
  friend class Session;
  explicit AgentHarness(
      std::shared_ptr<detail::AgentHarnessState> state);

  std::shared_ptr<detail::AgentHarnessState> state_;
};

}  // namespace oh_my_agent_sdk::service
