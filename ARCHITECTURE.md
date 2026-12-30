# Architecture

`oh-my-agent-sdk` separates stable protocol/run semantics from runtime
transport and high-level orchestration. Dependencies point inward only:

```text
service/ (orchestration) ──▶ interface/ (runtime) ──▶ domain/ (contract + semantics)
```

The repository root `oh_my_agent_sdk` package is a composition root. The
legacy modules `api.py`, `client.py`, `models.py` and `errors.py` are thin
re-export facades kept for existing imports.

## Directory responsibilities

| Directory | Responsibility | Owns | Must not contain |
| --- | --- | --- | --- |
| `domain/` | Language-level domain contract and pure semantics | Wire models and validation (`models.py`), error vocabulary (`errors.py`), run-event projection and activity state (`runs.py`) | Subprocesses, threads, sockets, filesystem I/O, orchestration loops |
| `interface/` | Runtime process and wire boundary | Launcher/command resolution, child process lifecycle, stdio framing, request/response pairing, notification subscriptions, typed protocol methods (`client.py`) | High-level `run()` / `Session` lifecycle decisions, event-to-result business rules |
| `service/` | Orchestration service | Startup policy, saved-route resolution, `AgentHarness` and `Session` lifecycle, command/prompt activity loops (`harness.py`) | Raw stdio framing, JSON-RPC decoding, process teardown primitives |

Rules enforced by `tests/test_architecture.py`:

- `domain` imports only `domain` and side-effect-free libraries; I/O modules are rejected.
- `interface` imports only `domain` and `interface`; it never imports the orchestration service.
- `service` imports `domain` and `interface`; it never reaches back into runtime internals beyond the interface API.
- Top-level modules are composition or compatibility facades only and contain no classes or functions.

## Multi-language SDK boundary

The domain vocabulary and run-result semantics are the stable contract:

- Wire shapes, error vocabulary, and event-to-`RunResult` projection must keep
  the same meaning and behavior (`domain/` requires no rewrite for new language SDKs).
- A new language SDK implements its own `interface` adapter over the same
  newline-delimited JSON-RPC stdio protocol and its own `service` orchestration
  over that adapter. Transport mechanics and concurrency primitives may differ
  by language; domain semantics must not.
- Language implementations live as sibling packages/directories and depend on
  the domain contract without changing it. They never add language-specific
  branches to the runtime domain.

The Python domain layer stays intentionally thin and pure so other languages
can mirror its semantics directly or generate their types from the shared wire
contract.
