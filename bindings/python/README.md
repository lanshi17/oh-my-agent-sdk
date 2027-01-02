# oh-my-agent-sdk (Python)

Python binding for driving a `dsh-pi` (or compatible DeepSeek Harness `dsh`) runtime over newline-delimited JSON-RPC on stdio.

## Architecture

This package is a language adapter over the repository's stable C ABI (`interfaces/c/`). The single domain/runtime/service implementation lives in the C++23 core (`core/`, `runtime/`); Python owns only JSON marshalling, exception mapping, idiomatic wrappers and callback bridging through the pybind11 module `oh_my_agent_sdk._native._core`.

```text
Python API (client.py, models.py, exceptions.py)
        │ JSON text / callbacks
        ▼
oh_my_agent_sdk._native._core (pybind11)
        │ stable C ABI
        ▼
interfaces/c → core/ (domain · runtime client · service) → runtime/
```

See [ARCHITECTURE.md](../../ARCHITECTURE.md) for the multi-language architecture standard and ABI rules.

Experimental namespace: `oh_my_agent_sdk.domain.experimental` is reserved for opt-in modules outside the stable contract; stable modules never import it.

## Install

```sh
python -m pip install oh-my-agent-sdk
```

`pip` installs the matching `oh-my-agent-sdk-runtime-bin` platform wheel automatically. It contains a pinned Node.js 24.22.3 binary, a pruned DSH 0.4.1 runtime and the bundled dsh-pi SDK payload, so no system Node.js, Bun, `dsh` or `dsh-pi` is needed.

The SDK wheel contains a compiled pybind11 extension and therefore requires a platform/Python matching wheel (built with scikit-build-core / cibuildwheel). Launcher resolution order is:

1. explicit `dsh_bin` / `AgentHarnessConfig.dsh_bin`;
2. the installed platform runtime (`oh-my-agent-sdk-runtime-bin`);
3. `dsh-pi` on `PATH`.

For Python on an unsupported platform, install the SDK without the platform dependency and install a compatible runtime separately, for example `npm install -g @deepseek-harness-pi/dsh-pi`.

## Quick start

```python
from oh_my_agent_sdk import AgentHarness

with AgentHarness(cwd="/absolute/path/to/workspace") as harness:
    result = harness.run("Say hi.", session_id="example-001")

print(result.final_response)
```

When `provider` and `model` are omitted, initialization reads the launcher's saved default route from `<dsh_bin> data models` and falls back to `deepseek-official` / `deepseek-flash` when no route is available. Pass both explicitly to select a route:

```python
with AgentHarness(
    dsh_bin="/absolute/path/to/dsh-pi",
    cwd="/absolute/path/to/workspace",
    provider="deepseek-official",
    model="deepseek-flash",
) as harness:
    result = harness.run("Summarize this repository.", session_id="example-001")
```

The public API keeps `HarnessClient`, `HarnessConfig`, `AgentHarness`, `AgentHarnessConfig`, `Session`, `RunResult`, typed wire models in `oh_my_agent_sdk.models` and exceptions in `oh_my_agent_sdk.exceptions` (also re-exported from `oh_my_agent_sdk.errors` and the package root): `HarnessError`, `TransportClosedError`, `SdkProtocolError`, `JsonRpcError`.

Native command refusals return `finish_reason="error"`; transport, routing, timeout and protocol failures raise. `UserQuestionHandler` callbacks run off the reader thread and receive a cooperative cancellation token with `is_set()`, `wait(timeout)` and `set()`.

## Development

Run from `bindings/python/`:

```sh
# Editable native build + runtime package + tests
uv pip install --python ../../.venv/bin/python -e ./runtime-bin -e ".[test]"
../../.venv/bin/python -m pytest

# Build a platform wheel for the current Python/platform (scikit-build-core)
uv build --wheel .
```

The extension links the repository's C ABI static library built from `core/`, `runtime/` and `interfaces/c/` via `bindings/python/CMakeLists.txt`; source distribution builds use scikit-build-core and require Ninja plus a C++23 compiler with module support (GCC 14+ or LLVM Clang 16+; AppleClang is not supported). The architecture gate lives in `tests/test_architecture.py` and the cross-language fixture test is `tests/test_integration_fixture.py`.

The bundled runtime payload package lives in [`runtime-bin/`](runtime-bin/README.md). Release workflows build runtime wheels natively for all five supported runtime platforms, and SDK wheels per platform/Python version with cibuildwheel.
