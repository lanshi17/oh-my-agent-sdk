cmake_minimum_required(VERSION 3.28)
project(oh_my_agent_sdk_runtime LANGUAGES CXX)

include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/OhMyAgentSdkWarnings.cmake)

find_package(Threads REQUIRED)

add_library(oh_my_agent_sdk_runtime STATIC)
target_sources(oh_my_agent_sdk_runtime
  PRIVATE src/client.cpp
  PUBLIC FILE_SET CXX_MODULES FILES
    include/oh_my_agent_sdk/runtime/client.cppm
)
target_include_directories(oh_my_agent_sdk_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(oh_my_agent_sdk_runtime PUBLIC cxx_std_23)
set_target_properties(oh_my_agent_sdk_runtime PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(oh_my_agent_sdk_runtime PUBLIC
  oh_my_agent_sdk_domain
  oh_my_agent_sdk_cppan
  Threads::Threads)
oh_my_agent_sdk_enable_warnings(oh_my_agent_sdk_runtime)
