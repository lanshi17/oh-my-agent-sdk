package io.github.lanshi17.ohmyagent.sdk.service;

import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;
import io.github.lanshi17.ohmyagent.sdk.domain.models.ResumeSessionOptions;
import io.github.lanshi17.ohmyagent.sdk.domain.runs.RunResult;
import io.github.lanshi17.ohmyagent.sdk.runtime.HarnessClient;
import io.github.lanshi17.ohmyagent.sdk.runtime.HarnessConfig;
import io.github.lanshi17.ohmyagent.sdk.runtime.NativeBridge;
import io.github.lanshi17.ohmyagent.sdk.runtime.NativeCallbackContext;
import io.github.lanshi17.ohmyagent.sdk.runtime.SavedRoute;

import java.lang.ref.Cleaner;
import java.nio.file.Path;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.function.Consumer;

/**
 * Reusable synchronous SDK for running dsh-pi agent turns.
 *
 * This Java class is a thin adapter over the native core; startup policy,
 * saved-route selection, Session lifecycle and run projection live in C++.
 */
public final class AgentHarness implements AutoCloseable {
    public static final String DEFAULT_PROVIDER = "deepseek-official";
    public static final String DEFAULT_MODEL = "deepseek-flash";
    private static final ObjectMapper MAPPER = new ObjectMapper();
    private static final JsonNodeFactory JSON = JsonNodeFactory.instance;
    private static final Cleaner CLEANER = Cleaner.create();

    private final AgentHarnessConfig config;
    private final long handle;
    private final Cleaner.Cleanable cleanable;
    private HarnessClient client;
    private boolean initialized;

    public AgentHarness() {
        this(AgentHarnessConfig.defaults());
    }

    public AgentHarness(AgentHarnessConfig config) {
        this.config = Objects.requireNonNull(config, "config");
        Map<String, String> environment = new LinkedHashMap<>(config.env());
        if (config.baseUrl() != null) {
            environment.put("DEEPSEEK_BASE_URL", config.baseUrl());
        }
        if (config.apiKey() != null) {
            environment.put("DEEPSEEK_API_KEY", config.apiKey());
        }
        ObjectNode payload = JSON.objectNode();
        putNullable(payload, "provider", config.provider());
        putNullable(payload, "model", config.model());
        putNullable(payload, "reasoning_effort", config.reasoningEffort());
        if (config.maxTokens() == null) {
            payload.putNull("max_tokens");
        } else {
            payload.put("max_tokens", config.maxTokens().intValue());
        }
        putNullable(payload, "cwd", config.cwd() == null ? null : config.cwd().toString());
        putNullable(payload, "runtime_cwd",
                config.runtimeCwd() == null ? null : config.runtimeCwd().toString());
        putNullable(payload, "dsh_bin", config.dshBin());
        payload.put("profile", config.profile());
        payload.set("patches", MAPPER.valueToTree(config.patches()));
        putNullable(payload, "dsh_home", config.dshHome());
        payload.set("env", MAPPER.valueToTree(environment));
        payload.put("initialize_timeout_seconds", config.initializeTimeoutSeconds());
        if (config.requestTimeoutSeconds() == null) {
            payload.putNull("request_timeout_seconds");
        } else {
            payload.put("request_timeout_seconds", config.requestTimeoutSeconds());
        }
        if (config.shutdownTimeoutSeconds() == null) {
            payload.putNull("shutdown_timeout_seconds");
        } else {
            payload.put("shutdown_timeout_seconds", config.shutdownTimeoutSeconds());
        }
        putNullable(payload, "base_url", config.baseUrl());
        putNullable(payload, "api_key", config.apiKey());
        payload.put("approval_requests", config.approvalRequests());
        payload.putNull("runtime_command");
        payload.putNull("launch_args");
        NativeCallbackContext callbacks = NativeCallbackContext.client(config.onUserQuestion());
        this.handle = NativeBridge.harnessCreate(
                payload.toString(), callbacks, config.onUserQuestion() != null);
        this.cleanable = CLEANER.register(this, new HarnessCleanup(handle));
    }

    public AgentHarnessConfig config() {
        return config;
    }

    public HarnessClient client() {
        if (client == null) {
            long borrowed = NativeBridge.harnessClient(handle);
            Map<String, String> environment = new LinkedHashMap<>(config.env());
            if (config.baseUrl() != null) {
                environment.put("DEEPSEEK_BASE_URL", config.baseUrl());
            }
            if (config.apiKey() != null) {
                environment.put("DEEPSEEK_API_KEY", config.apiKey());
            }
            Path resolvedCwd = resolvePath(config.cwd() == null
                    ? Path.of(System.getProperty("user.dir")) : config.cwd());
            Path resolvedRuntimeCwd = config.runtimeCwd() == null
                    ? resolvedCwd : resolvePath(config.runtimeCwd());
            HarnessConfig mirror = HarnessConfig.builder()
                    .dshBin(config.dshBin())
                    .profile(config.profile())
                    .patches(config.patches())
                    .dshHome(config.dshHome())
                    .cwd(resolvedRuntimeCwd)
                    .env(environment)
                    .initializeTimeoutSeconds(config.initializeTimeoutSeconds())
                    .requestTimeoutSeconds(config.requestTimeoutSeconds())
                    .shutdownTimeoutSeconds(config.shutdownTimeoutSeconds())
                    .onUserQuestion(config.onUserQuestion())
                    .build();
            client = new HarnessClient(borrowed, mirror);
        }
        return client;
    }

    public synchronized void start() {
        if (initialized) {
            return;
        }
        NativeBridge.harnessStart(handle);
        initialized = true;
    }

    @Override
    public synchronized void close() {
        NativeBridge.harnessClose(handle);
        initialized = false;
    }

    public Session startSession() {
        return startSession(null);
    }

    public Session startSession(String sessionId) {
        start();
        long sessionHandle = NativeBridge.harnessStartSession(
                handle, sessionId == null || sessionId.isEmpty() ? null : sessionId);
        return new Session(this, NativeBridge.sessionId(sessionHandle), sessionHandle);
    }

    public Session resumeSession(String sessionId) {
        return resumeSession(sessionId, null);
    }

    public Session resumeSession(String sessionId, ResumeSessionOptions options) {
        start();
        ObjectNode payload = JSON.objectNode();
        if (options != null && options.permissionMode() != null) {
            payload.put("permission_mode", options.permissionMode());
        }
        long sessionHandle = NativeBridge.harnessResumeSession(
                handle, sessionId, payload.toString());
        return new Session(this, NativeBridge.sessionId(sessionHandle), sessionHandle);
    }

    public RunResult run(String input) {
        return run(input, null, null, null);
    }

    public RunResult run(String input, String sessionId) {
        return run(input, sessionId, null, null);
    }

    public RunResult run(String input, String sessionId, Consumer<Notification> onNotification) {
        return run(input, sessionId, onNotification, null);
    }

    public RunResult run(
            String input,
            String sessionId,
            Consumer<Notification> onNotification,
            String timeZone) {
        return startSession(sessionId).run(input, onNotification, timeZone);
    }

    public RunResult run(List<? extends Map<String, ?>> contentBlocks) {
        return run(contentBlocks, null, null, null);
    }

    public RunResult run(List<? extends Map<String, ?>> contentBlocks, String sessionId) {
        return run(contentBlocks, sessionId, null, null);
    }

    public RunResult run(
            List<? extends Map<String, ?>> contentBlocks,
            String sessionId,
            Consumer<Notification> onNotification) {
        return run(contentBlocks, sessionId, onNotification, null);
    }

    public RunResult run(
            List<? extends Map<String, ?>> contentBlocks,
            String sessionId,
            Consumer<Notification> onNotification,
            String timeZone) {
        return startSession(sessionId).run(contentBlocks, onNotification, timeZone);
    }

    private static Path resolvePath(Path value) {
        Path path = value.toAbsolutePath().normalize();
        try {
            return path.toRealPath();
        } catch (java.io.IOException error) {
            return path;
        }
    }

    private static void putNullable(ObjectNode object, String field, String value) {
        if (value == null) {
            object.putNull(field);
        } else {
            object.put(field, value);
        }
    }

    private static final class HarnessCleanup implements Runnable {
        private final long handle;

        HarnessCleanup(long handle) {
            this.handle = handle;
        }

        @Override
        public void run() {
            NativeBridge.harnessDestroyQuietly(handle);
        }
    }
}
