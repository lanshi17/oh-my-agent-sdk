package io.github.lanshi17.ohmyagent.sdk.domain.errors;

import com.fasterxml.jackson.databind.JsonNode;

/** Raised when the runtime returns a JSON-RPC error response. */
public class JsonRpcException extends HarnessException {
    private final Integer code;
    private final JsonNode data;

    public JsonRpcException(Integer code, String message, JsonNode data) {
        super(message);
        this.code = code;
        this.data = data;
    }

    public JsonRpcException(Integer code, String message, JsonNode data, Throwable cause) {
        super(message, cause);
        this.code = code;
        this.data = data;
    }

    public Integer code() {
        return code;
    }

    public JsonNode data() {
        return data;
    }
}
