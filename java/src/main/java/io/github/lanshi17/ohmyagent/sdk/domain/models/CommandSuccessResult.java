package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;

/** Successful handler result, optionally linked to a Session event. */
public record CommandSuccessResult(String text, Long sourceEventSeq) implements CommandResult {
    public CommandSuccessResult {
        if (sourceEventSeq != null
                && (sourceEventSeq < 0 || sourceEventSeq > ModelJson.MAX_SAFE_INTEGER)) {
            throw ModelJson.invalid("command sourceEventSeq is out of range");
        }
    }

    static CommandSuccessResult fromJson(ObjectNode object) {
        return new CommandSuccessResult(
                ModelJson.optionalStringOmittingNull(object, "text", "command result"),
                ModelJson.optionalStrictInt(object, "sourceEventSeq", "command result", true));
    }

    @Override
    public String kind() {
        return "success";
    }

    @Override
    public ObjectNode toJson() {
        ObjectNode object = JsonNodeFactory.instance.objectNode();
        object.put("kind", kind());
        if (text != null) {
            object.put("text", text);
        }
        if (sourceEventSeq != null) {
            object.put("sourceEventSeq", sourceEventSeq);
        }
        return object;
    }
}
