package io.github.lanshi17.ohmyagent.sdk.service;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.JsonRpcException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.SdkProtocolException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.ValidationException;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;
import io.github.lanshi17.ohmyagent.sdk.domain.models.ResumeSessionOptions;
import io.github.lanshi17.ohmyagent.sdk.domain.runs.RunResult;
import io.github.lanshi17.ohmyagent.sdk.runtime.RuntimeProbe;
import io.github.lanshi17.ohmyagent.sdk.testing.FakeDshPi;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.atomic.AtomicInteger;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertSame;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;

class AgentHarnessTest {
    private static final ObjectMapper MAPPER = new ObjectMapper();
    private static final JsonNodeFactory JSON = JsonNodeFactory.instance;
    private static final AtomicInteger SCRIPT_SERIAL = new AtomicInteger();

    @TempDir
    Path tempDir;

    private Path script(String scenario) throws IOException {
        return FakeDshPi.install(
                tempDir.resolve("bin-" + SCRIPT_SERIAL.incrementAndGet()), scenario);
    }

    private static ObjectNode object() {
        return JSON.objectNode();
    }

    private static Map<String, String> env(String... pairs) {
        Map<String, String> result = new LinkedHashMap<>();
        for (int index = 0; index < pairs.length; index += 2) {
            result.put(pairs[index], pairs[index + 1]);
        }
        return result;
    }

    private static List<Map<String, Object>> textBlocks(String text) {
        return List.of(Map.of("type", "text", "text", text));
    }

    private static void assertReleased(AgentHarness harness) {
        assertEquals(0, RuntimeProbe.pendingResponses(harness.client()));
        assertEquals(0, RuntimeProbe.activeSubscribers(harness.client()));
    }

    private static JsonNode readJson(Path path) throws IOException {
        return MAPPER.readTree(path.toFile());
    }

    @Test
    void highLevelSdkRunsTurnAndPreservesAutoReviewErrors() throws Exception {
        Path runtime = script("turn-events");
        Path envDump = tempDir.resolve("env.json");
        Path initDump = tempDir.resolve("init.json");
        AgentHarnessConfig config = AgentHarnessConfig.builder()
                .dshBin(runtime.toString())
                .cwd(tempDir)
                .model("deepseek-v4-flash")
                .reasoningEffort("max")
                .maxTokens(4096)
                .approvalRequests(true)
                .env(env("ENV_DUMP", envDump.toString(),
                        "INIT_DUMP", initDump.toString(),
                        "DEEPSEEK_API_KEY", "env-key",
                        "DEEPSEEK_BASE_URL", "http://127.0.0.1:4321"))
                .build();
        RunResult result;
        try (AgentHarness harness = new AgentHarness(config)) {
            harness.start();
            result = harness.run(textBlocks("say hello"), "main");
        }
        assertEquals("hello from runtime", result.finalResponse());
        assertEquals("max-tokens", result.finishReason());
        assertEquals("turn/end", result.events().get(result.events().size() - 1)
                .get("type").asText());
        List<String> projectedErrors = new ArrayList<>();
        for (ObjectNode event : result.events()) {
            String type = event.get("type").asText();
            if (type.equals("tool/result") || type.equals("tool/ptc-dispatch")) {
                projectedErrors.add(event.get("data").get("error").toString());
            }
        }
        assertEquals(List.of(
                "{\"name\":\"AutoReviewDeniedError\",\"code\":\"AUTO_REVIEW_DENIED\","
                        + "\"reason\":\" native raw\\nreason \"}",
                "{\"name\":\"AutoReviewDeniedError\",\"code\":\"AUTO_REVIEW_DENIED\","
                        + "\"reason\":\" ptc raw\\nreason \"}"),
                projectedErrors);
        List<ObjectNode> ptcEvents = result.events().stream()
                .filter(event -> event.get("type").asText().startsWith("tool/ptc-dispatch"))
                .toList();
        assertEquals(List.of("tool/ptc-dispatch-start", "tool/ptc-dispatch"),
                ptcEvents.stream().map(event -> event.get("type").asText()).toList());
        assertEquals(3, ptcEvents.get(1).get("data").get("meta").get("view").get("line").asInt());
        for (ObjectNode event : ptcEvents) {
            assertFalse(event.get("data").has("description"));
            assertFalse(event.get("data").has("parameters"));
            assertFalse(event.get("data").has("schema"));
        }

        JsonNode dumpedEnv = readJson(envDump);
        assertEquals("env-key", dumpedEnv.get("DEEPSEEK_API_KEY").asText());
        assertEquals("http://127.0.0.1:4321", dumpedEnv.get("DEEPSEEK_BASE_URL").asText());
        assertTrue(dumpedEnv.get("DSH_CWD").isNull());
        assertTrue(dumpedEnv.get("DSH_SESSION_ROOT").isNull());
        assertTrue(dumpedEnv.get("DSH_CORDIS_CONFIG").isNull());
        assertEquals(MAPPER.readTree("""
                {"approvalRequests":true,"cwd":"%s","provider":"deepseek-official",
                 "model":"deepseek-v4-flash","reasoningEffort":"max","maxTokens":4096}
                """.formatted(tempDir.toRealPath())), readJson(initDump));
    }

    @Test
    void highLevelConfigOverridesBaseUrlAndApiKey() throws Exception {
        Path runtime = script("bridge");
        Path envDump = tempDir.resolve("env.json");
        AgentHarnessConfig config = AgentHarnessConfig.builder()
                .dshBin(runtime.toString())
                .cwd(tempDir)
                .env(env("ENV_DUMP", envDump.toString(),
                        "DEEPSEEK_API_KEY", "ambient-key",
                        "DEEPSEEK_BASE_URL", "http://ambient"))
                .apiKey("override-key")
                .baseUrl("http://override")
                .build();
        try (AgentHarness harness = new AgentHarness(config)) {
            harness.start();
        }
        JsonNode dumped = readJson(envDump);
        assertEquals("override-key", dumped.get("DEEPSEEK_API_KEY").asText());
        assertEquals("http://override", dumped.get("DEEPSEEK_BASE_URL").asText());
    }

    @Test
    void sessionRunInvokesNotificationCallbackBeforeReturning() throws Exception {
        Path runtime = script("subagent-basic");
        List<String> seen = new ArrayList<>();
        RunResult result;
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString()).cwd(tempDir).build())) {
            Session session = harness.startSession("main");
            result = session.run(textBlocks("spawn a helper"),
                    notification -> seen.add(notification.method()));
        }
        assertEquals(List.of("session.event", "session.status",
                "subagent.started", "session.status"), seen);
        assertNull(result.finishReason());
    }

    @Test
    void nestedSubagentTreeKeepsRootEventsAndGlobalNotificationsClean() throws Exception {
        Path runtime = script("subagent-tree");
        List<String> seen = new ArrayList<>();
        RunResult result;
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString()).cwd(tempDir).build())) {
            result = harness.run(textBlocks("delegate recursively"), "main",
                    notification -> seen.add(notification.method()));
            assertEquals(0, RuntimeProbe.globalNotifications(harness.client()));
        }
        assertEquals("root response", result.finalResponse());
        assertEquals(List.of("root response"), result.events().stream()
                .filter(event -> event.get("type").asText().equals("assistant/message"))
                .map(event -> event.get("data").get("content").get(0).get("text").asText())
                .toList());
        List<String> methods = result.notifications().stream().map(Notification::method).toList();
        assertEquals(List.of("session.event", "session.status", "subagent.started",
                "session.event", "subagent.started", "session.event",
                "subagent.finished", "subagent.finished", "session.event",
                "session.status"), methods);
        assertEquals(methods, seen);
    }

    @Test
    void ignoresNotificationsForOtherSessions() throws Exception {
        Path runtime = script("ignore-other");
        RunResult result;
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString()).cwd(tempDir).build())) {
            result = harness.run(textBlocks("stay in your lane"), "main");
        }
        assertEquals("right session", result.finalResponse());
        assertEquals(4, result.notifications().size());
        for (Notification notification : result.notifications()) {
            assertEquals("main", notification.payload().get("sessionId").asText());
        }
    }

    @Test
    void lateIdleWaitDoesNotReplayStaleNotifications() throws Exception {
        Path runtime = script("late-idle");
        RunResult first;
        RunResult second;
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString()).cwd(tempDir).build())) {
            first = harness.run(textBlocks("first turn"), "main");
            second = harness.run(textBlocks("second turn"), "main");
        }
        assertEquals("first", first.finalResponse());
        assertEquals("second", second.finalResponse());
        assertEquals(4, second.notifications().size());
        for (Notification notification : second.notifications()) {
            assertEquals("main", notification.payload().get("sessionId").asText());
        }
    }

    @Test
    void harnessResolvesSavedDefaultRoute() throws Exception {
        Path runtime = script("launch");
        Path argvDump = tempDir.resolve("argv.json");
        Path initDump = tempDir.resolve("init.json");
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString())
                .cwd(tempDir)
                .env(env("ARGV_DUMP", argvDump.toString(),
                        "INIT_DUMP", initDump.toString(),
                        "FAKE_MODELS",
                        "[{\"id\":\"saved-model\",\"provider\":\"saved-provider\",\"default\":true}]"))
                .build())) {
            harness.start();
        }
        assertEquals(MAPPER.readTree("""
                {"cwd":"%s","provider":"saved-provider","model":"saved-model"}
                """.formatted(tempDir.toRealPath())), readJson(initDump));
    }

    @Test
    void harnessExplicitRouteSkipsSavedRouteProbe() throws Exception {
        Path runtime = script("launch");
        Path initDump = tempDir.resolve("init.json");
        Path probeLog = tempDir.resolve("models-called");
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString())
                .cwd(tempDir)
                .provider("explicit-provider")
                .model("explicit-model")
                .env(env("INIT_DUMP", initDump.toString(),
                        "FAKE_MODELS",
                        "[{\"id\":\"saved-model\",\"provider\":\"saved-provider\",\"default\":true}]",
                        "DATA_MODELS_LOG", probeLog.toString()))
                .build())) {
            harness.start();
        }
        assertEquals(MAPPER.readTree("""
                {"cwd":"%s","provider":"explicit-provider","model":"explicit-model"}
                """.formatted(tempDir.toRealPath())), readJson(initDump));
        assertFalse(Files.exists(probeLog));
    }

    @Test
    void harnessFallsBackWhenDataModelsFails() throws Exception {
        Path runtime = script("launch");
        Path initDump = tempDir.resolve("init.json");
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString())
                .cwd(tempDir)
                .env(env("INIT_DUMP", initDump.toString(), "DATA_MODELS_FAIL", "1"))
                .build())) {
            harness.start();
        }
        assertEquals(MAPPER.readTree("""
                {"cwd":"%s","provider":"deepseek-official","model":"deepseek-flash"}
                """.formatted(tempDir.toRealPath())), readJson(initDump));
    }

    @Test
    void relativeCwdIsAbsoluteInProcessEnvironmentAndWire() throws Exception {
        Path runtime = script("launch");
        Path cwdDump = tempDir.resolve("cwd.json");
        Path initDump = tempDir.resolve("init.json");
        Path expectedBase = Path.of(System.getProperty("user.dir")).toRealPath();
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString())
                .cwd(".")
                .runtimeCwd(".")
                .env(env("CWD_DUMP", cwdDump.toString(), "INIT_DUMP", initDump.toString()))
                .build())) {
            harness.start();
        }
        JsonNode captured = readJson(cwdDump);
        assertEquals(expectedBase.toString(), captured.get("process").asText());
        assertTrue(captured.get("environment").isNull());
        assertEquals(expectedBase.toString(), readJson(initDump).get("cwd").asText());
    }

    @Test
    void sessionDirectoriesAreIndependentAndRelativePathsStayOnWire() throws Exception {
        Path runtime = script("directory");
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString()).cwd(tempDir).build())) {
            Session first = harness.startSession("first");
            Session second = harness.startSession("second");
            String origin = tempDir.toRealPath().toString();
            assertEquals(origin, first.getWorkingDirectory());
            assertEquals(Path.of(origin, "child").toString(),
                    first.setWorkingDirectory("child"));
            assertEquals(Path.of(origin, "child").toString(), first.getWorkingDirectory());
            assertEquals(origin, second.getWorkingDirectory());
            assertThrows(ValidationException.class,
                    () -> second.setWorkingDirectory("malformed"));
        }
    }

    @Test
    void resumePreservesIdentityAndSendsPermissionsOption() throws Exception {
        Path runtime = script("resume");
        Path requests = tempDir.resolve("requests.jsonl");
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString())
                .cwd(tempDir)
                .env(env("OUTCOME", "restored", "REQUEST_LOG", requests.toString()))
                .build())) {
            Session session = harness.resumeSession(
                    "saved", new ResumeSessionOptions("danger-full-access"));
            assertEquals("saved", session.id());
            assertSame(harness, session.harness());
        }
        List<JsonNode> frames = Files.readAllLines(requests, StandardCharsets.UTF_8).stream()
                .map(line -> {
                    try {
                        return MAPPER.readTree(line);
                    } catch (Exception error) {
                        throw new AssertionError(error);
                    }
                }).toList();
        assertEquals(List.of("initialize", "session/resume", "shutdown"),
                frames.stream().map(frame -> frame.get("method").asText()).toList());
        assertEquals(MAPPER.readTree("""
                {"sessionId":"saved","permissionMode":"danger-full-access"}
                """), frames.get(1).get("params"));
    }

    @Test
    void resumeWithoutOptionsOmitsPermissionMode() throws Exception {
        Path runtime = script("resume");
        Path requests = tempDir.resolve("requests.jsonl");
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString())
                .cwd(tempDir)
                .env(env("OUTCOME", "restored", "REQUEST_LOG", requests.toString()))
                .build())) {
            harness.resumeSession("saved", ResumeSessionOptions.empty());
        }
        List<String> lines = Files.readAllLines(requests, StandardCharsets.UTF_8);
        JsonNode resume = MAPPER.readTree(lines.get(1));
        assertEquals(MAPPER.readTree("{\"sessionId\":\"saved\"}"), resume.get("params"));
    }

    @Test
    void resumePropagatesFailure() throws Exception {
        Path runtime = script("resume");
        Path requests = tempDir.resolve("requests.jsonl");
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString())
                .cwd(tempDir)
                .env(env("OUTCOME", "missing", "REQUEST_LOG", requests.toString()))
                .build())) {
            JsonRpcException error = assertThrows(JsonRpcException.class,
                    () -> harness.resumeSession("saved"));
            assertTrue(error.getMessage().contains("session not found"));
        }
        assertTrue(Files.readString(requests, StandardCharsets.UTF_8).contains("session/resume"));
    }

    @Test
    void malformedTurnEndRaisesProtocolErrorAndReleasesSubscription() throws Exception {
        Path runtime = script("malformed-turn");
        try (AgentHarness harness = new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString()).cwd(tempDir).build())) {
            SdkProtocolException error = assertThrows(SdkProtocolException.class,
                    () -> harness.run(textBlocks("reject malformed turn ending"), "main"));
            assertEquals("turn/end event requires a string data.reason.kind",
                    error.getMessage());
            assertReleased(harness);
        }
    }

    @Test
    void agentHarnessConfigDefaultsAndPositionalCompatibility() {
        AgentHarnessConfig defaults = AgentHarnessConfig.defaults();
        assertFalse(defaults.approvalRequests());
        assertEquals("sdk", defaults.profile());
        assertEquals(30.0, defaults.initializeTimeoutSeconds());
        assertEquals(1.0, defaults.shutdownTimeoutSeconds());
        assertNull(defaults.requestTimeoutSeconds());
        assertTrue(defaults.env().isEmpty());
        assertTrue(defaults.patches().isEmpty());
        assertEquals(0, RuntimeProbe.pendingResponses(new AgentHarness(defaults).client()));
        assertEquals(0, RuntimeProbe.activeSubscribers(new AgentHarness(defaults).client()));
    }
}
