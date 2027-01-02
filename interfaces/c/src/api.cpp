// C ABI implementation over the C++ core and runtime layers.
#include "oh_my_agent_sdk/c_api.h"

#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

import cppan.json;
import cppan.wire;
import oh_my_agent_sdk.domain.errors;
import oh_my_agent_sdk.domain.models;
import oh_my_agent_sdk.domain.runs;
import oh_my_agent_sdk.runtime.client;
import oh_my_agent_sdk.service.harness;

struct oms_cancellation {
  oh_my_agent_sdk::runtime::CancellationToken *token = nullptr;
};

struct oms_client {
  std::shared_ptr<oh_my_agent_sdk::service::AgentHarness> harness_owner;
  std::unique_ptr<oh_my_agent_sdk::runtime::HarnessClient> owned;
  oh_my_agent_sdk::runtime::HarnessClient *client = nullptr;
};

struct oms_harness {
  std::shared_ptr<oh_my_agent_sdk::service::AgentHarness> harness;
};

struct oms_session {
  std::shared_ptr<oh_my_agent_sdk::service::AgentHarness> harness;
  std::string id;
};

struct oms_subscription {
  oh_my_agent_sdk::runtime::NotificationSubscription subscription;
};

namespace {

using cppan::Json;
using oh_my_agent_sdk::domain::CommandExecution;
using oh_my_agent_sdk::domain::IncomingRequest;
using oh_my_agent_sdk::domain::InitializeResponse;
using oh_my_agent_sdk::domain::JsonObject;
using oh_my_agent_sdk::domain::Notification;
using oh_my_agent_sdk::domain::RunResult;
using oh_my_agent_sdk::domain::UserQuestionRequest;
using oh_my_agent_sdk::runtime::HarnessClient;
using oh_my_agent_sdk::runtime::HarnessConfig;
using oh_my_agent_sdk::runtime::NotificationSubscription;
using oh_my_agent_sdk::runtime::PromptOptions;
using oh_my_agent_sdk::runtime::PromptReceipt;
using oh_my_agent_sdk::runtime::QueryResponse;
using oh_my_agent_sdk::runtime::RequestOptions;
using oh_my_agent_sdk::runtime::SavedRoute;
using oh_my_agent_sdk::runtime::CancellationToken;
using oh_my_agent_sdk::service::AgentHarness;
using oh_my_agent_sdk::service::AgentHarnessConfig;
using oh_my_agent_sdk::service::RunOptions;
using oh_my_agent_sdk::service::Session;

struct CallbackError : oh_my_agent_sdk::domain::HarnessError {
  using HarnessError::HarnessError;
};

char *allocate_string(const std::string &value) {
  char *buffer = static_cast<char *>(std::malloc(value.size() + 1));
  if (buffer == nullptr) throw std::bad_alloc();
  std::memcpy(buffer, value.data(), value.size());
  buffer[value.size()] = '\0';
  return buffer;
}

void write_out(std::string value, char **out) {
  if (out == nullptr) throw std::invalid_argument("output string pointer is required");
  *out = allocate_string(value);
}

void set_error(oms_error *error, int32_t code, std::string message,
               int32_t jsonrpc_code = 0, std::string data_json = {}) {
  if (error == nullptr) return;
  error->code = code;
  error->jsonrpc_code = jsonrpc_code;
  error->message = allocate_string(message);
  error->data_json = data_json.empty() ? nullptr : allocate_string(data_json);
}

int32_t fail(int32_t code, std::string message, oms_error *error,
             int32_t jsonrpc_code = 0, std::string data_json = {}) {
  set_error(error, code, std::move(message), jsonrpc_code, std::move(data_json));
  return code;
}

int32_t capture_exception(oms_error *error) {
  try {
    throw;
  } catch (const CallbackError &exception) {
    return fail(OMS_ERROR_CALLBACK, exception.what(), error);
  } catch (const oh_my_agent_sdk::domain::JsonRpcError &exception) {
    const int32_t code = exception.code().has_value()
                             ? static_cast<int32_t>(*exception.code())
                             : 0;
    std::string data;
    if (!exception.data().is_null()) data = cppan::dump(exception.data());
    return fail(OMS_ERROR_JSON_RPC, exception.message(), error, code,
                std::move(data));
  } catch (const oh_my_agent_sdk::domain::TransportClosedError &exception) {
    return fail(OMS_ERROR_TRANSPORT_CLOSED, exception.what(), error);
  } catch (const oh_my_agent_sdk::domain::ValidationError &exception) {
    return fail(OMS_ERROR_VALIDATION, exception.what(), error);
  } catch (const oh_my_agent_sdk::domain::TimeoutError &exception) {
    return fail(OMS_ERROR_TIMEOUT, exception.what(), error);
  } catch (const oh_my_agent_sdk::domain::SdkProtocolError &exception) {
    return fail(OMS_ERROR_PROTOCOL, exception.what(), error);
  } catch (const oh_my_agent_sdk::domain::HarnessError &exception) {
    return fail(OMS_ERROR_HARNESS, exception.what(), error);
  } catch (const std::invalid_argument &exception) {
    return fail(OMS_ERROR_ARGUMENT, exception.what(), error);
  } catch (const cppan::JsonError &exception) {
    return fail(OMS_ERROR_ARGUMENT, exception.what(), error);
  } catch (const std::bad_alloc &) {
    return fail(OMS_ERROR_INTERNAL, "out of memory", error);
  } catch (const std::exception &exception) {
    const std::string message = exception.what();
    const int32_t code =
        message.find("Unable to locate the `dsh-pi` runtime") != std::string::npos
            ? OMS_ERROR_NOT_FOUND
            : OMS_ERROR_HARNESS;
    return fail(code, message, error);
  } catch (...) {
    return fail(OMS_ERROR_INTERNAL, "unknown native error", error);
  }
}

Json parse_json(std::string_view text, const char *label) {
  if (text.empty()) throw std::invalid_argument(std::string(label) + " must not be empty");
  try {
    return cppan::parse(text);
  } catch (const cppan::JsonError &error) {
    throw std::invalid_argument(std::string(label) + " is not valid JSON: " + error.what());
  }
}

Json parse_object_or_empty(const char *text, const char *label) {
  if (text == nullptr || *text == '\0') return Json::object();
  Json value = parse_json(text, label);
  if (!value.is_object()) throw std::invalid_argument(std::string(label) + " must be a JSON object");
  return value;
}

const Json &require_object(const Json &value, const char *label) {
  if (!value.is_object()) throw std::invalid_argument(std::string(label) + " must be a JSON object");
  return value;
}

const Json &require_field(const Json &object, const char *key, const char *label) {
  const Json *value = object.find(key);
  if (value == nullptr) throw std::invalid_argument(std::string(label) + " requires " + key);
  return *value;
}

std::string require_string(const Json &object, const char *key, const char *label) {
  const Json &value = require_field(object, key, label);
  if (!value.is_string()) throw std::invalid_argument(std::string(label) + " requires string " + key);
  return value.as_string();
}

std::optional<std::string> optional_string(const Json &object, const char *key, const char *label) {
  const Json *value = object.find(key);
  if (value == nullptr || value->is_null()) return std::nullopt;
  if (!value->is_string()) throw std::invalid_argument(std::string(label) + " requires string " + key);
  return value->as_string();
}

std::vector<std::string> string_array(const Json &object, const char *key, const char *label) {
  const Json *value = object.find(key);
  if (value == nullptr || value->is_null()) return {};
  if (!value->is_array()) throw std::invalid_argument(std::string(label) + " requires array " + key);
  std::vector<std::string> result;
  for (const Json &item : value->as_array()) {
    if (!item.is_string()) throw std::invalid_argument(std::string(label) + " " + key + " entries must be strings");
    result.push_back(item.as_string());
  }
  return result;
}

std::optional<std::vector<std::string>> optional_string_array(const Json &object, const char *key, const char *label) {
  const Json *value = object.find(key);
  if (value == nullptr || value->is_null()) return std::nullopt;
  if (!value->is_array()) throw std::invalid_argument(std::string(label) + " requires array " + key);
  std::vector<std::string> result;
  for (const Json &item : value->as_array()) {
    if (!item.is_string()) throw std::invalid_argument(std::string(label) + " " + key + " entries must be strings");
    result.push_back(item.as_string());
  }
  return result;
}

std::map<std::string, std::string> string_map(const Json &object, const char *key, const char *label) {
  const Json *value = object.find(key);
  if (value == nullptr || value->is_null()) return {};
  if (!value->is_object()) throw std::invalid_argument(std::string(label) + " requires object " + key);
  std::map<std::string, std::string> result;
  for (const auto &[name, item] : value->as_object()) {
    if (!item.is_string()) throw std::invalid_argument(std::string(label) + " " + key + " entries must be strings");
    result[name] = item.as_string();
  }
  return result;
}

std::optional<double> optional_double(const Json &object, const char *key, const char *label) {
  const Json *value = object.find(key);
  if (value == nullptr || value->is_null()) return std::nullopt;
  if (!value->is_number()) throw std::invalid_argument(std::string(label) + " requires number " + key);
  return value->as_number();
}

double double_or(const Json &object, const char *key, double fallback, const char *label) {
  const auto value = optional_double(object, key, label);
  return value.has_value() ? *value : fallback;
}

std::optional<std::int64_t> optional_integer(const Json &object, const char *key, const char *label) {
  const Json *value = object.find(key);
  if (value == nullptr || value->is_null()) return std::nullopt;
  if (!value->is_integer()) throw std::invalid_argument(std::string(label) + " requires integer " + key);
  return value->as_int();
}

bool bool_or(const Json &object, const char *key, bool fallback, const char *label) {
  const Json *value = object.find(key);
  if (value == nullptr || value->is_null()) return fallback;
  if (!value->is_bool()) throw std::invalid_argument(std::string(label) + " requires boolean " + key);
  return value->as_bool();
}

std::vector<JsonObject> content_blocks(const Json &request, const char *label) {
  const Json &field = require_field(request, "content_blocks", label);
  if (!field.is_array()) throw std::invalid_argument(std::string(label) + " requires array content_blocks");
  std::vector<JsonObject> blocks;
  blocks.reserve(field.as_array().size());
  for (const Json &block : field.as_array()) {
    if (!block.is_object()) throw std::invalid_argument(std::string(label) + " content_blocks entries must be objects");
    blocks.push_back(block);
  }
  return blocks;
}

Json serialize_notification(const Notification &notification) {
  Json::Object fields;
  fields.emplace_back("method", Json::string(notification.method));
  fields.emplace_back("payload", notification.payload);
  return Json::object(std::move(fields));
}

Json serialize_request(const IncomingRequest &request) {
  Json::Object fields;
  fields.emplace_back("id", request.id);
  fields.emplace_back("method", Json::string(request.method));
  fields.emplace_back("payload", request.payload);
  return Json::object(std::move(fields));
}

Json serialize_run_result(const RunResult &result) {
  Json::Object fields;
  fields.emplace_back("session_id", Json::string(result.session_id));
  fields.emplace_back("final_response", Json::string(result.final_response));
  if (result.finish_reason.has_value()) {
    fields.emplace_back("finish_reason", Json::string(*result.finish_reason));
  } else {
    fields.emplace_back("finish_reason", Json::null());
  }
  Json::Array events;
  events.reserve(result.events.size());
  for (const JsonObject &event : result.events) events.push_back(event);
  fields.emplace_back("events", Json::array(std::move(events)));
  Json::Array notifications;
  notifications.reserve(result.notifications.size());
  for (const Notification &notification : result.notifications) {
    notifications.push_back(serialize_notification(notification));
  }
  fields.emplace_back("notifications", Json::array(std::move(notifications)));
  return Json::object(std::move(fields));
}

oh_my_agent_sdk::runtime::LogHandler make_log_handler(oms_callbacks callbacks) {
  if (callbacks.on_log == nullptr) return {};
  return [callbacks](const std::string &line) {
    callbacks.on_log(callbacks.user_data, line.c_str());
  };
}

oh_my_agent_sdk::runtime::UserQuestionHandler make_user_question_handler(oms_callbacks callbacks) {
  if (callbacks.on_user_question == nullptr) return {};
  return [callbacks](const UserQuestionRequest &request,
                     CancellationToken &token) -> Json {
    const std::string request_json = cppan::dump(request.to_json());
    oms_cancellation cancellation{&token};
    char *answer = nullptr;
    char *error_message = nullptr;
    const int32_t status = callbacks.on_user_question(
        callbacks.user_data, request_json.c_str(), &cancellation, &answer,
        &error_message);
    std::string error_text;
    if (error_message != nullptr) {
      error_text = error_message;
      std::free(error_message);
    }
    if (status != 0) {
      if (answer != nullptr) std::free(answer);
      throw std::runtime_error(error_text.empty() ? "user-question handler failed" : error_text);
    }
    if (answer == nullptr) throw std::runtime_error("user-question handler returned no answer");
    std::string answer_text = answer;
    std::free(answer);
    try {
      return cppan::parse(answer_text);
    } catch (const cppan::JsonError &) {
      throw std::runtime_error("user-question handler returned invalid JSON");
    }
  };
}

oh_my_agent_sdk::runtime::NotificationCallback make_notification_callback(const oms_observer *observer) {
  if (observer == nullptr || observer->on_notification == nullptr) return {};
  const oms_notification_callback callback = observer->on_notification;
  void *user_data = observer->user_data;
  return [callback, user_data](const Notification &notification) {
    const std::string payload = cppan::dump(serialize_notification(notification));
    char *error_message = nullptr;
    const int32_t status = callback(user_data, payload.c_str(), &error_message);
    std::string error_text;
    if (error_message != nullptr) {
      error_text = error_message;
      std::free(error_message);
    }
    if (status != 0) {
      throw CallbackError(error_text.empty() ? "notification callback failed" : error_text);
    }
  };
}

oh_my_agent_sdk::runtime::NotificationFilter make_notification_filter(
    oms_notification_filter_callback callback, void *user_data) {
  if (callback == nullptr) return {};
  return [callback, user_data](const Notification &notification) {
    const std::string payload = cppan::dump(serialize_notification(notification));
    int32_t matches = 0;
    char *error_message = nullptr;
    const int32_t status = callback(user_data, payload.c_str(), &matches, &error_message);
    std::string error_text;
    if (error_message != nullptr) {
      error_text = error_message;
      std::free(error_message);
    }
    if (status != 0) {
      throw CallbackError(error_text.empty() ? "notification filter failed" : error_text);
    }
    return matches != 0;
  };
}

void apply_client_config(const Json &object, HarnessConfig &config) {
  config.dsh_bin = optional_string(object, "dsh_bin", "client config");
  config.profile = optional_string(object, "profile", "client config").value_or("sdk");
  config.patches = string_array(object, "patches", "client config");
  config.dsh_home = optional_string(object, "dsh_home", "client config");
  config.cwd = optional_string(object, "cwd", "client config");
  config.env = string_map(object, "env", "client config");
  config.initialize_timeout_seconds = double_or(object, "initialize_timeout_seconds", 30.0, "client config");
  if (object.find("request_timeout_seconds") != nullptr) {
    config.request_timeout_seconds = optional_double(object, "request_timeout_seconds", "client config");
  }
  if (object.find("shutdown_timeout_seconds") != nullptr) {
    config.shutdown_timeout_seconds = optional_double(object, "shutdown_timeout_seconds", "client config");
  } else {
    config.shutdown_timeout_seconds = 1.0;
  }
  config.runtime_command = optional_string_array(object, "runtime_command", "client config");
}

HarnessConfig make_client_config(const Json &object, oms_callbacks callbacks) {
  HarnessConfig config;
  apply_client_config(object, config);
  config.on_user_question = make_user_question_handler(callbacks);
  config.on_log = make_log_handler(callbacks);
  return config;
}

void apply_harness_config(const Json &object, AgentHarnessConfig &config) {
  config.provider = optional_string(object, "provider", "harness config");
  config.model = optional_string(object, "model", "harness config");
  config.reasoning_effort = optional_string(object, "reasoning_effort", "harness config");
  config.max_tokens = optional_integer(object, "max_tokens", "harness config");
  config.cwd = optional_string(object, "cwd", "harness config");
  config.runtime_cwd = optional_string(object, "runtime_cwd", "harness config");
  config.dsh_bin = optional_string(object, "dsh_bin", "harness config");
  config.profile = optional_string(object, "profile", "harness config").value_or("sdk");
  config.patches = string_array(object, "patches", "harness config");
  config.dsh_home = optional_string(object, "dsh_home", "harness config");
  config.env = string_map(object, "env", "harness config");
  config.initialize_timeout_seconds = double_or(object, "initialize_timeout_seconds", 30.0, "harness config");
  if (object.find("request_timeout_seconds") != nullptr) {
    config.request_timeout_seconds = optional_double(object, "request_timeout_seconds", "harness config");
  }
  if (object.find("shutdown_timeout_seconds") != nullptr) {
    config.shutdown_timeout_seconds = optional_double(object, "shutdown_timeout_seconds", "harness config");
  } else {
    config.shutdown_timeout_seconds = 1.0;
  }
  config.base_url = optional_string(object, "base_url", "harness config");
  config.api_key = optional_string(object, "api_key", "harness config");
  config.approval_requests = bool_or(object, "approval_requests", false, "harness config");
  config.runtime_command = optional_string_array(object, "runtime_command", "harness config");
}

HarnessClient *client_of(oms_client *client) {
  if (client == nullptr || client->client == nullptr) throw std::invalid_argument("client handle is required");
  return client->client;
}

AgentHarness *harness_of(oms_harness *harness) {
  if (harness == nullptr || harness->harness == nullptr) throw std::invalid_argument("harness handle is required");
  return harness->harness.get();
}

Session session_of(oms_session *session) {
  if (session == nullptr || session->harness == nullptr) throw std::invalid_argument("session handle is required");
  return session->harness->start_session(session->id);
}

}  // namespace

extern "C" {

const char *oms_version(void) { return "0.1.0"; }

uint32_t oms_abi_version(void) { return OMS_ABI_VERSION; }

char *oms_alloc_string(const char *utf8) {
  if (utf8 == nullptr) return nullptr;
  try {
    return allocate_string(utf8);
  } catch (...) {
    return nullptr;
  }
}

void oms_string_free(char *value) { std::free(value); }

void oms_error_free(oms_error *error) {
  if (error == nullptr) return;
  std::free(error->message);
  std::free(error->data_json);
  error->message = nullptr;
  error->data_json = nullptr;
  error->code = 0;
  error->jsonrpc_code = 0;
}

int32_t oms_cancellation_is_set(const oms_cancellation *cancellation) {
  return cancellation != nullptr && cancellation->token != nullptr && cancellation->token->is_set() ? 1 : 0;
}

int32_t oms_cancellation_wait(const oms_cancellation *cancellation, double timeout_seconds) {
  if (cancellation == nullptr || cancellation->token == nullptr) return 0;
  if (cancellation->token->is_set()) return 1;
  return cancellation->token->wait_for(timeout_seconds) ? 1 : 0;
}

void oms_cancellation_set(oms_cancellation *cancellation) {
  if (cancellation != nullptr && cancellation->token != nullptr) cancellation->token->set();
}

int32_t oms_client_create(const char *config_json, const oms_callbacks *callbacks,
                          oms_client **out_client, oms_error *error) {
  try {
    if (out_client == nullptr) throw std::invalid_argument("out_client is required");
    const Json object = parse_object_or_empty(config_json, "client config");
    const oms_callbacks resolved = callbacks == nullptr ? oms_callbacks{} : *callbacks;
    HarnessConfig config = make_client_config(object, resolved);
    const auto launch_args = optional_string_array(object, "launch_args", "client config");
    auto handle = std::make_unique<oms_client>();
    handle->owned = std::make_unique<HarnessClient>(std::move(config), launch_args);
    handle->client = handle->owned.get();
    *out_client = handle.release();
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

void oms_client_destroy(oms_client *client) {
  if (client == nullptr) return;
  try {
    client->owned.reset();
  } catch (...) {
  }
  delete client;
}

int32_t oms_client_start(oms_client *client, oms_error *error) {
  try {
    client_of(client)->start();
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

void oms_client_close(oms_client *client) {
  if (client == nullptr || client->client == nullptr) return;
  try {
    client->client->close();
  } catch (...) {
  }
}

int32_t oms_client_initialize(oms_client *client, const char *options_json,
                              char **out_response_json, oms_error *error) {
  try {
    const Json options = parse_object_or_empty(options_json, "initialize options");
    oh_my_agent_sdk::runtime::InitializeOptions initialize;
    initialize.cwd = require_string(options, "cwd", "initialize options");
    initialize.provider = require_string(options, "provider", "initialize options");
    initialize.model = require_string(options, "model", "initialize options");
    initialize.reasoning_effort = optional_string(options, "reasoning_effort", "initialize options");
    initialize.max_tokens = optional_integer(options, "max_tokens", "initialize options");
    initialize.approval_requests = bool_or(options, "approval_requests", false, "initialize options");
    const InitializeResponse response = client_of(client)->initialize(initialize);
    write_out(cppan::dump(response.to_json()), out_response_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_client_session_prompt(oms_client *client, const char *request_json,
                                  const oms_observer *observer,
                                  char **out_message_id_json, oms_error *error) {
  try {
    const Json request = require_object(parse_json(request_json == nullptr ? "" : request_json, "session prompt request"), "session prompt request");
    PromptOptions options;
    if (observer != nullptr) {
      options.on_notification = make_notification_callback(observer);
      options.notification_subscription = observer->subscription == nullptr ? nullptr : &observer->subscription->subscription;
    }
    const std::string session_id = require_string(request, "session_id", "session prompt request");
    const auto blocks = content_blocks(request, "session prompt request");
    options.time_zone = optional_string(request, "time_zone", "session prompt request");
    const std::string id = client_of(client)->session_prompt(session_id, blocks, options);
    write_out(cppan::dump(Json::string(id)), out_message_id_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_client_resume_session(oms_client *client, const char *request_json,
                                  oms_error *error) {
  try {
    const Json request = require_object(parse_json(request_json == nullptr ? "" : request_json, "resume request"), "resume request");
    const std::string session_id = require_string(request, "session_id", "resume request");
    std::optional<oh_my_agent_sdk::domain::ResumeSessionOptions> options;
    if (request.find("permission_mode") != nullptr && !request.find("permission_mode")->is_null()) {
      oh_my_agent_sdk::domain::ResumeSessionOptions parsed;
      parsed.permission_mode = optional_string(request, "permission_mode", "resume request");
      options = parsed;
    }
    client_of(client)->resume_session(session_id, options);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_client_session_query(oms_client *client, const char *request_json,
                                 char **out_query_json, oms_error *error) {
  try {
    const Json request = require_object(parse_json(request_json == nullptr ? "" : request_json, "session query request"), "session query request");
    const std::string session_id = require_string(request, "session_id", "session query request");
    const auto blocks = content_blocks(request, "session query request");
    const auto time_zone = optional_string(request, "time_zone", "session query request");
    const QueryResponse response = client_of(client)->session_query(session_id, blocks, time_zone);
    Json::Object fields;
    if (const auto *prompt = std::get_if<PromptReceipt>(&response)) {
      fields.emplace_back("kind", Json::string("prompt"));
      fields.emplace_back("messageId", Json::string(prompt->message_id));
    } else {
      const auto &execution = std::get<CommandExecution>(response);
      fields.emplace_back("kind", Json::string("command"));
      fields.emplace_back("execution", execution.to_json());
    }
    write_out(cppan::dump(Json::object(std::move(fields))), out_query_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_client_get_working_directory(oms_client *client, const char *session_id,
                                          char **out_cwd_json, oms_error *error) {
  try {
    if (session_id == nullptr) throw std::invalid_argument("session_id is required");
    const std::string cwd = client_of(client)->get_working_directory(session_id);
    write_out(cppan::dump(Json::string(cwd)), out_cwd_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_client_set_working_directory(oms_client *client, const char *session_id,
                                          const char *path, char **out_cwd_json,
                                          oms_error *error) {
  try {
    if (session_id == nullptr) throw std::invalid_argument("session_id is required");
    if (path == nullptr) throw std::invalid_argument("path is required");
    const std::string cwd = client_of(client)->set_working_directory(session_id, path);
    write_out(cppan::dump(Json::string(cwd)), out_cwd_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_client_request(oms_client *client, const char *method,
                           const char *params_json,
                           const oms_request_options *options,
                           const oms_observer *observer, char **out_json,
                           oms_error *error) {
  try {
    if (method == nullptr) throw std::invalid_argument("method is required");
    Json params = (params_json == nullptr || *params_json == '\0')
                      ? Json::null()
                      : parse_json(params_json, "request params");
    RequestOptions request_options;
    if (options != nullptr && options->has_timeout != 0) {
      request_options.timeout_seconds = options->timeout_seconds;
    }
    if (observer != nullptr) {
      request_options.on_notification = make_notification_callback(observer);
      request_options.notification_filter =
          make_notification_filter(observer->filter, observer->user_data);
      request_options.notification_subscription = observer->subscription == nullptr ? nullptr : &observer->subscription->subscription;
    }
    const Json result = client_of(client)->request(method, params, request_options);
    write_out(cppan::dump(result), out_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_client_notify(oms_client *client, const char *method,
                          const char *params_json, oms_error *error) {
  try {
    if (method == nullptr) throw std::invalid_argument("method is required");
    Json params = (params_json == nullptr || *params_json == '\0')
                      ? Json::null()
                      : parse_json(params_json, "notification params");
    client_of(client)->notify(method, params);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_client_next_notification(oms_client *client, char **out_json,
                                     oms_error *error) {
  try {
    const Notification notification = client_of(client)->next_notification();
    write_out(cppan::dump(serialize_notification(notification)), out_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_client_subscription_create(
    oms_client *client, const char *session_id,
    const oms_subscription_callbacks *callbacks,
    oms_subscription **out_subscription, oms_error *error) {
  try {
    if (out_subscription == nullptr) throw std::invalid_argument("out_subscription is required");
    NotificationSubscription subscription =
        session_id != nullptr
            ? client_of(client)->subscribe_session_notifications(session_id)
            : client_of(client)->subscribe_notifications(
                  callbacks != nullptr
                      ? make_notification_filter(callbacks->filter, callbacks->user_data)
                      : oh_my_agent_sdk::runtime::NotificationFilter{});
    auto *handle = new oms_subscription{std::move(subscription)};
    *out_subscription = handle;
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_subscription_next(oms_subscription *subscription,
                              int32_t has_timeout, double timeout_seconds,
                              char **out_json, oms_error *error) {
  try {
    if (subscription == nullptr) throw std::invalid_argument("subscription is required");
    const std::optional<double> timeout =
        has_timeout != 0 ? std::optional<double>(timeout_seconds) : std::nullopt;
    const Notification notification = subscription->subscription.next(timeout);
    write_out(cppan::dump(serialize_notification(notification)), out_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_subscription_drain(oms_subscription *subscription,
                               const oms_notification_callback callback,
                               void *user_data, oms_error *error) {
  try {
    if (subscription == nullptr) throw std::invalid_argument("subscription is required");
    if (callback == nullptr) return OMS_OK;
    subscription->subscription.drain([callback, user_data](const Notification &notification) {
      const std::string payload = cppan::dump(serialize_notification(notification));
      char *error_message = nullptr;
      const int32_t status = callback(user_data, payload.c_str(), &error_message);
      std::string error_text;
      if (error_message != nullptr) {
        error_text = error_message;
        std::free(error_message);
      }
      if (status != 0) {
        throw CallbackError(error_text.empty() ? "notification callback failed" : error_text);
      }
    });
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

void oms_subscription_close(oms_subscription *subscription) {
  if (subscription == nullptr) return;
  try {
    subscription->subscription.close();
  } catch (...) {
  }
}

void oms_subscription_destroy(oms_subscription *subscription) {
  if (subscription == nullptr) return;
  try {
    subscription->subscription.close();
  } catch (...) {
  }
  delete subscription;
}

int32_t oms_client_next_request(oms_client *client, char **out_json,
                                oms_error *error) {
  try {
    const IncomingRequest request = client_of(client)->next_request();
    write_out(cppan::dump(serialize_request(request)), out_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_client_respond(oms_client *client, const char *request_id_json,
                           const char *result_json, oms_error *error) {
  try {
    if (request_id_json == nullptr) throw std::invalid_argument("request_id_json is required");
    const Json request_id = parse_json(request_id_json, "request id");
    Json result = (result_json == nullptr || *result_json == '\0')
                      ? Json::null()
                      : parse_json(result_json, "response result");
    client_of(client)->respond(request_id, result);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_client_respond_error(oms_client *client,
                                 const char *request_id_json, int32_t code,
                                 const char *message, const char *data_json,
                                 oms_error *error) {
  try {
    if (request_id_json == nullptr) throw std::invalid_argument("request_id_json is required");
    if (message == nullptr) throw std::invalid_argument("message is required");
    const Json request_id = parse_json(request_id_json, "request id");
    Json data = (data_json == nullptr || *data_json == '\0')
                    ? Json::null()
                    : parse_json(data_json, "error data");
    client_of(client)->respond_error(request_id, code, message, data);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_client_saved_route(oms_client *client, int32_t has_timeout,
                               double timeout_seconds, int32_t *out_has_route,
                               char **out_route_json, oms_error *error) {
  try {
    if (out_has_route == nullptr) throw std::invalid_argument("out_has_route is required");
    const double timeout = has_timeout != 0 ? timeout_seconds : 30.0;
    const std::optional<SavedRoute> route = client_of(client)->saved_route(timeout);
    *out_has_route = route.has_value() ? 1 : 0;
    if (!route.has_value()) {
      write_out(cppan::dump(Json::null()), out_route_json);
      return OMS_OK;
    }
    Json::Object fields;
    fields.emplace_back("provider", Json::string(route->provider));
    fields.emplace_back("model", Json::string(route->model));
    write_out(cppan::dump(Json::object(std::move(fields))), out_route_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

void oms_client_set_request_timeout(oms_client *client, int32_t has_value,
                                    double timeout_seconds) {
  if (client == nullptr || client->client == nullptr) return;
  try {
    client->client->set_request_timeout(has_value != 0
                                            ? std::optional<double>(timeout_seconds)
                                            : std::nullopt);
  } catch (...) {
  }
}

int32_t oms_client_is_running(const oms_client *client) {
  if (client == nullptr || client->client == nullptr) return 0;
  return client->client->is_running() ? 1 : 0;
}

long oms_client_process_id(const oms_client *client) {
  if (client == nullptr || client->client == nullptr) return 0;
  return client->client->process_id();
}

size_t oms_client_pending_request_count(const oms_client *client) {
  if (client == nullptr || client->client == nullptr) return 0;
  return client->client->pending_request_count();
}

size_t oms_client_active_subscription_count(const oms_client *client) {
  if (client == nullptr || client->client == nullptr) return 0;
  return client->client->active_subscription_count();
}

size_t oms_client_pending_notification_count(const oms_client *client) {
  if (client == nullptr || client->client == nullptr) return 0;
  return client->client->pending_notification_count();
}

int32_t oms_harness_create(const char *config_json,
                           const oms_callbacks *callbacks,
                           oms_harness **out_harness, oms_error *error) {
  try {
    if (out_harness == nullptr) throw std::invalid_argument("out_harness is required");
    const Json object = parse_object_or_empty(config_json, "harness config");
    const oms_callbacks resolved = callbacks == nullptr ? oms_callbacks{} : *callbacks;
    AgentHarnessConfig config;
    apply_harness_config(object, config);
    config.on_user_question = make_user_question_handler(resolved);
    config.on_log = make_log_handler(resolved);
    const auto launch_args = optional_string_array(object, "launch_args", "harness config");
    auto handle = std::make_unique<oms_harness>();
    handle->harness = std::make_shared<AgentHarness>(std::move(config), launch_args);
    *out_harness = handle.release();
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

void oms_harness_destroy(oms_harness *harness) {
  if (harness == nullptr) return;
  try {
    if (harness->harness != nullptr) harness->harness->close();
  } catch (...) {
  }
  delete harness;
}

int32_t oms_harness_start(oms_harness *harness, oms_error *error) {
  try {
    harness_of(harness)->start();
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

void oms_harness_close(oms_harness *harness) {
  if (harness == nullptr || harness->harness == nullptr) return;
  try {
    harness->harness->close();
  } catch (...) {
  }
}

int32_t oms_harness_client(oms_harness *harness, oms_client **out_client,
                           oms_error *error) {
  try {
    if (out_client == nullptr) throw std::invalid_argument("out_client is required");
    harness_of(harness);
    auto *client = new oms_client();
    client->harness_owner = harness->harness;
    client->client = &client->harness_owner->client();
    *out_client = client;
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_harness_start_session(oms_harness *harness, const char *session_id,
                                  oms_session **out_session, oms_error *error) {
  try {
    if (out_session == nullptr) throw std::invalid_argument("out_session is required");
    const std::optional<std::string> requested =
        session_id == nullptr ? std::nullopt : std::optional<std::string>(session_id);
    Session created = harness_of(harness)->start_session(requested);
    auto *handle = new oms_session();
    handle->harness = harness->harness;
    handle->id = created.id();
    *out_session = handle;
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_harness_resume_session(oms_harness *harness, const char *session_id,
                                   const char *options_json,
                                   oms_session **out_session, oms_error *error) {
  try {
    if (out_session == nullptr) throw std::invalid_argument("out_session is required");
    if (session_id == nullptr) throw std::invalid_argument("session_id is required");
    std::optional<oh_my_agent_sdk::domain::ResumeSessionOptions> options;
    if (options_json != nullptr && *options_json != '\0') {
      const Json object = parse_json(options_json, "resume options");
      if (!object.is_object()) throw std::invalid_argument("resume options must be a JSON object");
      if (object.find("permission_mode") != nullptr && !object.find("permission_mode")->is_null()) {
        oh_my_agent_sdk::domain::ResumeSessionOptions parsed;
        parsed.permission_mode = optional_string(object, "permission_mode", "resume options");
        options = parsed;
      }
    }
    Session created = harness_of(harness)->resume_session(session_id, options);
    auto *handle = new oms_session();
    handle->harness = harness->harness;
    handle->id = created.id();
    *out_session = handle;
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_harness_run(oms_harness *harness, const char *request_json,
                        const oms_observer *observer, char **out_run_json,
                        oms_error *error) {
  try {
    const Json request = require_object(parse_json(request_json == nullptr ? "" : request_json, "run request"), "run request");
    const auto blocks = content_blocks(request, "run request");
    RunOptions options;
    options.session_id = optional_string(request, "session_id", "run request");
    options.time_zone = optional_string(request, "time_zone", "run request");
    if (observer != nullptr) options.on_notification = make_notification_callback(observer);
    const RunResult result = harness_of(harness)->run(blocks, options);
    write_out(cppan::dump(serialize_run_result(result)), out_run_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

void oms_session_destroy(oms_session *session) { delete session; }

const char *oms_session_id(const oms_session *session) {
  return session == nullptr ? nullptr : session->id.c_str();
}

int32_t oms_session_get_working_directory(oms_session *session,
                                           char **out_cwd_json,
                                           oms_error *error) {
  try {
    const std::string cwd = session_of(session).get_working_directory();
    write_out(cppan::dump(Json::string(cwd)), out_cwd_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_session_set_working_directory(oms_session *session,
                                           const char *path,
                                           char **out_cwd_json,
                                           oms_error *error) {
  try {
    if (path == nullptr) throw std::invalid_argument("path is required");
    const std::string cwd = session_of(session).set_working_directory(path);
    write_out(cppan::dump(Json::string(cwd)), out_cwd_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

int32_t oms_session_run(oms_session *session, const char *request_json,
                        const oms_observer *observer, char **out_run_json,
                        oms_error *error) {
  try {
    const Json request = require_object(parse_json(request_json == nullptr ? "" : request_json, "session run request"), "session run request");
    const auto blocks = content_blocks(request, "session run request");
    RunOptions options;
    options.time_zone = optional_string(request, "time_zone", "session run request");
    if (observer != nullptr) options.on_notification = make_notification_callback(observer);
    Session active = session_of(session);
    const RunResult result = active.run(blocks, options);
    write_out(cppan::dump(serialize_run_result(result)), out_run_json);
    return OMS_OK;
  } catch (...) {
    return capture_exception(error);
  }
}

}  // extern "C"
