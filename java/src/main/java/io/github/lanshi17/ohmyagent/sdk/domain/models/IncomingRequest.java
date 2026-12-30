package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.ObjectNode;

import java.util.Objects;

/** One runtime-to-client JSON-RPC request. */
public record IncomingRequest(JsonNode id, String method, ObjectNode payload) {
    public IncomingRequest {
        Objects.requireNonNull(id, "id");
        Objects.requireNonNull(method, "method");
        Objects.requireNonNull(payload, "payload");
    }
}
