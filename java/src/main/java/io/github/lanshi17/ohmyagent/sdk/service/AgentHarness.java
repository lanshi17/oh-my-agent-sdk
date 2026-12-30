package io.github.lanshi17.ohmyagent.sdk.service;

import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;
import io.github.lanshi17.ohmyagent.sdk.domain.models.ResumeSessionOptions;
import io.github.lanshi17.ohmyagent.sdk.domain.runs.RunResult;
import io.github.lanshi17.ohmyagent.sdk.runtime.HarnessClient;
import io.github.lanshi17.ohmyagent.sdk.runtime.HarnessConfig;
import io.github.lanshi17.ohmyagent.sdk.runtime.SavedRoute;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayDeque;
import java.util.Deque;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.UUID;
import java.util.function.Consumer;

/**
 * Reusable synchronous SDK for running dsh-pi agent turns.
 *
 * The runtime subprocess starts lazily and remains owned by this instance
 * across calls to {@link #run}. The orchestrator owns startup policy, saved
 * route selection and Session lifecycle; transport stays in HarnessClient.
 */
public final class AgentHarness implements AutoCloseable {
    public static final String DEFAULT_PROVIDER = "deepseek-official";
    public static final String DEFAULT_MODEL = "deepseek-flash";

    private final AgentHarnessConfig config;
    private final String cwd;
    private final HarnessClient client;
    private boolean initialized;

    public AgentHarness() {
        this(AgentHarnessConfig.defaults());
    }

    public AgentHarness(AgentHarnessConfig config) {
        this.config = Objects.requireNonNull(config, "config");
        Path resolvedCwd = resolvePath(config.cwd() == null
                ? Path.of(System.getProperty("user.dir"))
                : config.cwd());
        Path resolvedRuntimeCwd = config.runtimeCwd() == null
                ? resolvedCwd : resolvePath(config.runtimeCwd());
        Map<String, String> env = new LinkedHashMap<>(config.env());
        if (config.baseUrl() != null) {
            env.put("DEEPSEEK_BASE_URL", config.baseUrl());
        }
        if (config.apiKey() != null) {
            env.put("DEEPSEEK_API_KEY", config.apiKey());
        }
        this.cwd = resolvedCwd.toString();
        HarnessConfig clientConfig = HarnessConfig.builder()
                .dshBin(config.dshBin())
                .profile(config.profile())
                .patches(config.patches())
                .dshHome(config.dshHome())
                .cwd(resolvedRuntimeCwd)
                .env(env)
                .initializeTimeoutSeconds(config.initializeTimeoutSeconds())
                .requestTimeoutSeconds(config.requestTimeoutSeconds())
                .shutdownTimeoutSeconds(config.shutdownTimeoutSeconds())
                .onUserQuestion(config.onUserQuestion())
                .build();
        this.client = new HarnessClient(clientConfig);
    }

    public AgentHarnessConfig config() {
        return config;
    }

    public HarnessClient client() {
        return client;
    }

    public synchronized void start() {
        if (initialized) {
            return;
        }
        String provider = config.provider();
        String model = config.model();
        SavedRoute saved = null;
        if (provider == null || model == null) {
            saved = client.savedRoute().orElse(null);
        }
        if (provider == null) {
            provider = saved == null ? DEFAULT_PROVIDER : saved.provider();
        }
        if (model == null) {
            model = saved != null && saved.provider().equals(provider)
                    ? saved.model() : DEFAULT_MODEL;
        }
        if (provider.strip().isEmpty()) {
            throw new IllegalArgumentException(
                    "AgentHarness config requires a non-empty provider");
        }
        if (model.strip().isEmpty()) {
            throw new IllegalArgumentException(
                    "AgentHarness config requires a non-empty model");
        }
        client.start();
        client.initialize(
                cwd, provider, model,
                config.reasoningEffort(), config.maxTokens(), config.approvalRequests());
        initialized = true;
    }

    @Override
    public void close() {
        client.close();
        initialized = false;
    }

    public Session startSession() {
        return startSession(null);
    }

    public Session startSession(String sessionId) {
        start();
        String id = sessionId == null || sessionId.isEmpty()
                ? "session-" + UUID.randomUUID().toString().replace("-", "")
                : sessionId;
        return new Session(this, id);
    }

    public Session resumeSession(String sessionId) {
        return resumeSession(sessionId, null);
    }

    public Session resumeSession(String sessionId, ResumeSessionOptions options) {
        start();
        client.resumeSession(sessionId, options);
        return new Session(this, sessionId);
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
        } catch (IOException error) {
            Path existing = path;
            Deque<Path> missing = new ArrayDeque<>();
            while (existing != null && !Files.exists(existing)) {
                Path name = existing.getFileName();
                if (name != null) {
                    missing.addFirst(name);
                }
                existing = existing.getParent();
            }
            if (existing != null) {
                try {
                    Path resolved = existing.toRealPath();
                    for (Path segment : missing) {
                        resolved = resolved.resolve(segment);
                    }
                    return resolved.normalize();
                } catch (IOException ignored) {
                }
            }
            return path;
        }
    }
}
