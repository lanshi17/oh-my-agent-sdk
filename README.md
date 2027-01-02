# oh-my-agent-sdk

Multi-language client SDKs for driving a `dsh-pi` (or compatible DeepSeek Harness `dsh`) runtime over newline-delimited JSON-RPC on stdio.

The runtime stays responsible for the agent loop, tools, sessions, credentials and shutdown. Each SDK owns its language runtime adapter, JSON-RPC framing, Session activity and orchestration service while sharing the same domain wire contract and run-result semantics.

## Languages

| Language | Directory | Distribution | Requirements |
| --- | --- | --- | --- |
| Python | [`python/`](python/README.md) | PyPI `oh-my-agent-sdk`, module `oh_my_agent_sdk` | Python >= 3.10, `pydantic>=2.12,<3`; runtime bundled by platform wheel |
| Java | [`java/`](java/README.md) | Maven `io.github.lanshi17:oh-my-agent-sdk` | Java 21+, Jackson Databind; install a compatible runtime separately |
| C++ | [`cpp/`](cpp/README.md) | CMake static libraries `oh_my_agent_sdk_domain`, `oh_my_agent_sdk_runtime`, `oh_my_agent_sdk_service` | C++23 compiler (GCC 13+), CMake 3.28+, POSIX runtime; explicit `dsh_bin` or `dsh-pi` on `PATH` |

The implementations are layered as `domain` → runtime interface (`interface/` in Python, `runtime/` in Java and C++ because `interface` is a Java keyword) → orchestration `service`. Each package also reserves `domain/experimental/` for opt-in feature modules outside the stable contract. See [ARCHITECTURE.md](ARCHITECTURE.md) for directory responsibilities, enforced dependency rules and the contract new language SDKs implement.

## Runtime installation

The Python SDK installs its own platform runtime through the pinned
`oh-my-agent-sdk-runtime-bin` dependency; no system Node.js, Bun or external
`dsh-pi`/`dsh` is needed on supported platforms:

```sh
python -m pip install oh-my-agent-sdk
```

Published runtime wheels cover Linux x64/arm64 (manylinux 2.28), macOS x64/arm64
(macOS 14+) and Windows x64. Unsupported platforms fail wheel resolution at
install time. Launcher resolution is: explicit `dsh_bin`/`dshBin` first, then
the bundled Python runtime, then `dsh-pi` on `PATH`.

For the Java SDK, or for Python on an unsupported platform, install a compatible
runtime separately:

```sh
npm install -g @deepseek-harness-pi/dsh-pi
```

Pass an explicit launcher path or command name in each SDK. A compatible `dsh` CLI works the same way; point `dsh_home` / `DSH_HOME` at its profile home when that runtime requires one. `dsh-pi` owns its private data directory and does not require `dsh_home`. The bundled runtime keeps those same dsh-pi paths and saved provider catalog; model credentials still come from the launch environment or dsh-pi's credential settings.

## Quick starts

Python:

```python
from oh_my_agent_sdk import AgentHarness

with AgentHarness(cwd="/absolute/path/to/workspace") as harness:
    result = harness.run("Say hi.", session_id="example-001")

print(result.final_response)
```

Java:

```java
import io.github.lanshi17.ohmyagent.sdk.domain.runs.RunResult;
import io.github.lanshi17.ohmyagent.sdk.service.AgentHarness;
import io.github.lanshi17.ohmyagent.sdk.service.AgentHarnessConfig;

AgentHarnessConfig config = AgentHarnessConfig.builder()
        .cwd(java.nio.file.Path.of("/absolute/path/to/workspace"))
        .build();
try (AgentHarness harness = new AgentHarness(config)) {
    RunResult result = harness.run("Say hi.", "example-001");
    System.out.println(result.finalResponse());
}
```

Language-specific guides:

- [Python SDK guide](python/README.md)
- [Java SDK guide](java/README.md)
- [C++ SDK guide](cpp/README.md)
- [Architecture and multi-language boundary](ARCHITECTURE.md)

## Shared contract

The language SDKs speak the same newline-delimited JSON-RPC stdio protocol and preserve the same domain semantics:

- wire models and validation (`domain/models`): initialize, command execution, approval and user-question payloads
- error vocabulary (`domain/errors`): harness, transport-closed, protocol, validation, timeout and JSON-RPC errors
- pure run projection (`domain/runs`): `RunResult`, final assistant text, `turn/end` reason, inbox receipts, command lifecycle pairing and notification recording

Each language implements its own runtime interface and orchestration service over that domain layer. Adding a language does not rewrite the domain semantics.

## Development

Python (from `python/`):

```sh
uv venv
uv pip install --python .venv/bin/python -e ./runtime-bin -e ".[test]"
.venv/bin/python -m pytest
python runtime-bin/build_runtime.py
uv build --wheel --out-dir dist
uv build --wheel --out-dir runtime-bin/dist runtime-bin
.venv/bin/python scripts/smoke_runtime.py \
  --sdk-wheel dist/oh_my_agent_sdk-0.1.0-py3-none-any.whl \
  --runtime-wheel runtime-bin/dist/oh_my_agent_sdk_runtime_bin-0.1.0-*.whl
```

Java (from `java/`):

```sh
mvn test
mvn verify
```

The C++ SDK (from `cpp/`):

```sh
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure
cpp-anything gate .   # when cpp-anything is installed
```

CI runs Python tests on 3.10/3.13/3.14, Python package builds, the bundled
Linux runtime wheel plus installed-wheel smoke, Java verification on 21/25, and
the C++ CMake build with CTest checks. Release tags build runtime wheels natively
for all five supported platforms, then publish `oh-my-agent-sdk-runtime-bin`
before `oh-my-agent-sdk`.

## License

MIT. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
