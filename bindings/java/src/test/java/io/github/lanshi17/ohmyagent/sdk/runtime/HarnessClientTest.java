package io.github.lanshi17.ohmyagent.sdk.runtime;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.NullNode;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessTimeoutException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.JsonRpcException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.ValidationException;
import io.github.lanshi17.ohmyagent.sdk.domain.models.ApprovalRequestParams;
import io.github.lanshi17.ohmyagent.sdk.domain.models.ApprovalRequestResult;
import io.github.lanshi17.ohmyagent.sdk.domain.models.InitializeResponse;
import io.github.lanshi17.ohmyagent.sdk.domain.models.IncomingRequest;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;
import io.github.lanshi17.ohmyagent.sdk.testing.FakeDshPi;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;
import org.junit.jupiter.params.ParameterizedTest;
import org.junit.jupiter.params.provider.ValueSource;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Optional;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import java.util.logging.Handler;
import java.util.logging.Level;
import java.util.logging.LogRecord;
import java.util.logging.Logger;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertInstanceOf;
import static org.junit.jupiter.api.Assertions.assertNotNull;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;

class HarnessClientTest {
    private static final ObjectMapper MAPPER = new ObjectMapper();
    private static final JsonNodeFactory JSON = JsonNodeFactory.instance;

    @TempDir
    Path tempDir;

    private Path script(String scenario) throws IOException {
        return FakeDshPi.install(tempDir.resolve("bin"), scenario);
    }

    private static ObjectNode json(String source) {
        try {
            return (ObjectNode) MAPPER.readTree(source);
        } catch (Exception error) {
            throw new AssertionError(error);
        }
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

    private HarnessClient emitClient() throws Exception {
        Path runtime = script("emit");
        HarnessClient client = new HarnessClient(
                HarnessConfig.builder().dshBin(runtime.toString()).build());
        client.start();
        client.initialize(tempDir.toString(), "mock", "mock");
        return client;
    }

    private static void emit(HarnessClient client, ObjectNode frame) {
        client.notify("emit", object().set("frame", frame));
        client.request("sync", object());
    }

    @Test
    void initializesSessionPromptAndRoutesNotifications() throws Exception {
        Path runtime = script("bridge");
        try (HarnessClient client = new HarnessClient(
                HarnessConfig.builder().dshBin(runtime.toString()).build())) {
            client.start();
            InitializeResponse initialized = client.initialize(
                    "/workspace", "deepseek-official", "dsagent");
            assertEquals("fake-dsh", initialized.serverInfo().name());

            String messageId = client.sessionPrompt("main", textBlocks("fix it"));
            assertEquals("message-1", messageId);
            Notification notification = client.nextNotification();
            assertEquals("llm/request", notification.method());
            assertEquals("req-1", notification.payload().get("requestId").asText());
            assertEquals("main", notification.payload().get("sessionId").asText());
        }
    }

    @Test
    void rejectsPromptResponseWithoutMessageId() throws Exception {
        Path runtime = script("bridge");
        try (HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .dshBin(runtime.toString())
                .env(env("BRIDGE_ACCEPTED_FALSE", "1"))
                .build())) {
            client.start();
            client.initialize("/workspace", "deepseek-official", "dsagent");
            assertThrows(ValidationException.class,
                    () -> client.sessionPrompt("main", textBlocks("fix it")));
        }
    }

    @Test
    void keepsUnmatchedNotificationsGloballyWhileSubscribed() throws Exception {
        try (HarnessClient client = emitClient();
             NotificationSubscription ignored = client.subscribeSessionNotifications("main")) {
            emit(client, json("""
                    {"jsonrpc":"2.0","method":"session.event",
                     "params":{"sessionId":"other","event":{"type":"assistant/message"}}}
                    """));
            assertEquals(1, client.pendingGlobalNotificationCount());
            Notification notification = client.nextNotification();
            assertInstanceOf(Notification.class, notification);
            assertEquals("session.event", notification.method());
            assertEquals("other", notification.payload().get("sessionId").asText());
        }
    }

    @Test
    void notificationTimeoutKeepsSubscriptionAvailableForLaterEvents() throws Exception {
        try (HarnessClient client = emitClient();
             NotificationSubscription subscription = client.subscribeNotifications()) {
            HarnessTimeoutException timeout = assertThrows(HarnessTimeoutException.class,
                    () -> subscription.next(0));
            assertEquals("timed out waiting for an SDK notification", timeout.getMessage());
            emit(client, json("""
                    {"jsonrpc":"2.0","method":"tick","params":{"value":1}}
                    """));
            assertEquals(1, subscription.next(0).payload().get("value").asInt());
        }
    }

    @Test
    void sessionSubscriptionTracksDescendantsAcrossSubscriptionsAndReusedChildren() throws Exception {
        try (HarnessClient client = emitClient()) {
            try (NotificationSubscription first = client.subscribeSessionNotifications("main")) {
                ObjectNode unknownChild = json("""
                        {"type":"subagent/catalog","seq":0,"time":1,
                         "data":{"version":1,"childId":"unreadable-child","childCreatedAt":1,"mode":"unknown"}}
                        """);
                ObjectNode initialParams = object().put("sessionId", "main");
                initialParams.set("event", unknownChild);
                ObjectNode initial = object().put("jsonrpc", "2.0")
                        .put("method", "session.event");
                initial.set("params", initialParams);
                emit(client, initial);
                assertEquals("main", first.next().payload().get("sessionId").asText());
                emit(client, json("""
                        {"jsonrpc":"2.0","method":"subagent.started",
                         "params":{"parentSessionId":"main","childSessionId":"child"}}
                        """));
                assertEquals("child", first.next().payload().get("childSessionId").asText());
            }
            try (NotificationSubscription second = client.subscribeSessionNotifications("main")) {
                emit(client, json("""
                        {"jsonrpc":"2.0","method":"subagent.started",
                         "params":{"parentSessionId":"child","childSessionId":"grandchild"}}
                        """));
                emit(client, json("""
                        {"jsonrpc":"2.0","method":"session.event",
                         "params":{"sessionId":"grandchild","event":{"type":"assistant/message"}}}
                        """));
                assertEquals("grandchild", second.next().payload().get("childSessionId").asText());
                assertEquals("grandchild", second.next().payload().get("sessionId").asText());
            }
            assertEquals(0, client.pendingGlobalNotificationCount());

            List<Notification> oldSeen = new ArrayList<>();
            List<Notification> newSeen = new ArrayList<>();
            try (NotificationSubscription oldParent = client.subscribeSessionNotifications("old-parent");
                 NotificationSubscription newParent = client.subscribeSessionNotifications("new-parent")) {
                emit(client, json("""
                        {"jsonrpc":"2.0","method":"subagent.started",
                         "params":{"parentSessionId":"old-parent","childSessionId":"reused-child"}}
                        """));
                oldParent.drain(oldSeen::add);
                newParent.drain(newSeen::add);
                assertEquals(List.of("subagent.started"),
                        oldSeen.stream().map(Notification::method).toList());
                assertEquals(List.of(), newSeen.stream().map(Notification::method).toList());

                emit(client, json("""
                        {"jsonrpc":"2.0","method":"subagent.started",
                         "params":{"parentSessionId":"new-parent","childSessionId":"reused-child"}}
                        """));
                oldParent.drain(oldSeen::add);
                newParent.drain(newSeen::add);
                assertEquals(List.of("subagent.started"),
                        newSeen.stream().map(Notification::method).toList());

                emit(client, json("""
                        {"jsonrpc":"2.0","method":"subagent.finished",
                         "params":{"parentSessionId":"old-parent","childSessionId":"reused-child"}}
                        """));
                emit(client, json("""
                        {"jsonrpc":"2.0","method":"session.event",
                         "params":{"sessionId":"reused-child","event":{"type":"assistant/message"}}}
                        """));
                oldParent.drain(oldSeen::add);
                newParent.drain(newSeen::add);
                assertEquals(List.of("subagent.started", "subagent.finished"),
                        oldSeen.stream().map(Notification::method).toList());
                assertEquals(List.of("subagent.started", "session.event"),
                        newSeen.stream().map(Notification::method).toList());
            }
            assertEquals(0, client.pendingGlobalNotificationCount());
        }
    }

    @Test
    void subtreeKeepsDescendantCompletionAfterCreatorFinishes() throws Exception {
        try (HarnessClient client = emitClient();
             NotificationSubscription subtree = client.subscribeSessionNotifications("child")) {
            String[][] edges = {
                    {"subagent.started", "root", "child"},
                    {"subagent.started", "child", "leaf"},
                    {"subagent.finished", "root", "child"},
                    {"subagent.finished", "child", "leaf"}
            };
            for (String[] edge : edges) {
                emit(client, json("""
                        {"jsonrpc":"2.0","method":"%s",
                         "params":{"parentSessionId":"%s","childSessionId":"%s"}}
                        """.formatted(edge[0], edge[1], edge[2])));
                List<Notification> received = new ArrayList<>();
                subtree.drain(received::add);
                assertEquals(1, received.size());
                assertEquals(edge[1], received.get(0).payload().get("parentSessionId").asText());
                assertEquals(edge[2], received.get(0).payload().get("childSessionId").asText());
            }
        }
    }

    @Test
    void notificationFilterFailureIsContainedToItsSubscription() throws Exception {
        Path runtime = script("bridge");
        try (HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .dshBin(runtime.toString()).build())) {
            client.start();
            client.initialize("/workspace", "deepseek-official", "dsagent");
            try (NotificationSubscription broken = client.subscribeNotifications(notification -> {
                throw new IllegalStateException("bad notification filter");
            }); NotificationSubscription healthy = client.subscribeNotifications(
                    notification -> notification.method().equals("tick"))) {
                client.notify("emit-first", object());
                IllegalStateException failure = assertThrows(IllegalStateException.class, broken::next);
                assertEquals("bad notification filter", failure.getMessage());
                assertEquals("emit-first", healthy.next().payload().get("source").asText());
                assertEquals(0, client.pendingGlobalNotificationCount());

                client.sessionPrompt("main", textBlocks("reader still works"));
                client.notify("emit-second", object());
                assertEquals("emit-second", healthy.next().payload().get("source").asText());
            }
        }
    }

    @Test
    void routesBridgeRequestsAndSendsResponses() throws Exception {
        Path runtime = script("bridge-requests");
        try (HarnessClient client = new HarnessClient(
                HarnessConfig.builder().dshBin(runtime.toString()).build())) {
            client.start();
            client.initialize("/workspace", "deepseek-official", "dsagent");
            IncomingRequest request = client.nextRequest();
            assertEquals("bridge-req-1", request.id().asText());
            assertEquals("llm.request", request.method());
            assertEquals("req-1", request.payload().get("requestId").asText());

            ObjectNode result = object();
            result.putArray("content_blocks").addObject()
                    .put("type", "text").put("text", "done");
            client.respond(request.id(), result);
            Notification notification = client.nextNotification();
            assertEquals("response/seen", notification.method());
            assertEquals("done", notification.payload().get("result")
                    .get("content_blocks").get(0).get("text").asText());
        }
    }

    @Test
    void ignoresNonJsonStdoutLines() throws Exception {
        Path runtime = script("bridge");
        try (HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .dshBin(runtime.toString())
                .env(env("STDOUT_NOISE", "1"))
                .build())) {
            client.start();
            InitializeResponse initialized = client.initialize(
                    "/workspace", "deepseek-official", "dsagent");
            assertEquals("fake-dsh", initialized.serverInfo().name());
        }
    }

    @Test
    void initializeTimesOutWithDiagnosticsAndSelectedProfile() throws Exception {
        Path runtime = script("hang-init");
        HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .dshBin(runtime.toString())
                .profile("web")
                .initializeTimeoutSeconds(0.3)
                .shutdownTimeoutSeconds(0.1)
                .build());
        client.start();
        long start = System.nanoTime();
        HarnessTimeoutException timeout = assertThrows(HarnessTimeoutException.class,
                () -> client.initialize("/workspace", "deepseek-official", "dsagent"));
        long elapsedMillis = TimeUnit.NANOSECONDS.toMillis(System.nanoTime() - start);
        assertTrue(elapsedMillis < 2_000, "elapsed " + elapsedMillis);
        assertTrue(timeout.getMessage().contains("bridge is still starting"), timeout.getMessage());
        assertTrue(timeout.getMessage().contains("profile 'web'"), timeout.getMessage());
    }

    @Test
    void closeTimesOutWhenShutdownDoesNotRespondAndReapsRuntime() throws Exception {
        Path runtime = script("hang-shutdown");
        HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .dshBin(runtime.toString())
                .shutdownTimeoutSeconds(0.1)
                .build());
        client.start();
        long pid = client.processIdForTests();
        assertTrue(pid > 0);
        client.initialize("/workspace", "deepseek-official", "dsagent");
        long start = System.nanoTime();
        client.close();
        long elapsedMillis = TimeUnit.NANOSECONDS.toMillis(System.nanoTime() - start);
        assertTrue(elapsedMillis < 2_000, "elapsed " + elapsedMillis);
        assertFalse(client.isRunningForTests());
        assertTrue(ProcessHandle.of(pid).map(handle -> !handle.isAlive()).orElse(true));
    }

    @Test
    void closeAllowsEofQuiescenceAfterShutdownResponse() throws Exception {
        Path marker = tempDir.resolve("quiesced.txt");
        Path runtime = script("quiesce");
        HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .dshBin(runtime.toString())
                .env(env("QUIESCED_MARKER", marker.toString()))
                .shutdownTimeoutSeconds(1.0)
                .build());
        client.start();
        client.initialize("/workspace", "deepseek-official", "dsagent");
        client.close();
        assertEquals("quiesced", Files.readString(marker, StandardCharsets.UTF_8));
    }

    @Test
    void initializeFailureReapsStartedRuntimeAndIncludesDiagnostics() throws Exception {
        Path runtime = script("reject-init");
        HarnessClient client = new HarnessClient(
                HarnessConfig.builder().dshBin(runtime.toString()).build());
        client.start();
        long pid = client.processIdForTests();
        assertTrue(pid > 0);
        JsonRpcException error = assertThrows(JsonRpcException.class,
                () -> client.initialize("/workspace", "deepseek-official", "dsagent"));
        assertEquals(-32000, error.code());
        assertTrue(error.getMessage().contains("bad initialize"));
        assertTrue(error.getMessage().contains("initialize diagnostic"), error.getMessage());
        assertFalse(client.isRunningForTests());
        assertTrue(ProcessHandle.of(pid).map(handle -> !handle.isAlive()).orElse(true));
    }

    @Test
    void runtimeClosedErrorIncludesStderrTail() throws Exception {
        Path runtime = script("crash");
        HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .dshBin(runtime.toString())
                .requestTimeoutSeconds(2.0)
                .build());
        client.start();
        HarnessException error = assertThrows(HarnessException.class,
                () -> client.initialize("/workspace", "deepseek-official", "dsagent"));
        assertTrue(error.getMessage().contains("fatal bridge exploded"), error.getMessage());
        client.close();
    }

    @Test
    void closeIsIdempotentBeforeAndAfterStart() throws Exception {
        new HarnessClient().close();
        Path runtime = script("bridge");
        HarnessClient client = new HarnessClient(
                HarnessConfig.builder().dshBin(runtime.toString()).build());
        client.start();
        client.initialize("/workspace", "deepseek-official", "dsagent");
        client.close();
        client.close();
    }

    @Test
    void serializesConcurrentWrites() throws Exception {
        Path log = tempDir.resolve("seen.jsonl");
        Path runtime = script("bridge");
        try (HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .dshBin(runtime.toString())
                .env(env("REQUEST_LOG", log.toString()))
                .build())) {
            client.start();
            client.initialize("/workspace", "deepseek-official", "dsagent");
            List<Thread> threads = new ArrayList<>();
            AtomicReference<Throwable> failure = new AtomicReference<>();
            for (int index = 0; index < 50; index++) {
                int value = index;
                Thread thread = new Thread(() -> {
                    try {
                        ObjectNode params = object().put("index", value);
                        client.notify("notice-" + value, params);
                    } catch (Throwable error) {
                        failure.compareAndSet(null, error);
                    }
                });
                threads.add(thread);
                thread.start();
            }
            for (Thread thread : threads) {
                thread.join(5_000);
                assertFalse(thread.isAlive());
            }
            assertNull(failure.get());
        }
        List<String> lines = Files.readAllLines(log, StandardCharsets.UTF_8);
        assertEquals(52, lines.size());
        long notices = 0;
        for (String line : lines) {
            JsonNode frame = MAPPER.readTree(line);
            assertNotNull(frame);
            if (frame.path("method").asText().startsWith("notice-")) {
                notices++;
            }
        }
        assertEquals(50, notices);
    }

    @Test
    void defaultLaunchUsesDshPiSdkProfileAndExplicitHome() throws Exception {
        Path runtime = FakeDshPi.install(tempDir.resolve("bin"), "launch");
        Path argvDump = tempDir.resolve("argv.json");
        Path home = tempDir.resolve("home");
        Path patch = tempDir.resolve("sdk.patch.yml");
        Files.writeString(patch, "[]\n", StandardCharsets.UTF_8);
        String pathEnv = tempDir.resolve("bin") + File.pathSeparator + System.getenv("PATH");
        try (HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .profile("sdk")
                .patches(List.of(patch.toString()))
                .dshHome(home.toString())
                .cwd(tempDir)
                .env(env("PATH", pathEnv,
                        "ARGV_DUMP", argvDump.toString(),
                        "DSH_HOME", tempDir.resolve("env-home").toString()))
                .build())) {
            client.start();
            InitializeResponse initialized = client.initialize(
                    "/workspace", "deepseek-official", "deepseek-v4-pro");
            assertEquals("dsh-pi-runtime", initialized.serverInfo().name());
        }
        assertEquals(MAPPER.readTree("""
                {"argv":["--profile","sdk","--patch","%s"],
                 "DSH_HOME":"%s","DSH_CORDIS_CONFIG":null}
                """.formatted(patch.toRealPath(), tempDir.toRealPath().resolve("home"))),
                MAPPER.readTree(argvDump.toFile()));
        assertTrue(Files.isExecutable(runtime));
    }

    @Test
    void acceptsExplicitEnvironmentDshHome() throws Exception {
        FakeDshPi.install(tempDir.resolve("bin"), "launch");
        Path argvDump = tempDir.resolve("argv.json");
        Path home = tempDir.resolve("environment-home");
        String pathEnv = tempDir.resolve("bin") + File.pathSeparator + System.getenv("PATH");
        try (HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .profile("custom")
                .env(env("PATH", pathEnv,
                        "ARGV_DUMP", argvDump.toString(),
                        "DSH_HOME", home.toString()))
                .build())) {
            client.start();
            client.initialize("/workspace", "deepseek-official", "deepseek-v4-pro");
        }
        JsonNode dump = MAPPER.readTree(argvDump.toFile());
        assertEquals(2, dump.get("argv").size());
        assertEquals("--profile", dump.get("argv").get(0).asText());
        assertEquals("custom", dump.get("argv").get(1).asText());
        assertEquals(home.toString(), dump.get("DSH_HOME").asText());
        assertTrue(dump.get("DSH_CORDIS_CONFIG").isNull());
    }

    @Test
    void allowsMissingDshHomeForDshPi() throws Exception {
        FakeDshPi.install(tempDir.resolve("bin"), "launch");
        Path argvDump = tempDir.resolve("argv.json");
        String pathEnv = tempDir.resolve("bin") + File.pathSeparator + System.getenv("PATH");
        try (HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .env(env("PATH", pathEnv, "ARGV_DUMP", argvDump.toString()))
                .build())) {
            client.start();
            client.initialize("/workspace", "deepseek-official", "dsagent");
        }
        JsonNode dump = MAPPER.readTree(argvDump.toFile());
        String ambient = System.getenv("DSH_HOME");
        if (ambient == null) {
            assertTrue(dump.get("DSH_HOME").isNull());
        } else {
            assertEquals(ambient, dump.get("DSH_HOME").asText());
        }
    }

    @Test
    void reportsMissingDshPiRuntime() {
        Path emptyBin = tempDir.resolve("empty-bin");
        try {
            Files.createDirectories(emptyBin);
        } catch (IOException error) {
            throw new AssertionError(error);
        }
        HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .env(env("PATH", emptyBin.toString()))
                .build());
        HarnessException error = assertThrows(HarnessException.class, client::start);
        assertTrue(error.getMessage().contains("Unable to locate the `dsh-pi` runtime"),
                error.getMessage());
        client.close();
    }

    @Test
    void savedRouteReadsDefaultModelRow() throws Exception {
        Path runtime = FakeDshPi.install(tempDir.resolve("bin"), "launch");
        try (HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .dshBin(runtime.toString())
                .env(env("FAKE_MODELS", "[]"))
                .build())) {
            assertEquals(Optional.empty(), client.savedRoute());
        }
        try (HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .dshBin(runtime.toString())
                .env(env("FAKE_MODELS", "[{\"id\":\"saved-model\",\"provider\":\"saved-provider\",\"default\":true}]"))
                .build())) {
            SavedRoute route = client.savedRoute().orElseThrow();
            assertEquals("saved-provider", route.provider());
            assertEquals("saved-model", route.model());
        }
    }

    @Test
    void savedRouteFallsBackWhenDataModelsFails() throws Exception {
        Path runtime = FakeDshPi.install(tempDir.resolve("bin"), "launch");
        try (HarnessClient client = new HarnessClient(HarnessConfig.builder()
                .dshBin(runtime.toString())
                .env(env("DATA_MODELS_FAIL", "1"))
                .build())) {
            assertEquals(Optional.empty(), client.savedRoute());
        }
    }

    @ParameterizedTest
    @ValueSource(booleans = {false, true})
    void approvalHandshakeAndResponse(boolean enabled) throws Exception {
        Path runtime = script("approval");
        try (HarnessClient client = new HarnessClient(
                HarnessConfig.builder().dshBin(runtime.toString()).build())) {
            client.start();
            client.initialize(tempDir.toString(), "mock", "mock", null, null, enabled);
            Notification capability = client.nextNotification();
            boolean advertised = capability.payload().path("approvalRequests").asBoolean(false);
            assertEquals(enabled, advertised);
            if (!enabled) {
                assertFalse(capability.payload().has("approvalRequests"));
                return;
            }
            IncomingRequest request = client.nextRequest();
            assertEquals("approval/request", request.method());
            ApprovalRequestParams question = ApprovalRequestParams.fromJson(request.payload());
            assertEquals("bash", question.toolName());
            assertNull(question.callId());
            client.respond(request.id(), new ApprovalRequestResult("rejected").toJson());
            Notification decision = client.nextNotification();
            assertEquals("decision", decision.method());
            assertEquals("rejected", decision.payload().get("outcome").asText());
        }
    }

    @Test
    void runtimeStderrLinesReachTheRuntimeLogger() throws Exception {
        Path runtime = script("stderr-lines");
        Logger logger = Logger.getLogger("oh_my_agent_sdk.runtime");
        List<LogRecord> records = new ArrayList<>();
        Handler handler = new Handler() {
            @Override
            public void publish(LogRecord record) {
                records.add(record);
            }

            @Override
            public void flush() {
            }

            @Override
            public void close() {
            }
        };
        logger.addHandler(handler);
        try {
            HarnessClient client = new HarnessClient(HarnessConfig.builder()
                    .dshBin(runtime.toString())
                    .requestTimeoutSeconds(2.0)
                    .build());
            client.start();
            long pid = client.processIdForTests();
            assertThrows(HarnessException.class,
                    () -> client.initialize("/workspace", "deepseek-official", "dsagent"));
            assertEquals(2, records.size());
            assertEquals(Level.INFO, records.get(0).getLevel());
            assertEquals("dsh runtime[" + pid
                            + "] stderr: dsh: fatal load failure: TypeError: boom",
                    records.get(0).getMessage());
            assertEquals("dsh runtime[" + pid
                            + "] stderr:     at node:internal/deps/undici/undici:6933:28",
                    records.get(1).getMessage());
            client.close();
        } finally {
            logger.removeHandler(handler);
        }
    }
}
