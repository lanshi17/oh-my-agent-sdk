package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;

import java.util.Objects;

/** One runtime-to-client JSON-RPC request. */
public record IncomingRequest(JsonNode id, String method, ObjectNode payload) {
    public IncomingRequest {
        Objects.requireNonNull(id, "id");
        Objects.requireNonNull(method, "method");
        Objects.requireNonNull(payload, "payload");
    }

    public static IncomingRequest fromJson(JsonNode node) {
        ObjectNode object = ModelJson.requireObject(node, "incoming request");
        JsonNode id = object.get("id");
        if (id == null || id.isNull()) {
            throw ModelJson.invalid("incoming request requires id");
        }
        String method = ModelJson.requiredString(object, "method", "incoming request");
        JsonNode payload = object.get("payload");
        ObjectNode payloadObject = payload != null && payload.isObject()
                ? (ObjectNode) payload.deepCopy() : JsonNodeFactory.instance.objectNode();
        return new IncomingRequest(id.deepCopy(), method, payloadObject);
    }
}
