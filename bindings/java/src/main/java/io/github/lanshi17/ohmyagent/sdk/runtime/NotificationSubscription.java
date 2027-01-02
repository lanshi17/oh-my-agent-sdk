package io.github.lanshi17.ohmyagent.sdk.runtime;

import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessTimeoutException;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;

import java.lang.ref.Cleaner;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.Consumer;

/** One live notification subscription owned by a {@link HarnessClient}. */
public final class NotificationSubscription implements AutoCloseable {
    private static final Cleaner CLEANER = Cleaner.create();

    private final HarnessClient client;
    private final long handle;
    private final NativeCallbackContext context;
    private final AtomicBoolean closed = new AtomicBoolean(false);
    private final Cleaner.Cleanable cleanable;

    NotificationSubscription(HarnessClient client, long handle, NativeCallbackContext context) {
        this.client = client;
        this.handle = handle;
        this.context = context;
        this.cleanable = CLEANER.register(this, new Cleanup(handle));
    }

    @Override
    public void close() {
        if (closed.compareAndSet(false, true)) {
            cleanable.clean();
        }
    }

    public Notification next() {
        try {
            return unwrap(NativeBridge.subscriptionNext(handle, false, 0.0));
        } catch (NativeCallbackError error) {
            if (context != null) {
                throw context.rethrow(error);
            }
            throw error;
        }
    }

    long nativeHandle() {
        return handle;
    }

    public Notification next(double timeoutSeconds) {
        if (timeoutSeconds < 0) {
            throw new IllegalArgumentException("timeout must be non-negative");
        }
        try {
            return unwrap(NativeBridge.subscriptionNext(handle, true, timeoutSeconds));
        } catch (NativeCallbackError error) {
            if (context != null) {
                throw context.rethrow(error);
            }
            throw error;
        }
    }

    public void drain(Consumer<Notification> onNotification) {
        while (true) {
            Notification notification;
            try {
                notification = next(0);
            } catch (HarnessTimeoutException timeout) {
                return;
            }
            onNotification.accept(notification);
        }
    }

    private Notification unwrap(com.fasterxml.jackson.databind.JsonNode value) {
        try {
            return Notification.fromJson(value);
        } catch (RuntimeException error) {
            throw new HarnessException(NativeCallbackContext.messageOf(error), error);
        }
    }

    private static final class Cleanup implements Runnable {
        private final long handle;

        Cleanup(long handle) {
            this.handle = handle;
        }

        @Override
        public void run() {
            NativeBridge.subscriptionDestroyQuietly(handle);
        }
    }
}
