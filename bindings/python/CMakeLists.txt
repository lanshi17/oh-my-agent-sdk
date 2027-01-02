cmake_minimum_required(VERSION 3.28)
project(oh_my_agent_sdk_python_binding LANGUAGES CXX)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/core/CMakeLists.txt")
  set(OH_MY_AGENT_SDK_NATIVE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
else()
  get_filename_component(OH_MY_AGENT_SDK_NATIVE_ROOT
    "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
endif()

include(${OH_MY_AGENT_SDK_NATIVE_ROOT}/cmake/OhMyAgentSdkWarnings.cmake)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Python REQUIRED COMPONENTS Interpreter Development.Module)
find_package(pybind11 CONFIG REQUIRED)

set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(OH_MY_AGENT_SDK_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(OH_MY_AGENT_SDK_BUILD_PYTHON_BINDING OFF CACHE BOOL "" FORCE)
set(OH_MY_AGENT_SDK_BUILD_JAVA_BINDING OFF CACHE BOOL "" FORCE)

add_subdirectory(${OH_MY_AGENT_SDK_NATIVE_ROOT}/core ${CMAKE_BINARY_DIR}/core)
add_subdirectory(${OH_MY_AGENT_SDK_NATIVE_ROOT}/runtime ${CMAKE_BINARY_DIR}/runtime)
add_subdirectory(${OH_MY_AGENT_SDK_NATIVE_ROOT}/interfaces/c ${CMAKE_BINARY_DIR}/interfaces/c)

pybind11_add_module(_core src/oh_my_agent_sdk/_native/_core.cpp)
target_link_libraries(_core PRIVATE oh_my_agent_sdk_c)
target_compile_features(_core PRIVATE cxx_std_23)
oh_my_agent_sdk_enable_warnings(_core)

install(TARGETS _core
  LIBRARY DESTINATION oh_my_agent_sdk/_native
  RUNTIME DESTINATION oh_my_agent_sdk/_native)
