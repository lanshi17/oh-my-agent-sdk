package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;

/** A command handler's reported failure. */
public record CommandErrorResult(String text) implements CommandResult {
    public CommandErrorResult {
        if (text == null || text.strip().isEmpty()) {
            throw ModelJson.invalid("command error text must not be blank");
        }
    }

    static CommandErrorResult fromJson(ObjectNode object) {
        return new CommandErrorResult(ModelJson.requiredString(object, "text", "command error result"));
    }

    @Override
    public String kind() {
        return "error";
    }

    @Override
    public ObjectNode toJson() {
        ObjectNode object = JsonNodeFactory.instance.objectNode();
        object.put("kind", kind());
        object.put("text", text);
        return object;
    }
}
