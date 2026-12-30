package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.ObjectNode;

/** Runtime identity reported during initialization. */
public record ServerInfo(String name, String version) {
    static ServerInfo fromJson(JsonNode node) {
        ObjectNode object = ModelJson.requireObject(node, "initialize serverInfo");
        return new ServerInfo(
                ModelJson.optionalString(object, "name", "serverInfo"),
                ModelJson.optionalString(object, "version", "serverInfo"));
    }
}
