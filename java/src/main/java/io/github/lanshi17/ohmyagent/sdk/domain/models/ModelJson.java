package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.ValidationException;

import java.util.ArrayList;
import java.util.List;

final class ModelJson {
    static final long MAX_SAFE_INTEGER = 9007199254740991L;

    private ModelJson() {
    }

    static ValidationException invalid(String message) {
        return new ValidationException(message);
    }

    static ObjectNode requireObject(JsonNode node, String context) {
        if (node == null || !node.isObject()) {
            throw invalid(context + " requires a JSON object");
        }
        return (ObjectNode) node;
    }

    static String requiredString(ObjectNode object, String field, String context) {
        if (!object.has(field)) {
            throw invalid(context + " requires " + field);
        }
        JsonNode value = object.get(field);
        if (!value.isTextual()) {
            throw invalid(context + " requires a string " + field);
        }
        return value.asText();
    }

    static String optionalString(ObjectNode object, String field, String context) {
        if (!object.has(field) || object.get(field).isNull()) {
            return null;
        }
        JsonNode value = object.get(field);
        if (!value.isTextual()) {
            throw invalid(context + " requires a string " + field);
        }
        return value.asText();
    }

    static String optionalStringOmittingNull(ObjectNode object, String field, String context) {
        if (!object.has(field)) {
            return null;
        }
        JsonNode value = object.get(field);
        if (value.isNull()) {
            throw invalid("optional command result fields must be omitted instead of null");
        }
        if (!value.isTextual()) {
            throw invalid(context + " requires a string " + field);
        }
        return value.asText();
    }

    static Long optionalStrictInt(ObjectNode object, String field, String context, boolean rejectNull) {
        if (!object.has(field)) {
            return null;
        }
        JsonNode value = object.get(field);
        if (value.isNull()) {
            if (rejectNull) {
                throw invalid("optional command result fields must be omitted instead of null");
            }
            return null;
        }
        if (!value.isIntegralNumber() || !value.canConvertToLong()) {
            throw invalid(context + " requires an integer " + field);
        }
        long parsed = value.longValue();
        if (parsed < 0 || parsed > MAX_SAFE_INTEGER) {
            throw invalid(context + " " + field + " is out of range");
        }
        return parsed;
    }

    static List<ObjectNode> objectList(ObjectNode object, String field, String context, boolean nonEmpty) {
        if (!object.has(field)) {
            throw invalid(context + " requires " + field);
        }
        JsonNode value = object.get(field);
        if (!value.isArray()) {
            throw invalid(context + " requires an array " + field);
        }
        if (nonEmpty && value.isEmpty()) {
            throw invalid(context + " requires at least one " + field + " entry");
        }
        List<ObjectNode> items = new ArrayList<>();
        for (JsonNode item : value) {
            if (!item.isObject()) {
                throw invalid(context + " " + field + " entries must be objects");
            }
            items.add((ObjectNode) item.deepCopy());
        }
        return items;
    }

    static List<String> stringList(ObjectNode object, String field, String context) {
        if (!object.has(field)) {
            throw invalid(context + " requires " + field);
        }
        JsonNode value = object.get(field);
        if (!value.isArray()) {
            throw invalid(context + " requires an array " + field);
        }
        List<String> items = new ArrayList<>();
        for (JsonNode item : value) {
            if (!item.isTextual()) {
                throw invalid(context + " " + field + " entries must be strings");
            }
            items.add(item.asText());
        }
        return List.copyOf(items);
    }
}
