package io.github.lanshi17.ohmyagent.sdk.service;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessTimeoutException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.SdkProtocolException;
import io.github.lanshi17.ohmyagent.sdk.domain.models.CommandExecution;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;
import io.github.lanshi17.ohmyagent.sdk.domain.runs.RunActivity;
import io.github.lanshi17.ohmyagent.sdk.domain.runs.RunResult;
import io.github.lanshi17.ohmyagent.sdk.runtime.NotificationSubscription;
import io.github.lanshi17.ohmyagent.sdk.runtime.QueryResponse;

import java.util.List;
import java.util.Map;
import java.util.function.Consumer;

/** One Session handle bound to an AgentHarness. */
public final class Session {
    private final AgentHarness harness;
    private final String id;

    Session(AgentHarness harness, String sessionId) {
        this.harness = harness;
        this.id = sessionId;
    }

    public AgentHarness harness() {
        return harness;
    }

    public String id() {
        return id;
    }

    /** Read the effective directory, recovering a missing directory to the Session origin. */
    public String getWorkingDirectory() {
        harness.start();
        return harness.client().getWorkingDirectory(id);
    }

    /** Change the effective directory while existing processes retain their own directories. */
    public String setWorkingDirectory(String path) {
        harness.start();
        return harness.client().setWorkingDirectory(id, path);
    }

    public RunResult run(String input) {
        return run(input, null, null);
    }

    public RunResult run(String input, Consumer<Notification> onNotification) {
        return run(input, onNotification, null);
    }

    public RunResult run(
            String input,
            Consumer<Notification> onNotification,
            String timeZone) {
        return runBlocks(
                List.of(Map.of("type", "text", "text", input)),
                onNotification, timeZone);
    }

    public RunResult run(List<? extends Map<String, ?>> contentBlocks) {
        return run(contentBlocks, null, null);
    }

    public RunResult run(
            List<? extends Map<String, ?>> contentBlocks,
            Consumer<Notification> onNotification) {
        return run(contentBlocks, onNotification, null);
    }

    public RunResult run(
            List<? extends Map<String, ?>> contentBlocks,
            Consumer<Notification> onNotification,
            String timeZone) {
        return runBlocks(contentBlocks, onNotification, timeZone);
    }

    private RunResult runBlocks(
            List<? extends Map<String, ?>> contentBlocks,
            Consumer<Notification> onNotification,
            String timeZone) {
        harness.start();
        try (NotificationSubscription subscription =
                     harness.client().subscribeSessionNotifications(id)) {
            QueryResponse response = harness.client().sessionQuery(
                    id, contentBlocks, timeZone);
            if (response instanceof QueryResponse.Command command) {
                CommandExecution execution = command.execution();
                RunActivity activity = new RunActivity(
                        id, RunActivity.Kind.COMMAND, execution.commandId());
                while (true) {
                    Notification notification = subscription.next();
                    ObjectNode payload = notification.payload();
                    if (notification.method().equals("session.query.completed")
                            && payload.get("sessionId") != null
                            && payload.get("sessionId").isTextual()
                            && payload.get("sessionId").asText().equals(id)) {
                        JsonNode commandId = payload.get("commandId");
                        if (commandId == null || !commandId.isTextual()
                                || commandId.asText().isEmpty()) {
                            throw new SdkProtocolException(
                                    "Invalid session.query.completed command identity");
                        }
                        if (!commandId.asText().equals(execution.commandId())) {
                            continue;
                        }
                        JsonNode finalResponse = payload.get("finalResponse");
                        JsonNode finishReason = payload.get("finishReason");
                        if (finalResponse == null || !finalResponse.isTextual()
                                || finishReason == null || !finishReason.isTextual()
                                || finishReason.asText().isEmpty()) {
                            throw new SdkProtocolException(
                                    "Invalid session.query.completed result");
                        }
                        while (!activity.commandDone()) {
                            Notification queued;
                            try {
                                queued = subscription.next(0);
                            } catch (HarnessTimeoutException timeout) {
                                break;
                            }
                            activity.record(queued, onNotification);
                        }
                        return activity.result(payload);
                    }
                    activity.record(notification, onNotification);
                }
            }
            RunActivity activity = new RunActivity(
                    id, RunActivity.Kind.PROMPT,
                    ((QueryResponse.Prompt) response).messageId());
            while (true) {
                Notification notification = subscription.next();
                if (!activity.record(notification, onNotification)) {
                    continue;
                }
                if (notification.method().equals("session.status")) {
                    ObjectNode payload = notification.payload();
                    JsonNode session = payload.get("sessionId");
                    JsonNode status = payload.get("status");
                    if (session != null && session.isTextual()
                            && session.asText().equals(id)
                            && status != null && status.isTextual()
                            && status.asText().equals("idle")) {
                        break;
                    }
                }
            }
            return activity.result();
        }
    }
}
