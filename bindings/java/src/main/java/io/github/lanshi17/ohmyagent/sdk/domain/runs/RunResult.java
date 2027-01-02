package io.github.lanshi17.ohmyagent.sdk.domain.runs;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;

import java.util.ArrayList;
import java.util.List;
import java.util.Objects;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.ValidationException;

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

    public static RunResult fromJson(JsonNode value) {
        if (value == null || !value.isObject()) {
            throw new ValidationException("run result requires a JSON object");
        }
        ObjectNode object = (ObjectNode) value;
        JsonNode sessionNode = object.get("session_id");
        JsonNode responseNode = object.get("final_response");
        if (sessionNode == null || !sessionNode.isTextual()) {
            throw new ValidationException("run result requires a string session_id");
        }
        if (responseNode == null || !responseNode.isTextual()) {
            throw new ValidationException("run result requires a string final_response");
        }
        String sessionId = sessionNode.asText();
        String finalResponse = responseNode.asText();
        JsonNode finishNode = object.get("finish_reason");
        String finishReason = finishNode == null || finishNode.isNull()
                ? null : finishNode.asText();
        List<ObjectNode> events = new ArrayList<>();
        JsonNode eventsNode = object.get("events");
        if (eventsNode != null && eventsNode.isArray()) {
            for (JsonNode event : eventsNode) {
                if (event.isObject()) {
                    events.add((ObjectNode) event.deepCopy());
                }
            }
        }
        List<Notification> notifications = new ArrayList<>();
        JsonNode notificationsNode = object.get("notifications");
        if (notificationsNode != null && notificationsNode.isArray()) {
            for (JsonNode notification : notificationsNode) {
                notifications.add(Notification.fromJson(notification));
            }
        }
        return new RunResult(sessionId, finalResponse, finishReason, events, notifications);
    }
}
