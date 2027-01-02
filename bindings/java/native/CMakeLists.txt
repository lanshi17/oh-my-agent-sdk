cmake_minimum_required(VERSION 3.28)
project(oh_my_agent_sdk_jni LANGUAGES CXX)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../../cmake/OhMyAgentSdkWarnings.cmake)

find_package(JNI REQUIRED)

add_library(oh_my_agent_sdk_jni SHARED oh_my_agent_sdk_jni.cpp)
target_include_directories(oh_my_agent_sdk_jni PRIVATE ${JNI_INCLUDE_DIRS})
target_compile_features(oh_my_agent_sdk_jni PRIVATE cxx_std_23)
target_link_libraries(oh_my_agent_sdk_jni PRIVATE oh_my_agent_sdk_c)
oh_my_agent_sdk_enable_warnings(oh_my_agent_sdk_jni)
set_target_properties(oh_my_agent_sdk_jni PROPERTIES
  OUTPUT_NAME oh_my_agent_sdk_jni
  LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/java-native
)
