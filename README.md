# oh-my-agent-sdk

Multi-language client SDKs for driving a `dsh-pi` (or compatible DeepSeek Harness `dsh`) runtime over newline-delimited JSON-RPC on stdio.

The runtime stays responsible for the agent loop, tools, sessions, credentials and shutdown. Each SDK owns its language runtime adapter, JSON-RPC framing, Session activity and orchestration service while sharing the same domain wire contract and run-result semantics.

## Languages

| Language | Directory | Distribution | Requirements |
| --- | --- | --- | --- |
| Python | [`python/`](python/README.md) | PyPI `oh-my-agent-sdk`, module `oh_my_agent_sdk` | Python >= 3.10, `pydantic>=2.12,<3` |
| Java | [`java/`](java/README.md) | Maven `io.github.lanshi17:oh-my-agent-sdk` | Java 17+, Jackson Databind |

Both implementations are layered as `domain` → runtime interface (`interface/` in Python, `runtime/` in Java because `interface` is a Java keyword) → orchestration `service`. See [ARCHITECTURE.md](ARCHITECTURE.md) for directory responsibilities, enforced dependency rules and the contract new language SDKs implement.

## Install a runtime

Install a compatible runtime separately. The default launcher lookup expects `dsh-pi` on `PATH`:

```sh
npm install -g @deepseek-harness-pi/dsh-pi
```

Pass an explicit launcher path or command name in each SDK. A compatible `dsh` CLI works the same way; point `dsh_home` / `DSH_HOME` at its profile home when that runtime requires one. `dsh-pi` owns its private data directory and does not require `dsh_home`.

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
- [Architecture and multi-language boundary](ARCHITECTURE.md)

## Shared contract

Both SDKs speak the same newline-delimited JSON-RPC stdio protocol and preserve the same domain semantics:

- wire models and validation (`domain/models`): initialize, command execution, approval and user-question payloads
- error vocabulary (`domain/errors`): harness, transport-closed, protocol, validation, timeout and JSON-RPC errors
- pure run projection (`domain/runs`): `RunResult`, final assistant text, `turn/end` reason, inbox receipts, command lifecycle pairing and notification recording

Each language implements its own runtime interface and orchestration service over that domain layer. Adding a language does not rewrite the domain semantics.

## Development

Python (from `python/`):

```sh
uv venv
uv pip install --python .venv/bin/python -e ".[test]"
.venv/bin/python -m pytest
uv build
python -m twine check dist/*
```

Java (from `java/`):

```sh
mvn test
mvn verify
```

CI runs Python tests on 3.10/3.13/3.14, Python package builds, and Java verification on 17/21/25.

## License

MIT. See [LICENSE](LICENSE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
