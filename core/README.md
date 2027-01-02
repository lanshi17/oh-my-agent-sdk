# C++ Core and Runtime

This directory holds the single C++23 implementation of the SDK domain,
protocol runtime client and orchestration service. Python and Java bindings
call it through the stable C ABI in [`../interfaces/c/`](../interfaces/c).

```text
core/
  include/oh_my_agent_sdk/domain/    module interfaces: wire models, errors, run projection
  include/oh_my_agent_sdk/service/   module interface: AgentHarness, AgentHarnessConfig, Session, RunOptions
  src/domain/, src/service/          module implementation units
  include/cppan/, src/port.cpp ...   cpp-anything porting tooling (internal)
runtime/
  include/oh_my_agent_sdk/runtime/client.cppm
  src/client.cpp                     subprocess, stdio JSON-RPC, subscriptions, user questions
interfaces/c/
  include/oh_my_agent_sdk/c_api.h    stable C ABI
  src/api.cpp                        exception → error-code marshalling
```

C++ interfaces use `.cppm` C++20 modules and `.cpp` implementation units; the
C ABI header remains `.h` for C consumers. Module builds require the Ninja
generator and a compiler with C++ module dependency scanning (GCC 14+ or
LLVM Clang 16+; AppleClang is not supported).

Build everything from the repository root:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Optional targets:

```sh
cmake -S . -B build -G Ninja -DOH_MY_AGENT_SDK_BUILD_JAVA_BINDING=ON
cmake --build build --target oh_my_agent_sdk_jni
```

Static library targets: `oh_my_agent_sdk_cppan`, `oh_my_agent_sdk_domain`,
`oh_my_agent_sdk_runtime`, `oh_my_agent_sdk_service`, `oh_my_agent_sdk_c`
(`interfaces/c`). The C ABI
version is exposed through `oms_abi_version()`; see root
[ARCHITECTURE.md](../ARCHITECTURE.md) for layer rules, memory ownership and
error mapping.

The runtime transport currently targets POSIX platforms (Linux and macOS).
