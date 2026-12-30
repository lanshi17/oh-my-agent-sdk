package io.github.lanshi17.ohmyagent.sdk.domain.runs;

import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;

import java.util.List;
import java.util.Objects;

/** Completed input with result text, outcome, root events and Session-tree notifications. */
public record RunResult(
        String sessionId,
        String finalResponse,
        String finishReason,
        List<ObjectNode> events,
        List<Notification> notifications) {
    public RunResult {
        Objects.requireNonNull(sessionId, "sessionId");
        Objects.requireNonNull(finalResponse, "finalResponse");
        events = List.copyOf(Objects.requireNonNull(events, "events"));
        notifications = List.copyOf(Objects.requireNonNull(notifications, "notifications"));
    }
}
