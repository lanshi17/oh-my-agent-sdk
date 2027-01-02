# oh-my-agent-sdk (Java)

Java binding for driving a `dsh-pi` (or compatible DeepSeek Harness `dsh`) runtime over newline-delimited JSON-RPC on stdio.

## Architecture

This package is a language adapter over the repository's stable C ABI (`interfaces/c/`). Domain logic, stdio JSON-RPC transport, Session lifecycle, routing and run projection live once in the C++23 core (`core/`, `runtime/`). Java owns the public API types, JSON marshalling, exception mapping and JNI callback bridging through `NativeBridge` / `NativeCallbackContext`.

```text
Java API (HarnessClient, AgentHarness, Session, domain models)
        │ JSON text / callbacks
        ▼
NativeBridge (JNI) ── liboh_my_agent_sdk_jni
        │ stable C ABI
        ▼
interfaces/c → core/ (domain · runtime client · service) → runtime/
```

The JNI shared library is built by CMake during Maven's `generate-resources` phase and loaded from `java.library.path`, `-Doh.my.agent.sdk.native.dir=...`, `-Doh.my.agent.sdk.native=...`, or a jar resource under `native/<platform>/` (and `native/` flat fallback). See [ARCHITECTURE.md](../../ARCHITECTURE.md) for the architecture standard.

## Requirements

- JDK 21+ (tested on JDK 21 and 25)
- Jackson Databind
- CMake 3.28+ with Ninja, a C++23 compiler with module support (GCC 14+ or LLVM Clang 16+; AppleClang is not supported), and CMake JNI discovery for building the native library
- A compatible runtime: pass `dsh_bin` / `AgentHarnessConfig.dshBin`, or install `dsh-pi` on `PATH` and install `@deepseek-harness-pi/dsh-pi`

## Usage

```java
import io.github.lanshi17.ohmyagent.sdk.domain.runs.RunResult;
import io.github.lanshi17.ohmyagent.sdk.service.AgentHarness;
import io.github.lanshi17.ohmyagent.sdk.service.AgentHarnessConfig;

try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
        .cwd("/absolute/path/to/workspace")
        .build())) {
    RunResult result = harness.run("Say hi.", "example-001");
    System.out.println(result.finalResponse());
}
```

Public packages:

- `io.github.lanshi17.ohmyagent.sdk.domain`: wire models, error vocabulary and `RunResult`.
- `runtime`: `HarnessClient`, `HarnessConfig`, `NotificationSubscription`, `UserQuestionHandler`, `QueryResponse`, `SavedRoute`, `CancellationSignal`, and the JNI adapter classes.
- `service`: `AgentHarness`, `AgentHarnessConfig`, `Session`.

When `provider` and `model` are omitted, the native core resolves the launcher's saved default route and falls back to `deepseek-official` / `deepseek-flash`. `UserQuestionHandler` callbacks run on a native worker thread and receive a cooperative `CancellationSignal`.

## Development

Run from `bindings/java/`:

```sh
mvn -B verify
```

Maven invokes CMake to build `liboh_my_agent_sdk_jni` into `target/native` and packages it into `target/classes/native` before tests/packaging. The architecture gate lives in `src/test/java/.../architecture/ArchitectureTest.java`; `IntegrationFixtureTest` shares `tests/integration/fixture_runtime.py` and `expected_run.json` with the Python and C++ tests.
