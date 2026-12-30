package io.github.lanshi17.ohmyagent.sdk.domain.runs;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.SdkProtocolException;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;

import java.util.ArrayList;
import java.util.List;
import java.util.function.Consumer;

/** Collect one input's root events and Session-tree notifications from its admission. */
public final class RunActivity {
    public enum Kind {
        PROMPT("prompt"),
        COMMAND("command");

        private final String wireValue;

        Kind(String wireValue) {
            this.wireValue = wireValue;
        }

        public String wireValue() {
            return wireValue;
        }
    }

    private final String sessionId;
    private final Kind receiptKind;
    private final String receiptId;
    private boolean received;
    private boolean commandDone;
    private final List<ObjectNode> events = new ArrayList<>();
    private final List<Notification> notifications = new ArrayList<>();

    public RunActivity(String sessionId, Kind receiptKind, String receiptId) {
        this.sessionId = sessionId;
        this.receiptKind = receiptKind;
        this.receiptId = receiptId;
    }

    public String sessionId() {
        return sessionId;
    }

    public Kind receiptKind() {
        return receiptKind;
    }

    public String receiptId() {
        return receiptId;
    }

    public boolean received() {
        return received;
    }

    public boolean commandDone() {
        return commandDone;
    }

    public List<ObjectNode> events() {
        return events;
    }

    public List<Notification> notifications() {
        return notifications;
    }

    public boolean record(Notification notification, Consumer<Notification> onNotification) {
        if (notification.method().equals("session.query.completed")) {
            return false;
        }
        if (!received) {
            if (receiptKind == Kind.PROMPT) {
                if (!isInboxReceipt(notification, sessionId, receiptId)) {
                    return false;
                }
            } else if (!isCommandEvent(notification, sessionId, receiptId, "command/run")) {
                return false;
            }
            received = true;
        }
        ObjectNode payload = notification.payload();
        ObjectNode event = null;
        if (notification.method().equals("session.event")
                && RunProjection.textEquals(payload.get("sessionId"), sessionId)) {
            JsonNode candidate = payload.get("event");
            if (candidate != null && candidate.isObject()) {
                event = (ObjectNode) candidate;
            }
        }
        if (receiptKind == Kind.COMMAND
                && event != null
                && RunProjection.isText(event, "type", "command/done")) {
            JsonNode data = event.get("data");
            if (data != null && data.isObject()
                    && RunProjection.textEquals(data.get("commandId"), receiptId)) {
                commandDone = true;
            }
        }
        notifications.add(notification);
        if (onNotification != null) {
            onNotification.accept(notification);
        }
        if (event != null) {
            events.add(event);
        }
        return true;
    }

    public RunResult result() {
        return result(null);
    }

    public RunResult result(ObjectNode completed) {
        if (completed != null && !commandDone) {
            throw new SdkProtocolException("Command completion is missing matching lifecycle events");
        }
        String finalResponse = completed != null
                ? completed.get("finalResponse").asText()
                : RunProjection.finalResponse(events);
        String finishReason = completed != null
                ? completed.get("finishReason").asText()
                : RunProjection.finishReason(events);
        return new RunResult(sessionId, finalResponse, finishReason, events, notifications);
    }

    private static boolean isInboxReceipt(Notification notification, String sessionId, String messageId) {
        if (!notification.method().equals("session.event")
                || !RunProjection.textEquals(notification.payload().get("sessionId"), sessionId)) {
            return false;
        }
        JsonNode event = notification.payload().get("event");
        if (event == null || !event.isObject()
                || !RunProjection.isText(event, "type", "agent/inbox/spliced")) {
            return false;
        }
        JsonNode data = event.get("data");
        JsonNode inserted = data != null && data.isObject() ? data.get("inserted") : null;
        if (inserted == null || !inserted.isArray()) {
            return false;
        }
        for (JsonNode message : inserted) {
            if (message.isObject()
                    && RunProjection.textEquals(message.get("id"), messageId)) {
                return true;
            }
        }
        return false;
    }

    private static boolean isCommandEvent(
            Notification notification, String sessionId, String commandId, String eventType) {
        if (!notification.method().equals("session.event")
                || !RunProjection.textEquals(notification.payload().get("sessionId"), sessionId)) {
            return false;
        }
        JsonNode event = notification.payload().get("event");
        if (event == null || !event.isObject()
                || !RunProjection.isText(event, "type", eventType)) {
            return false;
        }
        JsonNode data = event.get("data");
        return data != null && data.isObject()
                && RunProjection.textEquals(data.get("commandId"), commandId);
    }
}
