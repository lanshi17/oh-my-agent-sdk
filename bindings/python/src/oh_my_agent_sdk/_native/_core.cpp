// pybind11 adapter over the stable C ABI (interfaces/c).
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "oh_my_agent_sdk/c_api.h"

namespace py = pybind11;

namespace {

struct CallbackContext {
  py::object on_log;
  py::object on_user_question;
  py::object on_notification;
  py::object filter;
  py::object pending_exception;
  bool capture_errors = false;

  ~CallbackContext() {
    // PyObjects are released while the Python interpreter still owns the wrapper.
  }
};

std::string take_python_error_message(CallbackContext* context, bool store_exception) {
  PyObject* type = nullptr;
  PyObject* value = nullptr;
  PyObject* traceback = nullptr;
  PyErr_Fetch(&type, &value, &traceback);
  PyErr_NormalizeException(&type, &value, &traceback);
  std::string message = "callback failed";
  if (value != nullptr) {
    try {
      message = py::str(value).cast<std::string>();
    } catch (...) {
    }
    if (store_exception && context != nullptr) {
      context->pending_exception = py::reinterpret_steal<py::object>(value);
    } else {
      Py_XDECREF(value);
    }
  }
  Py_XDECREF(type);
  Py_XDECREF(traceback);
  return message;
}

class CancellationToken {
 public:
  explicit CancellationToken(const oms_cancellation* cancellation = nullptr)
      : cancellation_(cancellation) {}

  bool is_set() const {
    return cancellation_ != nullptr && oms_cancellation_is_set(cancellation_) != 0;
  }

  bool wait(std::optional<double> timeout_seconds = std::nullopt) const {
    if (cancellation_ == nullptr) return false;
    const double timeout = timeout_seconds.has_value() ? *timeout_seconds : 1.0e9;
    int32_t cancelled = 0;
    {
      py::gil_scoped_release release;
      cancelled = oms_cancellation_wait(cancellation_, timeout > 0.0 ? timeout : 0.0);
    }
    return cancelled != 0;
  }

  void set() {
    if (cancellation_ != nullptr) {
      oms_cancellation_set(const_cast<oms_cancellation*>(cancellation_));
    }
  }

 private:
  const oms_cancellation* cancellation_ = nullptr;
};

void log_trampoline(void* user_data, const char* line) {
  auto* context = static_cast<CallbackContext*>(user_data);
  if (context == nullptr || context->on_log.is_none()) return;
  py::gil_scoped_acquire gil;
  PyObject* argument = PyUnicode_FromString(line == nullptr ? "" : line);
  if (argument == nullptr) {
    PyErr_Clear();
    return;
  }
  PyObject* result = PyObject_CallFunctionObjArgs(context->on_log.ptr(), argument, nullptr);
  Py_DECREF(argument);
  if (result != nullptr) {
    Py_DECREF(result);
  } else {
    PyErr_Clear();
  }
}

int32_t notification_trampoline(void* user_data, const char* notification_json,
                                char** error_message) {
  auto* context = static_cast<CallbackContext*>(user_data);
  if (context == nullptr || context->on_notification.is_none()) return 0;
  py::gil_scoped_acquire gil;
  PyObject* argument = PyUnicode_FromString(notification_json == nullptr ? "{}" : notification_json);
  if (argument == nullptr) {
    const std::string message = take_python_error_message(context, true);
    if (error_message != nullptr) *error_message = oms_alloc_string(message.c_str());
    return 1;
  }
  PyObject* result = PyObject_CallFunctionObjArgs(context->on_notification.ptr(), argument, nullptr);
  Py_DECREF(argument);
  if (result != nullptr) {
    Py_DECREF(result);
    return 0;
  }
  const std::string message = take_python_error_message(context, true);
  if (error_message != nullptr) *error_message = oms_alloc_string(message.c_str());
  return 1;
}

int32_t filter_trampoline(void* user_data, const char* notification_json,
                          int32_t* out_matches, char** error_message) {
  auto* context = static_cast<CallbackContext*>(user_data);
  if (out_matches != nullptr) *out_matches = 0;
  if (context == nullptr || context->filter.is_none()) return 0;
  py::gil_scoped_acquire gil;
  PyObject* argument = PyUnicode_FromString(notification_json == nullptr ? "{}" : notification_json);
  if (argument == nullptr) {
    const std::string message = take_python_error_message(context, true);
    if (error_message != nullptr) *error_message = oms_alloc_string(message.c_str());
    return 1;
  }
  PyObject* result = PyObject_CallFunctionObjArgs(context->filter.ptr(), argument, nullptr);
  Py_DECREF(argument);
  if (result == nullptr) {
    const std::string message = take_python_error_message(context, true);
    if (error_message != nullptr) *error_message = oms_alloc_string(message.c_str());
    return 1;
  }
  const int truth = PyObject_IsTrue(result);
  Py_DECREF(result);
  if (truth < 0) {
    const std::string message = take_python_error_message(context, true);
    if (error_message != nullptr) *error_message = oms_alloc_string(message.c_str());
    return 1;
  }
  if (out_matches != nullptr) *out_matches = truth != 0 ? 1 : 0;
  return 0;
}

int32_t user_question_trampoline(void* user_data, const char* request_json,
                                 const oms_cancellation* cancellation,
                                 char** out_answer_json, char** error_message) {
  auto* context = static_cast<CallbackContext*>(user_data);
  if (context == nullptr || context->on_user_question.is_none()) {
    if (error_message != nullptr) {
      *error_message = oms_alloc_string("no user-question handler configured");
    }
    return 1;
  }
  py::gil_scoped_acquire gil;
  py::object cancellation_object = py::cast(CancellationToken(cancellation));
  PyObject* argument = PyUnicode_FromString(request_json == nullptr ? "{}" : request_json);
  if (argument == nullptr) {
    const std::string message = take_python_error_message(context, false);
    if (error_message != nullptr) *error_message = oms_alloc_string(message.c_str());
    return 1;
  }
  PyObject* result = PyObject_CallFunctionObjArgs(
      context->on_user_question.ptr(), argument, cancellation_object.ptr(), nullptr);
  Py_DECREF(argument);
  if (result == nullptr) {
    const std::string message = take_python_error_message(context, false);
    if (error_message != nullptr) *error_message = oms_alloc_string(message.c_str());
    return 1;
  }
  if (!PyUnicode_Check(result)) {
    Py_DECREF(result);
    if (error_message != nullptr) {
      *error_message = oms_alloc_string("user-question handler must return JSON text");
    }
    return 1;
  }
  const char* text = PyUnicode_AsUTF8(result);
  if (text == nullptr) {
    PyErr_Clear();
    Py_DECREF(result);
    if (error_message != nullptr) {
      *error_message = oms_alloc_string("user-question handler returned invalid text");
    }
    return 1;
  }
  if (out_answer_json != nullptr) *out_answer_json = oms_alloc_string(text);
  Py_DECREF(result);
  return 0;
}

[[noreturn]] void raise_native(oms_error& error, int32_t status,
                               const std::shared_ptr<CallbackContext>& context = nullptr) {
  const int32_t code = error.code != 0 ? error.code : status;
  const int32_t jsonrpc_code = error.jsonrpc_code;
  std::string message = error.message == nullptr ? "native call failed" : error.message;
  std::string data_json = error.data_json == nullptr ? "" : error.data_json;
  oms_error_free(&error);
  if (code == OMS_ERROR_CALLBACK && context && !context->pending_exception.is_none()) {
    py::object exception = std::move(context->pending_exception);
    context->pending_exception = py::none();
    PyErr_SetObject(reinterpret_cast<PyObject*>(Py_TYPE(exception.ptr())), exception.ptr());
    throw py::error_already_set();
  }
  py::object exception = py::module_::import("oh_my_agent_sdk.exceptions")
                              .attr("from_native")(code, message, jsonrpc_code, data_json);
  PyErr_SetObject(reinterpret_cast<PyObject*>(Py_TYPE(exception.ptr())), exception.ptr());
  throw py::error_already_set();
}

void require_ok(int32_t status, oms_error& error,
                const std::shared_ptr<CallbackContext>& context = nullptr) {
  if (status != OMS_OK) raise_native(error, status, context);
}

std::string take_string(char* value) {
  if (value == nullptr) return {};
  std::string text(value);
  oms_string_free(value);
  return text;
}

class Observer {
 public:
  Observer(py::object on_notification, py::object filter)
      : context_(std::make_shared<CallbackContext>()) {
    context_->on_notification = std::move(on_notification);
    context_->filter = std::move(filter);
    context_->capture_errors = true;
  }

  const std::shared_ptr<CallbackContext>& context() const { return context_; }

  oms_observer raw(oms_subscription* subscription = nullptr) const {
    oms_observer observer{};
    observer.user_data = context_.get();
    observer.on_notification =
        context_->on_notification.is_none() ? nullptr : &notification_trampoline;
    observer.filter = context_->filter.is_none() ? nullptr : &filter_trampoline;
    observer.subscription = subscription;
    return observer;
  }

 private:
  std::shared_ptr<CallbackContext> context_;
};

class NativeSubscription {
 public:
  NativeSubscription(oms_subscription* handle, std::shared_ptr<CallbackContext> context)
      : handle_(handle), context_(std::move(context)) {}

  NativeSubscription(const NativeSubscription&) = delete;
  NativeSubscription& operator=(const NativeSubscription&) = delete;

  ~NativeSubscription() { destroy(); }

  void close() {
    if (handle_ == nullptr) return;
    oms_subscription_close(handle_);
    closed_ = true;
  }

  void destroy() {
    if (handle_ != nullptr) {
      oms_subscription_destroy(handle_);
      handle_ = nullptr;
    }
    closed_ = true;
  }

  bool closed() const { return closed_; }

  oms_subscription* handle() const { return handle_; }

  const std::shared_ptr<CallbackContext>& context() const { return context_; }

  std::string next(std::optional<double> timeout_seconds) {
    if (handle_ == nullptr) throw std::runtime_error("subscription is closed");
    oms_error error{};
    char* output = nullptr;
    const int32_t has_timeout = timeout_seconds.has_value() ? 1 : 0;
    const double timeout = timeout_seconds.has_value() ? *timeout_seconds : 0.0;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_subscription_next(handle_, has_timeout, timeout, &output, &error);
    }
    require_ok(status, error, context_);
    return take_string(output);
  }

 private:
  oms_subscription* handle_ = nullptr;
  std::shared_ptr<CallbackContext> context_;
  bool closed_ = false;
};

class NativeClient {
 public:
  NativeClient(const std::string& config_json, py::object on_log,
               py::object on_user_question)
      : context_(std::make_shared<CallbackContext>()) {
    context_->on_log = std::move(on_log);
    context_->on_user_question = std::move(on_user_question);
    context_->capture_errors = false;
    keepalive_.push_back(context_);
    oms_callbacks callbacks{};
    callbacks.user_data = context_.get();
    callbacks.on_log = context_->on_log.is_none() ? nullptr : &log_trampoline;
    callbacks.on_user_question =
        context_->on_user_question.is_none() ? nullptr : &user_question_trampoline;
    oms_error error{};
    const int32_t status = oms_client_create(config_json.c_str(), &callbacks, &client_, &error);
    require_ok(status, error, context_);
  }

  NativeClient(oms_client* borrowed_handle, std::shared_ptr<CallbackContext> shared_context)
      : client_(borrowed_handle), context_(std::move(shared_context)) {
    if (context_) keepalive_.push_back(context_);
  }

  NativeClient(const NativeClient&) = delete;
  NativeClient& operator=(const NativeClient&) = delete;

  ~NativeClient() { destroy(); }

  void destroy() {
    if (client_ == nullptr) return;
    if (PyGILState_Check()) {
      py::gil_scoped_release release;
      oms_client_destroy(client_);
    } else {
      oms_client_destroy(client_);
    }
    client_ = nullptr;
    keepalive_.clear();
  }

  void start() {
    oms_error error{};
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_start(client_, &error);
    }
    require_ok(status, error, context_);
  }

  void close() {
    if (client_ == nullptr) return;
    py::gil_scoped_release release;
    oms_client_close(client_);
  }

  std::string initialize(const std::string& options_json) {
    oms_error error{};
    char* output = nullptr;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_initialize(client_, options_json.c_str(), &output, &error);
    }
    require_ok(status, error, context_);
    return take_string(output);
  }

  std::string session_prompt(const std::string& request_json, std::shared_ptr<Observer> observer,
                             std::shared_ptr<NativeSubscription> subscription) {
    oms_error error{};
    char* output = nullptr;
    keepalive_.push_back(observer ? observer->context() : nullptr);
    if (subscription) keepalive_.push_back(subscription->context());
    const std::optional<oms_observer> observer_value =
        observer ? std::optional<oms_observer>(
                       observer->raw(subscription ? subscription->handle() : nullptr))
                 : std::nullopt;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_session_prompt(
          client_, request_json.c_str(), observer_value ? &*observer_value : nullptr,
          &output, &error);
    }
    require_ok(status, error, observer ? observer->context() : context_);
    return take_string(output);
  }

  void resume_session(const std::string& request_json) {
    oms_error error{};
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_resume_session(client_, request_json.c_str(), &error);
    }
    require_ok(status, error, context_);
  }

  std::string session_query(const std::string& request_json) {
    oms_error error{};
    char* output = nullptr;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_session_query(client_, request_json.c_str(), &output, &error);
    }
    require_ok(status, error, context_);
    return take_string(output);
  }

  std::string get_working_directory(const std::string& session_id) {
    oms_error error{};
    char* output = nullptr;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_get_working_directory(client_, session_id.c_str(), &output, &error);
    }
    require_ok(status, error, context_);
    return take_string(output);
  }

  std::string set_working_directory(const std::string& session_id, const std::string& path) {
    oms_error error{};
    char* output = nullptr;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_set_working_directory(client_, session_id.c_str(), path.c_str(),
                                                &output, &error);
    }
    require_ok(status, error, context_);
    return take_string(output);
  }

  std::string request(const std::string& method, const std::string& params_json,
                      std::optional<double> timeout_seconds,
                      std::shared_ptr<Observer> observer,
                      std::shared_ptr<NativeSubscription> subscription) {
    oms_error error{};
    char* output = nullptr;
    keepalive_.push_back(observer ? observer->context() : nullptr);
    if (subscription) keepalive_.push_back(subscription->context());
    oms_request_options options{};
    options.has_timeout = timeout_seconds.has_value() ? 1 : 0;
    options.timeout_seconds = timeout_seconds.value_or(0.0);
    const std::optional<oms_observer> observer_value =
        observer ? std::optional<oms_observer>(
                       observer->raw(subscription ? subscription->handle() : nullptr))
                 : std::nullopt;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_request(client_, method.c_str(), params_json.c_str(),
                                  &options, observer_value ? &*observer_value : nullptr,
                                  &output, &error);
    }
    require_ok(status, error, observer ? observer->context() : context_);
    return take_string(output);
  }

  void notify(const std::string& method, const std::string& params_json) {
    oms_error error{};
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_notify(client_, method.c_str(), params_json.c_str(), &error);
    }
    require_ok(status, error, context_);
  }

  std::string next_notification() {
    oms_error error{};
    char* output = nullptr;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_next_notification(client_, &output, &error);
    }
    require_ok(status, error, context_);
    return take_string(output);
  }

  std::shared_ptr<NativeSubscription> subscription_create(
      std::optional<std::string> session_id, std::optional<py::object> filter) {
    auto context = std::make_shared<CallbackContext>();
    context->capture_errors = true;
    if (filter.has_value()) context->filter = *filter;
    keepalive_.push_back(context);
    oms_subscription_callbacks callbacks{};
    callbacks.user_data = context.get();
    callbacks.filter = filter.has_value() && !filter->is_none() ? &filter_trampoline : nullptr;
    oms_error error{};
    oms_subscription* handle = nullptr;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_subscription_create(
          client_, session_id.has_value() ? session_id->c_str() : nullptr,
          callbacks.filter != nullptr ? &callbacks : nullptr, &handle, &error);
    }
    require_ok(status, error, context);
    return std::make_shared<NativeSubscription>(handle, context);
  }

  std::string next_request() {
    oms_error error{};
    char* output = nullptr;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_next_request(client_, &output, &error);
    }
    require_ok(status, error, context_);
    return take_string(output);
  }

  void respond(const std::string& request_id_json, const std::string& result_json) {
    oms_error error{};
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_respond(client_, request_id_json.c_str(), result_json.c_str(), &error);
    }
    require_ok(status, error, context_);
  }

  void respond_error(const std::string& request_id_json, int32_t code,
                     const std::string& message, const std::string& data_json) {
    oms_error error{};
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_respond_error(client_, request_id_json.c_str(), code, message.c_str(),
                                        data_json.c_str(), &error);
    }
    require_ok(status, error, context_);
  }

  std::optional<std::string> saved_route(std::optional<double> timeout_seconds) {
    oms_error error{};
    int32_t has_route = 0;
    char* output = nullptr;
    const int32_t has_timeout = timeout_seconds.has_value() ? 1 : 0;
    const double timeout = timeout_seconds.value_or(0.0);
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_client_saved_route(client_, has_timeout, timeout, &has_route, &output,
                                      &error);
    }
    require_ok(status, error, context_);
    std::string json = take_string(output);
    if (has_route == 0) return std::nullopt;
    return json;
  }

  void set_request_timeout(std::optional<double> timeout_seconds) {
    oms_client_set_request_timeout(client_, timeout_seconds.has_value() ? 1 : 0,
                                   timeout_seconds.value_or(0.0));
  }

  bool is_running() const { return client_ != nullptr && oms_client_is_running(client_) != 0; }

  long process_id() const { return client_ == nullptr ? 0 : oms_client_process_id(client_); }

  size_t pending_request_count() const {
    return client_ == nullptr ? 0 : oms_client_pending_request_count(client_);
  }

  size_t active_subscription_count() const {
    return client_ == nullptr ? 0 : oms_client_active_subscription_count(client_);
  }

  size_t pending_notification_count() const {
    return client_ == nullptr ? 0 : oms_client_pending_notification_count(client_);
  }

 private:
  oms_client* client_ = nullptr;
  std::shared_ptr<CallbackContext> context_;
  std::vector<std::shared_ptr<CallbackContext>> keepalive_;
};

class NativeHarness;

class NativeSession {
 public:
  NativeSession(oms_session* handle, NativeHarness* parent);
  NativeSession(const NativeSession&) = delete;
  NativeSession& operator=(const NativeSession&) = delete;
  ~NativeSession();

  std::string id() const;
  std::string get_working_directory();
  std::string set_working_directory(const std::string& path);
  std::string run(const std::string& request_json, std::shared_ptr<Observer> observer);

 private:
  oms_session* handle_ = nullptr;
  NativeHarness* parent_;
};

class NativeHarness {
 public:
  NativeHarness(const std::string& config_json, py::object on_log, py::object on_user_question)
      : context_(std::make_shared<CallbackContext>()) {
    context_->on_log = std::move(on_log);
    context_->on_user_question = std::move(on_user_question);
    keepalive_.push_back(context_);
    oms_callbacks callbacks{};
    callbacks.user_data = context_.get();
    callbacks.on_log = context_->on_log.is_none() ? nullptr : &log_trampoline;
    callbacks.on_user_question =
        context_->on_user_question.is_none() ? nullptr : &user_question_trampoline;
    oms_error error{};
    const int32_t status = oms_harness_create(config_json.c_str(), &callbacks, &harness_, &error);
    require_ok(status, error, context_);
  }

  NativeHarness(const NativeHarness&) = delete;
  NativeHarness& operator=(const NativeHarness&) = delete;

  ~NativeHarness() {
    if (harness_ != nullptr) {
      if (PyGILState_Check()) {
        py::gil_scoped_release release;
        oms_harness_destroy(harness_);
      } else {
        oms_harness_destroy(harness_);
      }
    }
    keepalive_.clear();
  }

  void start() {
    oms_error error{};
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_harness_start(harness_, &error);
    }
    require_ok(status, error, context_);
  }

  void close() {
    if (harness_ == nullptr) return;
    py::gil_scoped_release release;
    oms_harness_close(harness_);
  }

  std::shared_ptr<NativeClient> client() {
    if (!client_) {
      oms_error error{};
      oms_client* raw = nullptr;
      int32_t status = 0;
      {
        py::gil_scoped_release release;
        status = oms_harness_client(harness_, &raw, &error);
      }
      require_ok(status, error, context_);
      client_ = std::make_shared<NativeClient>(raw, context_);
    }
    return client_;
  }

  std::shared_ptr<NativeSession> start_session(std::optional<std::string> session_id) {
    oms_error error{};
    oms_session* raw = nullptr;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_harness_start_session(
          harness_, session_id.has_value() ? session_id->c_str() : nullptr, &raw, &error);
    }
    require_ok(status, error, context_);
    return std::make_shared<NativeSession>(raw, this);
  }

  std::shared_ptr<NativeSession> resume_session(std::optional<std::string> session_id,
                                                const std::string& options_json) {
    if (!session_id.has_value()) throw std::invalid_argument("session_id is required");
    oms_error error{};
    oms_session* raw = nullptr;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_harness_resume_session(harness_, session_id->c_str(), options_json.c_str(),
                                          &raw, &error);
    }
    require_ok(status, error, context_);
    return std::make_shared<NativeSession>(raw, this);
  }

  void keep(const std::shared_ptr<CallbackContext>& context) {
    if (context) keepalive_.push_back(context);
  }

  std::string run(const std::string& request_json, std::shared_ptr<Observer> observer) {
    oms_error error{};
    char* output = nullptr;
    keepalive_.push_back(observer ? observer->context() : nullptr);
    const std::optional<oms_observer> observer_value =
        observer ? std::optional<oms_observer>(observer->raw()) : std::nullopt;
    int32_t status = 0;
    {
      py::gil_scoped_release release;
      status = oms_harness_run(harness_, request_json.c_str(),
                               observer_value ? &*observer_value : nullptr, &output, &error);
    }
    require_ok(status, error, observer ? observer->context() : context_);
    return take_string(output);
  }

  void attach_client(std::shared_ptr<NativeClient> client) { client_ = std::move(client); }

  const std::shared_ptr<CallbackContext>& context() const { return context_; }

  oms_harness* raw() const { return harness_; }

 private:
  oms_harness* harness_ = nullptr;
  std::shared_ptr<CallbackContext> context_;
  std::vector<std::shared_ptr<CallbackContext>> keepalive_;
  std::shared_ptr<NativeClient> client_;
};



NativeSession::NativeSession(oms_session* handle, NativeHarness* parent)
    : handle_(handle), parent_(parent) {}

NativeSession::~NativeSession() {
  if (handle_ != nullptr) oms_session_destroy(handle_);
}

std::string NativeSession::id() const {
  const char* value = oms_session_id(handle_);
  return value == nullptr ? "" : value;
}

std::string NativeSession::get_working_directory() {
  oms_error error{};
  char* output = nullptr;
  int32_t status = 0;
  {
    py::gil_scoped_release release;
    status = oms_session_get_working_directory(handle_, &output, &error);
  }
  require_ok(status, error, parent_->context());
  return take_string(output);
}

std::string NativeSession::set_working_directory(const std::string& path) {
  oms_error error{};
  char* output = nullptr;
  int32_t status = 0;
  {
    py::gil_scoped_release release;
    status = oms_session_set_working_directory(handle_, path.c_str(), &output, &error);
  }
  require_ok(status, error, parent_->context());
  return take_string(output);
}

std::string NativeSession::run(const std::string& request_json,
                               std::shared_ptr<Observer> observer) {
  oms_error error{};
  char* output = nullptr;
  parent_->keep(observer ? observer->context() : nullptr);
  const std::optional<oms_observer> observer_value =
      observer ? std::optional<oms_observer>(observer->raw()) : std::nullopt;
  int32_t status = 0;
  {
    py::gil_scoped_release release;
    status = oms_session_run(handle_, request_json.c_str(),
                             observer_value ? &*observer_value : nullptr, &output, &error);
  }
  require_ok(status, error, observer ? observer->context() : parent_->context());
  return take_string(output);
}


}  // namespace

PYBIND11_MODULE(_core, module) {
  module.doc() = "Native binding over the oh-my-agent-sdk C ABI";

  py::class_<CancellationToken>(module, "CancellationToken")
      .def(py::init<>())
      .def("is_set", &CancellationToken::is_set)
      .def("wait", &CancellationToken::wait, py::arg("timeout") = py::none())
      .def("set", &CancellationToken::set);

  py::class_<Observer, std::shared_ptr<Observer>>(module, "Observer")
      .def(py::init<py::object, py::object>(),
           py::arg("on_notification") = py::none(),
           py::arg("filter") = py::none());

  py::class_<NativeSubscription, std::shared_ptr<NativeSubscription>>(module, "Subscription")
      .def("next", &NativeSubscription::next, py::arg("timeout") = py::none())
      .def("close", &NativeSubscription::close)
      .def("closed", &NativeSubscription::closed);

  py::class_<NativeClient, std::shared_ptr<NativeClient>>(module, "Client")
      .def(py::init<const std::string&, py::object, py::object>(),
           py::arg("config_json"), py::arg("on_log") = py::none(),
           py::arg("on_user_question") = py::none())
      .def("start", &NativeClient::start)
      .def("close", &NativeClient::close)
      .def("initialize", &NativeClient::initialize)
      .def("session_prompt", &NativeClient::session_prompt,
           py::arg("request_json"), py::arg("observer") = nullptr,
           py::arg("subscription") = nullptr)
      .def("resume_session", &NativeClient::resume_session)
      .def("session_query", &NativeClient::session_query)
      .def("get_working_directory", &NativeClient::get_working_directory)
      .def("set_working_directory", &NativeClient::set_working_directory)
      .def("request", &NativeClient::request, py::arg("method"), py::arg("params_json"),
           py::arg("timeout_seconds") = py::none(), py::arg("observer") = nullptr,
           py::arg("subscription") = nullptr)
      .def("notify", &NativeClient::notify)
      .def("next_notification", &NativeClient::next_notification)
      .def("subscription_create", &NativeClient::subscription_create)
      .def("next_request", &NativeClient::next_request)
      .def("respond", &NativeClient::respond)
      .def("respond_error", &NativeClient::respond_error)
      .def("saved_route", &NativeClient::saved_route, py::arg("timeout_seconds") = py::none())
      .def("set_request_timeout", &NativeClient::set_request_timeout)
      .def("is_running", &NativeClient::is_running)
      .def("process_id", &NativeClient::process_id)
      .def("pending_request_count", &NativeClient::pending_request_count)
      .def("active_subscription_count", &NativeClient::active_subscription_count)
      .def("pending_notification_count", &NativeClient::pending_notification_count);

  py::class_<NativeHarness, std::shared_ptr<NativeHarness>>(module, "Harness")
      .def(py::init<const std::string&, py::object, py::object>(),
           py::arg("config_json"), py::arg("on_log") = py::none(),
           py::arg("on_user_question") = py::none())
      .def("start", &NativeHarness::start)
      .def("close", &NativeHarness::close)
      .def("client", &NativeHarness::client)
      .def("start_session", &NativeHarness::start_session, py::arg("session_id") = py::none())
      .def("resume_session", &NativeHarness::resume_session, py::arg("session_id"), py::arg("options_json"))
      .def("run", &NativeHarness::run, py::arg("request_json"), py::arg("observer") = nullptr);

  py::class_<NativeSession, std::shared_ptr<NativeSession>>(module, "Session")
      .def("id", &NativeSession::id)
      .def("get_working_directory", &NativeSession::get_working_directory)
      .def("set_working_directory", &NativeSession::set_working_directory)
      .def("run", &NativeSession::run, py::arg("request_json"), py::arg("observer") = nullptr);

  module.def("abi_version", []() { return oms_abi_version(); });
  module.def("version", []() { return std::string(oms_version()); });
}
