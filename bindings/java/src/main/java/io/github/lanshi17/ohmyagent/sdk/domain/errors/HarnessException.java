package io.github.lanshi17.ohmyagent.sdk.domain.errors;

/** Base runtime exception for SDK and runtime failures. */
public class HarnessException extends RuntimeException {
    public HarnessException(String message) {
        super(message);
    }

    public HarnessException(String message, Throwable cause) {
        super(message, cause);
    }
}
