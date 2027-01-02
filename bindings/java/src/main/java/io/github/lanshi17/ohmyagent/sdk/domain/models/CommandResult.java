package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.ObjectNode;

/** A native command handler's success or error result. */
public sealed interface CommandResult permits CommandSuccessResult, CommandErrorResult {
    String kind();

    String text();

    ObjectNode toJson();

    static CommandResult fromJson(JsonNode node) {
        ObjectNode object = ModelJson.requireObject(node, "command result");
        String kind = ModelJson.requiredString(object, "kind", "command result");
        return switch (kind) {
            case "success" -> CommandSuccessResult.fromJson(object);
            case "error" -> CommandErrorResult.fromJson(object);
            default -> throw ModelJson.invalid("command result requires kind success or error");
        };
    }
}
