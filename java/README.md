# oh-my-agent-sdk (Java)

Java client SDK for driving a `dsh-pi` (or compatible DeepSeek Harness `dsh`) runtime over newline-delimited JSON-RPC on stdio.

The runtime stays responsible for the agent loop, tools, sessions, credentials and shutdown; this client owns the subprocess, JSON-RPC framing and Session activity. It implements the same wire protocol and domain semantics as the sibling [Python SDK](../python/README.md).

## Requirements

- Java 21 or newer
- Maven 3.9+ (build)
- A compatible runtime on `PATH` (`dsh-pi`) or an explicit `dshBin`

```sh
npm install -g @deepseek-harness-pi/dsh-pi
```

## Dependency

```xml
<dependency>
  <groupId>io.github.lanshi17</groupId>
  <artifactId>oh-my-agent-sdk</artifactId>
  <version>0.1.0</version>
</dependency>
```

Until Maven Central publication is configured, build and install the artifact locally:

```sh
cd java
mvn install
```

## Quick start

The same flow is in [`examples/Minimal.java`](examples/Minimal.java).

```java
import io.github.lanshi17.ohmyagent.sdk.domain.runs.RunResult;
import io.github.lanshi17.ohmyagent.sdk.service.AgentHarness;
import io.github.lanshi17.ohmyagent.sdk.service.AgentHarnessConfig;

import java.nio.file.Path;

AgentHarnessConfig config = AgentHarnessConfig.builder()
        .cwd(Path.of("/absolute/path/to/workspace"))
        .build();
try (AgentHarness harness = new AgentHarness(config)) {
    RunResult result = harness.run("Say hi.", "example-001");
    System.out.println(result.finalResponse());
}
```

When `provider` and `model` are omitted, initialization reads the launcher's saved default route from `<dshBin> data models` and falls back to `deepseek-official` / `deepseek-flash` when no route is available. Pass both explicitly to select a route:

```java
AgentHarnessConfig config = AgentHarnessConfig.builder()
        .dshBin("/absolute/path/to/dsh-pi")
        .cwd(Path.of("/absolute/path/to/workspace"))
        .provider("deepseek-official")
        .model("deepseek-flash")
        .reasoningEffort("high")
        .maxTokens(16_384)
        .build();
```

`AgentHarness` starts lazily and reuses its runtime process until `close()` or try-with-resources exit. `baseUrl` and `apiKey` override `DEEPSEEK_BASE_URL` and `DEEPSEEK_API_KEY` in the child environment.

## Launch options

`AgentHarnessConfig.builder()` and `HarnessConfig.builder()` expose the same launch controls. `HarnessConfig` is the protocol-layer equivalent used by `HarnessClient`.

| Builder option | Default | Meaning |
| --- | --- | --- |
| `dshBin(String)` | resolved from `PATH` (`dsh-pi`) | Launcher command or path |
| `profile(String)` | `"sdk"` | Runtime profile passed as `--profile <profile>` |
| `patches(List<String>)` / `patches(String...)` | empty | Ordered patch files forwarded as `--patch <path>` |
| `dshHome(String)` | unset | Optional `DSH_HOME` forwarded to the child environment |
| `env(Map<String,String>)` | empty | Extra child environment overrides |
| `cwd(Path)` | current directory | Agent workspace recorded in `initialize` (and protocol client working directory) |
| `runtimeCwd(Path)` | `cwd` | Subprocess working directory (`AgentHarnessConfig`) |
| `provider`, `model` | saved route, then `deepseek-official` / `deepseek-flash` | Route sent in `initialize` |
| `reasoningEffort`, `maxTokens` | unset | Optional route limits sent in `initialize` |
| `initializeTimeoutSeconds` | `30.0` | Bound on the initial handshake |
| `requestTimeoutSeconds` | unset | Per-request protocol wait; unbounded when omitted |
| `shutdownTimeoutSeconds` | `1.0` | Shutdown and termination grace budget |
| `onUserQuestion` | unset | Handler for `user-question/ask` requests |
| `approvalRequests` | `false` | Opt in to server `approval/request` messages (`AgentHarnessConfig`) |
| `baseUrl`, `apiKey` | unset | Child environment overrides (`AgentHarnessConfig`) |

The launcher inherits the caller's environment by default. Every runtime stderr line is logged to the `oh_my_agent_sdk.runtime` JUL logger at `INFO` and retained as diagnostics for transport failures and timeouts.

## Sessions, commands and streaming

`Session.run(...)` is the high-level prompt-or-command entry for strings and content-block arrays. Every call returns `RunResult`:

- `sessionId()`: the receiving Session
- `finalResponse()`: final assistant text, state-only command text, or failure diagnostic
- `finishReason()`: terminal `turn/end` reason kind, or the native command outcome
- `events()`: root-session `session.event` payloads in wire order
- `notifications()`: root Session and descendant notifications in wire order

```java
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;
import io.github.lanshi17.ohmyagent.sdk.domain.models.ResumeSessionOptions;
import io.github.lanshi17.ohmyagent.sdk.service.Session;

import java.util.ArrayList;
import java.util.List;

try (AgentHarness harness = new AgentHarness(
        AgentHarnessConfig.builder().cwd(Path.of("/workspace")).build())) {
    Session session = harness.startSession("review-1");
    List<Notification> seen = new ArrayList<>();
    RunResult result = session.run(
            "Inspect the failing tests.",
            seen::add,
            "Asia/Shanghai");
    System.out.println(result.finalResponse() + " " + result.finishReason());

    session.getWorkingDirectory();
    session.setWorkingDirectory("subdir");
    Session restored = harness.resumeSession(
            "review-1", new ResumeSessionOptions("workspace-write"));

    RunResult withBlocks = harness.run(
            List.of(
                    java.util.Map.of("type", "text", "text", "Describe this image."),
                    java.util.Map.of("type", "image", "data", "AQ==",
                            "mimeType", "image/png", "name", "diagram.png")),
            "review-1");
}
```

`resumeSession` replaces the saved permission preset when `ResumeSessionOptions` has a non-null `permissionMode`; use `ResumeSessionOptions.empty()` to keep saved permissions. `timeZone` accepts `UTC` or an IANA `Area/Location` name and is sent as the wire `timeZone` field. Native commands such as `/compact`, `/plan` and `/goal` are routed by the runtime's `session/query` handler.

Use `HarnessClient` directly when you own the protocol subscription and session lifecycle:

```java
import io.github.lanshi17.ohmyagent.sdk.runtime.HarnessClient;
import io.github.lanshi17.ohmyagent.sdk.runtime.HarnessConfig;

import java.util.List;
import java.util.Map;

try (HarnessClient client = new HarnessClient(
        HarnessConfig.builder().dshBin("/path/to/dsh-pi").build())) {
    client.start();
    client.initialize("/workspace", "deepseek-official", "deepseek-flash");
    String messageId = client.sessionPrompt(
            "main", List.of(Map.of("type", "text", "text", "Hello")));
}
```

`HarnessClient.subscribeNotifications()` and `subscribeSessionNotifications(sessionId)` return a `NotificationSubscription` (try-with-resources). `next(timeoutSeconds)` bounds one local wait without cancelling runtime work. `HarnessClient.start()` is explicit; `AgentHarness` starts lazily or via `start()`.

## User questions and approvals

Pass `onUserQuestion` to answer `ask_user_question` through the native protocol. The handler runs on its own thread, may make further client requests, and should release work when `CancellationSignal.isCancelled()` becomes true or `CancellationSignal.await(...)` returns. Return a `UserQuestionAnswer` or a JSON-serializable object shaped as `{"answers": [{"id": ..., "selected": [...], "custom": ...}]}`; return `{"cancelled": true}` to dismiss.

Approval handling is opt-in. Set `approvalRequests(true)` on `AgentHarnessConfig` or pass `approvalRequests=true` to `HarnessClient.initialize`, then handle `client.nextRequest()` concurrently with a running turn:

```java
import io.github.lanshi17.ohmyagent.sdk.domain.models.ApprovalRequestParams;
import io.github.lanshi17.ohmyagent.sdk.domain.models.ApprovalRequestResult;
import io.github.lanshi17.ohmyagent.sdk.domain.models.IncomingRequest;
import io.github.lanshi17.ohmyagent.sdk.runtime.HarnessClient;
import io.github.lanshi17.ohmyagent.sdk.runtime.HarnessConfig;

HarnessConfig config = HarnessConfig.builder().dshBin("/path/to/dsh-pi").build();
try (HarnessClient client = new HarnessClient(config)) {
    client.start();
    client.initialize("/workspace", "deepseek-official", "deepseek-flash",
            null, null, true);
    IncomingRequest request = client.nextRequest();
    if (request.method().equals("approval/request")) {
        ApprovalRequestParams question = ApprovalRequestParams.fromJson(request.payload());
        client.respond(request.id(), new ApprovalRequestResult("allowed-once").toJson());
    } else {
        client.respondError(request.id(), -32601, "Unsupported client request");
    }
}
```

## Errors

Typed failures live in `io.github.lanshi17.ohmyagent.sdk.domain.errors`:
`HarnessException`, `TransportClosedException`, `SdkProtocolException`,
`ValidationException`, `HarnessTimeoutException` and `JsonRpcException`.
Native command refusals return `finishReason() == "error"`; transport, routing,
timeout and protocol failures throw. `JsonRpcException` exposes `code()` and
`data()`.

## Architecture and development

The module follows the repository layering contract:

```text
service/ (AgentHarness, Session) -> runtime/ (HarnessClient, stdio JSON-RPC) -> domain/ (models, errors, runs, experimental)
```

`runtime/` is the Java name for the interface layer because `interface` is a
reserved keyword. See the repository
[ARCHITECTURE.md](https://github.com/lanshi17/oh-my-agent-sdk/blob/master/ARCHITECTURE.md).
The architecture gate lives in `src/test/java/.../architecture/ArchitectureTest.java`.

Experimental feature modules live under
`io.github.lanshi17.ohmyagent.sdk.domain.experimental`. They follow the domain
rules (domain-only dependencies, no I/O), are never imported by stable layers,
and are outside the stable contract; experimental APIs may change or be removed
without notice.

Run from the `java/` directory:

```sh
mvn test
mvn verify
```

The built jar is `target/oh-my-agent-sdk-0.1.0.jar`.

## License

MIT. See [`LICENSE`](LICENSE) and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
