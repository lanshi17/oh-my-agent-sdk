cmake_minimum_required(VERSION 3.28)
project(oh_my_agent_sdk_core LANGUAGES CXX)

include(${CMAKE_CURRENT_SOURCE_DIR}/../cmake/OhMyAgentSdkWarnings.cmake)

add_library(oh_my_agent_sdk_cppan STATIC)
target_sources(oh_my_agent_sdk_cppan
  PUBLIC FILE_SET CXX_MODULES FILES
    include/cppan/json.cppm
    include/cppan/profile.cppm
    include/cppan/wire.cppm
)
set_target_properties(oh_my_agent_sdk_cppan PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(oh_my_agent_sdk_cppan PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(oh_my_agent_sdk_cppan PUBLIC cxx_std_23)
oh_my_agent_sdk_enable_warnings(oh_my_agent_sdk_cppan)

add_library(cppan_port_oh_my_agent_sdk_domain_runs STATIC)
target_sources(cppan_port_oh_my_agent_sdk_domain_runs
  PRIVATE src/port.cpp
  PUBLIC FILE_SET CXX_MODULES FILES
    include/oh_my_agent_sdk_domain_runs/port.cppm
)
set_target_properties(cppan_port_oh_my_agent_sdk_domain_runs PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(cppan_port_oh_my_agent_sdk_domain_runs PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(cppan_port_oh_my_agent_sdk_domain_runs PUBLIC cxx_std_23)
target_link_libraries(cppan_port_oh_my_agent_sdk_domain_runs PUBLIC oh_my_agent_sdk_cppan)
oh_my_agent_sdk_enable_warnings(cppan_port_oh_my_agent_sdk_domain_runs)

add_library(oh_my_agent_sdk_domain STATIC)
target_sources(oh_my_agent_sdk_domain
  PRIVATE
    src/domain/models.cpp
    src/domain/runs.cpp
  PUBLIC FILE_SET CXX_MODULES FILES
    include/oh_my_agent_sdk/domain/errors.cppm
    include/oh_my_agent_sdk/domain/models.cppm
    include/oh_my_agent_sdk/domain/runs.cppm
    include/oh_my_agent_sdk/domain/experimental/experimental.cppm
)
target_include_directories(oh_my_agent_sdk_domain PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(oh_my_agent_sdk_domain PUBLIC cxx_std_23)
set_target_properties(oh_my_agent_sdk_domain PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(oh_my_agent_sdk_domain PUBLIC
  cppan_port_oh_my_agent_sdk_domain_runs
  oh_my_agent_sdk_cppan)
oh_my_agent_sdk_enable_warnings(oh_my_agent_sdk_domain)

add_library(oh_my_agent_sdk_service STATIC)
target_sources(oh_my_agent_sdk_service
  PRIVATE src/service/harness.cpp
  PUBLIC FILE_SET CXX_MODULES FILES
    include/oh_my_agent_sdk/service/harness.cppm
)
target_include_directories(oh_my_agent_sdk_service PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(oh_my_agent_sdk_service PUBLIC cxx_std_23)
set_target_properties(oh_my_agent_sdk_service PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(oh_my_agent_sdk_service PUBLIC
  oh_my_agent_sdk_domain
  oh_my_agent_sdk_runtime
  oh_my_agent_sdk_cppan)
oh_my_agent_sdk_enable_warnings(oh_my_agent_sdk_service)
