package io.github.lanshi17.ohmyagent.sdk.runtime;

import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.TransportClosedException;
import io.github.lanshi17.ohmyagent.sdk.domain.models.UserQuestionAnswer;
import io.github.lanshi17.ohmyagent.sdk.domain.models.UserQuestionAnswerItem;
import io.github.lanshi17.ohmyagent.sdk.domain.models.UserQuestionRequest;
import io.github.lanshi17.ohmyagent.sdk.service.AgentHarness;
import io.github.lanshi17.ohmyagent.sdk.service.AgentHarnessConfig;
import io.github.lanshi17.ohmyagent.sdk.testing.FakeDshPi;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;
import org.junit.jupiter.params.ParameterizedTest;
import org.junit.jupiter.params.provider.ValueSource;

import java.nio.file.Path;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertTrue;

class UserQuestionTest {
    private static final JsonNodeFactory JSON = JsonNodeFactory.instance;

    @TempDir
    Path tempDir;

    private static ObjectNode object() {
        return JSON.objectNode();
    }

    private static HarnessConfig config(Path runtime, UserQuestionHandler handler) {
        HarnessConfig.Builder builder = HarnessConfig.builder()
                .dshBin(runtime.toString())
                .requestTimeoutSeconds(5.0);
        if (handler != null) {
            builder.onUserQuestion(handler);
        }
        return builder.build();
    }

    @Test
    void callbackPreservesQuestionMetadataAndAnswersWithoutBlockingReader() throws Exception {
        Path runtime = FakeDshPi.install(tempDir.resolve("bin"), "questions");
        HarnessClient[] holder = new HarnessClient[1];
        UserQuestionHandler handler = (request, cancelled) -> {
            assertEquals("main", request.sessionId());
            assertEquals("plan-review", request.questions().get(0)
                    .get("intent").get("kind").asText());
            assertEquals("Plan to review", request.questions().get(0).get("detail").asText());
            assertFalse(cancelled.isCancelled());
            ObjectNode stats = holder[0].request("stats", object());
            assertEquals(true, stats.get("capabilities").get("userQuestions").asBoolean());
            return new UserQuestionAnswer(List.of(
                    new UserQuestionAnswerItem("format", List.of("CSV"), null)));
        };
        try (HarnessClient client = new HarnessClient(config(runtime, handler))) {
            holder[0] = client;
            client.start();
            client.initialize(tempDir.toString(), "mock", "mock");
            ObjectNode result = client.request("ask", object());
            assertEquals("format", result.get("answer").get("answers").get(0).get("id").asText());
            assertEquals("CSV", result.get("answer").get("answers").get(0)
                    .get("selected").get(0).asText());
            assertFalse(result.get("answer").get("answers").get(0).has("custom"));
            assertTrue(result.get("error").isNull());
        }
    }

    @Test
    void missingCallbackDoesNotAdvertiseQuestionSupport() throws Exception {
        Path runtime = FakeDshPi.install(tempDir.resolve("bin"), "questions");
        try (HarnessClient client = new HarnessClient(config(runtime, null))) {
            client.start();
            client.initialize(tempDir.toString(), "mock", "mock");
            ObjectNode stats = client.request("stats", object());
            assertTrue(stats.get("capabilities").isNull());
        }
    }

    @Test
    void callbackCanDismissQuestionWithoutProviderError() throws Exception {
        Path runtime = FakeDshPi.install(tempDir.resolve("bin"), "questions");
        try (HarnessClient client = new HarnessClient(config(runtime,
                (request, cancelled) -> Map.of("cancelled", true)))) {
            client.start();
            client.initialize(tempDir.toString(), "mock", "mock");
            ObjectNode result = client.request("ask", object());
            assertTrue(result.get("answer").get("cancelled").asBoolean());
            assertTrue(result.get("error").isNull());
        }
    }

    @ParameterizedTest
    @ValueSource(strings = {"cancel", "disconnect", "close"})
    void cancellationStopsCooperativeHostWorkAndSuppressesLateAnswer(String action) throws Exception {
        Path runtime = FakeDshPi.install(tempDir.resolve("bin"), "questions");
        CountDownLatch entered = new CountDownLatch(1);
        CountDownLatch stopped = new CountDownLatch(1);
        AtomicReference<Throwable> callerFailure = new AtomicReference<>();
        UserQuestionHandler handler = (request, cancelled) -> {
            entered.countDown();
            assertTrue(cancelled.await(5, TimeUnit.SECONDS), "callback did not receive cancellation");
            stopped.countDown();
            return Map.of("answers", List.of(Map.of("id", "format", "selected", List.of("late"))));
        };
        try (HarnessClient client = new HarnessClient(config(runtime, handler))) {
            client.start();
            client.initialize(tempDir.toString(), "mock", "mock");
            Thread caller = new Thread(() -> {
                try {
                    client.request("ask", object().put("requestId", "pending"));
                } catch (Throwable error) {
                    callerFailure.set(error);
                }
            });
            caller.start();
            try {
                assertTrue(entered.await(5, TimeUnit.SECONDS));
                List<Thread> workers = client.questionWorkerThreadsForTests();
                if (action.equals("close")) {
                    client.close();
                } else {
                    try {
                        client.request(action, object().put("requestId", "pending"));
                    } catch (TransportClosedException error) {
                        assertEquals("disconnect", action);
                    }
                }
                assertTrue(stopped.await(5, TimeUnit.SECONDS));
                for (Thread worker : workers) {
                    worker.join(5_000);
                    assertFalse(worker.isAlive());
                }
                caller.join(5_000);
                assertFalse(caller.isAlive());
                if (action.equals("cancel")) {
                    assertEquals(0, client.request("stats", object()).get("replies").asInt());
                    assertNull(callerFailure.get());
                } else {
                    assertTrue(callerFailure.get() instanceof TransportClosedException);
                }
            } finally {
                client.close();
                caller.join(5_000);
            }
        }
    }

    @Test
    void callbackFailureIsReturnedToRuntimeAndReaderRemainsUsable() throws Exception {
        Path runtime = FakeDshPi.install(tempDir.resolve("bin"), "questions");
        try (HarnessClient client = new HarnessClient(config(runtime, (request, cancelled) -> {
            throw new IllegalArgumentException("answer service unavailable");
        }))) {
            client.start();
            client.initialize(tempDir.toString(), "mock", "mock");
            ObjectNode result = client.request("ask", object());
            assertEquals(-32603, result.get("error").get("code").asInt());
            assertEquals("answer service unavailable", result.get("error").get("message").asText());
            assertTrue(result.get("answer").isNull());
            assertEquals(1, client.request("stats", object()).get("replies").asInt());
        }
    }

    @Test
    void highLevelConfigInstallsSameNativeCallback() throws Exception {
        Path runtime = FakeDshPi.install(tempDir.resolve("bin"), "questions");
        AgentHarnessConfig config = AgentHarnessConfig.builder()
                .dshBin(runtime.toString())
                .cwd(tempDir)
                .onUserQuestion((request, cancelled) -> Map.of("answers",
                        List.of(Map.of("id", "format", "selected", List.of(),
                                "custom", "JSON"))))
                .build();
        try (AgentHarness harness = new AgentHarness(config)) {
            harness.start();
            ObjectNode result = harness.client().request("ask", object());
            assertEquals("JSON", result.get("answer").get("answers").get(0)
                    .get("custom").asText());
        }
    }

    @Test
    void lateCallbackCannotAnswerOrRemoveNewProcessQuestion() throws Exception {
        Path runtime = FakeDshPi.install(tempDir.resolve("bin"), "questions");
        CountDownLatch oldEntered = new CountDownLatch(1);
        CountDownLatch releaseOld = new CountDownLatch(1);
        CountDownLatch newEntered = new CountDownLatch(1);
        CountDownLatch stopped = new CountDownLatch(1);
        Thread[] oldWorker = new Thread[1];

        UserQuestionHandler oldHandler = (request, cancelled) -> {
            oldEntered.countDown();
            assertTrue(releaseOld.await(5, TimeUnit.SECONDS));
            assertTrue(cancelled.isCancelled());
            return Map.of("answers", List.of(Map.of("id", "format", "selected", List.of("old"))));
        };
        UserQuestionHandler newHandler = (request, cancelled) -> {
            newEntered.countDown();
            assertTrue(cancelled.await(5, TimeUnit.SECONDS));
            stopped.countDown();
            return Map.of("answers", List.of(Map.of("id", "format", "selected", List.of("new"))));
        };
        AtomicReference<UserQuestionHandler> active = new AtomicReference<>(oldHandler);
        UserQuestionHandler dispatch = (request, cancelled) -> active.get().handle(request, cancelled);
        AtomicReference<Throwable> oldFailure = new AtomicReference<>();
        AtomicReference<Throwable> newFailure = new AtomicReference<>();

        try (HarnessClient client = new HarnessClient(config(runtime, dispatch))) {
            client.start();
            client.initialize(tempDir.toString(), "mock", "mock");
            Thread oldCaller = new Thread(() -> {
                try {
                    client.request("ask", object().put("requestId", "reused"));
                } catch (Throwable error) {
                    oldFailure.set(error);
                }
            });
            oldCaller.start();
            try {
                assertTrue(oldEntered.await(5, TimeUnit.SECONDS));
                oldWorker[0] = client.questionWorkerThreadsForTests().get(0);
                client.close();
                oldCaller.join(5_000);
                assertFalse(oldCaller.isAlive());
                assertTrue(oldFailure.get() instanceof TransportClosedException);

                active.set(newHandler);
                client.start();
                client.initialize(tempDir.toString(), "mock", "mock");
                Thread newCaller = new Thread(() -> {
                    try {
                        client.request("ask", object().put("requestId", "reused"));
                    } catch (Throwable error) {
                        newFailure.set(error);
                    }
                });
                newCaller.start();
                try {
                    assertTrue(newEntered.await(5, TimeUnit.SECONDS));
                    releaseOld.countDown();
                    oldWorker[0].join(5_000);
                    assertFalse(oldWorker[0].isAlive());
                    assertEquals(0, client.request("stats", object()).get("replies").asInt());
                    client.request("cancel", object().put("requestId", "reused"));
                    assertTrue(stopped.await(5, TimeUnit.SECONDS));
                    newCaller.join(5_000);
                    assertFalse(newCaller.isAlive());
                    assertNull(newFailure.get());
                } finally {
                    releaseOld.countDown();
                    client.close();
                    newCaller.join(5_000);
                }
            } finally {
                releaseOld.countDown();
                client.close();
                oldCaller.join(5_000);
            }
        }
    }
}
