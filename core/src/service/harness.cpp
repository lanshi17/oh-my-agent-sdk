// Orchestration service implementation: lazy startup, saved-route selection,
// Session handles and prompt/command run loops.
module;

#include <cctype>
#include <filesystem>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

module oh_my_agent_sdk.service.harness;

import cppan.json;
import cppan.wire;
import oh_my_agent_sdk.domain.errors;
import oh_my_agent_sdk.domain.models;
import oh_my_agent_sdk.domain.runs;
import oh_my_agent_sdk.runtime.client;

namespace oh_my_agent_sdk::service {

namespace {

using cppan::Json;
using domain::CommandExecution;
using domain::JsonObject;
using domain::Notification;
using domain::ReceiptKind;
using domain::RunActivity;
using domain::RunResult;
using domain::SdkProtocolError;
using domain::TimeoutError;
using domain::ValidationError;
using runtime::PromptReceipt;
using runtime::QueryResponse;

[[nodiscard]] std::string trim_whitespace(std::string_view text) {
  std::size_t begin = 0;
  std::size_t end = text.size();
  while (begin < end &&
         std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
    ++begin;
  }
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
    --end;
  }
  return std::string(text.substr(begin, end - begin));
}

[[nodiscard]] std::string resolve_path(const std::string& path) {
  std::error_code error;
  const std::filesystem::path input(path);
  const std::filesystem::path absolute = std::filesystem::absolute(input, error);
  const std::filesystem::path candidate = error ? input : absolute;
  const std::filesystem::path canonical =
      std::filesystem::weakly_canonical(candidate, error);
  if (!error) return canonical.string();
  return candidate.lexically_normal().string();
}

[[nodiscard]] std::string random_hex32() {
  static std::mutex mutex;
  static std::mt19937_64 engine([] {
    std::random_device device;
    std::seed_seq seed{device(), device(), device(), device()};
    return std::mt19937_64(seed);
  }());
  std::uint64_t first = 0;
  std::uint64_t second = 0;
  {
    std::lock_guard<std::mutex> lock(mutex);
    first = engine();
    second = engine();
  }
  static constexpr std::string_view digits = "0123456789abcdef";
  std::string out;
  out.reserve(32);
  for (int shift = 60; shift >= 0; shift -= 4) {
    out.push_back(digits[(first >> shift) & 0xF]);
  }
  for (int shift = 60; shift >= 0; shift -= 4) {
    out.push_back(digits[(second >> shift) & 0xF]);
  }
  return out;
}

[[noreturn]] void throw_domain_error(const cppan::PortError& error) {
  if (error.type == "SdkProtocolError") {
    throw SdkProtocolError(error.message);
  }
  if (error.type == "ValidationError") {
    throw ValidationError(error.message);
  }
  throw SdkProtocolError(error.type + ": " + error.message);
}

[[nodiscard]] bool payload_text_equals(
    const Json& payload, std::string_view key, std::string_view expected) {
  const Json* value = payload.find(key);
  return value != nullptr && value->is_string() &&
         value->as_string() == expected;
}

}  // namespace

namespace detail {

struct AgentHarnessState {
  AgentHarnessConfig config;
  std::string cwd;
  std::unique_ptr<runtime::HarnessClient> client;
  bool initialized = false;
  std::mutex mutex;

  AgentHarnessState(
      AgentHarnessConfig config_value,
      std::optional<std::vector<std::string>> launch_args);
  ~AgentHarnessState();

  void start();
  void close() noexcept;
};

AgentHarnessState::AgentHarnessState(
    AgentHarnessConfig config_value,
    std::optional<std::vector<std::string>> launch_args)
    : config(std::move(config_value)) {
  const std::string configured_cwd =
      config.cwd.has_value() && !config.cwd->empty()
          ? *config.cwd
          : std::filesystem::current_path().string();
  cwd = resolve_path(configured_cwd);
  const std::string runtime_cwd =
      config.runtime_cwd.has_value()
          ? resolve_path(*config.runtime_cwd)
          : cwd;
  auto env = config.env;
  if (config.base_url.has_value()) {
    env["DEEPSEEK_BASE_URL"] = *config.base_url;
  }
  if (config.api_key.has_value()) {
    env["DEEPSEEK_API_KEY"] = *config.api_key;
  }
  runtime::HarnessConfig client_config;
  client_config.dsh_bin = config.dsh_bin;
  client_config.profile = config.profile;
  client_config.patches = config.patches;
  client_config.dsh_home = config.dsh_home;
  client_config.cwd = runtime_cwd;
  client_config.env = std::move(env);
  client_config.initialize_timeout_seconds =
      config.initialize_timeout_seconds;
  client_config.request_timeout_seconds =
      config.request_timeout_seconds;
  client_config.shutdown_timeout_seconds =
      config.shutdown_timeout_seconds;
  client_config.on_user_question = config.on_user_question;
  client_config.on_log = config.on_log;
  client_config.runtime_command = config.runtime_command;
  client = std::make_unique<runtime::HarnessClient>(
      std::move(client_config), std::move(launch_args));
}

AgentHarnessState::~AgentHarnessState() { close(); }

void AgentHarnessState::start() {
  std::lock_guard<std::mutex> lock(mutex);
  if (initialized) return;
  std::optional<std::string> provider = config.provider;
  std::optional<std::string> model = config.model;
  std::optional<runtime::SavedRoute> saved;
  if (!provider.has_value() || !model.has_value()) {
    saved = client->saved_route();
  }
  if (!provider.has_value()) {
    provider = saved.has_value()
                   ? saved->provider
                   : std::string(AgentHarness::DEFAULT_PROVIDER);
  }
  if (!model.has_value()) {
    model = saved.has_value() && saved->provider == *provider
                ? saved->model
                : std::string(AgentHarness::DEFAULT_MODEL);
  }
  if (trim_whitespace(*provider).empty()) {
    throw std::invalid_argument(
        "AgentHarness config requires a non-empty provider");
  }
  if (trim_whitespace(*model).empty()) {
    throw std::invalid_argument(
        "AgentHarness config requires a non-empty model");
  }
  client->start();
  runtime::InitializeOptions options;
  options.cwd = cwd;
  options.provider = *provider;
  options.model = *model;
  options.reasoning_effort = config.reasoning_effort;
  options.max_tokens = config.max_tokens;
  options.approval_requests = config.approval_requests;
  (void)client->initialize(options);
  initialized = true;
}

void AgentHarnessState::close() noexcept {
  try {
    std::lock_guard<std::mutex> lock(mutex);
    if (client != nullptr) client->close();
    initialized = false;
  } catch (...) {
  }
}

}  // namespace detail

// ---------------------------------------------------------------------------
// Session
// ---------------------------------------------------------------------------

Session::Session(std::shared_ptr<AgentHarness> harness, std::string session_id)
    : harness_(std::move(harness)), id_(std::move(session_id)) {}

AgentHarness& Session::harness() noexcept { return *harness_; }

const AgentHarness& Session::harness() const noexcept { return *harness_; }

std::string Session::get_working_directory() {
  harness_->start();
  return harness_->client().get_working_directory(id_);
}

std::string Session::set_working_directory(const std::string& path) {
  harness_->start();
  return harness_->client().set_working_directory(id_, path);
}

RunResult Session::run(const std::string& input, const RunOptions& options) {
  Json::Object block;
  block.emplace_back("type", Json::string("text"));
  block.emplace_back("text", Json::string(input));
  return run(std::vector<JsonObject>{Json::object(std::move(block))},
             options);
}

RunResult Session::run(
    const std::vector<JsonObject>& content_blocks,
    const RunOptions& options) {
  harness_->start();
  runtime::NotificationSubscription subscription =
      harness_->client().subscribe_session_notifications(id_);
  const QueryResponse response =
      harness_->client().session_query(id_, content_blocks, options.time_zone);
  if (const auto* execution = std::get_if<CommandExecution>(&response)) {
    RunActivity activity(id_, ReceiptKind::Command, execution->command_id);
    while (true) {
      const Notification notification = subscription.next();
      const Json& payload = notification.payload;
      if (notification.method == "session.query.completed" &&
          payload_text_equals(payload, "sessionId", id_)) {
        const Json* command_id = payload.find("commandId");
        if (command_id == nullptr || !command_id->is_string() ||
            command_id->as_string().empty()) {
          throw SdkProtocolError(
              "Invalid session.query.completed command identity");
        }
        if (command_id->as_string() != execution->command_id) continue;
        const Json* final_response = payload.find("finalResponse");
        const Json* finish_reason = payload.find("finishReason");
        if (final_response == nullptr || !final_response->is_string() ||
            finish_reason == nullptr || !finish_reason->is_string() ||
            finish_reason->as_string().empty()) {
          throw SdkProtocolError(
              "Invalid session.query.completed result");
        }
        while (!activity.command_done()) {
          Notification queued;
          try {
            queued = subscription.next(0.0);
          } catch (const TimeoutError&) {
            break;
          }
          (void)activity.record(queued, options.on_notification);
        }
        auto result = activity.result(&payload);
        if (!result.has_value()) throw_domain_error(result.error());
        return std::move(*result);
      }
      (void)activity.record(notification, options.on_notification);
    }
  }
  const auto& receipt = std::get<PromptReceipt>(response);
  RunActivity activity(id_, ReceiptKind::Prompt, receipt.message_id);
  while (true) {
    const Notification notification = subscription.next();
    if (!activity.record(notification, options.on_notification)) continue;
    if (notification.method == "session.status" &&
        payload_text_equals(notification.payload, "sessionId", id_) &&
        payload_text_equals(notification.payload, "status", "idle")) {
      break;
    }
  }
  auto result = activity.result();
  if (!result.has_value()) throw_domain_error(result.error());
  return std::move(*result);
}

// ---------------------------------------------------------------------------
// AgentHarness
// ---------------------------------------------------------------------------

AgentHarness::AgentHarness(
    AgentHarnessConfig config,
    std::optional<std::vector<std::string>> launch_args)
    : state_(std::make_shared<detail::AgentHarnessState>(
          std::move(config), std::move(launch_args))) {}

AgentHarness::AgentHarness(
    std::shared_ptr<detail::AgentHarnessState> state)
    : state_(std::move(state)) {}

AgentHarness::~AgentHarness() = default;

const AgentHarnessConfig& AgentHarness::config() const noexcept {
  return state_->config;
}

runtime::HarnessClient& AgentHarness::client() noexcept {
  return *state_->client;
}

const runtime::HarnessClient& AgentHarness::client() const noexcept {
  return *state_->client;
}

void AgentHarness::start() { state_->start(); }

void AgentHarness::close() noexcept { state_->close(); }

Session AgentHarness::start_session(std::optional<std::string> session_id) {
  start();
  std::string id;
  if (session_id.has_value() && !session_id->empty()) {
    id = *session_id;
  } else {
    id = "session-" + random_hex32();
  }
  auto handle = std::shared_ptr<AgentHarness>(new AgentHarness(state_));
  return Session(std::move(handle), std::move(id));
}

Session AgentHarness::resume_session(
    const std::string& session_id,
    std::optional<ResumeSessionOptions> options) {
  start();
  state_->client->resume_session(session_id, std::move(options));
  auto handle = std::shared_ptr<AgentHarness>(new AgentHarness(state_));
  return Session(std::move(handle), session_id);
}

RunResult AgentHarness::run(
    const std::string& input, const RunOptions& options) {
  return start_session(options.session_id).run(input, options);
}

RunResult AgentHarness::run(
    const std::vector<JsonObject>& content_blocks,
    const RunOptions& options) {
  return start_session(options.session_id).run(content_blocks, options);
}

}  // namespace oh_my_agent_sdk::service
