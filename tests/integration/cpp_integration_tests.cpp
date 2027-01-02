// Cross-language integration: drive the shared fixture runtime through the C ABI.
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

#include "cppan/json.hpp"
#include "oh_my_agent_sdk/c_api.h"

namespace {

using cppan::Json;

std::string read_file(const char* path) {
  std::ifstream input(path);
  if (!input) throw std::runtime_error(std::string("cannot read ") + path);
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

void verify(bool condition, std::string_view message) {
  if (!condition) throw std::runtime_error(std::string(message));
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::cerr << "usage: integration_tests <fixture_runtime.py> <expected_run.json>\n";
    return 2;
  }
  try {
    const Json expected = cppan::parse(read_file(argv[2]));
    Json::Object launch_args;
    Json::Array args;
    args.push_back(Json::string("python3"));
    args.push_back(Json::string(argv[1]));
    Json::Object config_fields;
    config_fields.emplace_back("provider", Json::string("mock"));
    config_fields.emplace_back("model", Json::string("mock"));
    config_fields.emplace_back("cwd", Json::string("."));
    config_fields.emplace_back("launch_args", Json::array(std::move(args)));
    const std::string config = cppan::dump(Json::object(std::move(config_fields)));

    oms_error error{};
    oms_harness* harness = nullptr;
    int32_t status = oms_harness_create(config.c_str(), nullptr, &harness, &error);
    if (status != OMS_OK) throw std::runtime_error(error.message ? error.message : "harness create failed");
    oms_session* session = nullptr;
    status = oms_harness_start_session(harness, "integration-1", &session, &error);
    if (status != OMS_OK) {
      const std::string message = error.message ? error.message : "start_session failed";
      oms_error_free(&error);
      oms_harness_destroy(harness);
      throw std::runtime_error(message);
    }
    Json::Object run_request;
    Json::Array blocks;
    Json::Object text_block;
    text_block.emplace_back("type", Json::string("text"));
    text_block.emplace_back("text", Json::string("hello integration"));
    blocks.push_back(Json::object(std::move(text_block)));
    run_request.emplace_back("content_blocks", Json::array(std::move(blocks)));
    char* output = nullptr;
    status = oms_session_run(session, cppan::dump(Json::object(std::move(run_request))).c_str(),
                             nullptr, &output, &error);
    if (status != OMS_OK) {
      const std::string message = error.message ? error.message : "session run failed";
      oms_error_free(&error);
      oms_session_destroy(session);
      oms_harness_destroy(harness);
      throw std::runtime_error(message);
    }
    const Json actual = cppan::parse(output);
    oms_string_free(output);
    oms_session_destroy(session);
    oms_harness_destroy(harness);

    verify(actual.find("session_id") != nullptr &&
               actual.find("session_id")->as_string() == expected.find("sessionId")->as_string(),
           "session id matches fixture");
    verify(actual.find("final_response")->as_string() ==
               expected.find("finalResponse")->as_string(),
           "final response matches fixture");
    verify(actual.find("finish_reason")->as_string() ==
               expected.find("finishReason")->as_string(),
           "finish reason matches fixture");
    Json::Array event_types;
    for (const Json& event : actual.find("events")->as_array()) {
      event_types.push_back(*event.find("type"));
    }
    verify(Json::array(std::move(event_types)) == *expected.find("eventTypes"),
           "event types match fixture");
    Json::Array methods;
    for (const Json& notification : actual.find("notifications")->as_array()) {
      methods.push_back(*notification.find("method"));
    }
    verify(Json::array(std::move(methods)) == *expected.find("notificationMethods"),
           "notification methods match fixture");
    std::cout << "cross-language integration fixture passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "integration failure: " << error.what() << "\n";
    return 1;
  }
}
