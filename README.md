# oh-my-agent-sdk

Multi-language client SDKs for driving a `dsh-pi` (or compatible DeepSeek Harness `dsh`) runtime over newline-delimited JSON-RPC on stdio.

The repository follows a **C++ Core + Stable C ABI + Language Bindings + Native SDK** architecture. Domain logic, protocol framing, Session orchestration, command/prompt run loops and run projection live once in the C++ core. Python and Java are thin language adapters over the stable C ABI in [`interfaces/c/`](interfaces/c/include/oh_my_agent_sdk/c_api.h); they must not reimplement domain semantics.

## Repository layout

```text
core/                    C++23 core: domain, runtime interface, service orchestration
runtime/                 C++23 runtime transport/platform layer (stdio JSON-RPC subprocess)
interfaces/c/            Stable C ABI over the core and runtime
bindings/
  python/                PyPI package `oh-my-agent-sdk`, pybind11 adapter over C ABI
    runtime-bin/         `oh-my-agent-sdk-runtime-bin` platform wheel (pinned runtime payload)
  java/                  Maven artifact `io.github.lanshi17:oh-my-agent-sdk`, JNI adapter
tests/
  core/                  C++ domain, SDK and architecture gates
  abi/                   C ABI boundary tests
  integration/           Shared cross-language fixture runtime and expected results
benchmarks/              Native C ABI benchmark
cmake/                   Shared CMake helpers
scripts/                 Installed-wheel smoke (`smoke_runtime.py`)
.github/workflows/       CI and release pipelines
```

## Languages

| Language | Directory | Distribution | Requirements |
| --- | --- | --- | --- |
| C++ | [`core/`](core/README.md) + [`runtime/`](runtime) + [`interfaces/c/`](interfaces/c) | CMake static libraries `oh_my_agent_sdk_cppan`, `oh_my_agent_sdk_domain`, `oh_my_agent_sdk_runtime`, `oh_my_agent_sdk_service`, `oh_my_agent_sdk_c` | C++23 compiler with module support (GCC 14+ or LLVM Clang 16+; AppleClang is not supported), CMake 3.28+, Ninja; POSIX runtime; explicit `dsh_bin` or `dsh-pi` on `PATH` |
| Python | [`bindings/python/`](bindings/python/README.md) | PyPI `oh-my-agent-sdk`, module `oh_my_agent_sdk` | Python >= 3.10, `pydantic>=2.12,<3`, native extension built with CMake + pybind11; runtime bundled by platform wheel |
| Java | [`bindings/java/`](bindings/java/README.md) | Maven `io.github.lanshi17:oh-my-agent-sdk` | Java 21+, Jackson Databind, JNI library built with CMake; install a compatible runtime separately |

Python and Java keep their language-facing API (`HarnessClient`, `AgentHarness`, `Session`, typed models and exception vocabulary) while delegating protocol transport, lifecycle, routing and projection to the single C++ implementation through the C ABI. See [`ARCHITECTURE.md`](ARCHITECTURE.md) for the architecture standard, memory ownership rules, exception mapping and versioning policy.

## Build and test

Requirements: CMake >= 3.28 with Ninja, a C++23 compiler with module support (GCC 14+ or LLVM Clang 16+; AppleClang is not supported), JDK 21+ and Maven for the Java binding, Python 3.10+ for the Python binding.

```sh
# Native core, C ABI, tests, benchmarks and cross-language integration fixture
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure

# Python binding (from bindings/python/)
uv pip install --python ../../.venv/bin/python -e ./runtime-bin -e ".[test]"
../../.venv/bin/python -m pytest

# Java binding (from bindings/java/; Maven invokes CMake with Ninja for the JNI library)
mvn -B verify
```

C++ source interfaces are `.cppm` module interface units with `.cpp`
implementation units; the stable C ABI remains `c_api.h`.

The Java JNI target can also be built directly from the root:

```sh
cmake -S . -B build -G Ninja -DOH_MY_AGENT_SDK_BUILD_JAVA_BINDING=ON
cmake --build build --target oh_my_agent_sdk_jni
```

## Runtime distribution

The runtime stays responsible for the agent loop, tools, sessions, credentials and shutdown. Each SDK owns its language adapter, and Python also ships a pinned Node + pruned DSH/dsh-pi payload through `oh-my-agent-sdk-runtime-bin`; launcher order is explicit `dsh_bin` → bundled runtime → `dsh-pi` on `PATH`. Java and C++ users pass `dsh_bin` or install `dsh-pi` on `PATH`.

The C++ core/runtime currently targets POSIX platforms (Linux and macOS). The Python runtime payload itself covers Linux x64/arm64, macOS x64/arm64 and Windows x64; native runtime portability for Windows is a separate platform-layer task.

## License

MIT. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
