package io.github.lanshi17.ohmyagent.sdk.service;

import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;
import io.github.lanshi17.ohmyagent.sdk.domain.runs.RunResult;
import io.github.lanshi17.ohmyagent.sdk.runtime.NativeBridge;
import io.github.lanshi17.ohmyagent.sdk.runtime.NativeCallbackContext;
import io.github.lanshi17.ohmyagent.sdk.runtime.NativeCallbackError;

import java.lang.ref.Cleaner;
import java.util.List;
import java.util.Map;
import java.util.function.Consumer;

/** One Session handle bound to an AgentHarness. */
public final class Session {
    private static final ObjectMapper MAPPER = new ObjectMapper();
    private static final JsonNodeFactory JSON = JsonNodeFactory.instance;
    private static final Cleaner CLEANER = Cleaner.create();

    private final AgentHarness harness;
    private final long handle;
    private final String id;
    private final Cleaner.Cleanable cleanable;

    Session(AgentHarness harness, String sessionId, long handle) {
        this.harness = harness;
        this.id = sessionId;
        this.handle = handle;
        this.cleanable = CLEANER.register(this, new SessionCleanup(handle));
    }

    public AgentHarness harness() {
        return harness;
    }

    public String id() {
        return id;
    }

    public String getWorkingDirectory() {
        harness.start();
        return NativeBridge.sessionGetWorkingDirectory(handle);
    }

    public String setWorkingDirectory(String path) {
        harness.start();
        return NativeBridge.sessionSetWorkingDirectory(handle, path);
    }

    public RunResult run(String input) {
        return run(input, null, null);
    }

    public RunResult run(String input, Consumer<Notification> onNotification) {
        return run(input, onNotification, null);
    }

    public RunResult run(
            String input,
            Consumer<Notification> onNotification,
            String timeZone) {
        return runBlocks(
                List.of(Map.of("type", "text", "text", input)),
                onNotification, timeZone);
    }

    public RunResult run(List<? extends Map<String, ?>> contentBlocks) {
        return run(contentBlocks, null, null);
    }

    public RunResult run(
            List<? extends Map<String, ?>> contentBlocks,
            Consumer<Notification> onNotification) {
        return run(contentBlocks, onNotification, null);
    }

    public RunResult run(
            List<? extends Map<String, ?>> contentBlocks,
            Consumer<Notification> onNotification,
            String timeZone) {
        return runBlocks(contentBlocks, onNotification, timeZone);
    }

    private RunResult runBlocks(
            List<? extends Map<String, ?>> contentBlocks,
            Consumer<Notification> onNotification,
            String timeZone) {
        harness.start();
        ObjectNode request = JSON.objectNode();
        request.set("content_blocks", MAPPER.valueToTree(contentBlocks));
        if (timeZone != null) {
            request.put("time_zone", timeZone);
        }
        NativeCallbackContext observer = onNotification == null ? null
                : NativeCallbackContext.observer(onNotification, null);
        try {
            return RunResult.fromJson(NativeBridge.sessionRun(handle, request.toString(), observer));
        } catch (NativeCallbackError error) {
            if (observer != null) {
                throw observer.rethrow(error);
            }
            throw error;
        }
    }

    private static final class SessionCleanup implements Runnable {
        private final long handle;

        SessionCleanup(long handle) {
            this.handle = handle;
        }

        @Override
        public void run() {
            NativeBridge.sessionDestroyQuietly(handle);
        }
    }
}
