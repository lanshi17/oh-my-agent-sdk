// Runtime interface and orchestration service behavior tests.
//
// The same executable is also a small fake dsh runtime when launched with
// `--fake-runtime <mode>` (or via `dsh_bin`, where it accepts the default
// `--profile ...` launch arguments and `data models` probes).
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include <unistd.h>

import cppan.json;
import cppan.wire;
import oh_my_agent_sdk.domain.errors;
import oh_my_agent_sdk.domain.models;
import oh_my_agent_sdk.domain.runs;
import oh_my_agent_sdk.runtime.client;
import oh_my_agent_sdk.service.harness;

namespace {

using cppan::Json;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

using oh_my_agent_sdk::domain::CommandExecution;
using oh_my_agent_sdk::domain::HarnessError;
using oh_my_agent_sdk::domain::IncomingRequest;
using oh_my_agent_sdk::domain::InitializeResponse;
using oh_my_agent_sdk::domain::JsonObject;
using oh_my_agent_sdk::domain::JsonRpcError;
using oh_my_agent_sdk::domain::JsonValue;
using oh_my_agent_sdk::domain::Notification;
using oh_my_agent_sdk::domain::ResumeSessionOptions;
using oh_my_agent_sdk::domain::RunResult;
using oh_my_agent_sdk::domain::SdkProtocolError;
using oh_my_agent_sdk::domain::TimeoutError;
using oh_my_agent_sdk::domain::TransportClosedError;
using oh_my_agent_sdk::domain::UserQuestionAnswer;
using oh_my_agent_sdk::domain::UserQuestionAnswerItem;
using oh_my_agent_sdk::domain::UserQuestionRequest;
using oh_my_agent_sdk::domain::ValidationError;
using oh_my_agent_sdk::runtime::CancellationToken;
using oh_my_agent_sdk::runtime::HarnessClient;
using oh_my_agent_sdk::runtime::HarnessConfig;
using oh_my_agent_sdk::runtime::InitializeOptions;
using oh_my_agent_sdk::runtime::PromptOptions;
using oh_my_agent_sdk::runtime::PromptReceipt;
using oh_my_agent_sdk::runtime::QueryResponse;
using oh_my_agent_sdk::runtime::RequestOptions;
using oh_my_agent_sdk::runtime::SavedRoute;
using oh_my_agent_sdk::service::AgentHarness;
using oh_my_agent_sdk::service::AgentHarnessConfig;
using oh_my_agent_sdk::service::RunOptions;
using oh_my_agent_sdk::service::Session;

int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
  }
}

[[nodiscard]] std::string self_executable() {
  char buffer[4096];
  const ssize_t count =
      ::readlink("/proc/self/exe", buffer, sizeof buffer - 1);
  if (count <= 0) {
    expect(false, "readlink /proc/self/exe");
    return {};
  }
  buffer[count] = '\0';
  return std::string(buffer);
}

[[nodiscard]] std::vector<std::string> launch_args(
    const std::string& mode) {
  return {self_executable(), "--fake-runtime", mode};
}

class TempDir {
 public:
  TempDir() {
    static std::mutex mutex;
    static int counter = 0;
    std::lock_guard<std::mutex> lock(mutex);
    const auto stamp = Clock::now().time_since_epoch().count();
    path = fs::temp_directory_path() /
           ("oh-my-agent-sdk-cpp-" + std::to_string(::getpid()) + "-" +
            std::to_string(++counter) + "-" + std::to_string(stamp));
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code error;
    fs::remove_all(path, error);
  }
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  fs::path path;
};

[[nodiscard]] std::string read_text(const fs::path& path) {
  std::ifstream input(path);
  if (!input) return {};
  return std::string(std::istreambuf_iterator<char>(input),
                     std::istreambuf_iterator<char>());
}

[[nodiscard]] Json read_json(const fs::path& path) {
  const std::string text = read_text(path);
  expect(!text.empty(), "file is not empty: " + path.string());
  if (text.empty()) return Json::null();
  try {
    return cppan::parse(text);
  } catch (const cppan::JsonError&) {
    expect(false, "file contains valid JSON: " + path.string());
    return Json::null();
  }
}

[[nodiscard]] bool wait_for_json(
    const fs::path& path, int timeout_ms, Json& out) {
  const auto deadline =
      Clock::now() + std::chrono::milliseconds(timeout_ms);
  while (Clock::now() < deadline) {
    const std::string text = read_text(path);
    if (!text.empty()) {
      try {
        out = cppan::parse(text);
        return true;
      } catch (const cppan::JsonError&) {
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return false;
}

[[nodiscard]] const Json* field(
    const Json& value, std::string_view key) {
  return value.find(key);
}

[[nodiscard]] bool is_string_field(
    const Json& value, std::string_view key, std::string_view expected) {
  const Json* entry = field(value, key);
  return entry != nullptr && entry->is_string() &&
         entry->as_string() == expected;
}

[[nodiscard]] std::vector<Json> request_frames(const fs::path& log) {
  std::vector<Json> frames;
  std::ifstream input(log);
  std::string line;
  while (std::getline(input, line)) {
    if (line.empty()) continue;
    try {
      frames.push_back(cppan::parse(line));
    } catch (const cppan::JsonError&) {
      expect(false, "request log line parses");
    }
  }
  return frames;
}

[[nodiscard]] std::vector<Json> frames_for_method(
    const fs::path& log, std::string_view method) {
  std::vector<Json> selected;
  for (Json& frame : request_frames(log)) {
    const Json* name = frame.find("method");
    if (name != nullptr && name->is_string() &&
        name->as_string() == method) {
      selected.push_back(std::move(frame));
    }
  }
  return selected;
}

void write_json_atomic(const std::string& path, const Json& value) {
  const std::string temporary = path + ".tmp";
  {
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    output << cppan::dump(value);
  }
  std::error_code error;
  fs::rename(temporary, path, error);
}

void append_request_log(const std::string& path, const std::string& line) {
  if (path.empty()) return;
  std::ofstream output(path, std::ios::app | std::ios::binary);
  output << line << '\n';
}

std::vector<std::string> split_keys(const std::string& text) {
  std::vector<std::string> keys;
  std::size_t start = 0;
  while (start <= text.size()) {
    const std::size_t comma = text.find(',', start);
    const std::string key =
        comma == std::string::npos ? text.substr(start)
                                   : text.substr(start, comma - start);
    if (!key.empty()) keys.push_back(key);
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return keys;
}

// ---------------------------------------------------------------------------
// Fake dsh runtime
// ---------------------------------------------------------------------------

int fake_data_models() {
  const char* failure = std::getenv("SAVED_ROUTE_FAIL");
  if (failure != nullptr && std::string(failure) == "1") return 1;
  const char* rows = std::getenv("SAVED_ROUTE_ROWS");
  const std::string body =
      rows != nullptr && *rows != '\0'
          ? std::string(rows)
          : R"([{"id":"saved-model","provider":"saved-provider","default":true}])";
  std::cout << body << '\n' << std::flush;
  return 0;
}

int fake_runtime(int argc, char** argv) {
  std::string mode = "basic";
  if (argc >= 3 && std::string_view(argv[1]) == "--fake-runtime") {
    mode = argv[2];
  } else if (const char* configured = std::getenv("FAKE_RUNTIME_MODE");
             configured != nullptr) {
    mode = configured;
  }

  if (const char* dump = std::getenv("ARGV_DUMP"); dump != nullptr) {
    Json::Array arguments;
    for (int i = 0; i < argc; ++i) {
      arguments.push_back(Json::string(argv[i]));
    }
    write_json_atomic(dump, Json::array(std::move(arguments)));
  }
  if (const char* dump = std::getenv("ENV_DUMP"); dump != nullptr) {
    const char* configured = std::getenv("ENV_DUMP_KEYS");
    Json::Object values;
    for (const std::string& key :
         split_keys(configured == nullptr ? "" : configured)) {
      const char* value = std::getenv(key.c_str());
      values.emplace_back(key,
                          value == nullptr ? Json::null()
                                           : Json::string(value));
    }
    std::error_code error;
    const std::string cwd = fs::current_path(error).string();
    values.emplace_back("_CWD", Json::string(cwd));
    write_json_atomic(dump, Json::object(std::move(values)));
  }
  if (mode == "crash") {
    std::cerr << "fatal bridge exploded\n" << std::flush;
    return 42;
  }
  if (mode == "hang") {
    std::cerr << "bridge is still starting\n" << std::flush;
    std::this_thread::sleep_for(std::chrono::seconds(60));
    return 0;
  }

  const char* request_log_value = std::getenv("REQUEST_LOG");
  const std::string request_log =
      request_log_value == nullptr ? "" : request_log_value;

  auto send = [](Json frame) {
    std::cout << cppan::dump(frame) << '\n' << std::flush;
  };
  auto send_response = [&](const Json& id, Json result) {
    Json::Object frame;
    frame.emplace_back("jsonrpc", Json::string("2.0"));
    frame.emplace_back("id", id);
    frame.emplace_back("result", std::move(result));
    send(Json::object(std::move(frame)));
  };
  auto send_error = [&](const Json& id, int code, std::string message) {
    Json::Object error;
    error.emplace_back("code", Json::integer(code));
    error.emplace_back("message", Json::string(std::move(message)));
    Json::Object frame;
    frame.emplace_back("jsonrpc", Json::string("2.0"));
    frame.emplace_back("id", id);
    frame.emplace_back("error", Json::object(std::move(error)));
    send(Json::object(std::move(frame)));
  };
  auto send_notification = [&](std::string method, Json params) {
    Json::Object frame;
    frame.emplace_back("jsonrpc", Json::string("2.0"));
    frame.emplace_back("method", Json::string(std::move(method)));
    frame.emplace_back("params", std::move(params));
    send(Json::object(std::move(frame)));
  };
  auto send_event = [&](const std::string& session, const std::string& type,
                        Json data) {
    Json::Object event;
    event.emplace_back("type", Json::string(type));
    event.emplace_back("data", std::move(data));
    Json::Object params;
    params.emplace_back("sessionId", Json::string(session));
    params.emplace_back("event", Json::object(std::move(event)));
    send_notification("session.event", Json::object(std::move(params)));
  };
  auto send_status = [&](const std::string& session, const std::string& status) {
    Json::Object params;
    params.emplace_back("sessionId", Json::string(session));
    params.emplace_back("status", Json::string(status));
    send_notification("session.status", Json::object(std::move(params)));
  };
  auto send_inbox = [&](const std::string& session, const std::string& message) {
    Json::Object inserted_entry;
    inserted_entry.emplace_back("id", Json::string(message));
    Json::Array inserted;
    inserted.push_back(Json::object(std::move(inserted_entry)));
    Json::Object data;
    data.emplace_back("target", Json::string("next-turn"));
    data.emplace_back("start", Json::integer(0));
    data.emplace_back("inserted", Json::array(std::move(inserted)));
    send_event(session, "agent/inbox/spliced",
               Json::object(std::move(data)));
  };
  auto send_assistant = [&](const std::string& session, std::string text) {
    Json::Object text_block;
    text_block.emplace_back("type", Json::string("text"));
    text_block.emplace_back("text", Json::string(std::move(text)));
    Json::Array content;
    content.push_back(Json::object(std::move(text_block)));
    Json::Object message;
    message.emplace_back("role", Json::string("assistant"));
    message.emplace_back("content", Json::array(std::move(content)));
    Json::Object data;
    data.emplace_back("message", Json::object(std::move(message)));
    send_event(session, "assistant/message", Json::object(std::move(data)));
  };
  auto send_turn_end = [&](const std::string& session) {
    Json::Object reason;
    reason.emplace_back("kind", Json::string("completed"));
    Json::Object data;
    data.emplace_back("turn", Json::integer(1));
    data.emplace_back("reason", Json::object(std::move(reason)));
    send_event(session, "turn/end", Json::object(std::move(data)));
  };
  auto send_subagent_edge = [&](const std::string& method,
                                const std::string& session) {
    Json::Object params;
    params.emplace_back("parentSessionId", Json::string(session));
    params.emplace_back("childSessionId", Json::string("child-1"));
    send_notification(method, Json::object(std::move(params)));
  };
  auto send_command_flow = [&](const Json& id, const std::string& session,
                               const std::string& command_id) {
    Json::Object run_data;
    run_data.emplace_back("commandId", Json::string(command_id));
    send_event(session, "command/run", Json::object(std::move(run_data)));
    Json::Object done_data;
    done_data.emplace_back("commandId", Json::string(command_id));
    done_data.emplace_back("kind", Json::string("success"));
    send_event(session, "command/done", Json::object(std::move(done_data)));
    Json::Object completed;
    completed.emplace_back("sessionId", Json::string(session));
    completed.emplace_back("commandId", Json::string(command_id));
    completed.emplace_back("finalResponse",
                           Json::string("command completed"));
    completed.emplace_back("finishReason", Json::string("completed"));
    send_notification("session.query.completed",
                      Json::object(std::move(completed)));
    Json::Object success;
    success.emplace_back("kind", Json::string("success"));
    success.emplace_back("text", Json::string("command completed"));
    Json::Object execution;
    execution.emplace_back("commandId", Json::string(command_id));
    execution.emplace_back("result", Json::object(std::move(success)));
    Json::Object result;
    result.emplace_back("kind", Json::string("command"));
    result.emplace_back("execution", Json::object(std::move(execution)));
    send_response(id, Json::object(std::move(result)));
  };
  auto send_question_request = [&]() {
    Json::Object question;
    question.emplace_back("id", Json::string("q1"));
    question.emplace_back("question", Json::string("Proceed?"));
    Json::Array questions;
    questions.push_back(Json::object(std::move(question)));
    Json::Object params;
    params.emplace_back("requestId", Json::string("q-1"));
    params.emplace_back("sessionId", Json::string("main"));
    params.emplace_back("questions", Json::array(std::move(questions)));
    Json::Object frame;
    frame.emplace_back("jsonrpc", Json::string("2.0"));
    frame.emplace_back("id", Json::string("ask-1"));
    frame.emplace_back("method", Json::string("user-question/ask"));
    frame.emplace_back("params", Json::object(std::move(params)));
    send(Json::object(std::move(frame)));
  };

  std::string working_directory = "/initial";
  int serial = 0;
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line.empty()) continue;
    append_request_log(request_log, line);
    Json frame;
    try {
      frame = cppan::parse(line);
    } catch (const cppan::JsonError&) {
      continue;
    }
    if (!frame.is_object()) continue;
    const Json* method_value = frame.find("method");
    if (method_value == nullptr || !method_value->is_string()) {
      const Json* frame_id = frame.find("id");
      if (frame_id != nullptr && frame_id->is_string() &&
          frame_id->as_string() == "ask-1") {
        if (const char* dump = std::getenv("QUESTION_DUMP");
            dump != nullptr) {
          write_json_atomic(dump, frame);
        }
      }
      continue;
    }
    const std::string method = method_value->as_string();
    const Json* id_ptr = frame.find("id");
    const bool has_id =
        id_ptr != nullptr &&
        (id_ptr->is_string() || id_ptr->is_integer());
    const Json id = has_id ? *id_ptr : Json::null();
    const Json* params_ptr = frame.find("params");
    const Json params = params_ptr != nullptr && params_ptr->is_object()
                            ? *params_ptr
                            : Json::object();

    if (method == "initialize") {
      if (const char* dump = std::getenv("INIT_DUMP"); dump != nullptr) {
        write_json_atomic(dump, params);
      }
      Json::Object server_info;
      server_info.emplace_back("name", Json::string("fake-runtime"));
      Json::Object result;
      result.emplace_back("serverInfo",
                          Json::object(std::move(server_info)));
      send_response(id, Json::object(std::move(result)));
      if (mode == "question") send_question_request();
    } else if (method == "session/prompt") {
      Json::Object result;
      result.emplace_back("messageId", Json::string("literal-input"));
      send_response(id, Json::object(std::move(result)));
    } else if (method == "session/resume") {
      send_response(id, Json::object());
    } else if (method == "session/working-directory/get") {
      Json::Object result;
      result.emplace_back("cwd", Json::string(working_directory));
      send_response(id, Json::object(std::move(result)));
    } else if (method == "session/working-directory/set") {
      if (const Json* path = params.find("path");
          path != nullptr && path->is_string()) {
        working_directory = path->as_string();
      }
      Json::Object result;
      result.emplace_back("cwd", Json::string(working_directory));
      send_response(id, Json::object(std::move(result)));
    } else if (method == "session/query") {
      const Json* session_field = params.find("sessionId");
      const std::string session =
          session_field != nullptr && session_field->is_string()
              ? session_field->as_string()
              : std::string();
      std::string text;
      if (const Json* blocks = params.find("contentBlocks");
          blocks != nullptr && blocks->is_array()) {
        for (const Json& block : blocks->as_array()) {
          if (!block.is_object()) continue;
          const Json* type = block.find("type");
          const Json* content = block.find("text");
          if (type != nullptr && type->is_string() &&
              type->as_string() == "text" && content != nullptr &&
              content->is_string()) {
            text += content->as_string();
          }
        }
      }
      if (text == "/compact") {
        send_command_flow(id, session, "command-1");
      } else if (text == "rpc-error") {
        send_error(id, -32602, "query rejected");
      } else if (text == "bad-route") {
        Json::Object result;
        result.emplace_back("kind", Json::string("unknown"));
        send_response(id, Json::object(std::move(result)));
      } else if (text == "bad-execution") {
        Json::Object execution;
        execution.emplace_back("commandId", Json::string("c"));
        Json::Object result;
        result.emplace_back("kind", Json::string("command"));
        result.emplace_back("execution", Json::object(std::move(execution)));
        send_response(id, Json::object(std::move(result)));
      } else if (text == "hold-command") {
        // Intentionally no response until released; used only for timeouts.
      } else {
        ++serial;
        const std::string message = "message-" + std::to_string(serial);
        Json::Object result;
        result.emplace_back("kind", Json::string("prompt"));
        result.emplace_back("messageId", Json::string(message));
        send_response(id, Json::object(std::move(result)));
        send_inbox(session, message);
        if (mode == "tree") {
          send_subagent_edge("subagent.started", session);
          send_assistant("child-1", "child answer");
          send_subagent_edge("subagent.finished", session);
          send_assistant("other-session", "other answer");
        }
        send_assistant(session, "answer: " + text);
        send_turn_end(session);
        send_status(session, "idle");
      }
    } else if (method == "barrier") {
      send_response(id, Json::object());
    } else if (method == "request-with-notice") {
      Json::Object notice;
      notice.emplace_back("value", Json::integer(2));
      send_notification("custom.progress", Json::object(std::move(notice)));
      send_response(id, Json::object());
    } else if (method == "emit-notice") {
      if (has_id) send_response(id, Json::object());
      Json::Object notice;
      notice.emplace_back("value", Json::integer(1));
      send_notification("custom.notice", Json::object(std::move(notice)));
    } else if (method == "scalar-response") {
      send_response(id, Json::string("hello"));
    } else if (method == "slow-noop") {
      // Intentionally no response.
    } else if (method == "release" || method == "disconnect") {
      send_response(id, Json::object());
      if (method == "disconnect") break;
    } else if (method == "shutdown") {
      send_response(id, Json::object());
      break;
    } else if (has_id) {
      send_error(id, -32601, "unknown method");
    }
  }
  return 0;
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

void test_service_prompt_run() {
  TempDir directory;
  const fs::path init_dump = directory.path / "init.json";
  const fs::path env_dump = directory.path / "env.json";
  const fs::path argv_dump = directory.path / "argv.json";
  const fs::path request_log = directory.path / "requests.jsonl";
  AgentHarnessConfig config;
  config.cwd = directory.path.string();
  config.model = "deepseek-v4-flash";
  config.reasoning_effort = "max";
  config.max_tokens = 4096;
  config.approval_requests = true;
  config.base_url = "http://127.0.0.1:4321";
  config.api_key = "env-key";
  config.env = {
      {"INIT_DUMP", init_dump.string()},
      {"ENV_DUMP", env_dump.string()},
      {"ENV_DUMP_KEYS", "DEEPSEEK_API_KEY,DEEPSEEK_BASE_URL,DSH_HOME"},
      {"ARGV_DUMP", argv_dump.string()},
      {"REQUEST_LOG", request_log.string()},
  };

  AgentHarness harness(config, launch_args("basic"));
  std::vector<Notification> callback_notifications;
  RunOptions options;
  options.session_id = "main";
  options.on_notification = [&](const Notification& notification) {
    callback_notifications.push_back(notification);
  };
  const RunResult result = harness.run("say hello", options);
  expect(result.session_id == "main", "prompt result keeps session id");
  expect(result.final_response == "answer: say hello",
         "prompt result projects final response");
  expect(result.finish_reason.has_value() &&
             *result.finish_reason == "completed",
         "prompt result projects finish reason");
  expect(result.events.size() == 3, "prompt events exclude non-session rows");
  if (result.events.size() == 3) {
    expect(is_string_field(result.events[0], "type", "agent/inbox/spliced"),
           "first root event is the admission receipt");
    expect(is_string_field(result.events[1], "type", "assistant/message"),
           "assistant message is a root event");
    expect(is_string_field(result.events[2], "type", "turn/end"),
           "turn/end is the last root event");
  }
  expect(result.notifications.size() == callback_notifications.size(),
         "callback observes every recorded notification");
  for (std::size_t i = 0;
       i < result.notifications.size() &&
       i < callback_notifications.size();
       ++i) {
    expect(result.notifications[i].method ==
               callback_notifications[i].method &&
               result.notifications[i].payload ==
                   callback_notifications[i].payload,
           "callback notification matches recorded notification");
  }
  Session session = harness.start_session("main");
  expect(session.get_working_directory() == "/initial",
         "get_working_directory returns runtime directory");
  expect(session.set_working_directory("/next") == "/next",
         "set_working_directory returns updated directory");
  expect(session.get_working_directory() == "/next",
         "working directory persists in runtime");

  const Json init = read_json(init_dump);
  expect(is_string_field(init, "provider", "deepseek-official"),
         "initialize uses default provider");
  expect(is_string_field(init, "model", "deepseek-v4-flash"),
         "initialize uses configured model");
  expect(is_string_field(init, "reasoningEffort", "max"),
         "initialize forwards reasoning effort");
  const Json* max_tokens = field(init, "maxTokens");
  expect(max_tokens != nullptr && max_tokens->is_integer() &&
             max_tokens->as_int() == 4096,
         "initialize forwards max tokens");
  const Json* approval = field(init, "approvalRequests");
  expect(approval != nullptr && approval->is_bool() &&
             approval->as_bool(),
         "initialize forwards approval request opt-in");
  expect(init.find("capabilities") == nullptr,
         "initialize omits user-question capability without handler");
  expect(is_string_field(init, "cwd",
                         fs::weakly_canonical(directory.path).string()),
         "initialize resolves cwd");

  const Json env = read_json(env_dump);
  expect(is_string_field(env, "DEEPSEEK_API_KEY", "env-key"),
         "api_key env override reaches runtime");
  expect(is_string_field(env, "DEEPSEEK_BASE_URL",
                         "http://127.0.0.1:4321"),
         "base_url env override reaches runtime");
  const char* inherited_home = std::getenv("DSH_HOME");
  const Json* dumped_home = field(env, "DSH_HOME");
  const bool home_matches =
      inherited_home == nullptr
          ? dumped_home != nullptr && dumped_home->is_null()
          : dumped_home != nullptr && dumped_home->is_string() &&
                dumped_home->as_string() == inherited_home;
  expect(home_matches, "DSH_HOME stays untouched with launch args");
  expect(is_string_field(env, "_CWD",
                         fs::weakly_canonical(directory.path).string()),
         "runtime cwd resolves config cwd");

  const Json argv = read_json(argv_dump);
  const std::vector<std::string> expected_args = launch_args("basic");
  expect(argv.is_array() && argv.size() == expected_args.size(),
         "launch args reach runtime unchanged");
  if (argv.is_array()) {
    for (std::size_t i = 0; i < expected_args.size() &&
                            i < argv.as_array().size();
         ++i) {
      const Json& item = argv.as_array()[i];
      expect(item.is_string() &&
                 item.as_string() == expected_args[i],
             "launch arg matches");
    }
  }
  const auto queries = frames_for_method(request_log, "session/query");
  expect(queries.size() == 1, "one session/query frame logged");
  if (!queries.empty()) {
    const Json* params = queries[0].find("params");
    expect(params != nullptr && is_string_field(*params, "sessionId", "main"),
           "session/query keeps session id");
    const Json* blocks =
        params == nullptr ? nullptr : params->find("contentBlocks");
    expect(blocks != nullptr && blocks->is_array() &&
               blocks->size() == 1,
           "session/query sends one text block");
    if (blocks != nullptr && blocks->is_array() && !blocks->as_array().empty()) {
      expect(is_string_field(blocks->as_array()[0], "type", "text") &&
                 is_string_field(blocks->as_array()[0], "text", "say hello"),
             "session/query text block keeps input text");
    }
    expect(params != nullptr && params->find("timeZone") == nullptr,
           "session/query omits timeZone when unset");
  }
  harness.close();
  bool closed = false;
  try {
    harness.client().notify("x", Json::object());
  } catch (const TransportClosedError& error) {
    closed = std::string(error.what()) == "dsh runtime is not running";
  }
  expect(closed, "notify after close reports runtime not running");
}

void test_command_run_and_session_options() {
  TempDir directory;
  const fs::path request_log = directory.path / "requests.jsonl";
  AgentHarnessConfig config;
  config.cwd = directory.path.string();
  config.env = {{"REQUEST_LOG", request_log.string()}};
  AgentHarness harness(config, launch_args("basic"));

  std::vector<Notification> callback_notifications;
  RunOptions compact_options;
  compact_options.session_id = "main";
  compact_options.on_notification = [&](const Notification& notification) {
    callback_notifications.push_back(notification);
  };
  const RunResult command = harness.run("/compact", compact_options);
  expect(command.session_id == "main", "command result keeps session id");
  expect(command.final_response == "command completed",
         "command result uses completed final response");
  expect(command.finish_reason.has_value() &&
             *command.finish_reason == "completed",
         "command result uses completed finish reason");
  expect(command.events.size() == 2 &&
             is_string_field(command.events[0], "type", "command/run") &&
             is_string_field(command.events[1], "type", "command/done"),
         "command result records command lifecycle events");
  expect(command.notifications.size() == 2,
         "command result records lifecycle notifications");
  expect(callback_notifications.size() == command.notifications.size(),
         "command callback observes lifecycle notifications");

  RunOptions zoned_options;
  zoned_options.session_id = "main";
  zoned_options.time_zone = "UTC";
  const RunResult zoned = harness.run("hello tz", zoned_options);
  expect(zoned.final_response == "answer: hello tz",
         "ordinary run with time zone returns response");

  Session resumed =
      harness.resume_session("main", ResumeSessionOptions{"plan"});
  expect(resumed.id() == "main", "resume_session returns named handle");
  harness.client().resume_session("main");
  expect(true, "resume without options");

  Session first = harness.start_session();
  Session second = harness.start_session();
  expect(first.id().rfind("session-", 0) == 0 && first.id().size() == 40,
         "generated session id shape");
  expect(first.id() != second.id(), "generated session ids are distinct");

  const auto queries = frames_for_method(request_log, "session/query");
  expect(queries.size() == 2, "two query frames logged");
  if (queries.size() == 2) {
    const Json* compact_params = queries[0].find("params");
    const Json* compact_blocks =
        compact_params == nullptr ? nullptr
                                  : compact_params->find("contentBlocks");
    expect(compact_blocks != nullptr && compact_blocks->is_array() &&
               !compact_blocks->as_array().empty() &&
               is_string_field(compact_blocks->as_array()[0], "type", "text") &&
               is_string_field(compact_blocks->as_array()[0], "text",
                               "/compact"),
           "slash text is forwarded as a literal content block");
    const Json* zoned_params = queries[1].find("params");
    expect(zoned_params != nullptr &&
               is_string_field(*zoned_params, "timeZone", "UTC"),
           "session/query forwards time zone");
  }
  const auto resumes = frames_for_method(request_log, "session/resume");
  expect(resumes.size() == 2, "two resume frames logged");
  if (resumes.size() == 2) {
    const Json* first_params = resumes[0].find("params");
    const Json* second_params = resumes[1].find("params");
    expect(first_params != nullptr &&
               is_string_field(*first_params, "sessionId", "main") &&
               is_string_field(*first_params, "permissionMode", "plan"),
           "resume forwards permission mode");
    expect(second_params != nullptr &&
               is_string_field(*second_params, "sessionId", "main") &&
               second_params->find("permissionMode") == nullptr,
           "resume omits permission mode when unset");
  }
}

void test_session_outlives_harness() {
  TempDir directory;
  AgentHarnessConfig config;
  config.cwd = directory.path.string();
  Session session = [&config]() {
    AgentHarness harness(config, launch_args("basic"));
    return harness.start_session("main");
  }();
  const RunResult result = session.run("session lifetime");
  expect(result.session_id == "main" &&
             result.final_response == "answer: session lifetime",
         "Session keeps its harness runtime alive");
  expect(session.harness().config().cwd.has_value() &&
             *session.harness().config().cwd == config.cwd,
         "Session retains harness configuration");
  expect(session.get_working_directory() == "/initial",
         "Session handle remains usable after original harness scope");
}

void test_tree_notifications() {
  TempDir directory;
  AgentHarnessConfig config;
  config.cwd = directory.path.string();
  AgentHarness harness(config, launch_args("tree"));
  std::vector<Notification> callback_notifications;
  RunOptions options;
  options.session_id = "main";
  options.on_notification = [&](const Notification& notification) {
    callback_notifications.push_back(notification);
  };
  const RunResult result = harness.run("branch", options);
  expect(result.final_response == "answer: branch",
         "tree run projects root final response");
  expect(result.events.size() == 3,
         "child session events do not pollute root events");
  int assistant_events = 0;
  for (const Json& event : result.events) {
    if (is_string_field(event, "type", "assistant/message")) {
      ++assistant_events;
    }
  }
  expect(assistant_events == 1, "only root assistant message is projected");
  bool child_seen = false;
  bool other_seen = false;
  bool started_seen = false;
  bool finished_seen = false;
  for (const Notification& notification : result.notifications) {
    if (notification.method == "subagent.started") started_seen = true;
    if (notification.method == "subagent.finished") finished_seen = true;
    const Json* session = notification.payload.find("sessionId");
    if (session != nullptr && session->is_string()) {
      if (session->as_string() == "child-1") child_seen = true;
      if (session->as_string() == "other-session") other_seen = true;
    }
  }
  expect(started_seen && finished_seen,
         "subagent lifecycle edges reach the parent subscription");
  expect(child_seen, "descendant session events reach the parent subscription");
  expect(!other_seen, "unrelated session events are filtered out");
  expect(result.notifications.size() == callback_notifications.size(),
         "tree callback observes every recorded notification");
}

void test_observer_error_releases_subscription() {
  TempDir directory;
  AgentHarnessConfig config;
  config.cwd = directory.path.string();
  config.request_timeout_seconds = 2.0;
  AgentHarness harness(config, launch_args("basic"));
  RunOptions options;
  options.session_id = "main";
  options.on_notification = [](const Notification&) {
    throw std::runtime_error("observer boom");
  };
  bool threw = false;
  try {
    (void)harness.run("hello", options);
  } catch (const std::runtime_error& error) {
    threw = std::string(error.what()) == "observer boom";
  }
  expect(threw, "observer error propagates out of run");
  RequestOptions barrier_options;
  barrier_options.timeout_seconds = 2.0;
  const JsonValue barrier =
      harness.client().request("barrier", Json::object(), barrier_options);
  expect(barrier.is_object(), "runtime remains usable after observer error");
}

void test_initialize_timeout_and_crash_diagnostics() {
  TempDir directory;
  {
    oh_my_agent_sdk::runtime::HarnessConfig config;
    config.cwd = directory.path.string();
    config.profile = "web";
    config.initialize_timeout_seconds = 0.1;
    HarnessClient client(config, launch_args("hang"));
    client.start();
    const auto started = Clock::now();
    bool timed_out = false;
    try {
      InitializeOptions options;
      options.cwd = directory.path.string();
      options.provider = "p";
      options.model = "m";
      (void)client.initialize(options);
    } catch (const TimeoutError& error) {
      const std::string text = error.what();
      timed_out = text.find("initialize timed out waiting for dsh runtime") !=
                      std::string::npos &&
                  text.find("bridge is still starting") != std::string::npos &&
                  text.find("profile 'web'") != std::string::npos;
    }
    expect(timed_out, "initialize timeout reports stderr and profile");
    const auto elapsed =
        std::chrono::duration<double>(Clock::now() - started).count();
    expect(elapsed < 3.0, "initialize timeout reaps runtime promptly");
    client.close();
  }
  {
    oh_my_agent_sdk::runtime::HarnessConfig config;
    config.cwd = directory.path.string();
    config.request_timeout_seconds = 2.0;
    HarnessClient client(config, launch_args("crash"));
    client.start();
    bool reported = false;
    try {
      InitializeOptions options;
      options.cwd = directory.path.string();
      options.provider = "p";
      options.model = "m";
      (void)client.initialize(options);
    } catch (const HarnessError& error) {
      reported =
          std::string(error.what()).find("fatal bridge exploded") !=
          std::string::npos;
    }
    expect(reported, "crash error includes stderr tail");
    client.close();
  }
}

void test_launch_exec_failure_reports_start_error() {
  TempDir directory;
  const fs::path script = directory.path / "bad-runtime";
  {
    std::ofstream output(script);
    output << "#!/definitely/not/a/real/interpreter\n";
  }
  std::error_code error;
  fs::permissions(script, fs::perms::owner_all,
                  fs::perm_options::replace, error);
  expect(!error, "bad runtime script is executable");
  HarnessConfig config;
  config.cwd = directory.path.string();
  config.dsh_bin = script.string();
  HarnessClient client(config);
  bool rejected = false;
  std::string message;
  const auto started = Clock::now();
  try {
    client.start();
  } catch (const std::runtime_error& failure) {
    rejected = true;
    message = failure.what();
  }
  const double elapsed =
      std::chrono::duration<double>(Clock::now() - started).count();
  expect(rejected, "exec failure is reported by start()");
  expect(message.find("Cannot execute") != std::string::npos &&
             message.find("bad-runtime") != std::string::npos,
         "exec failure names the executable");
  expect(elapsed < 2.0, "exec failure fails before initialize timeout");
}

void test_handler_cancellation_on_close() {
  TempDir directory;
  const fs::path question_dump = directory.path / "question.json";
  AgentHarnessConfig config;
  config.cwd = directory.path.string();
  config.env = {{"QUESTION_DUMP", question_dump.string()}};
  std::atomic<bool> entered{false};
  std::atomic<bool> cancelled{false};
  config.on_user_question = [&](const UserQuestionRequest&,
                                CancellationToken& token) -> JsonValue {
    entered.store(true);
    cancelled.store(token.wait_for(5.0));
    return cppan::parse(R"({"answers":[]})");
  };
  AgentHarness harness(config, launch_args("question"));
  harness.start();
  const auto deadline = Clock::now() + std::chrono::seconds(3);
  while (!entered.load() && Clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  expect(entered.load(), "handler entered before close");
  const auto started = Clock::now();
  harness.close();
  const auto elapsed =
      std::chrono::duration<double>(Clock::now() - started).count();
  expect(elapsed < 3.0, "close completes with cooperative cancellation");
  expect(cancelled.load(), "close signals the cancellation token");
  expect(!fs::exists(question_dump),
         "late cancelled answer is not written to runtime");
}

void test_handler_can_close_runtime() {
  TempDir directory;
  AgentHarnessConfig config;
  config.cwd = directory.path.string();
  std::atomic<bool> entered{false};
  std::atomic<bool> release{false};
  std::atomic<bool> closed_from_handler{false};
  std::atomic<double> close_seconds{0.0};
  AgentHarness* harness_ptr = nullptr;
  config.on_user_question = [&](const UserQuestionRequest&,
                                CancellationToken&) -> JsonValue {
    entered.store(true);
    while (!release.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto started = Clock::now();
    harness_ptr->close();
    close_seconds.store(
        std::chrono::duration<double>(Clock::now() - started).count());
    closed_from_handler.store(true);
    return cppan::parse(R"({"answers":[]})");
  };
  AgentHarness harness(config, launch_args("question"));
  harness_ptr = &harness;
  harness.start();
  const auto deadline = Clock::now() + std::chrono::seconds(3);
  while (!entered.load() && Clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  expect(entered.load(), "handler entered before close from handler");
  release.store(true);
  const auto done_deadline = Clock::now() + std::chrono::seconds(3);
  while (!closed_from_handler.load() && Clock::now() < done_deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  expect(closed_from_handler.load(),
         "handler thread returns after closing runtime");
  expect(close_seconds.load() < 0.4,
         "handler does not wait for its own completion grace period");
  harness.close();
}

void test_low_level_client() {
  TempDir directory;
  const fs::path init_dump = directory.path / "init.json";
  const fs::path request_log = directory.path / "requests.jsonl";
  oh_my_agent_sdk::runtime::HarnessConfig config;
  config.cwd = directory.path.string();
  config.request_timeout_seconds = 2.0;
  config.env = {
      {"INIT_DUMP", init_dump.string()},
      {"REQUEST_LOG", request_log.string()},
  };
  HarnessClient client(config, launch_args("basic"));
  client.close();
  client.close();
  client.start();
  bool closed_before_start = false;
  try {
    HarnessClient unstarted(
        oh_my_agent_sdk::runtime::HarnessConfig{},
        launch_args("basic"));
    unstarted.notify("x", Json::object());
  } catch (const TransportClosedError& error) {
    closed_before_start =
        std::string(error.what()) == "dsh runtime is not running";
  }
  expect(closed_before_start, "notify before start reports runtime not running");

  InitializeOptions init_options;
  init_options.cwd = directory.path.string();
  init_options.provider = "p";
  init_options.model = "m";
  const InitializeResponse initialized = client.initialize(init_options);
  expect(initialized.server_info.has_value() &&
             initialized.server_info->name.has_value() &&
             *initialized.server_info->name == "fake-runtime",
         "initialize decodes serverInfo");

  auto blocked = client.subscribe_notifications(
      [](const Notification&) { return false; });
  bool notification_timeout = false;
  try {
    (void)blocked.next(0.05);
  } catch (const TimeoutError& error) {
    notification_timeout =
        std::string(error.what()) ==
        "timed out waiting for an SDK notification";
  }
  expect(notification_timeout, "subscription timeout is local");
  blocked.close();

  auto all = client.subscribe_notifications();
  client.notify("emit-notice", Json::object());
  const Notification notice = all.next(2.0);
  expect(notice.method == "custom.notice" &&
             field(notice.payload, "value") != nullptr &&
             field(notice.payload, "value")->as_int() == 1,
         "subscription receives filtered notification");
  all.close();

  auto broken = client.subscribe_notifications(
      [](const Notification&) -> bool {
        throw std::runtime_error("bad filter");
      });
  auto healthy = client.subscribe_notifications();
  client.notify("emit-notice", Json::object());
  const Notification delivered = healthy.next(2.0);
  expect(delivered.method == "custom.notice",
         "healthy subscription survives another filter failure");
  bool filter_threw = false;
  try {
    (void)broken.next(1.0);
  } catch (const std::runtime_error& error) {
    filter_threw = std::string(error.what()) == "bad filter";
  }
  expect(filter_threw, "filter failure is contained to its subscription");
  healthy.close();
  broken.close();

  std::vector<Notification> observed;
  RequestOptions observed_options;
  observed_options.timeout_seconds = 2.0;
  observed_options.on_notification = [&](const Notification& notification) {
    observed.push_back(notification);
  };
  const JsonValue observed_response = client.request(
      "request-with-notice", Json::object(), observed_options);
  expect(observed_response.is_object(),
         "request with notification callback returns response");
  expect(observed.size() == 1 &&
             observed[0].method == "custom.progress" &&
             field(observed[0].payload, "value") != nullptr &&
             field(observed[0].payload, "value")->as_int() == 2,
         "request drains temporary notification subscription");

  const QueryResponse query = client.session_query(
      "s1", "hello", std::optional<std::string>("UTC"));
  const auto* receipt = std::get_if<PromptReceipt>(&query);
  expect(receipt != nullptr && receipt->message_id == "message-1",
         "session_query returns prompt receipt");

  PromptOptions prompt_options;
  prompt_options.time_zone = "Asia/Shanghai";
  const Json::Object slash_block{
      {"type", Json::string("text")},
      {"text", Json::string("/compact")},
  };
  const std::string prompt_id = client.session_prompt(
      "s1", {Json::object(slash_block)}, prompt_options);
  expect(prompt_id == "literal-input",
         "session_prompt returns accepted message id");

  expect(client.get_working_directory("s1") == "/initial",
         "get_working_directory returns initial directory");
  expect(client.set_working_directory("s1", "/work") == "/work",
         "set_working_directory returns set directory");

  client.resume_session("s1", ResumeSessionOptions{"plan"});
  client.resume_session("s1");

  bool bad_route = false;
  try {
    (void)client.session_query("s1", "bad-route");
  } catch (const SdkProtocolError& error) {
    bad_route =
        std::string(error.what()).find("requires a prompt messageId") !=
        std::string::npos;
  }
  expect(bad_route, "session_query rejects unknown routing result");
  bool bad_execution = false;
  try {
    (void)client.session_query("s1", "bad-execution");
  } catch (const SdkProtocolError& error) {
    bad_execution =
        std::string(error.what()) ==
        "session/query returned an invalid command result";
  }
  expect(bad_execution, "session_query rejects invalid command result");

  bool rpc_error = false;
  try {
    (void)client.session_query("s1", "rpc-error");
  } catch (const JsonRpcError& error) {
    rpc_error = error.code() == -32602 &&
                error.message() == "query rejected";
  }
  expect(rpc_error, "JSON-RPC error is surfaced with code and message");

  bool scalar_validation = false;
  try {
    (void)client.request("scalar-response", Json::object());
  } catch (const ValidationError& error) {
    scalar_validation =
        std::string(error.what()).find("must be a JSON object") !=
        std::string::npos;
  }
  expect(scalar_validation, "request rejects non-object response");

  RequestOptions timeout_options;
  timeout_options.timeout_seconds = 0.2;
  bool request_timeout = false;
  try {
    (void)client.request("slow-noop", Json::object(), timeout_options);
  } catch (const TimeoutError& error) {
    request_timeout =
        std::string(error.what()).find(
            "slow-noop timed out waiting for dsh runtime") !=
        std::string::npos;
  }
  expect(request_timeout, "request timeout raises TimeoutError");
  RequestOptions barrier_options;
  barrier_options.timeout_seconds = 2.0;
  expect(client.request("barrier", Json::object(), barrier_options)
             .is_object(),
         "runtime stays responsive after a request timeout");

  const auto queries = frames_for_method(request_log, "session/query");
  expect(queries.size() == 4, "query frames logged");
  if (!queries.empty()) {
    const Json* params = queries[0].find("params");
    expect(params != nullptr && is_string_field(*params, "timeZone", "UTC") &&
               is_string_field(*params, "sessionId", "s1"),
           "session_query forwards time zone and session id");
  }
  const auto prompts = frames_for_method(request_log, "session/prompt");
  expect(prompts.size() == 1, "prompt frame logged");
  if (!prompts.empty()) {
    const Json* params = prompts[0].find("params");
    expect(params != nullptr &&
               is_string_field(*params, "timeZone", "Asia/Shanghai"),
           "session_prompt forwards time zone");
    const Json* blocks =
        params == nullptr ? nullptr : params->find("contentBlocks");
    expect(blocks != nullptr && blocks->is_array() &&
               blocks->size() == 1 &&
               is_string_field(blocks->as_array()[0], "text", "/compact"),
           "session_prompt keeps slash text literal");
  }
  const auto resumes = frames_for_method(request_log, "session/resume");
  expect(resumes.size() == 2, "resume frames logged");
  if (resumes.size() == 2) {
    const Json* first_params = resumes[0].find("params");
    const Json* second_params = resumes[1].find("params");
    expect(first_params != nullptr &&
               is_string_field(*first_params, "permissionMode", "plan"),
           "resume forwards permission mode");
    expect(second_params != nullptr &&
               second_params->find("permissionMode") == nullptr,
           "resume omits permission mode when unset");
  }

  client.close();
  client.close();
  bool notify_closed = false;
  try {
    client.notify("x", Json::object());
  } catch (const TransportClosedError& error) {
    notify_closed =
        std::string(error.what()) == "dsh runtime is not running";
  }
  expect(notify_closed, "notify after close reports runtime not running");
}

void test_user_question_handler() {
  TempDir directory;
  const fs::path question_dump = directory.path / "question.json";
  const fs::path init_dump = directory.path / "init.json";
  AgentHarnessConfig config;
  config.cwd = directory.path.string();
  config.env = {
      {"QUESTION_DUMP", question_dump.string()},
      {"INIT_DUMP", init_dump.string()},
  };
  std::atomic<bool> called{false};
  config.on_user_question = [&](const UserQuestionRequest& request,
                                CancellationToken& token) -> JsonValue {
    called.store(true);
    expect(request.request_id == "q-1", "handler receives requestId");
    expect(request.session_id == "main", "handler receives sessionId");
    expect(request.questions.size() == 1 &&
               is_string_field(request.questions[0], "id", "q1") &&
               is_string_field(request.questions[0], "question",
                               "Proceed?"),
           "handler receives question metadata");
    expect(!token.is_set(), "handler sees live cancellation token");
    UserQuestionAnswer answer;
    UserQuestionAnswerItem item;
    item.id = "q1";
    item.selected = {"Yes"};
    item.custom = "more";
    answer.answers.push_back(item);
    return answer.to_json();
  };
  AgentHarness harness(config, launch_args("question"));
  harness.start();
  Json response;
  const bool received = wait_for_json(question_dump, 3000, response);
  expect(received, "handler answer is written back to runtime");
  if (received) {
    expect(is_string_field(response, "jsonrpc", "2.0") &&
               is_string_field(response, "id", "ask-1"),
           "answer frame targets the question request");
    const Json* result = response.find("result");
    expect(result != nullptr &&
               *result == cppan::parse(
                              R"({"answers":[{"id":"q1","selected":["Yes"],"custom":"more"}]})"),
           "answer wire shape matches the domain model");
  }
  expect(called.load(), "user-question handler ran");
  const Json init = read_json(init_dump);
  const Json* capabilities = init.find("capabilities");
  expect(capabilities != nullptr &&
             capabilities->find("userQuestions") != nullptr &&
             capabilities->find("userQuestions")->is_bool() &&
             capabilities->find("userQuestions")->as_bool(),
         "initialize advertises user-question capability");
  RequestOptions barrier_options;
  barrier_options.timeout_seconds = 2.0;
  expect(harness.client()
             .request("barrier", Json::object(), barrier_options)
             .is_object(),
         "reader remains usable after a question answer");
}

void test_user_question_handler_failure() {
  TempDir directory;
  const fs::path question_dump = directory.path / "question.json";
  AgentHarnessConfig config;
  config.cwd = directory.path.string();
  config.env = {{"QUESTION_DUMP", question_dump.string()}};
  config.on_user_question = [](const UserQuestionRequest&,
                               CancellationToken&) -> JsonValue {
    throw std::runtime_error("handler boom");
  };
  AgentHarness harness(config, launch_args("question"));
  harness.start();
  Json response;
  const bool received = wait_for_json(question_dump, 3000, response);
  expect(received, "handler failure is written back to runtime");
  if (received) {
    const Json* error = response.find("error");
    expect(error != nullptr && error->is_object(),
           "handler failure sends an error frame");
    if (error != nullptr && error->is_object()) {
      const Json* code = error->find("code");
      expect(code != nullptr && code->is_integer() &&
                 code->as_int() == -32603,
             "handler failure uses -32603");
      expect(is_string_field(*error, "message", "handler boom"),
             "handler failure preserves message");
    }
  }
  RequestOptions barrier_options;
  barrier_options.timeout_seconds = 2.0;
  expect(harness.client()
             .request("barrier", Json::object(), barrier_options)
             .is_object(),
         "reader remains usable after a handler failure");
}

void test_incoming_request_without_handler() {
  TempDir directory;
  const fs::path question_dump = directory.path / "question.json";
  const fs::path init_dump = directory.path / "init.json";
  AgentHarnessConfig config;
  config.cwd = directory.path.string();
  config.env = {
      {"QUESTION_DUMP", question_dump.string()},
      {"INIT_DUMP", init_dump.string()},
  };
  AgentHarness harness(config, launch_args("question"));
  harness.start();
  const Json init = read_json(init_dump);
  expect(init.find("capabilities") == nullptr,
         "initialize omits capability without handler");
  const IncomingRequest incoming = harness.client().next_request();
  expect(incoming.id.is_string() && incoming.id.as_string() == "ask-1",
         "next_request returns runtime request id");
  expect(incoming.method == "user-question/ask",
         "next_request returns runtime method");
  expect(is_string_field(incoming.payload, "requestId", "q-1"),
         "next_request carries request payload");
  Json::Object data;
  data.emplace_back("detail", Json::integer(1));
  harness.client().respond_error(incoming.id, -32000, "denied",
                                 Json::object(std::move(data)));
  Json response;
  const bool received = wait_for_json(question_dump, 3000, response);
  expect(received, "manual error response reaches runtime");
  if (received) {
    const Json* error = response.find("error");
    expect(error != nullptr && error->is_object() &&
               is_string_field(*error, "message", "denied"),
           "manual error response carries message");
    if (error != nullptr && error->is_object()) {
      const Json* code = error->find("code");
      const Json* detail = error->find("data");
      expect(code != nullptr && code->is_integer() &&
                 code->as_int() == -32000,
             "manual error response carries code");
      expect(detail != nullptr &&
                 detail->find("detail") != nullptr &&
                 detail->find("detail")->as_int() == 1,
             "manual error response carries data");
    }
  }
}

void test_saved_route_and_default_launch() {
  TempDir directory;
  const fs::path init_dump = directory.path / "init.json";
  const fs::path argv_dump = directory.path / "argv.json";
  const fs::path env_dump = directory.path / "env.json";
  const fs::path patch_path = directory.path / "patch.yaml";
  {
    std::ofstream output(patch_path);
    output << "patch: true\n";
  }
  const fs::path home_path = directory.path / "home";
  AgentHarnessConfig config;
  config.cwd = directory.path.string();
  config.dsh_bin = self_executable();
  config.dsh_home = home_path.string();
  config.patches = {patch_path.string()};
  config.env = {
      {"INIT_DUMP", init_dump.string()},
      {"ARGV_DUMP", argv_dump.string()},
      {"ENV_DUMP", env_dump.string()},
      {"ENV_DUMP_KEYS", "DSH_HOME"},
      {"SAVED_ROUTE_ROWS",
       R"([{"id":"saved-model","provider":"saved-provider","default":true}])"},
  };
  AgentHarness harness(config);
  RunOptions options;
  options.session_id = "main";
  const RunResult result = harness.run("route", options);
  expect(result.final_response == "answer: route",
         "default-launch runtime completes run");
  const Json init = read_json(init_dump);
  expect(is_string_field(init, "provider", "saved-provider") &&
             is_string_field(init, "model", "saved-model"),
         "saved default route supplies provider and model");
  const Json env = read_json(env_dump);
  expect(is_string_field(
             env, "DSH_HOME",
             fs::weakly_canonical(home_path).string()),
         "dsh_home resolves into DSH_HOME env");
  const Json argv = read_json(argv_dump);
  expect(argv.is_array() && argv.size() == 5,
         "default launch passes profile and patch flags");
  if (argv.is_array() && argv.size() == 5) {
    expect(argv.as_array()[0].is_string() &&
               argv.as_array()[0].as_string() ==
                   fs::weakly_canonical(*config.dsh_bin).string(),
           "default launch uses dsh_bin");
    expect(argv.as_array()[1].is_string() &&
               argv.as_array()[1].as_string() == "--profile" &&
               argv.as_array()[2].is_string() &&
               argv.as_array()[2].as_string() == "sdk",
           "default launch passes sdk profile");
    expect(argv.as_array()[3].is_string() &&
               argv.as_array()[3].as_string() == "--patch" &&
               argv.as_array()[4].is_string() &&
               argv.as_array()[4].as_string() ==
                   fs::weakly_canonical(patch_path).string(),
           "default launch passes resolved patch path");
  }
}

void test_saved_route_fallback() {
  TempDir directory;
  const fs::path init_dump = directory.path / "init.json";
  AgentHarnessConfig config;
  config.cwd = directory.path.string();
  config.dsh_bin = self_executable();
  config.env = {
      {"INIT_DUMP", init_dump.string()},
      {"SAVED_ROUTE_FAIL", "1"},
  };
  AgentHarness harness(config);
  RunOptions options;
  options.session_id = "main";
  const RunResult result = harness.run("fallback", options);
  expect(result.final_response == "answer: fallback",
         "fallback route completes run");
  const Json init = read_json(init_dump);
  expect(is_string_field(init, "provider", "deepseek-official") &&
             is_string_field(init, "model", "deepseek-flash"),
         "failed saved-route probe falls back to built-in defaults");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 3 && std::string_view(argv[1]) == "--fake-runtime") {
    return fake_runtime(argc, argv);
  }
  if (argc >= 3 && std::string_view(argv[1]) == "data" &&
      std::string_view(argv[2]) == "models") {
    return fake_data_models();
  }
  if (argc >= 2 && std::string_view(argv[1]).rfind("--", 0) == 0) {
    return fake_runtime(argc, argv);
  }
  test_service_prompt_run();
  test_session_outlives_harness();
  test_command_run_and_session_options();
  test_tree_notifications();
  test_observer_error_releases_subscription();
  test_initialize_timeout_and_crash_diagnostics();
  test_launch_exec_failure_reports_start_error();
  test_handler_cancellation_on_close();
  test_handler_can_close_runtime();
  test_low_level_client();
  test_user_question_handler();
  test_user_question_handler_failure();
  test_incoming_request_without_handler();
  test_saved_route_and_default_launch();
  test_saved_route_fallback();
  if (failures != 0) {
    std::cerr << failures << " failure(s)\n";
    return 1;
  }
  std::cout << "cpp runtime and service tests passed\n";
  return 0;
}
