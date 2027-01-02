# Multi-language SDK Architecture Standard

`oh-my-agent-sdk` implements the **C++ Core + Stable C ABI + Language Bindings**
architecture. The domain logic is implemented once in C++; Python and Java are
adapters that speak only to the stable C ABI.

```text
Application / user code
        │
        ├── Python SDK (bindings/python) ── pybind11 ──┐
        ├── Java SDK   (bindings/java)   ── JNI ───────┤
        └── any FFI consumer ──────────── C ABI ───────┤
                                                       ▼
                                         interfaces/c/ (stable C ABI)
                                                       │
                                                       ▼
                                            core/ (C++23 core)
                                   domain · runtime client · service orchestration
                                                       │
                                                       ▼
                                         runtime/ (C++23 transport/platform)
```

## Three independently evolving concepts

| Concept | Location | Owns | Must not contain |
| --- | --- | --- | --- |
| **Domain** | `core/include/oh_my_agent_sdk/domain/`, `core/src/domain/` | Wire models and validation, error vocabulary, run-event projection and activity state (`RunResult`, `RunActivity`, `final_response`, `finish_reason`) | Subprocesses, filesystem/network I/O, threads, logging, orchestration loops |
| **Interface / Runtime** | `core/include/oh_my_agent_sdk/runtime/`, `runtime/` | Launcher resolution (`dsh_bin`/runtime command/`PATH`), child-process lifecycle, stdio framing, JSON-RPC request/response pairing, notification subscriptions, session-tree routing, user-question callbacks, request timeouts | Service startup policy, Session `run()` lifecycle decisions, event-to-result business rules |
| **Service** | `core/include/oh_my_agent_sdk/service/`, `core/src/service/` | Lazy startup, saved-route selection, `AgentHarness`/`Session` lifecycle, prompt/command run loops and activity collection | Raw stdio framing, JSON-RPC decoding, process teardown primitives |
| **C ABI** | `interfaces/c/include/oh_my_agent_sdk/c_api.h`, `interfaces/c/src/api.cpp` | Opaque handles, UTF-8 JSON payloads, explicit error codes, memory ownership, callbacks, ABI version; translates C++ exceptions to C error codes | C++ types across the boundary, leaking exceptions, language-specific policy |
| **Language bindings** | `bindings/python/`, `bindings/java/` | Language-facing API, JSON marshalling, exception mapping, cancellation objects, idiomatic wrappers | Domain algorithms, JSON-RPC framing, process ownership, run projection, routing, duplicated lifecycle rules |

Dependency direction is strictly inward: `domain` ← `runtime` ← `service` ←
`interfaces/c` ← `bindings/*`. `domain` never imports runtime/service headers;
`runtime` never imports service; stable layers never import experimental
modules.

## Stable C ABI rules

- C++ exceptions never cross the boundary. Every fallible call returns an
  `oms_error_code` (`0 == OMS_OK`) and may fill `oms_error` with
  `code`, `jsonrpc_code`, UTF-8 `message` and optional JSON `data_json`.
- Handles are opaque (`oms_client`, `oms_harness`, `oms_session`,
  `oms_subscription`) and destroyed exactly once. Borrowed client handles from
  `oms_harness_client` keep the harness alive until destroyed.
- Inputs and structured results are UTF-8 JSON text. Output strings are
  allocated by the library and freed with `oms_string_free`; `oms_error` fields
  are freed with `oms_error_free`.
- Callbacks return `0` on success. On failure they set `*error_message` with
  `oms_alloc_string()` and return non-zero. Callback errors map to
  `OMS_ERROR_CALLBACK` so bindings can re-raise the original host exception.
- Cancellation is cooperative through `oms_cancellation_*` handles; user-question
  handlers run on native threads and must not block the runtime reader.
- ABI version is advertised by `oms_abi_version()` (currently `1`). Incompatible
  changes increment it; additive changes keep it and remain source compatible.

### Error vocabulary mapping

| C ABI code | Python | Java |
| --- | --- | --- |
| `OMS_ERROR_HARNESS` | `HarnessError` | `HarnessException` |
| `OMS_ERROR_TRANSPORT_CLOSED` | `TransportClosedError` | `TransportClosedException` |
| `OMS_ERROR_VALIDATION` | pydantic `ValidationError` | `ValidationException` |
| `OMS_ERROR_TIMEOUT` | `TimeoutError` | `HarnessTimeoutException` |
| `OMS_ERROR_PROTOCOL` | `SdkProtocolError` | `SdkProtocolException` |
| `OMS_ERROR_JSON_RPC` | `JsonRpcError` | `JsonRpcException` |
| `OMS_ERROR_ARGUMENT` | `ValueError` | `IllegalArgumentException` |
| `OMS_ERROR_NOT_FOUND` | `FileNotFoundError` | `HarnessException` (missing runtime) |
| `OMS_ERROR_CALLBACK` | original Python callback exception | original Java callback throwable |

## Build, packaging and release

- CMake builds `core`, `runtime`, `interfaces/c`, tests, benchmarks, and
  optionally the Python extension or Java JNI library.
- `bindings/python` uses pybind11 + scikit-build-core + cibuildwheel. Wheels are
  Python-ABI and platform specific (extension module in
  `oh_my_agent_sdk/_native/`). The pinned dsh-pi runtime is distributed
  separately as per-platform `oh-my-agent-sdk-runtime-bin` wheels.
- `bindings/java` uses Maven; the JNI native library is built by CMake during
  Maven's `generate-resources` phase and loaded from `java.library.path` /
  `oh.my.agent.sdk.native.dir` / jar resource. Native distribution follows the
  same platform-tagged resource convention for platform-specific artifacts.
- Versions are tracked at three levels: **Core version** (domain semantics),
  **ABI version** (only increments on incompatible C ABI changes), and **SDK
  version** (language package patch releases can move independently without
  changing the core implementation).

## Versioning policy

The Python package and runtime-bin package share the SDK version; Java follows
the same release tag. C ABI compatibility is governed by `OMS_ABI_VERSION`.
Language packages may release documentation or API-only fixes independently as
long as they link an ABI-compatible native core.

## Enforced gates

- C++ (`tests/core/architecture_tests.cpp`): domain purity/I/O-free includes;
  runtime never imports service; service never imports experimental; stable
  layers never import `domain.experimental`. C++ interfaces are `.cppm`
  modules and implementations are `.cpp` files.
- C ABI (`tests/abi/c_api_tests.cpp`): error mapping, ownership, handle
  lifecycle, timeout and argument validation on the boundary.
- Integration (`tests/integration/`): Python, Java and C++ tests all drive the
  same deterministic fixture runtime and compare against `expected_run.json`.
- Python (`bindings/python/tests/test_architecture.py`): only `_native/_core.cpp`
  touches C ABI entry points; Python adapter modules contain no transport,
  threading, subprocess or routing logic; experimental namespace is not imported
  by stable modules.
- Java (`bindings/java/.../architecture/ArchitectureTest.java`): package
  declarations match layers; domain stays pure; internal JNI bridges are only
  used from runtime/service adapters; no duplicated run activity/projection
  classes remain.

## Experimental features

`core/include/oh_my_agent_sdk/domain/experimental/`,
`bindings/python/.../domain/experimental/` and
`bindings/java/.../domain/experimental/` reserve opt-in namespaces outside the
stable contract. Stable layers never import them; experimental APIs may change
or be removed without notice.
