# oh-my-agent-sdk C++ SDK

C++23 mirror of the shared SDK contract. The package implements the same
`service -> interface/runtime -> domain` layering as the Python and Java
packages.

## Layout

```text
cpp/
  include/oh_my_agent_sdk/domain/
    errors.hpp           Python error vocabulary (HarnessError, TransportClosedError,
                         ValidationError, TimeoutError, SdkProtocolError, JsonRpcError)
    models.hpp           wire models, aliases and strict JSON validation
    runs.hpp             RunResult, RunActivity, final_response, finish_reason
    experimental/        reserved opt-in experimental domain namespace
  include/oh_my_agent_sdk/runtime/
    client.hpp           HarnessClient, HarnessConfig, NotificationSubscription,
                         CancellationToken, SavedRoute, QueryResponse
  include/oh_my_agent_sdk/service/
    harness.hpp          AgentHarness, AgentHarnessConfig, Session, RunOptions
  src/domain/
    models.cpp           strict model decoding/encoding
    runs.cpp             run activity state and event projection
  src/runtime/
    client.cpp           POSIX subprocess transport, JSON-RPC framing,
                         reader/stderr pumps, subscriptions, request pairing
  src/service/
    harness.cpp          lazy startup, saved-route resolution, Session lifecycles,
                         prompt/command run loops
  src/port.cpp           cpp-anything port of oh_my_agent_sdk.domain.runs
  cases.jsonl            recorded characterization suite for the run projection
  tests/
    domain_tests.cpp     domain behavior tests (CTest)
    sdk_tests.cpp        runtime and service behavior tests (CTest)
    architecture_tests.cpp
                         layer purity/import gate (CTest)
  .cppan/                cpp-anything project metadata
```

Domain APIs use `cppan::Result<T>` / `cppan::PortError` for fallible operations;
the `PortError::type` field mirrors the Python exception class name
(`ValidationError`, `SdkProtocolError`, `KeyError`, `TypeError`). The exception
classes in `errors.hpp` provide the same vocabulary for C++ callers that prefer
exceptions in the runtime and service layers.

Runtime and service APIs mirror the Python package:

- `runtime::HarnessClient` owns a POSIX `dsh`-compatible stdio subprocess,
  JSON-RPC request/response pairing, notification subscriptions (including
  subagent session-tree filtering), runtime-to-client requests, cooperative
  user-question handlers, working-directory RPCs, session prompt/query/resume,
  and saved-route probing via `<dsh_bin> data models`.
- `service::AgentHarness` provides lazy initialization, provider/model
  defaults and saved-route selection, `run()` convenience calls and
  `Session` handles. `Session::run()` projects `RunResult` through the domain
  `RunActivity` loop for both prompts and native commands.
- The C++ package has no Python bundled runtime resolver; launcher resolution
  uses explicit `dsh_bin` or `dsh-pi` on `PATH`. The runtime implementation
  targets POSIX platforms (fork/exec/pipes/poll).

## Ported projection functions

| Python source | cpp-anything driver signature | Domain API |
| --- | --- | --- |
| `final_response(events: list[JsonObject]) -> str` | `final_response(const cppan::Json& events)` | `Result<std::string> final_response(std::span<const JsonObject> events)` |
| `finish_reason(events: list[JsonObject]) -> str \| None` | `finish_reason(const cppan::Json& events)` | `Result<std::optional<std::string>> finish_reason(std::span<const JsonObject> events)` |

`src/port.cpp` is the generated-port body checked by cpp-anything; the domain
wrappers in `src/domain/runs.cpp` call it directly, so there is one projection
implementation. Because cpp-anything 0.5.0 emits an invalid template for a
`list[JsonObject]` parameter, the bridge was generated from a temporary bare
`list` annotation to get a valid driver boundary; the Python source was restored
and all 74 recorded cases were captured from the original implementation,
including real event supplies via `record --inputs`.

## Build and test

```sh
cmake -S cpp -B cpp/build
cmake --build cpp/build -j
ctest --test-dir cpp/build --output-on-failure
cpp-anything gate cpp
```

`cpp-anything gate cpp` must keep passing; `ctest` runs the domain behavior,
runtime/service behavior and layer architecture checks.
