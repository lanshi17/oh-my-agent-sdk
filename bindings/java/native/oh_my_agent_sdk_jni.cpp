// JNI adapter over the stable C ABI (interfaces/c).
#include <jni.h>

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cppan/json.hpp"
#include "oh_my_agent_sdk/c_api.h"

namespace {

using cppan::Json;

struct AttachedEnv {
  JavaVM* vm = nullptr;
  JNIEnv* env = nullptr;
  bool attached = false;

  explicit AttachedEnv(JavaVM* java_vm) : vm(java_vm) {
    if (vm == nullptr) return;
    void* pointer = nullptr;
    const jint result = vm->GetEnv(&pointer, JNI_VERSION_1_8);
    if (result == JNI_OK) {
      env = static_cast<JNIEnv*>(pointer);
    } else if (result == JNI_EDETACHED) {
      if (vm->AttachCurrentThreadAsDaemon(&pointer, nullptr) == JNI_OK) {
        env = static_cast<JNIEnv*>(pointer);
        attached = true;
      }
    }
  }

  ~AttachedEnv() {
    if (attached && vm != nullptr) vm->DetachCurrentThread();
  }
};

std::u16string utf8_to_utf16(std::string_view input) {
  std::u16string output;
  output.reserve(input.size());
  std::size_t index = 0;
  while (index < input.size()) {
    const unsigned char first = static_cast<unsigned char>(input[index]);
    char32_t codepoint = 0;
    std::size_t length = 1;
    if (first < 0x80) {
      codepoint = first;
    } else if ((first & 0xE0) == 0xC0 && index + 1 < input.size()) {
      codepoint = (first & 0x1F) << 6;
      codepoint |= static_cast<unsigned char>(input[index + 1]) & 0x3F;
      length = 2;
    } else if ((first & 0xF0) == 0xE0 && index + 2 < input.size()) {
      codepoint = (first & 0x0F) << 12;
      codepoint |= (static_cast<unsigned char>(input[index + 1]) & 0x3F) << 6;
      codepoint |= static_cast<unsigned char>(input[index + 2]) & 0x3F;
      length = 3;
    } else if ((first & 0xF8) == 0xF0 && index + 3 < input.size()) {
      codepoint = (first & 0x07) << 18;
      codepoint |= (static_cast<unsigned char>(input[index + 1]) & 0x3F) << 12;
      codepoint |= (static_cast<unsigned char>(input[index + 2]) & 0x3F) << 6;
      codepoint |= static_cast<unsigned char>(input[index + 3]) & 0x3F;
      length = 4;
    } else {
      codepoint = 0xFFFD;
    }
    index += length;
    if (codepoint <= 0xFFFF) {
      output.push_back(static_cast<char16_t>(codepoint));
    } else {
      codepoint -= 0x10000;
      output.push_back(static_cast<char16_t>(0xD800 | (codepoint >> 10)));
      output.push_back(static_cast<char16_t>(0xDC00 | (codepoint & 0x3FF)));
    }
  }
  return output;
}

std::string utf16_to_utf8(const jchar* input, jsize length) {
  std::string output;
  for (jsize index = 0; index < length; ++index) {
    char32_t codepoint = input[index];
    if (codepoint >= 0xD800 && codepoint <= 0xDBFF && index + 1 < length) {
      const char32_t low = input[index + 1];
      if (low >= 0xDC00 && low <= 0xDFFF) {
        codepoint = 0x10000 + ((codepoint - 0xD800) << 10) + (low - 0xDC00);
        ++index;
      }
    }
    if (codepoint < 0x80) {
      output.push_back(static_cast<char>(codepoint));
    } else if (codepoint < 0x800) {
      output.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
      output.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint < 0x10000) {
      output.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
      output.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
      output.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
      output.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
      output.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
      output.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
      output.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
  }
  return output;
}

jstring new_jstring(JNIEnv* env, std::string_view utf8) {
  const std::u16string utf16 = utf8_to_utf16(utf8);
  return env->NewString(reinterpret_cast<const jchar*>(utf16.data()),
                        static_cast<jsize>(utf16.size()));
}

std::string jstring_to_utf8(JNIEnv* env, jstring value) {
  if (value == nullptr) return {};
  const jsize length = env->GetStringLength(value);
  const jchar* chars = env->GetStringChars(value, nullptr);
  if (chars == nullptr) return {};
  std::string result = utf16_to_utf8(chars, length);
  env->ReleaseStringChars(value, chars);
  return result;
}

std::string take_java_exception(JNIEnv* env, std::string_view fallback) {
  jthrowable exception = env->ExceptionOccurred();
  if (exception == nullptr) return std::string(fallback);
  env->ExceptionClear();
  std::string message(fallback);
  jclass throwable = env->FindClass("java/lang/Throwable");
  if (throwable != nullptr) {
    jmethodID get_message =
        env->GetMethodID(throwable, "getMessage", "()Ljava/lang/String;");
    if (get_message != nullptr) {
      jobject text = env->CallObjectMethod(exception, get_message);
      if (env->ExceptionCheck()) {
        env->ExceptionClear();
      } else if (text != nullptr) {
        message = jstring_to_utf8(env, static_cast<jstring>(text));
        env->DeleteLocalRef(text);
      }
    }
    env->DeleteLocalRef(throwable);
  }
  env->DeleteLocalRef(exception);
  return message;
}

struct JniCallbackContext {
  JavaVM* vm = nullptr;
  jobject global_context = nullptr;
  jmethodID on_log = nullptr;
  jmethodID on_user_question = nullptr;
  jmethodID on_notification = nullptr;
  jmethodID filter_notification = nullptr;
  jmethodID filter_enabled = nullptr;
};

JniCallbackContext* make_context(JNIEnv* env, jobject object) {
  if (object == nullptr) return nullptr;
  auto* context = new JniCallbackContext();
  if (env->GetJavaVM(&context->vm) != JNI_OK) {
    delete context;
    return nullptr;
  }
  context->global_context = env->NewGlobalRef(object);
  jclass cls = env->GetObjectClass(object);
  if (cls == nullptr) {
    env->DeleteGlobalRef(context->global_context);
    delete context;
    return nullptr;
  }
  context->on_log = env->GetMethodID(cls, "onLog", "(Ljava/lang/String;)V");
  context->on_user_question = env->GetMethodID(
      cls, "handleUserQuestion", "(Ljava/lang/String;J)Ljava/lang/String;");
  context->on_notification =
      env->GetMethodID(cls, "onNotification", "(Ljava/lang/String;)V");
  context->filter_notification =
      env->GetMethodID(cls, "filterNotification", "(Ljava/lang/String;)I");
  context->filter_enabled = env->GetMethodID(cls, "filterEnabled", "()Z");
  env->DeleteLocalRef(cls);
  if (context->on_log == nullptr || context->on_user_question == nullptr ||
      context->on_notification == nullptr ||
      context->filter_notification == nullptr || context->filter_enabled == nullptr) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteGlobalRef(context->global_context);
    delete context;
    return nullptr;
  }
  return context;
}

void release_context(JNIEnv* env, JniCallbackContext* context) {
  if (context == nullptr) return;
  if (context->global_context != nullptr && env != nullptr) {
    env->DeleteGlobalRef(context->global_context);
  }
  delete context;
}

bool context_filter_enabled(JNIEnv* env, JniCallbackContext* context) {
  if (context == nullptr) return false;
  const jboolean enabled =
      env->CallBooleanMethod(context->global_context, context->filter_enabled);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return false;
  }
  return enabled == JNI_TRUE;
}

void jni_log_trampoline(void* user_data, const char* line) {
  auto* context = static_cast<JniCallbackContext*>(user_data);
  if (context == nullptr) return;
  AttachedEnv scope(context->vm);
  if (scope.env == nullptr) return;
  JNIEnv* env = scope.env;
  if (env->PushLocalFrame(8) != 0) return;
  jstring message = new_jstring(env, line == nullptr ? "" : line);
  if (message != nullptr) {
    env->CallVoidMethod(context->global_context, context->on_log, message);
    if (env->ExceptionCheck()) env->ExceptionClear();
  }
  env->PopLocalFrame(nullptr);
}

int32_t jni_notification_trampoline(void* user_data, const char* notification_json,
                                    char** error_message) {
  auto* context = static_cast<JniCallbackContext*>(user_data);
  if (context == nullptr) return 0;
  AttachedEnv scope(context->vm);
  if (scope.env == nullptr) {
    if (error_message != nullptr) *error_message = oms_alloc_string("JNI attach failed");
    return 1;
  }
  JNIEnv* env = scope.env;
  const std::string fallback = "notification callback failed";
  if (env->PushLocalFrame(8) != 0) return 0;
  jstring payload = new_jstring(env, notification_json == nullptr ? "{}" : notification_json);
  std::string error;
  bool failed = false;
  if (payload == nullptr) {
    failed = true;
  } else {
    env->CallVoidMethod(context->global_context, context->on_notification, payload);
    if (env->ExceptionCheck()) {
      failed = true;
      error = take_java_exception(env, fallback);
    }
  }
  env->PopLocalFrame(nullptr);
  if (failed) {
    if (error.empty()) error = fallback;
    if (error_message != nullptr) *error_message = oms_alloc_string(error.c_str());
    return 1;
  }
  return 0;
}

int32_t jni_filter_trampoline(void* user_data, const char* notification_json,
                              int32_t* out_matches, char** error_message) {
  auto* context = static_cast<JniCallbackContext*>(user_data);
  if (out_matches != nullptr) *out_matches = 0;
  if (context == nullptr) return 0;
  AttachedEnv scope(context->vm);
  if (scope.env == nullptr) {
    if (error_message != nullptr) *error_message = oms_alloc_string("JNI attach failed");
    return 1;
  }
  JNIEnv* env = scope.env;
  const std::string fallback = "notification filter failed";
  if (env->PushLocalFrame(8) != 0) return 0;
  jstring payload = new_jstring(env, notification_json == nullptr ? "{}" : notification_json);
  if (payload == nullptr) {
    env->PopLocalFrame(nullptr);
    if (error_message != nullptr) *error_message = oms_alloc_string("JNI string creation failed");
    return 1;
  }
  const jint result = env->CallIntMethod(context->global_context,
                                         context->filter_notification, payload);
  if (env->ExceptionCheck()) {
    const std::string error = take_java_exception(env, fallback);
    env->PopLocalFrame(nullptr);
    if (error_message != nullptr) *error_message = oms_alloc_string(error.c_str());
    return 1;
  }
  env->PopLocalFrame(nullptr);
  if (out_matches != nullptr) *out_matches = result != 0 ? 1 : 0;
  return 0;
}

int32_t jni_user_question_trampoline(void* user_data, const char* request_json,
                                     const oms_cancellation* cancellation,
                                     char** out_answer_json, char** error_message) {
  auto* context = static_cast<JniCallbackContext*>(user_data);
  if (context == nullptr) {
    if (error_message != nullptr) *error_message = oms_alloc_string("no user-question handler");
    return 1;
  }
  AttachedEnv scope(context->vm);
  if (scope.env == nullptr) {
    if (error_message != nullptr) *error_message = oms_alloc_string("JNI attach failed");
    return 1;
  }
  JNIEnv* env = scope.env;
  const std::string fallback = "user-question handler failed";
  if (env->PushLocalFrame(8) != 0) return 0;
  jstring request = new_jstring(env, request_json == nullptr ? "{}" : request_json);
  if (request == nullptr) {
    env->PopLocalFrame(nullptr);
    if (error_message != nullptr) *error_message = oms_alloc_string("JNI string creation failed");
    return 1;
  }
  jobject result = env->CallObjectMethod(
      context->global_context, context->on_user_question, request,
      static_cast<jlong>(reinterpret_cast<std::intptr_t>(cancellation)));
  if (env->ExceptionCheck()) {
    const std::string error = take_java_exception(env, fallback);
    env->PopLocalFrame(nullptr);
    if (error_message != nullptr) *error_message = oms_alloc_string(error.c_str());
    return 1;
  }
  if (result == nullptr) {
    env->PopLocalFrame(nullptr);
    if (error_message != nullptr) *error_message = oms_alloc_string("user-question handler returned no answer");
    return 1;
  }
  const std::string answer = jstring_to_utf8(env, static_cast<jstring>(result));
  env->PopLocalFrame(nullptr);
  if (out_answer_json != nullptr) *out_answer_json = oms_alloc_string(answer.c_str());
  return 0;
}

// ---------------------------------------------------------------------------
// Envelope helpers
// ---------------------------------------------------------------------------

Json error_envelope(int32_t status, oms_error& error) {
  const int32_t code = error.code != 0 ? error.code : status;
  const int32_t jsonrpc_code = error.jsonrpc_code;
  const std::string message = error.message == nullptr ? "native call failed" : error.message;
  Json data = Json::null();
  if (error.data_json != nullptr) {
    try {
      data = cppan::parse(error.data_json);
    } catch (const cppan::JsonError&) {
      data = Json::string(error.data_json);
    }
  }
  Json::Object error_fields;
  error_fields.emplace_back("code", Json::integer(code));
  error_fields.emplace_back("jsonrpcCode", Json::integer(jsonrpc_code));
  error_fields.emplace_back("message", Json::string(message));
  error_fields.emplace_back("data", data);
  Json::Object fields;
  fields.emplace_back("ok", Json::boolean(false));
  fields.emplace_back("error", Json::object(std::move(error_fields)));
  return Json::object(std::move(fields));
}

jstring jstring_envelope(JNIEnv* env, const Json& envelope) {
  return new_jstring(env, cppan::dump(envelope));
}

jstring ok_value(JNIEnv* env, Json value) {
  Json::Object fields;
  fields.emplace_back("ok", Json::boolean(true));
  fields.emplace_back("value", std::move(value));
  return jstring_envelope(env, Json::object(std::move(fields)));
}

jstring ok_void(JNIEnv* env) {
  Json::Object fields;
  fields.emplace_back("ok", Json::boolean(true));
  return jstring_envelope(env, Json::object(std::move(fields)));
}

jstring finish_string_output(JNIEnv* env, int32_t status, oms_error& error, char* output) {
  if (status != OMS_OK) {
    oms_string_free(output);
    const Json envelope = error_envelope(status, error);
    oms_error_free(&error);
    return jstring_envelope(env, envelope);
  }
  Json value = Json::null();
  if (output != nullptr) {
    try {
      value = cppan::parse(output);
    } catch (const cppan::JsonError&) {
      value = Json::string(output);
    }
    oms_string_free(output);
  }
  return ok_value(env, std::move(value));
}

jstring finish_void(JNIEnv* env, int32_t status, oms_error& error) {
  if (status != OMS_OK) {
    const Json envelope = error_envelope(status, error);
    oms_error_free(&error);
    return jstring_envelope(env, envelope);
  }
  return ok_void(env);
}

std::mutex g_registry_mutex;
std::map<jlong, std::vector<JniCallbackContext*>> g_client_contexts;
std::map<jlong, JniCallbackContext*> g_harness_contexts;

void register_client_context(jlong handle, JniCallbackContext* context) {
  if (context == nullptr) return;
  std::lock_guard<std::mutex> lock(g_registry_mutex);
  g_client_contexts[handle].push_back(context);
}

void clear_client_contexts(JNIEnv* env, jlong handle) {
  std::vector<JniCallbackContext*> contexts;
  {
    std::lock_guard<std::mutex> lock(g_registry_mutex);
    const auto found = g_client_contexts.find(handle);
    if (found != g_client_contexts.end()) {
      contexts = std::move(found->second);
      g_client_contexts.erase(found);
    }
  }
  for (JniCallbackContext* context : contexts) release_context(env, context);
}

void register_harness_context(jlong handle, JniCallbackContext* context) {
  if (context == nullptr) return;
  std::lock_guard<std::mutex> lock(g_registry_mutex);
  g_harness_contexts[handle] = context;
}

void clear_harness_context(JNIEnv* env, jlong handle) {
  JniCallbackContext* context = nullptr;
  {
    std::lock_guard<std::mutex> lock(g_registry_mutex);
    const auto found = g_harness_contexts.find(handle);
    if (found != g_harness_contexts.end()) {
      context = found->second;
      g_harness_contexts.erase(found);
    }
  }
  release_context(env, context);
}

template <typename T>
T* handle_pointer(jlong handle) {
  return reinterpret_cast<T*>(static_cast<std::intptr_t>(handle));
}

template <typename T>
jlong pointer_handle(T* pointer) {
  return static_cast<jlong>(reinterpret_cast<std::intptr_t>(pointer));
}

thread_local std::vector<JniCallbackContext*> t_stack_contexts;

oms_observer make_observer(JNIEnv* env, jlong client_handle, jobject callback_object,
                           jlong subscription_handle, bool& persistent) {
  oms_observer observer{};
  observer.subscription = handle_pointer<oms_subscription>(subscription_handle);
  if (callback_object == nullptr) return observer;
  JniCallbackContext* context = make_context(env, callback_object);
  if (context == nullptr) return observer;
  observer.user_data = context;
  observer.on_notification = &jni_notification_trampoline;
  observer.filter = &jni_filter_trampoline;
  persistent = context_filter_enabled(env, context);
  if (persistent) {
    register_client_context(client_handle, context);
  } else {
    // Lifetime is the synchronous native call; callbacks run on this thread.
    t_stack_contexts.push_back(context);
  }
  return observer;
}

}  // namespace

extern "C" {

JNIEXPORT jint JNICALL Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeAbiVersion(
    JNIEnv*, jclass) {
  return static_cast<jint>(oms_abi_version());
}

JNIEXPORT jstring JNICALL Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeVersion(
    JNIEnv* env, jclass) {
  return new_jstring(env, oms_version());
}

JNIEXPORT jboolean JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeCancellationIsSet(
    JNIEnv*, jclass, jlong handle) {
  return oms_cancellation_is_set(handle_pointer<oms_cancellation>(handle)) != 0
             ? JNI_TRUE
             : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeCancellationWait(
    JNIEnv*, jclass, jlong handle, jdouble timeout_seconds) {
  return oms_cancellation_wait(handle_pointer<oms_cancellation>(handle), timeout_seconds) != 0
             ? JNI_TRUE
             : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeCancellationSet(
    JNIEnv*, jclass, jlong handle) {
  oms_cancellation_set(handle_pointer<oms_cancellation>(handle));
}

JNIEXPORT jstring JNICALL Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientCreate(
    JNIEnv* env, jclass, jstring config_json, jobject callbacks, jboolean has_user_question) {
  const std::string config = jstring_to_utf8(env, config_json);
  JniCallbackContext* context = make_context(env, callbacks);
  oms_callbacks native_callbacks{};
  native_callbacks.user_data = context;
  native_callbacks.on_log = context == nullptr ? nullptr : &jni_log_trampoline;
  native_callbacks.on_user_question =
      (context != nullptr && has_user_question == JNI_TRUE) ? &jni_user_question_trampoline
                                                           : nullptr;
  oms_client* client = nullptr;
  oms_error error{};
  const int32_t status = oms_client_create(
      config.c_str(), context == nullptr ? nullptr : &native_callbacks, &client, &error);
  if (status != OMS_OK) {
    release_context(env, context);
    const Json envelope = error_envelope(status, error);
    oms_error_free(&error);
    return jstring_envelope(env, envelope);
  }
  const jlong handle = pointer_handle(client);
  register_client_context(handle, context);
  return ok_value(env, Json::integer(handle));
}

JNIEXPORT jstring JNICALL Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientStart(
    JNIEnv* env, jclass, jlong handle) {
  oms_error error{};
  const int32_t status = oms_client_start(handle_pointer<oms_client>(handle), &error);
  return finish_void(env, status, error);
}

JNIEXPORT jstring JNICALL Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientClose(
    JNIEnv* env, jclass, jlong handle) {
  oms_client_close(handle_pointer<oms_client>(handle));
  return ok_void(env);
}

JNIEXPORT jstring JNICALL Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientDestroy(
    JNIEnv* env, jclass, jlong handle) {
  oms_client_destroy(handle_pointer<oms_client>(handle));
  clear_client_contexts(env, handle);
  return ok_void(env);
}

JNIEXPORT jstring JNICALL Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientInitialize(
    JNIEnv* env, jclass, jlong handle, jstring options_json) {
  const std::string options = jstring_to_utf8(env, options_json);
  oms_error error{};
  char* output = nullptr;
  const int32_t status =
      oms_client_initialize(handle_pointer<oms_client>(handle), options.c_str(), &output, &error);
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientSessionPrompt(
    JNIEnv* env, jclass, jlong handle, jstring request_json, jobject observer_object,
    jlong subscription_handle) {
  const std::string request = jstring_to_utf8(env, request_json);
  bool persistent = false;
  t_stack_contexts.clear();
  oms_observer observer =
      make_observer(env, handle, observer_object, subscription_handle, persistent);
  oms_error error{};
  char* output = nullptr;
  const int32_t status = oms_client_session_prompt(
      handle_pointer<oms_client>(handle), request.c_str(),
      observer_object == nullptr && subscription_handle == 0 ? nullptr : &observer,
      &output, &error);
  for (JniCallbackContext* context : t_stack_contexts) release_context(env, context);
  t_stack_contexts.clear();
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientResumeSession(
    JNIEnv* env, jclass, jlong handle, jstring request_json) {
  const std::string request = jstring_to_utf8(env, request_json);
  oms_error error{};
  const int32_t status =
      oms_client_resume_session(handle_pointer<oms_client>(handle), request.c_str(), &error);
  return finish_void(env, status, error);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientSessionQuery(
    JNIEnv* env, jclass, jlong handle, jstring request_json) {
  const std::string request = jstring_to_utf8(env, request_json);
  oms_error error{};
  char* output = nullptr;
  const int32_t status = oms_client_session_query(
      handle_pointer<oms_client>(handle), request.c_str(), &output, &error);
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientGetWorkingDirectory(
    JNIEnv* env, jclass, jlong handle, jstring session_id) {
  const std::string session = jstring_to_utf8(env, session_id);
  oms_error error{};
  char* output = nullptr;
  const int32_t status = oms_client_get_working_directory(
      handle_pointer<oms_client>(handle), session.c_str(), &output, &error);
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientSetWorkingDirectory(
    JNIEnv* env, jclass, jlong handle, jstring session_id, jstring path) {
  const std::string session = jstring_to_utf8(env, session_id);
  const std::string path_text = jstring_to_utf8(env, path);
  oms_error error{};
  char* output = nullptr;
  const int32_t status = oms_client_set_working_directory(
      handle_pointer<oms_client>(handle), session.c_str(), path_text.c_str(), &output, &error);
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientRequest(
    JNIEnv* env, jclass, jlong handle, jstring method, jstring params_json,
    jboolean has_timeout, jdouble timeout_seconds, jobject observer_object,
    jlong subscription_handle) {
  const std::string method_text = jstring_to_utf8(env, method);
  const std::string params = jstring_to_utf8(env, params_json);
  t_stack_contexts.clear();
  bool persistent = false;
  oms_observer observer =
      make_observer(env, handle, observer_object, subscription_handle, persistent);
  oms_request_options options{};
  options.has_timeout = has_timeout == JNI_TRUE ? 1 : 0;
  options.timeout_seconds = timeout_seconds;
  oms_error error{};
  char* output = nullptr;
  const int32_t status = oms_client_request(
      handle_pointer<oms_client>(handle), method_text.c_str(), params.c_str(), &options,
      observer_object == nullptr && subscription_handle == 0 ? nullptr : &observer, &output,
      &error);
  for (JniCallbackContext* context : t_stack_contexts) release_context(env, context);
  t_stack_contexts.clear();
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientNotify(
    JNIEnv* env, jclass, jlong handle, jstring method, jstring params_json) {
  const std::string method_text = jstring_to_utf8(env, method);
  const std::string params = jstring_to_utf8(env, params_json);
  oms_error error{};
  const int32_t status = oms_client_notify(handle_pointer<oms_client>(handle),
                                           method_text.c_str(), params.c_str(), &error);
  return finish_void(env, status, error);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientNextNotification(
    JNIEnv* env, jclass, jlong handle) {
  oms_error error{};
  char* output = nullptr;
  const int32_t status =
      oms_client_next_notification(handle_pointer<oms_client>(handle), &output, &error);
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientSubscriptionCreate(
    JNIEnv* env, jclass, jlong client_handle, jstring session_id, jobject callbacks) {
  const std::string session = jstring_to_utf8(env, session_id);
  const bool has_session = session_id != nullptr;
  JniCallbackContext* context = make_context(env, callbacks);
  const bool filter_enabled = context != nullptr && context_filter_enabled(env, context);
  oms_subscription_callbacks subscription_callbacks{};
  subscription_callbacks.user_data = context;
  subscription_callbacks.filter = filter_enabled ? &jni_filter_trampoline : nullptr;
  oms_subscription* subscription = nullptr;
  oms_error error{};
  const int32_t status = oms_client_subscription_create(
      handle_pointer<oms_client>(client_handle),
      has_session ? session.c_str() : nullptr,
      (!has_session && filter_enabled) ? &subscription_callbacks : nullptr, &subscription,
      &error);
  if (status != OMS_OK) {
    release_context(env, context);
    const Json envelope = error_envelope(status, error);
    oms_error_free(&error);
    return jstring_envelope(env, envelope);
  }
  if (!has_session && filter_enabled) {
    register_client_context(client_handle, context);
  } else {
    release_context(env, context);
  }
  return ok_value(env, Json::integer(pointer_handle(subscription)));
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeSubscriptionNext(
    JNIEnv* env, jclass, jlong handle, jboolean has_timeout, jdouble timeout_seconds) {
  oms_error error{};
  char* output = nullptr;
  const int32_t status = oms_subscription_next(
      handle_pointer<oms_subscription>(handle), has_timeout == JNI_TRUE ? 1 : 0,
      timeout_seconds, &output, &error);
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeSubscriptionDestroy(
    JNIEnv* env, jclass, jlong handle) {
  oms_subscription_destroy(handle_pointer<oms_subscription>(handle));
  return ok_void(env);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientNextRequest(
    JNIEnv* env, jclass, jlong handle) {
  oms_error error{};
  char* output = nullptr;
  const int32_t status =
      oms_client_next_request(handle_pointer<oms_client>(handle), &output, &error);
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientRespond(
    JNIEnv* env, jclass, jlong handle, jstring request_id_json, jstring result_json) {
  const std::string id = jstring_to_utf8(env, request_id_json);
  const std::string result = jstring_to_utf8(env, result_json);
  oms_error error{};
  const int32_t status = oms_client_respond(handle_pointer<oms_client>(handle), id.c_str(),
                                            result.c_str(), &error);
  return finish_void(env, status, error);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientRespondError(
    JNIEnv* env, jclass, jlong handle, jstring request_id_json, jint code, jstring message,
    jstring data_json) {
  const std::string id = jstring_to_utf8(env, request_id_json);
  const std::string message_text = jstring_to_utf8(env, message);
  const std::string data = jstring_to_utf8(env, data_json);
  oms_error error{};
  const int32_t status = oms_client_respond_error(
      handle_pointer<oms_client>(handle), id.c_str(), static_cast<int32_t>(code),
      message_text.c_str(), data.empty() ? nullptr : data.c_str(), &error);
  return finish_void(env, status, error);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientSavedRoute(
    JNIEnv* env, jclass, jlong handle, jboolean has_timeout, jdouble timeout_seconds) {
  int32_t has_route = 0;
  char* output = nullptr;
  oms_error error{};
  const int32_t status = oms_client_saved_route(
      handle_pointer<oms_client>(handle), has_timeout == JNI_TRUE ? 1 : 0, timeout_seconds,
      &has_route, &output, &error);
  if (status != OMS_OK) {
    oms_string_free(output);
    const Json envelope = error_envelope(status, error);
    oms_error_free(&error);
    return jstring_envelope(env, envelope);
  }
  Json value = Json::null();
  if (has_route != 0 && output != nullptr) {
    try {
      value = cppan::parse(output);
    } catch (const cppan::JsonError&) {
      value = Json::null();
    }
  }
  oms_string_free(output);
  return ok_value(env, std::move(value));
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientSetRequestTimeout(
    JNIEnv* env, jclass, jlong handle, jboolean has_value, jdouble timeout_seconds) {
  oms_client_set_request_timeout(handle_pointer<oms_client>(handle), has_value == JNI_TRUE ? 1 : 0,
                                 timeout_seconds);
  return ok_void(env);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientIsRunning(
    JNIEnv* env, jclass, jlong handle) {
  return ok_value(env, Json::boolean(oms_client_is_running(handle_pointer<oms_client>(handle)) != 0));
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientProcessId(
    JNIEnv* env, jclass, jlong handle) {
  return ok_value(env, Json::integer(oms_client_process_id(handle_pointer<oms_client>(handle))));
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientPendingRequestCount(
    JNIEnv* env, jclass, jlong handle) {
  return ok_value(env, Json::integer(static_cast<std::int64_t>(
                             oms_client_pending_request_count(handle_pointer<oms_client>(handle)))));
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientActiveSubscriptionCount(
    JNIEnv* env, jclass, jlong handle) {
  return ok_value(
      env, Json::integer(static_cast<std::int64_t>(
               oms_client_active_subscription_count(handle_pointer<oms_client>(handle)))));
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeClientPendingNotificationCount(
    JNIEnv* env, jclass, jlong handle) {
  return ok_value(
      env, Json::integer(static_cast<std::int64_t>(
               oms_client_pending_notification_count(handle_pointer<oms_client>(handle)))));
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeHarnessCreate(
    JNIEnv* env, jclass, jstring config_json, jobject callbacks, jboolean has_user_question) {
  const std::string config = jstring_to_utf8(env, config_json);
  JniCallbackContext* context = make_context(env, callbacks);
  oms_callbacks native_callbacks{};
  native_callbacks.user_data = context;
  native_callbacks.on_log = context == nullptr ? nullptr : &jni_log_trampoline;
  native_callbacks.on_user_question =
      (context != nullptr && has_user_question == JNI_TRUE) ? &jni_user_question_trampoline
                                                           : nullptr;
  oms_harness* harness = nullptr;
  oms_error error{};
  const int32_t status = oms_harness_create(
      config.c_str(), context == nullptr ? nullptr : &native_callbacks, &harness, &error);
  if (status != OMS_OK) {
    release_context(env, context);
    const Json envelope = error_envelope(status, error);
    oms_error_free(&error);
    return jstring_envelope(env, envelope);
  }
  const jlong handle = pointer_handle(harness);
  register_harness_context(handle, context);
  return ok_value(env, Json::integer(handle));
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeHarnessStart(
    JNIEnv* env, jclass, jlong handle) {
  oms_error error{};
  const int32_t status = oms_harness_start(handle_pointer<oms_harness>(handle), &error);
  return finish_void(env, status, error);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeHarnessClose(
    JNIEnv* env, jclass, jlong handle) {
  oms_harness_close(handle_pointer<oms_harness>(handle));
  return ok_void(env);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeHarnessDestroy(
    JNIEnv* env, jclass, jlong handle) {
  oms_harness_destroy(handle_pointer<oms_harness>(handle));
  clear_harness_context(env, handle);
  return ok_void(env);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeHarnessClient(
    JNIEnv* env, jclass, jlong handle) {
  oms_client* client = nullptr;
  oms_error error{};
  const int32_t status =
      oms_harness_client(handle_pointer<oms_harness>(handle), &client, &error);
  if (status != OMS_OK) {
    const Json envelope = error_envelope(status, error);
    oms_error_free(&error);
    return jstring_envelope(env, envelope);
  }
  return ok_value(env, Json::integer(pointer_handle(client)));
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeHarnessStartSession(
    JNIEnv* env, jclass, jlong handle, jstring session_id) {
  const std::string session = jstring_to_utf8(env, session_id);
  oms_session* created = nullptr;
  oms_error error{};
  const int32_t status = oms_harness_start_session(
      handle_pointer<oms_harness>(handle), session_id == nullptr ? nullptr : session.c_str(),
      &created, &error);
  if (status != OMS_OK) {
    const Json envelope = error_envelope(status, error);
    oms_error_free(&error);
    return jstring_envelope(env, envelope);
  }
  return ok_value(env, Json::integer(pointer_handle(created)));
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeHarnessResumeSession(
    JNIEnv* env, jclass, jlong handle, jstring session_id, jstring options_json) {
  const std::string session = jstring_to_utf8(env, session_id);
  const std::string options = jstring_to_utf8(env, options_json);
  oms_session* created = nullptr;
  oms_error error{};
  const int32_t status = oms_harness_resume_session(
      handle_pointer<oms_harness>(handle), session.c_str(), options.c_str(), &created, &error);
  if (status != OMS_OK) {
    const Json envelope = error_envelope(status, error);
    oms_error_free(&error);
    return jstring_envelope(env, envelope);
  }
  return ok_value(env, Json::integer(pointer_handle(created)));
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeHarnessRun(
    JNIEnv* env, jclass, jlong handle, jstring request_json, jobject observer_object) {
  const std::string request = jstring_to_utf8(env, request_json);
  t_stack_contexts.clear();
  oms_observer observer{};
  if (observer_object != nullptr) {
    JniCallbackContext* context = make_context(env, observer_object);
    if (context != nullptr) {
      observer.user_data = context;
      observer.on_notification = &jni_notification_trampoline;
      t_stack_contexts.push_back(context);
    }
  }
  oms_error error{};
  char* output = nullptr;
  const int32_t status = oms_harness_run(
      handle_pointer<oms_harness>(handle), request.c_str(),
      observer_object == nullptr ? nullptr : &observer, &output, &error);
  for (JniCallbackContext* context : t_stack_contexts) release_context(env, context);
  t_stack_contexts.clear();
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeSessionId(
    JNIEnv* env, jclass, jlong handle) {
  const char* value = oms_session_id(handle_pointer<oms_session>(handle));
  return ok_value(env, Json::string(value == nullptr ? "" : value));
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeSessionGetWorkingDirectory(
    JNIEnv* env, jclass, jlong handle) {
  oms_error error{};
  char* output = nullptr;
  const int32_t status = oms_session_get_working_directory(
      handle_pointer<oms_session>(handle), &output, &error);
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeSessionSetWorkingDirectory(
    JNIEnv* env, jclass, jlong handle, jstring path) {
  const std::string path_text = jstring_to_utf8(env, path);
  oms_error error{};
  char* output = nullptr;
  const int32_t status = oms_session_set_working_directory(
      handle_pointer<oms_session>(handle), path_text.c_str(), &output, &error);
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeSessionRun(
    JNIEnv* env, jclass, jlong handle, jstring request_json, jobject observer_object) {
  const std::string request = jstring_to_utf8(env, request_json);
  t_stack_contexts.clear();
  oms_observer observer{};
  if (observer_object != nullptr) {
    JniCallbackContext* context = make_context(env, observer_object);
    if (context != nullptr) {
      observer.user_data = context;
      observer.on_notification = &jni_notification_trampoline;
      t_stack_contexts.push_back(context);
    }
  }
  oms_error error{};
  char* output = nullptr;
  const int32_t status = oms_session_run(
      handle_pointer<oms_session>(handle), request.c_str(),
      observer_object == nullptr ? nullptr : &observer, &output, &error);
  for (JniCallbackContext* context : t_stack_contexts) release_context(env, context);
  t_stack_contexts.clear();
  return finish_string_output(env, status, error, output);
}

JNIEXPORT jstring JNICALL
Java_io_github_lanshi17_ohmyagent_sdk_runtime_NativeBridge_nativeSessionDestroy(
    JNIEnv* env, jclass, jlong handle) {
  oms_session_destroy(handle_pointer<oms_session>(handle));
  return ok_void(env);
}

}  // extern "C"
