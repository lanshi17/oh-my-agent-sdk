package io.github.lanshi17.ohmyagent.sdk.service;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessTimeoutException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.JsonRpcException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.SdkProtocolException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.ValidationException;
import io.github.lanshi17.ohmyagent.sdk.domain.models.CommandExecution;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;
import io.github.lanshi17.ohmyagent.sdk.domain.runs.RunResult;
import io.github.lanshi17.ohmyagent.sdk.runtime.QueryResponse;
import io.github.lanshi17.ohmyagent.sdk.runtime.RuntimeProbe;
import io.github.lanshi17.ohmyagent.sdk.testing.FakeDshPi;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;
import org.junit.jupiter.params.ParameterizedTest;
import org.junit.jupiter.params.provider.Arguments;
import org.junit.jupiter.params.provider.MethodSource;
import org.junit.jupiter.params.provider.ValueSource;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import java.util.stream.Stream;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertInstanceOf;
import static org.junit.jupiter.api.Assertions.assertNotNull;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;

class SessionRunTest {
    private static final ObjectMapper MAPPER = new ObjectMapper();
    private static final JsonNodeFactory JSON = JsonNodeFactory.instance;

    @TempDir
    Path tempDir;

    private Path runtime() throws IOException {
        return FakeDshPi.install(tempDir.resolve("bin"), "queries");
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

    private AgentHarness harness(Path runtime, Map<String, String> extraEnv) {
        Map<String, String> environment = new LinkedHashMap<>();
        environment.put("REQUEST_LOG", tempDir.resolve("requests.jsonl").toString());
        environment.putAll(extraEnv);
        return new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString())
                .cwd(tempDir)
                .dshHome(tempDir.resolve("home").toString())
                .requestTimeoutSeconds(5.0)
                .env(environment)
                .build());
    }

    private AgentHarness harness(Path runtime, Map<String, String> extraEnv, double requestTimeout) {
        Map<String, String> environment = new LinkedHashMap<>();
        environment.put("REQUEST_LOG", tempDir.resolve("requests.jsonl").toString());
        environment.putAll(extraEnv);
        return new AgentHarness(AgentHarnessConfig.builder()
                .dshBin(runtime.toString())
                .cwd(tempDir)
                .dshHome(tempDir.resolve("home").toString())
                .requestTimeoutSeconds(requestTimeout)
                .env(environment)
                .build());
    }

    private static void assertReleased(AgentHarness harness) {
        assertEquals(0, RuntimeProbe.pendingResponses(harness.client()));
        assertEquals(0, RuntimeProbe.activeSubscribers(harness.client()));
    }

    private List<JsonNode> requestFrames() throws IOException {
        Path log = tempDir.resolve("requests.jsonl");
        if (!Files.exists(log)) {
            return List.of();
        }
        List<JsonNode> frames = new ArrayList<>();
        for (String line : Files.readAllLines(log, StandardCharsets.UTF_8)) {
            frames.add(MAPPER.readTree(line));
        }
        return frames;
    }

    private void release(AgentHarness harness) {
        harness.client().request("release", object(), 5.0, null, null, null);
    }

    @Test
    void runReturnsCommandWithoutWaitingForIdle() throws Exception {
        Path runtime = runtime();
        try (AgentHarness harness = harness(runtime, Map.of())) {
            List<Notification> notifications = new ArrayList<>();
            RunResult first = harness.startSession("main").run("/compact", notifications::add);
            assertEquals("main", first.sessionId());
            assertEquals("completed", first.finishReason());
            assertEquals(List.of("command/run", "command/done"), notifications.stream()
                    .filter(notification -> notification.method().equals("session.event"))
                    .map(notification -> notification.payload().get("event").get("type").asText())
                    .toList());
            assertReleased(harness);

            List<Notification> more = new ArrayList<>();
            RunResult second = harness.run("/compact", "main", more::add);
            assertEquals("completed", second.finishReason());
            assertEquals(2, more.size());
            assertReleased(harness);
        }
    }

    @Test
    void topLevelCommandResultsIdentifyDistinctSessionsAndAllowContinuingOne() throws Exception {
        Path runtime = runtime();
        try (AgentHarness harness = harness(runtime, Map.of())) {
            RunResult first = harness.run("/compact");
            RunResult second = harness.run("/compact");
            assertFalse(first.sessionId().isEmpty());
            assertFalse(second.sessionId().isEmpty());
            assertFalse(first.sessionId().equals(second.sessionId()));
            RunResult continued = harness.run("continue the first session", first.sessionId());
            assertEquals(first.sessionId(), continued.sessionId());
            List<String> sessionIds = requestFrames().stream()
                    .filter(frame -> "session/query".equals(frame.path("method").asText()))
                    .map(frame -> frame.path("params").get("sessionId").asText())
                    .toList();
            assertEquals(List.of(first.sessionId(), second.sessionId(), first.sessionId()),
                    sessionIds);
            assertReleased(harness);
        }
    }

    static Stream<Arguments> commandResultVariants() {
        return Stream.of(
                Arguments.of("{\"kind\":\"success\"}", ""),
                Arguments.of("{\"kind\":\"success\",\"text\":\"Compacted.\",\"sourceEventSeq\":0}", "Compacted."),
                Arguments.of("{\"kind\":\"success\",\"sourceEventSeq\":9007199254740991}", ""),
                Arguments.of("{\"kind\":\"error\",\"text\":\"The agent is busy.\"}", "The agent is busy."));
    }

    @ParameterizedTest
    @MethodSource("commandResultVariants")
    void runAddsSessionIdentityWithoutChangingCommandResults(
            String resultJson, String expectedText) throws Exception {
        Path runtime = runtime();
        ObjectNode result = (ObjectNode) MAPPER.readTree(resultJson);
        ObjectNode execution = object().put("commandId", "custom-command");
        execution.set("result", result);
        ObjectNode response = object().put("kind", "command");
        response.set("execution", execution);
        Map<String, String> env = new LinkedHashMap<>();
        env.put("QUERY_RESPONSE", MAPPER.writeValueAsString(response));
        try (AgentHarness harness = harness(runtime, env)) {
            RunResult returned = harness.run("custom-response");
            assertFalse(returned.sessionId().isEmpty());
            assertEquals(expectedText, returned.finalResponse());
            assertEquals("error".equals(result.path("kind").asText()) ? "error" : "completed",
                    returned.finishReason());
            QueryResponse lowLevel = harness.client().sessionQuery(
                    returned.sessionId(), "custom-response", null);
            CommandExecution executionResult = ((QueryResponse.Command) lowLevel).execution();
            assertEquals(MAPPER.readTree(execution.toString()),
                    MAPPER.readTree(executionResult.toJson().toString()));
            assertReleased(harness);
        }
    }

    @Test
    void runPreservesOrdinaryWhitespaceAndContentBlocks() throws Exception {
        Path runtime = runtime();
        try (AgentHarness harness = harness(runtime, Map.of())) {
            RunResult preserved = harness.startSession("main").run("  preserve whitespace  ");
            assertEquals("answer for   preserve whitespace  ", preserved.finalResponse());
            assertEquals("completed", preserved.finishReason());
            assertReleased(harness);

            List<Map<String, Object>> blocks = List.of(
                    Map.of("type", "text", "text", "Explain this image."),
                    Map.of("type", "image", "data", "AQ==",
                            "mimeType", "image/png", "name", "diagram.png"));
            RunResult image = harness.run(blocks, "main");
            assertEquals("answer for Explain this image.", image.finalResponse());
            JsonNode lastQuery = requestFrames().get(requestFrames().size() - 1);
            assertEquals("session/query", lastQuery.get("method").asText());
            assertEquals(MAPPER.valueToTree(blocks), lastQuery.get("params").get("contentBlocks"));
            assertReleased(harness);

            List<Map<String, Object>> planBlocks = List.of(
                    Map.of("type", "text", "text", "/plan Describe this image."),
                    Map.of("type", "image", "data", "AQ==", "mimeType", "image/png", "name", "diagram.png"));
            List<Notification> notifications = new ArrayList<>();
            RunResult plan = harness.run(planBlocks, "main", notifications::add);
            assertEquals(List.of("command/run", "command/done"), notifications.stream()
                    .filter(notification -> notification.method().equals("session.event"))
                    .map(notification -> notification.payload().get("event").get("type").asText())
                    .toList());
            assertNotNull(plan.finalResponse());
            assertReleased(harness);
        }
    }

    @Test
    void runAndPromptSendTimeZoneOnlyWhenProvided() throws Exception {
        Path runtime = runtime();
        try (AgentHarness harness = harness(runtime, Map.of())) {
            harness.run("ordinary", "main", null, "Asia/Shanghai");
            harness.startSession("main").run("ordinary");
            List<Map<String, Object>> blocks = textBlocks("when is noon?");
            assertEquals("literal-input", harness.client().sessionPrompt(
                    "main", blocks, null, null, "UTC"));
            assertEquals("literal-input", harness.client().sessionPrompt("main", blocks));
            List<JsonNode> frames = requestFrames();
            List<JsonNode> queries = frames.stream()
                    .filter(frame -> frame.get("method").asText().equals("session/query"))
                    .map(frame -> frame.get("params"))
                    .toList();
            assertEquals(List.of(
                    MAPPER.readTree("""
                            {"sessionId":"main","contentBlocks":[{"type":"text","text":"ordinary"}],
                             "timeZone":"Asia/Shanghai"}
                            """),
                    MAPPER.readTree("""
                            {"sessionId":"main","contentBlocks":[{"type":"text","text":"ordinary"}]}
                            """)), queries);
            List<JsonNode> prompts = frames.stream()
                    .filter(frame -> frame.get("method").asText().equals("session/prompt"))
                    .map(frame -> frame.get("params"))
                    .toList();
            assertEquals(2, prompts.size());
            assertEquals("UTC", prompts.get(0).get("timeZone").asText());
            assertFalse(prompts.get(1).has("timeZone"));
            assertReleased(harness);
        }
    }

    @Test
    void concurrentRunsKeepTheirOwnResults() throws Exception {
        Path runtime = runtime();
        try (AgentHarness harness = harness(runtime, Map.of())) {
            Session session = harness.startSession("main");
            CountDownLatch entered = new CountDownLatch(1);
            AtomicReference<RunResult> firstResult = new AtomicReference<>();
            AtomicReference<Throwable> firstFailure = new AtomicReference<>();
            Thread first = new Thread(() -> {
                try {
                    firstResult.set(session.run("hold-prompt", notice -> entered.countDown()));
                } catch (Throwable error) {
                    firstFailure.set(error);
                }
            });
            first.start();
            try {
                assertTrue(entered.await(5, TimeUnit.SECONDS),
                        "the first run must observe its receipt");
                RunResult second = session.run("/compact");
                assertEquals("completed", second.finishReason());
            } finally {
                release(harness);
            }
            first.join(5_000);
            assertFalse(first.isAlive());
            assertNull(firstFailure.get());
            assertEquals("answer for hold-prompt", firstResult.get().finalResponse());
            assertReleased(harness);
        }
    }

    @ParameterizedTest
    @ValueSource(strings = {"missing-run", "missing-done", "missing-both", "unrelated-done", "invalid-done"})
    void commandResultRejectsIncompleteLifecycle(String text) throws Exception {
        Path runtime = runtime();
        try (AgentHarness harness = harness(runtime, Map.of())) {
            Session session = harness.startSession("main");
            SdkProtocolException error = assertThrows(SdkProtocolException.class,
                    () -> session.run(text));
            assertTrue(error.getMessage().contains("lifecycle"), error.getMessage());
            assertReleased(harness);
            assertEquals("answer for after", session.run("after").finalResponse());
            assertReleased(harness);
        }
    }

    @Test
    void failureCompletionCanPrecedeHandlerSettlement() throws Exception {
        Path runtime = runtime();
        Map<String, String> env = new LinkedHashMap<>();
        env.put("QUERY_LIFECYCLE", "late-done");
        env.put("QUERY_RESPONSE",
                "{\"kind\":\"command\",\"execution\":{\"commandId\":\"early-failure\",\"result\":{\"kind\":\"success\"}}}");
        env.put("QUERY_COMPLETION",
                "{\"finalResponse\":\"goal service unloaded\",\"finishReason\":\"error\"}");
        try (AgentHarness harness = harness(runtime, env)) {
            RunResult result = harness.startSession("main").run("custom-response");
            assertEquals("goal service unloaded", result.finalResponse());
            assertEquals("error", result.finishReason());
            assertEquals(List.of("command/run", "command/done"), result.events().stream()
                    .map(event -> event.get("type").asText()).toList());
            assertReleased(harness);
        }
    }

    @Test
    void runReportsRoutingFailuresWithoutRetry() throws Exception {
        Path runtime = runtime();
        try (AgentHarness harness = harness(runtime, Map.of())) {
            Session session = harness.startSession("main");
            assertThrows(JsonRpcException.class, () -> session.run("rpc-error"));
            assertReleased(harness);
            SdkProtocolException badRoute = assertThrows(SdkProtocolException.class,
                    () -> session.run("bad-route"));
            assertTrue(badRoute.getMessage().contains("session/query requires"));
            assertReleased(harness);
            SdkProtocolException badExecution = assertThrows(SdkProtocolException.class,
                    () -> session.run("bad-execution"));
            assertInstanceOf(ValidationException.class, badExecution.getCause());
            assertReleased(harness);
            assertEquals("completed", session.run("/compact").finishReason());
            assertReleased(harness);
        }
    }

    @Test
    void observerErrorReleasesRunSubscription() throws Exception {
        Path runtime = runtime();
        try (AgentHarness harness = harness(runtime, Map.of())) {
            for (String text : List.of("ordinary", "/compact")) {
                RuntimeException error = assertThrows(RuntimeException.class,
                        () -> harness.startSession("main").run(text, notice -> {
                            throw new IllegalStateException("observer failed");
                        }));
                assertTrue(error.getMessage().contains("observer failed"));
                assertReleased(harness);
            }
            assertEquals("answer for after observer",
                    harness.startSession("main").run("after observer").finalResponse());
            assertReleased(harness);
        }
    }

    @Test
    void commandTimeoutKeepsRuntimeResponsive() throws Exception {
        Path runtime = runtime();
        try (AgentHarness harness = harness(runtime, Map.of(), 0.5)) {
            HarnessTimeoutException timeout = assertThrows(HarnessTimeoutException.class,
                    () -> harness.startSession("main").run("hold-command"));
            assertTrue(timeout.getMessage().contains("session/query timed out"));
            assertReleased(harness);
            release(harness);
            RunResult result = harness.startSession("main").run("/compact");
            assertEquals("completed", result.finishReason());
            assertReleased(harness);
        }
    }

    static Stream<String> invalidRoutingResponses() {
        return Stream.of(
                "null",
                "[]",
                "{\"kind\":\"unknown\"}",
                "{\"kind\":\"prompt\"}",
                "{\"kind\":\"prompt\",\"messageId\":\"\"}",
                "{\"kind\":\"prompt\",\"messageId\":4}",
                "{\"kind\":\"command\",\"execution\":{\"commandId\":\"c\"}}",
                "{\"kind\":\"command\",\"execution\":{\"commandId\":\"c\",\"result\":{\"kind\":\"success\",\"sourceEventSeq\":true}}}");
    }

    @ParameterizedTest
    @MethodSource("invalidRoutingResponses")
    void runRejectsInvalidRoutingResponsesAsProtocolErrors(String response) throws Exception {
        Path runtime = runtime();
        Map<String, String> env = new LinkedHashMap<>();
        env.put("QUERY_RESPONSE", response);
        try (AgentHarness harness = harness(runtime, env)) {
            SdkProtocolException error = assertThrows(SdkProtocolException.class,
                    () -> harness.startSession("main").run("custom-response"));
            if (response.contains("\"kind\":\"command\"")) {
                assertInstanceOf(ValidationException.class, error.getCause());
            }
            assertReleased(harness);
            assertEquals("completed", harness.startSession("main").run("/compact").finishReason());
            assertReleased(harness);
        }
    }

    @Test
    void planRunWaitsForModelOutputAfterCommandReceipt() throws Exception {
        Path runtime = runtime();
        try (AgentHarness harness = harness(runtime, Map.of())) {
            CountDownLatch admitted = new CountDownLatch(1);
            Session session = harness.startSession("plan");
            AtomicReference<RunResult> result = new AtomicReference<>();
            AtomicReference<Throwable> failure = new AtomicReference<>();
            Thread running = new Thread(() -> {
                try {
                    result.set(session.run("/plan hold", notice -> {
                        if (notice.method().equals("session.event")
                                && notice.payload().get("event").get("type").asText()
                                .equals("command/done")) {
                            admitted.countDown();
                        }
                    }));
                } catch (Throwable error) {
                    failure.set(error);
                }
            });
            running.start();
            try {
                assertTrue(admitted.await(5, TimeUnit.SECONDS));
                assertTrue(running.isAlive());
            } finally {
                release(harness);
            }
            running.join(5_000);
            assertFalse(running.isAlive());
            assertNull(failure.get());
            assertEquals("Generated plan", result.get().finalResponse());
            assertEquals("completed", result.get().finishReason());
            assertReleased(harness);
        }
    }

    static Stream<String> malformedCompletions() {
        return Stream.of(
                "{\"commandId\":null}",
                "{\"finalResponse\":1}",
                "{\"finishReason\":null}",
                "{\"finishReason\":\"\"}");
    }

    @ParameterizedTest
    @MethodSource("malformedCompletions")
    void runRejectsMalformedCompletionAndReleasesSubscription(String completion) throws Exception {
        Path runtime = runtime();
        Map<String, String> env = new LinkedHashMap<>();
        env.put("QUERY_RESPONSE",
                "{\"kind\":\"command\",\"execution\":{\"commandId\":\"c\",\"result\":{\"kind\":\"success\"}}}");
        env.put("QUERY_COMPLETION", completion);
        try (AgentHarness harness = harness(runtime, env)) {
            assertThrows(SdkProtocolException.class,
                    () -> harness.run("custom-response"));
            assertReleased(harness);
        }
    }

    static Stream<String> malformedNativeResults() {
        return Stream.of(
                "{}",
                "{\"commandId\":\"command-1\"}",
                "{\"commandId\":\"\",\"result\":{\"kind\":\"success\"}}",
                "{\"commandId\":\"command-1\",\"result\":{\"kind\":\"unknown\"}}",
                "{\"commandId\":\"command-1\",\"result\":{\"kind\":\"error\"}}",
                "{\"commandId\":\"command-1\",\"result\":{\"kind\":\"error\",\"text\":\"\"}}",
                "{\"commandId\":\"command-1\",\"result\":{\"kind\":\"error\",\"text\":\" \\t\\n\"}}",
                "{\"commandId\":\"command-1\",\"result\":{\"kind\":\"success\",\"text\":null}}",
                "{\"commandId\":\"command-1\",\"result\":{\"kind\":\"success\",\"sourceEventSeq\":null}}",
                "{\"commandId\":\"command-1\",\"result\":{\"kind\":\"success\",\"sourceEventSeq\":\"4\"}}",
                "{\"commandId\":\"command-1\",\"result\":{\"kind\":\"success\",\"sourceEventSeq\":true}}",
                "{\"commandId\":\"command-1\",\"result\":{\"kind\":\"success\",\"sourceEventSeq\":-1}}",
                "{\"commandId\":\"command-1\",\"result\":{\"kind\":\"success\",\"sourceEventSeq\":9007199254740992}}");
    }

    @ParameterizedTest
    @MethodSource("malformedNativeResults")
    void runRejectsMalformedNativeResults(String execution) throws Exception {
        Path runtime = runtime();
        Map<String, String> env = new LinkedHashMap<>();
        env.put("QUERY_RESPONSE",
                "{\"kind\":\"command\",\"execution\":" + execution + "}");
        try (AgentHarness harness = harness(runtime, env)) {
            SdkProtocolException error = assertThrows(SdkProtocolException.class,
                    () -> harness.run("custom-response"));
            assertInstanceOf(ValidationException.class, error.getCause());
            assertReleased(harness);
        }
    }

    @Test
    void lowLevelPromptKeepsSlashTextAsOrdinaryPrompt() throws Exception {
        Path runtime = runtime();
        try (AgentHarness harness = harness(runtime, Map.of())) {
            List<Map<String, Object>> blocks = textBlocks("/compact");
            harness.start();
            assertEquals("literal-input", harness.client().sessionPrompt("main", blocks));
            JsonNode last = requestFrames().get(requestFrames().size() - 1);
            assertEquals("session/prompt", last.get("method").asText());
            assertEquals(MAPPER.valueToTree(blocks), last.get("params").get("contentBlocks"));
            assertFalse(last.get("params").has("timeZone"));
        }
    }
}
