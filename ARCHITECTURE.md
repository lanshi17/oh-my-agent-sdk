# Architecture

`oh-my-agent-sdk` is a multi-language SDK repository. Each language package
separates stable protocol/run semantics from runtime transport and high-level
orchestration. Dependencies point inward only:

```text
service/ (orchestration) ──▶ interface/runtime (transport) ──▶ domain/ (contract + semantics)
```

Opt-in experimental feature modules live under `domain/experimental/`, inherit
the domain dependency and purity rules, and are never imported by stable
layers.

Language packages live as sibling directories:

```text
python/                  Python SDK (module `oh_my_agent_sdk`)
  src/oh_my_agent_sdk/
    domain/              models.py, errors.py, runs.py
      experimental/      opt-in experimental domain feature modules
    interface/           client.py
    service/             harness.py
    __init__.py          composition root
    api.py client.py models.py errors.py   thin compatibility facades
  tests/test_architecture.py
  runtime-bin/           `oh-my-agent-sdk-runtime-bin` platform wheel
                         (module `oh_my_agent_sdk_runtime`, pinned Node + pruned DSH/dsh-pi closure)
  scripts/smoke_runtime.py
                         clean-venv installed-wheel end-to-end smoke
java/                    Java SDK (Maven `io.github.lanshi17:oh-my-agent-sdk`)
  src/main/java/io/github/lanshi17/ohmyagent/sdk/
    domain/
      models/            wire models and strict validation
      errors/            exception vocabulary
      runs/              RunResult, RunActivity, RunProjection
      experimental/      opt-in experimental domain feature modules
    runtime/             runtime interface: HarnessClient, HarnessConfig, subscriptions
    service/             AgentHarness, AgentHarnessConfig, Session
  src/test/java/.../architecture/ArchitectureTest.java
cpp/                     C++ SDK (C++23, CMake static libraries `oh_my_agent_sdk_domain`,
                         `oh_my_agent_sdk_runtime`, `oh_my_agent_sdk_service`)
  include/oh_my_agent_sdk/domain/
    errors.hpp           error vocabulary
    models.hpp           wire models and strict validation
    runs.hpp             RunResult, RunActivity, final_response, finish_reason
    experimental/        reserved opt-in experimental namespace
  include/oh_my_agent_sdk/runtime/
    client.hpp           HarnessClient, HarnessConfig, NotificationSubscription,
                         CancellationToken, SavedRoute, QueryResponse
  include/oh_my_agent_sdk/service/
    harness.hpp          AgentHarness, AgentHarnessConfig, Session, RunOptions
  src/domain/            models.cpp, runs.cpp
  src/runtime/           client.cpp (POSIX stdio transport and JSON-RPC client)
  src/service/           harness.cpp (startup policy, Session run loops)
  src/port.cpp           cpp-anything port of the domain/runs projection
  tests/
    domain_tests.cpp     domain behavior tests
    sdk_tests.cpp        runtime/service behavior tests
    architecture_tests.cpp
                         layer purity/import gate
```

The Python `interface/` layer is named `runtime/` in Java because `interface` is
a reserved Java keyword. It owns the same responsibilities and obeys the same
dependency direction.

The `cpp/` package implements the full `domain` → `runtime` → `service` stack
under the same dependency direction. Its runtime launches a POSIX stdio
subprocess via an explicit `dsh_bin` or `dsh-pi` on `PATH`; the Python bundled
platform-wheel resolver is not part of the C++ package.

## Directory responsibilities

| Layer | Python | Java | Owns | Must not contain |
| --- | --- | --- | --- | --- |
| `domain/` | `python/src/oh_my_agent_sdk/domain/` | `java/.../sdk/domain/` | Wire models and validation (`models`), error vocabulary (`errors`), run-event projection and activity state (`runs`) | Subprocesses, threads, sockets, filesystem I/O, logging, orchestration loops |
| interface / runtime | `python/src/oh_my_agent_sdk/interface/client.py` | `java/.../sdk/runtime/HarnessClient.java`, `HarnessConfig.java`, `NotificationSubscription.java`, `UserQuestionHandler.java`, `QueryResponse.java` | Launcher/command resolution (explicit `dsh_bin` → bundled runtime → `PATH`), child process lifecycle, stdio framing, request/response pairing, notification subscriptions, typed protocol methods | High-level `run()` / `Session` lifecycle decisions, event-to-result business rules |
| `service/` | `python/src/oh_my_agent_sdk/service/harness.py` | `java/.../sdk/service/AgentHarness.java`, `AgentHarnessConfig.java`, `Session.java` | Startup policy, saved-route resolution, `AgentHarness` and `Session` lifecycle, command/prompt activity loops | Raw stdio framing, JSON-RPC decoding, process teardown primitives |
| `domain/experimental/` | `python/src/oh_my_agent_sdk/domain/experimental/` | `java/.../sdk/domain/experimental/` | Opt-in experimental domain feature modules outside the stable contract | Changes to stable protocol/run semantics; I/O; imports of `domain.experimental` from stable layers |
| composition | `python/src/oh_my_agent_sdk/__init__.py` and facades `api.py`, `client.py`, `models.py`, `errors.py` | Java callers import the public classes from `domain`, `runtime` and `service` directly | Public import surface and compatibility re-exports | Layer implementations in facades |

## Enforced rules

Python — `python/tests/test_architecture.py`:

- `domain` imports only `domain` and side-effect-free libraries; I/O modules are rejected.
- `interface` imports only `domain` and `interface`; it never imports the orchestration service.
- `service` imports `domain`, `interface` and `service`; it never reaches back into runtime internals beyond the interface API.
- `domain/experimental` follows the `domain` rules (domain-only imports, no I/O); stable layers never import `domain.experimental`.
- Top-level modules are composition or compatibility facades only and contain no classes or functions.

Java — `java/src/test/java/.../architecture/ArchitectureTest.java`:

- package declarations match their layer directory and source trees contain only `domain`, `runtime` and `service` packages
- `domain` imports only `domain` packages and pure data libraries, never `java.io`, `java.nio.file`, `java.net`, concurrency, logging or process APIs
- `runtime` imports only `domain` and `runtime`, never `service`
- `service` imports `domain`, `runtime` and `service`; it never reaches into runtime internals outside the public runtime API
- `domain/experimental` follows the `domain` rules (domain-only imports, no I/O); stable layers never import `domain.experimental`

C++ — `cpp/tests/architecture_tests.cpp`:

- `domain` sources include only standard-library headers and `domain` headers; I/O, process, concurrency and logging headers are rejected
- `domain` never includes `runtime/`, `service/` or `domain/experimental`
- `runtime` may use process, filesystem and concurrency facilities, includes `domain` and `runtime`, and never includes `service` or `domain/experimental`
- `service` includes `domain`, `runtime` and `service`, and never includes `domain/experimental`
- `domain/experimental` follows the `domain` rules (domain-only imports, no I/O); stable layers never include `domain/experimental`

## Experimental features

Each language package reserves a `domain/experimental/` namespace for new
opt-in feature modules: `oh_my_agent_sdk.domain.experimental` in Python,
`io.github.lanshi17.ohmyagent.sdk.domain.experimental` in Java and
`oh_my_agent_sdk::domain::experimental` in C++. These modules are not part of
the stable cross-language contract, follow the domain layer rules (domain-only
dependencies, no I/O), and must not be imported by stable layers; experimental
APIs may change or be removed without notice. A feature is promoted into
`domain/`, `interface/`/`runtime/` or `service/` only after its semantics
stabilize.

## Multi-language SDK boundary

The domain vocabulary and run-result semantics are the stable contract:

- Wire shapes, error vocabulary, and event-to-`RunResult` projection keep the
  same meaning and behavior across languages (`domain/` requires no rewrite for
  new language SDKs).
- Every language SDK has its own `domain` mirror of that contract, its own
  runtime interface adapter over the same newline-delimited JSON-RPC stdio
  protocol, and its own orchestration service over that adapter. Transport
  mechanics and concurrency primitives may differ by language; domain semantics
  must not.
- Language implementations live as sibling packages/directories and depend on
  the domain contract without changing it. They never add language-specific
  branches to the runtime domain.
- The Python domain layer is intentionally thin and pure so other languages can
  mirror its semantics directly or generate their types from the shared wire
  contract. The Java domain is a direct semantic mirror: same models, strict
  validation, exception vocabulary and run projection.
- Error names map by language convention: Python `HarnessError` /
  `TransportClosedError` / `SdkProtocolError` / `JsonRpcError` correspond to
  Java `HarnessException` / `TransportClosedException` / `SdkProtocolException` /
  `JsonRpcException`. Java adds `ValidationException` for strict domain input
  validation and `HarnessTimeoutException` for request and notification wait
  deadlines.

### Adding another language

1. Add a sibling directory (for example `typescript/`) with its own package
   metadata.
2. Mirror the domain wire models, error vocabulary and run projection behavior
   from the existing domain layer; do not change existing domain files or add
   language branches to them.
3. Implement the runtime interface over the same stdio JSON-RPC protocol and
   the orchestration service over that interface.
4. Add an architecture/import gate equivalent to the existing Python and Java
   tests, plus behavior tests for protocol routing, run projection and Session
   isolation.
