package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;

/** Settled command result and the id pairing its command/run and command/done events. */
public record CommandExecution(String commandId, CommandResult result) {
    public CommandExecution {
        if (commandId == null || commandId.isEmpty()) {
            throw ModelJson.invalid("command execution requires a non-empty commandId");
        }
        if (result == null) {
            throw ModelJson.invalid("command execution requires a result");
        }
    }

    public static CommandExecution fromJson(JsonNode node) {
        ObjectNode object = ModelJson.requireObject(node, "command execution");
        String commandId = ModelJson.requiredString(object, "commandId", "command execution");
        if (commandId.isEmpty()) {
            throw ModelJson.invalid("command execution requires a non-empty commandId");
        }
        if (!object.has("result")) {
            throw ModelJson.invalid("command execution requires a result");
        }
        return new CommandExecution(commandId, CommandResult.fromJson(object.get("result")));
    }

    public ObjectNode toJson() {
        ObjectNode object = JsonNodeFactory.instance.objectNode();
        object.put("commandId", commandId);
        object.set("result", result.toJson());
        return object;
    }
}
