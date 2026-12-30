package io.github.lanshi17.ohmyagent.sdk.domain.errors;

/** Raised when decoded wire data violates the domain model contract. */
public class ValidationException extends HarnessException {
    public ValidationException(String message) {
        super(message);
    }

    public ValidationException(String message, Throwable cause) {
        super(message, cause);
    }
}
