# oh-my-agent-sdk

Python client SDK for driving a `dsh-pi` (or compatible DeepSeek Harness `dsh`) runtime over newline-delimited JSON-RPC on stdio.

This package is a standalone distribution of the Python SDK protocol client, adapted for `dsh-pi`'s `sdk` profile. The runtime stays responsible for the agent loop, tools, sessions, credentials and shutdown; this client owns the subprocess, JSON-RPC framing and Session activity.

## Architecture

The package splits stable domain semantics from the runtime interface and the
orchestration service:

```text
service/ (AgentHarness, Session) -> interface/ (HarnessClient, stdio JSON-RPC) -> domain/ (models, errors, run projection, experimental)
```

See [ARCHITECTURE.md](https://github.com/lanshi17/oh-my-agent-sdk/blob/master/ARCHITECTURE.md)
for directory responsibilities, enforced dependency rules and the contract
language SDKs implement. The repository also ships the sibling Java SDK under
[`java/`](https://github.com/lanshi17/oh-my-agent-sdk/tree/master/java). `pytest`
runs the architecture gate in `tests/test_architecture.py`.

Experimental feature modules live under `oh_my_agent_sdk.domain.experimental`.
They follow the domain rules (domain-only dependencies, no I/O), are never
imported by stable layers, and are outside the stable contract; experimental
APIs may change or be removed without notice.

## Install

```sh
python -m pip install oh-my-agent-sdk
```

`pip` installs the matching `oh-my-agent-sdk-runtime-bin` platform wheel
automatically. It contains a pinned Node.js 24.22.3 binary, a pruned DSH 0.4.1
runtime and the bundled dsh-pi SDK payload, so no system Node.js, Bun, `dsh` or
`dsh-pi` is needed. Published runtime wheels cover Linux x64/arm64
(manylinux 2.28), macOS x64/arm64 (macOS 14+) and Windows x64. Unsupported
platforms fail installation instead of leaving an unusable wheel.

Launcher resolution order is:

1. explicit `dsh_bin` / `AgentHarnessConfig.dsh_bin`;
2. the installed platform runtime (`oh-my-agent-sdk-runtime-bin`);
3. `dsh-pi` on `PATH`.

The bundled runtime launches the real dsh-pi launcher under its bundled Node
binary. It keeps dsh-pi's private data directory (`~/.dsh-pi/data` in a packaged
install), so existing sessions, credentials, provider catalog and SQLite state
remain compatible with an installed `dsh-pi`. `DSH_PI_DSH` still overrides the
host command used by dsh-pi when explicitly set. `dsh_home` / `DSH_HOME` is
forwarded for external compatible runtimes; dsh-pi owns its own data directory
and ignores it.

For Python on an unsupported platform, install the SDK without the platform
dependency (`python -m pip install --no-deps oh-my-agent-sdk pydantic`) and
install a compatible runtime separately:

```sh
npm install -g @deepseek-harness-pi/dsh-pi
```

Pass `dsh_bin` to select another launcher path or command name. A compatible `dsh` CLI works the same way; point `dsh_home` or `DSH_HOME` at its profile home when that runtime requires one. Model credentials are still required (for example `DEEPSEEK_API_KEY`, `DEEPSEEK_BASE_URL`, or dsh-pi's saved credential store); the bundled runtime does not create credentials or a provider TUI wizard. Optional plugins installed through the runtime's plugin manager may still need `pnpm` or network access.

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
    reasoning_effort="high",
    max_tokens=16_384,
) as harness:
    result = harness.run("Summarize this repository.")
```

`AgentHarness` starts lazily and reuses its runtime process until `close()` or context-manager exit. `base_url` and `api_key` override `DEEPSEEK_BASE_URL` and `DEEPSEEK_API_KEY` in the child environment.

## Launch options

`AgentHarness(config=None, **options)` accepts an `AgentHarnessConfig` or keyword options. `HarnessClient(HarnessConfig(...))` exposes the same launch controls at the protocol layer.

| Option | Default | Meaning |
| --- | --- | --- |
| `dsh_bin` | bundled platform runtime, then `PATH` (`dsh-pi`) | Launcher command or path |
| `profile` | `"sdk"` | Runtime profile passed as `--profile <profile>` |
| `patches` | `()` | Ordered patch files forwarded as `--patch <path>` |
| `dsh_home` | `None` | Optional `DSH_HOME` forwarded to the child environment |
| `env` | `{}` | Extra child environment overrides |
| `cwd` | current directory | Agent workspace recorded in `initialize` |
| `runtime_cwd` | `cwd` | Subprocess working directory |
| `provider`, `model` | saved route, then `deepseek-official` / `deepseek-flash` | Route sent in `initialize` |
| `reasoning_effort`, `max_tokens` | unset | Optional route limits sent in `initialize` |
| `initialize_timeout_seconds` | `30.0` | Bound on the initial handshake |
| `request_timeout_seconds` | `None` | Per-request protocol wait; unbounded when omitted |
| `shutdown_timeout_seconds` | `1.0` | Shutdown and termination grace budget |
| `on_user_question` | unset | Handler for `user-question/ask` requests |
| `approval_requests` | `False` | Opt in to server `approval/request` messages |

The launcher inherits the caller's environment by default. Every runtime stderr line is logged to `oh_my_agent_sdk.runtime` at `INFO` and retained as diagnostics for transport failures and timeouts.

## Sessions, commands and streaming

`Session.run(input, on_notification=...)` is the high-level prompt-or-command entry for strings and content-block arrays. Every call returns `RunResult`:

- `session_id`: the receiving Session
- `final_response`: final assistant text, state-only command text, or failure diagnostic
- `finish_reason`: terminal `turn/end` reason kind, or the native command outcome
- `events`: root-session `session.event` payloads in wire order
- `notifications`: root Session and descendant notifications in wire order

```python
from pathlib import Path

with AgentHarness() as harness:
    session = harness.start_session("review-1")
    result = session.run(
        "Inspect the failing tests.",
        time_zone="Asia/Shanghai",
        on_notification=lambda notification: print(notification.method),
    )
    print(result.final_response, result.finish_reason)

    assert session.get_working_directory() == str(Path.cwd().resolve())
    session.set_working_directory("subdir")
    restored = harness.resume_session("review-1")
```

`resume_session(session_id, {"permission_mode": "workspace-write"})` replaces the saved permission preset before resumed execution; omit the options to keep saved permissions. `time_zone` accepts `UTC` or an IANA `Area/Location` name and is sent as the wire `timeZone` field. Native commands such as `/compact`, `/plan` and `/goal` are routed by the runtime's `session/query` handler.

Use `HarnessClient` directly when you own the protocol subscription and session lifecycle:

```python
from oh_my_agent_sdk import HarnessClient, HarnessConfig

with HarnessClient(HarnessConfig(dsh_bin="/path/to/dsh-pi")) as client:
    client.initialize(cwd="/workspace", provider="deepseek-official", model="deepseek-flash")
    message_id = client.session_prompt("main", [{"type": "text", "text": "Hello"}])
```

`HarnessClient.subscribe_notifications()` and `subscribe_session_notifications(session_id)` return a `NotificationSubscription`; `next(timeout_seconds=...)` bounds one local wait without cancelling runtime work.

## User questions and approvals

Pass `on_user_question(request, cancelled)` to answer `ask_user_question` through the native protocol. The handler runs on its own thread, may make further client requests, and should release work when the cancellation event is set. Return `UserQuestionAnswer` or a JSON object shaped as `{"answers": [{"id": ..., "selected": [...], "custom": ...}]}`; return `{"cancelled": True}` to dismiss.

Approval handling is opt-in. Set `approval_requests=True` on `AgentHarness` / `HarnessConfig.initialize`, then handle `client.next_request()` concurrently with a running turn:

```python
from oh_my_agent_sdk import ApprovalRequestParams, ApprovalRequestResult, HarnessClient, HarnessConfig

with HarnessClient(HarnessConfig(dsh_bin="/path/to/dsh-pi")) as client:
    client.initialize(
        cwd="/workspace",
        provider="deepseek-official",
        model="deepseek-flash",
        approval_requests=True,
    )
    request = client.next_request()
    if request.method == "approval/request":
        question = ApprovalRequestParams.model_validate(request.payload)
        client.respond(request.id, ApprovalRequestResult(outcome="allowed-once").model_dump())
    else:
        client.respond_error(request.id, code=-32601, message="Unsupported client request")
```

## Errors

Typed failures live in `oh_my_agent_sdk.errors` and are re-exported from the package root: `HarnessError`, `TransportClosedError`, `SdkProtocolError` and `JsonRpcError`. Native command refusals return `finish_reason="error"`; transport, routing, timeout and protocol failures raise.

## Development

Run from the `python/` directory:

```sh
cd python
uv venv
uv pip install --python .venv/bin/python -e ./runtime-bin -e ".[test]"
.venv/bin/python -m pytest

# Build and test the bundled platform runtime (native platform only):
python runtime-bin/build_runtime.py
uv build --wheel --out-dir runtime-bin/dist runtime-bin
uv build --wheel --out-dir dist
.venv/bin/python scripts/smoke_runtime.py \
  --sdk-wheel dist/oh_my_agent_sdk-0.1.0-py3-none-any.whl \
  --runtime-wheel runtime-bin/dist/oh_my_agent_sdk_runtime_bin-0.1.0-*.whl
```

Release publication uses GitHub Actions Trusted Publishing from the repository
workflow `.github/workflows/release.yml` (environment `pypi`, tag `v<version>`).
Configure pending publishers for both `oh-my-agent-sdk` and
`oh-my-agent-sdk-runtime-bin` pointing at this repository, workflow and `pypi`
environment before the first tag. Release jobs build the five runtime wheels
natively, validate names/sizes/metadata and run the installed-wheel smoke on
each platform, then publish the runtime wheels before the SDK wheel.

## License

MIT. See [`LICENSE`](LICENSE) and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
