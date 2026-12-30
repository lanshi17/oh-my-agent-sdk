package io.github.lanshi17.ohmyagent.sdk.domain.errors;

/** Raised when a protocol request or local notification wait exceeds its deadline. */
public class HarnessTimeoutException extends HarnessException {
    public HarnessTimeoutException(String message) {
        super(message);
    }

    public HarnessTimeoutException(String message, Throwable cause) {
        super(message, cause);
    }
}
