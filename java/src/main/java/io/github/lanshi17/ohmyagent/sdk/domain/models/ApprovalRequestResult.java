package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;

import java.util.Set;

/** One-operation decision; allowed-once is the only grant. */
public record ApprovalRequestResult(String outcome) {
    private static final Set<String> OUTCOMES = Set.of("allowed-once", "rejected", "cancelled");

    public ApprovalRequestResult {
        if (outcome == null || !OUTCOMES.contains(outcome)) {
            throw ModelJson.invalid("approval outcome must be allowed-once, rejected or cancelled");
        }
    }

    public static ApprovalRequestResult fromJson(JsonNode node) {
        ObjectNode object = ModelJson.requireObject(node, "approval result");
        return new ApprovalRequestResult(
                ModelJson.requiredString(object, "outcome", "approval result"));
    }

    public ObjectNode toJson() {
        ObjectNode object = JsonNodeFactory.instance.objectNode();
        object.put("outcome", outcome);
        return object;
    }
}
