package io.github.lanshi17.ohmyagent.sdk.runtime;

/** Marker for callback failures that carry the original host throwable in NativeCallbackContext. */
public final class NativeCallbackError extends RuntimeException {
    NativeCallbackError(String message) {
        super(message);
    }
}
