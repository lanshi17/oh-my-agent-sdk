cmake_minimum_required(VERSION 3.28)
project(oh_my_agent_sdk_c_api LANGUAGES CXX)

include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/OhMyAgentSdkWarnings.cmake)

add_library(oh_my_agent_sdk_c STATIC src/api.cpp)
set_target_properties(oh_my_agent_sdk_c PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(oh_my_agent_sdk_c PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(oh_my_agent_sdk_c PUBLIC cxx_std_23)
target_link_libraries(oh_my_agent_sdk_c PUBLIC
  oh_my_agent_sdk_service
  oh_my_agent_sdk_cppan)
oh_my_agent_sdk_enable_warnings(oh_my_agent_sdk_c)
