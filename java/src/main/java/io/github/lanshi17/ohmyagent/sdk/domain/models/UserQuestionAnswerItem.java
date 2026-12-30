package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;

import java.util.List;

/** Answer to one original question id, using selected labels or custom text. */
public record UserQuestionAnswerItem(String id, List<String> selected, String custom) {
    public UserQuestionAnswerItem {
        if (id == null) {
            throw ModelJson.invalid("answer item requires an id");
        }
        if (selected == null) {
            throw ModelJson.invalid("answer item requires selected labels");
        }
        selected = List.copyOf(selected);
    }

    static UserQuestionAnswerItem fromJson(JsonNode node) {
        ObjectNode object = ModelJson.requireObject(node, "answer item");
        return new UserQuestionAnswerItem(
                ModelJson.requiredString(object, "id", "answer item"),
                ModelJson.stringList(object, "selected", "answer item"),
                ModelJson.optionalString(object, "custom", "answer item"));
    }

    ObjectNode toJson() {
        ObjectNode object = JsonNodeFactory.instance.objectNode();
        object.put("id", id);
        var selectedNode = object.putArray("selected");
        selected.forEach(selectedNode::add);
        if (custom != null) {
            object.put("custom", custom);
        }
        return object;
    }
}
