package io.github.lanshi17.ohmyagent.sdk.runtime;

/** Test-only access to client bookkeeping across package boundaries. */
public final class RuntimeProbe {
    private RuntimeProbe() {
    }

    public static int pendingResponses(HarnessClient client) {
        return client.pendingResponseCount();
    }

    public static int activeSubscribers(HarnessClient client) {
        return client.activeSubscriberCount();
    }

    public static int globalNotifications(HarnessClient client) {
        return client.pendingGlobalNotificationCount();
    }

    public static long processId(HarnessClient client) {
        return client.processIdForTests();
    }

    public static boolean isRunning(HarnessClient client) {
        return client.isRunningForTests();
    }
}
