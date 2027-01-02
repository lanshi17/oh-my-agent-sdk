add_executable(oh_my_agent_sdk_integration_tests cpp_integration_tests.cpp)
target_compile_features(oh_my_agent_sdk_integration_tests PRIVATE cxx_std_23)
target_link_libraries(oh_my_agent_sdk_integration_tests PRIVATE oh_my_agent_sdk_c)
oh_my_agent_sdk_enable_warnings(oh_my_agent_sdk_integration_tests)
add_test(NAME integration_tests
  COMMAND oh_my_agent_sdk_integration_tests
          ${CMAKE_CURRENT_SOURCE_DIR}/fixture_runtime.py
          ${CMAKE_CURRENT_SOURCE_DIR}/expected_run.json)
