package io.github.lanshi17.ohmyagent.sdk.domain.errors;

/** Raised when the runtime sends data outside the SDK protocol. */
public class SdkProtocolException extends HarnessException {
    public SdkProtocolException(String message) {
        super(message);
    }

    public SdkProtocolException(String message, Throwable cause) {
        super(message, cause);
    }
}
