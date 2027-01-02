package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.ObjectNode;

/** Decoded initialize response. */
public record InitializeResponse(ServerInfo serverInfo) {
    public static InitializeResponse fromJson(JsonNode node) {
        ObjectNode object = ModelJson.requireObject(node, "initialize response");
        if (!object.has("serverInfo") || object.get("serverInfo").isNull()) {
            return new InitializeResponse(null);
        }
        return new InitializeResponse(ServerInfo.fromJson(object.get("serverInfo")));
    }
}
