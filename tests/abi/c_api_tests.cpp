// Boundary tests for the stable C ABI: error mapping, ownership and handles.
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>

#include "oh_my_agent_sdk/c_api.h"

namespace {

int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
  }
}

std::string message_of(const oms_error& error) {
  return error.message == nullptr ? "" : error.message;
}

void test_metadata_and_strings() {
  expect(oms_abi_version() == OMS_ABI_VERSION, "ABI version matches header");
  expect(std::string_view(oms_version()).size() > 0, "core version is reported");
  char* value = oms_alloc_string("hello");
  expect(value != nullptr && std::string(value) == "hello", "alloc_string copies UTF-8");
  oms_string_free(value);
  oms_string_free(nullptr);
  oms_alloc_string(nullptr);
}

void test_error_mapping() {
  oms_error error{};
  oms_client* client = nullptr;
  int32_t status = oms_client_create("{not json", nullptr, &client, &error);
  expect(status == OMS_ERROR_ARGUMENT, "invalid config is an argument error");
  expect(error.code == OMS_ERROR_ARGUMENT, "error carries code");
  expect(std::string(message_of(error)).find("client config") != std::string::npos,
         "error carries message");
  oms_error_free(&error);
  expect(error.message == nullptr && error.data_json == nullptr, "error_free clears fields");

  status = oms_client_create("{\"dsh_bin\":4}", nullptr, &client, &error);
  expect(status == OMS_ERROR_ARGUMENT, "wrong field type is an argument error");
  oms_error_free(&error);
  oms_string_free(nullptr);
}

void test_client_lifecycle_errors() {
  oms_error error{};
  oms_client* client = nullptr;
  int32_t status = oms_client_create("{}", nullptr, &client, &error);
  expect(status == OMS_OK && client != nullptr, "default client creates");
  expect(oms_client_is_running(client) == 0, "client is not running before start");
  expect(oms_client_process_id(client) == 0, "process id is zero before start");
  expect(oms_client_pending_request_count(client) == 0, "no pending requests");
  expect(oms_client_active_subscription_count(client) == 0, "no active subscriptions");

  status = oms_client_notify(client, "ping", "{}", &error);
  expect(status == OMS_ERROR_TRANSPORT_CLOSED, "notify before start reports transport closed");
  oms_error_free(&error);

  oms_subscription* subscription = nullptr;
  status = oms_client_subscription_create(client, nullptr, nullptr, &subscription, &error);
  expect(status == OMS_OK && subscription != nullptr, "subscription creates before start");
  char* output = nullptr;
  status = oms_subscription_next(subscription, 1, 0.0, &output, &error);
  expect(status == OMS_ERROR_TIMEOUT, "empty subscription poll times out");
  expect(std::string(message_of(error)).find("timed out") != std::string::npos,
         "timeout message is preserved");
  oms_error_free(&error);
  oms_subscription_close(subscription);
  oms_subscription_destroy(subscription);

  char* result = nullptr;
  status = oms_client_session_query(client, "{\"bad\":true}", &result, &error);
  expect(status == OMS_ERROR_ARGUMENT, "missing session_id is an argument error");
  oms_error_free(&error);
  oms_client_close(client);
  oms_client_close(client);
  oms_client_destroy(client);
}

void test_harness_lifecycle_errors() {
  oms_error error{};
  oms_harness* harness = nullptr;
  int32_t status = oms_harness_create(
      "{\"provider\":\" \",\"model\":\"m\"}", nullptr, &harness, &error);
  expect(status == OMS_OK && harness != nullptr, "harness creates");
  status = oms_harness_start(harness, &error);
  expect(status == OMS_ERROR_ARGUMENT, "blank provider is an argument error");
  expect(std::string(message_of(error)).find("provider") != std::string::npos,
         "argument error preserves message");
  oms_error_free(&error);
  oms_harness_close(harness);
  oms_harness_destroy(harness);

  status = oms_harness_create("[]", nullptr, &harness, &error);
  expect(status == OMS_ERROR_ARGUMENT, "non-object harness config is rejected");
  oms_error_free(&error);

  status = oms_harness_create("{}", nullptr, &harness, &error);
  expect(status == OMS_OK && harness != nullptr, "default harness creates");
  oms_session* session = nullptr;
  status = oms_harness_start_session(harness, "main", &session, &error);
  expect(status != OMS_OK && session == nullptr, "start_session fails without runtime");
  oms_error_free(&error);
  oms_harness_destroy(harness);
}

}  // namespace

int main() {
  test_metadata_and_strings();
  test_error_mapping();
  test_client_lifecycle_errors();
  test_harness_lifecycle_errors();
  if (failures != 0) {
    std::cerr << failures << " test(s) failed\n";
    return 1;
  }
  std::cout << "all C ABI tests passed\n";
  return 0;
}
