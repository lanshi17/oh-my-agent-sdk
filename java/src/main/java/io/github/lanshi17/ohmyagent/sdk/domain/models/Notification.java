package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.node.ObjectNode;

import java.util.Objects;

/** One runtime notification with its JSON object payload. */
public record Notification(String method, ObjectNode payload) {
    public Notification {
        Objects.requireNonNull(method, "method");
        Objects.requireNonNull(payload, "payload");
    }
}
