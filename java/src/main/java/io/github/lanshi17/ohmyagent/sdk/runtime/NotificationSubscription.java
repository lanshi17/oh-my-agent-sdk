package io.github.lanshi17.ohmyagent.sdk.runtime;

import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessTimeoutException;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;

import java.util.concurrent.BlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.function.Consumer;

/** One live notification subscription owned by a {@link HarnessClient}. */
public final class NotificationSubscription implements AutoCloseable {
    private final HarnessClient client;
    private final String subscriptionId;
    private final BlockingQueue<Object> notifications;
    private final AtomicBoolean closed = new AtomicBoolean(false);

    NotificationSubscription(HarnessClient client, String subscriptionId, BlockingQueue<Object> notifications) {
        this.client = client;
        this.subscriptionId = subscriptionId;
        this.notifications = notifications;
    }

    @Override
    public void close() {
        if (closed.compareAndSet(false, true)) {
            client.unsubscribeNotifications(subscriptionId);
        }
    }

    public Notification next() {
        try {
            return unwrap(notifications.take());
        } catch (InterruptedException error) {
            Thread.currentThread().interrupt();
            throw new HarnessException("interrupted while waiting for an SDK notification", error);
        }
    }

    public Notification next(double timeoutSeconds) {
        if (timeoutSeconds < 0) {
            throw new IllegalArgumentException("timeout must be non-negative");
        }
        try {
            long nanos = Math.max(0L, (long) Math.ceil(timeoutSeconds * 1_000_000_000.0));
            Object item = notifications.poll(nanos, TimeUnit.NANOSECONDS);
            if (item == null) {
                throw new HarnessTimeoutException("timed out waiting for an SDK notification");
            }
            return unwrap(item);
        } catch (InterruptedException error) {
            Thread.currentThread().interrupt();
            throw new HarnessException("interrupted while waiting for an SDK notification", error);
        }
    }

    public void drain(Consumer<Notification> onNotification) {
        while (true) {
            Object item = notifications.poll();
            if (item == null) {
                return;
            }
            onNotification.accept(unwrap(item));
        }
    }

    void offer(Object item) {
        notifications.offer(item);
    }

    static Notification unwrap(Object item) {
        if (item instanceof Notification notification) {
            return notification;
        }
        Throwable error = (Throwable) item;
        if (error instanceof RuntimeException runtimeException) {
            throw runtimeException;
        }
        if (error instanceof Error err) {
            throw err;
        }
        throw new HarnessException(error.getMessage(), error);
    }
}
