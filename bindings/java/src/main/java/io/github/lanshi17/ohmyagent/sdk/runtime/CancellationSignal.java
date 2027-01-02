package io.github.lanshi17.ohmyagent.sdk.runtime;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

/** Cooperative cancellation observed by a user-question handler running off the reader thread. */
public final class CancellationSignal {
    private final long nativeHandle;
    private final AtomicBoolean cancelled = new AtomicBoolean(false);
    private final CountDownLatch latch = new CountDownLatch(1);

    public CancellationSignal() {
        this.nativeHandle = 0;
    }

    CancellationSignal(long nativeHandle) {
        this.nativeHandle = nativeHandle;
    }

    public boolean isCancelled() {
        if (nativeHandle != 0) {
            return NativeBridge.cancellationIsSet(nativeHandle);
        }
        return cancelled.get();
    }

    public void cancel() {
        if (nativeHandle != 0) {
            NativeBridge.cancellationSet(nativeHandle);
            return;
        }
        if (cancelled.compareAndSet(false, true)) {
            latch.countDown();
        }
    }

    public boolean await(long timeout, TimeUnit unit) throws InterruptedException {
        if (nativeHandle != 0) {
            return NativeBridge.cancellationWait(
                    nativeHandle, Math.max(0.0, unit.toNanos(timeout) / 1_000_000_000.0));
        }
        return latch.await(timeout, unit);
    }
}
