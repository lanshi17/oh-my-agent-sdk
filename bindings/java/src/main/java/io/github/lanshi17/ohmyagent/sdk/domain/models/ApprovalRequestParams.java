package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.ObjectNode;

/** Server-to-client approval/request payload after explicit handshake opt-in. */
public record ApprovalRequestParams(String sessionId, String toolName, String callId, String reason) {
    public static ApprovalRequestParams fromJson(JsonNode node) {
        ObjectNode object = ModelJson.requireObject(node, "approval/request");
        return new ApprovalRequestParams(
                ModelJson.requiredString(object, "sessionId", "approval/request"),
                ModelJson.requiredString(object, "toolName", "approval/request"),
                ModelJson.optionalString(object, "callId", "approval/request"),
                ModelJson.optionalString(object, "reason", "approval/request"));
    }
}
