package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.ObjectNode;

import java.util.List;

/** Runtime question batch; questions retain their options, detail and presentation intent. */
public record UserQuestionRequest(String requestId, String sessionId, List<ObjectNode> questions) {
    public UserQuestionRequest {
        if (requestId == null || requestId.isEmpty()) {
            throw ModelJson.invalid("user-question request requires a non-empty requestId");
        }
        if (sessionId == null) {
            throw ModelJson.invalid("user-question request requires sessionId");
        }
        if (questions == null || questions.isEmpty()) {
            throw ModelJson.invalid("user-question request requires questions");
        }
        questions = List.copyOf(questions);
    }

    public static UserQuestionRequest fromJson(JsonNode node) {
        ObjectNode object = ModelJson.requireObject(node, "user-question/ask");
        String requestId = ModelJson.requiredString(object, "requestId", "user-question/ask");
        if (requestId.isEmpty()) {
            throw ModelJson.invalid("user-question request requires a non-empty requestId");
        }
        return new UserQuestionRequest(
                requestId,
                ModelJson.requiredString(object, "sessionId", "user-question/ask"),
                ModelJson.objectList(object, "questions", "user-question/ask", true));
    }
}
