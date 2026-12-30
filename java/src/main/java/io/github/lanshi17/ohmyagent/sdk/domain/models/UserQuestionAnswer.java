package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;

import java.util.ArrayList;
import java.util.List;

/** One answer per original question; an empty batch is not an implicit approval. */
public record UserQuestionAnswer(List<UserQuestionAnswerItem> answers) {
    public UserQuestionAnswer {
        if (answers == null) {
            throw ModelJson.invalid("user-question answer requires answers");
        }
        answers = List.copyOf(answers);
    }

    public static UserQuestionAnswer fromJson(JsonNode node) {
        ObjectNode object = ModelJson.requireObject(node, "user-question answer");
        if (!object.has("answers") || !object.get("answers").isArray()) {
            throw ModelJson.invalid("user-question answer requires answers");
        }
        List<UserQuestionAnswerItem> items = new ArrayList<>();
        for (JsonNode item : object.get("answers")) {
            items.add(UserQuestionAnswerItem.fromJson(item));
        }
        return new UserQuestionAnswer(items);
    }

    public ObjectNode toJson() {
        ObjectNode object = JsonNodeFactory.instance.objectNode();
        var answersNode = object.putArray("answers");
        for (UserQuestionAnswerItem item : answers) {
            answersNode.add(item.toJson());
        }
        return object;
    }
}
