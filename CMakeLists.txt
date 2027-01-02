cmake_minimum_required(VERSION 3.28)
project(oh_my_agent_sdk VERSION 0.1.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/OhMyAgentSdkWarnings.cmake)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(OH_MY_AGENT_SDK_BUILD_BENCHMARKS "Build native benchmarks" ON)
option(OH_MY_AGENT_SDK_BUILD_PYTHON_BINDING "Build the Python extension module" OFF)
option(OH_MY_AGENT_SDK_BUILD_JAVA_BINDING "Build the Java JNI binding" OFF)

add_subdirectory(core)
add_subdirectory(runtime)
add_subdirectory(interfaces/c)

include(CTest)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()

if(OH_MY_AGENT_SDK_BUILD_BENCHMARKS)
  add_subdirectory(benchmarks)
endif()

if(OH_MY_AGENT_SDK_BUILD_PYTHON_BINDING)
  add_subdirectory(bindings/python)
endif()

if(OH_MY_AGENT_SDK_BUILD_JAVA_BINDING)
  add_subdirectory(bindings/java/native)
endif()
