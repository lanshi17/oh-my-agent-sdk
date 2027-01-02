package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;

import java.util.Objects;

/** One runtime notification with its JSON object payload. */
public record Notification(String method, ObjectNode payload) {
    public Notification {
        Objects.requireNonNull(method, "method");
        Objects.requireNonNull(payload, "payload");
    }

    public static Notification fromJson(JsonNode node) {
        ObjectNode object = ModelJson.requireObject(node, "notification");
        String method = ModelJson.requiredString(object, "method", "notification");
        JsonNode payload = object.get("payload");
        ObjectNode payloadObject = payload != null && payload.isObject()
                ? (ObjectNode) payload.deepCopy() : JsonNodeFactory.instance.objectNode();
        return new Notification(method, payloadObject);
    }
}
