package io.github.lanshi17.ohmyagent.sdk.domain.errors;

/** Raised when the runtime subprocess exits or closes stdout. */
public class TransportClosedException extends HarnessException {
    public TransportClosedException(String message) {
        super(message);
    }

    public TransportClosedException(String message, Throwable cause) {
        super(message, cause);
    }
}
