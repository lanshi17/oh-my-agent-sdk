package io.github.lanshi17.ohmyagent.sdk.domain.runs;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.SdkProtocolException;

import java.util.List;

/** Pure event projection: turn outcomes and final assistant text. */
public final class RunProjection {
    private RunProjection() {
    }

    public static String finalResponse(List<ObjectNode> events) {
        for (int index = events.size() - 1; index >= 0; index--) {
            ObjectNode event = events.get(index);
            if (!isText(event, "type", "assistant/message")) {
                continue;
            }
            JsonNode data = event.get("data");
            if (data == null || !data.isObject()) {
                continue;
            }
            JsonNode message = data.get("message");
            JsonNode contentOwner = message != null && message.isObject() ? message : data;
            JsonNode content = contentOwner.get("content");
            if (content == null || !content.isArray()) {
                continue;
            }
            StringBuilder parts = new StringBuilder();
            for (JsonNode block : content) {
                if (block.isObject() && isText(block, "type", "text")) {
                    parts.append(textValue(block.get("text")));
                }
            }
            return parts.toString();
        }
        return "";
    }

    public static String finishReason(List<ObjectNode> events) {
        for (int index = events.size() - 1; index >= 0; index--) {
            ObjectNode event = events.get(index);
            if (!isText(event, "type", "turn/end")) {
                continue;
            }
            JsonNode data = event.get("data");
            JsonNode reason = data != null && data.isObject() ? data.get("reason") : null;
            JsonNode kind = reason != null && reason.isObject() ? reason.get("kind") : null;
            if (kind == null || !kind.isTextual()) {
                throw new SdkProtocolException("turn/end event requires a string data.reason.kind");
            }
            return kind.asText();
        }
        return null;
    }

    static boolean isText(JsonNode node, String field, String expected) {
        JsonNode value = node.get(field);
        return value != null && value.isTextual() && value.asText().equals(expected);
    }

    static boolean textEquals(JsonNode node, String expected) {
        return node != null && node.isTextual() && node.asText().equals(expected);
    }

    static String textValue(JsonNode node) {
        if (node == null || node.isNull()) {
            return "";
        }
        if (node.isTextual()) {
            return node.asText();
        }
        if (node.isBoolean()) {
            return node.asBoolean() ? "True" : "False";
        }
        if (node.isNumber()) {
            return node.asText();
        }
        return node.toString();
    }
}
