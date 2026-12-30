package io.github.lanshi17.ohmyagent.sdk.runtime;

import com.fasterxml.jackson.core.JsonProcessingException;
import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.NullNode;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessTimeoutException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.JsonRpcException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.SdkProtocolException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.TransportClosedException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.ValidationException;
import io.github.lanshi17.ohmyagent.sdk.domain.models.CommandExecution;
import io.github.lanshi17.ohmyagent.sdk.domain.models.IncomingRequest;
import io.github.lanshi17.ohmyagent.sdk.domain.models.InitializeResponse;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;
import io.github.lanshi17.ohmyagent.sdk.domain.models.ResumeSessionOptions;
import io.github.lanshi17.ohmyagent.sdk.domain.models.UserQuestionAnswer;
import io.github.lanshi17.ohmyagent.sdk.domain.models.UserQuestionRequest;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.Optional;
import java.util.Set;
import java.util.UUID;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import java.util.concurrent.atomic.AtomicReference;
import java.util.function.Consumer;
import java.util.logging.Logger;

/**
 * Synchronous JSON-RPC client for the SDK runtime over newline-delimited stdio.
 *
 * This is the runtime interface layer: it owns the child process, launcher
 * arguments, framing, request/response pairing and notification routing. High
 * level run semantics live in {@code service}; wire models live in
 * {@code domain}.
 */
public final class HarnessClient implements AutoCloseable {
    private static final ObjectMapper MAPPER = new ObjectMapper();
    private static final JsonNodeFactory JSON = JsonNodeFactory.instance;
    private static final Logger RUNTIME_LOGGER = Logger.getLogger("oh_my_agent_sdk.runtime");
    private static final int STDERR_TAIL_LIMIT = 400;
    private static final double SAVED_ROUTE_TIMEOUT_SECONDS = 30.0;

    private final HarnessConfig config;
    private final Object lock = new Object();
    private final Object writeLock = new Object();
    private final Map<String, CompletableFuture<JsonNode>> responses = new LinkedHashMap<>();
    private final BlockingQueue<Object> notifications = new LinkedBlockingQueue<>();
    private final Map<String, Subscriber> notificationSubscribers = new LinkedHashMap<>();
    private final BlockingQueue<Object> requests = new LinkedBlockingQueue<>();
    private final Map<String, String> sessionParents = new ConcurrentHashMap<>();
    private final Deque<String> stderrLines = new ArrayDeque<>(STDERR_TAIL_LIMIT);
    private final Map<String, QuestionTask> questionTasks = new LinkedHashMap<>();
    private volatile Process process;
    private volatile Thread readerThread;
    private volatile Thread stderrThread;
    private volatile boolean closing;
    private volatile UserQuestionHandler userQuestionHandler;

    static {
        // INFO runtime logs stay silent unless the host attaches a handler,
        // matching the Python logger's default lastResort threshold.
        RUNTIME_LOGGER.setUseParentHandlers(false);
    }

    public HarnessClient() {
        this(HarnessConfig.defaults());
    }

    public HarnessClient(HarnessConfig config) {
        this.config = Objects.requireNonNull(config, "config");
    }

    public HarnessConfig config() {
        return config;
    }

    public void start() {
        if (process != null) {
            return;
        }
        synchronized (lock) {
            if (process != null) {
                return;
            }
            sessionParents.clear();
            questionTasks.clear();
            closing = false;
            userQuestionHandler = config.onUserQuestion();
        }
        Map<String, String> env = mergedEnv();
        List<String> args = defaultLaunchArgs(env);
        ProcessBuilder builder = new ProcessBuilder(args);
        if (config.cwd() != null) {
            builder.directory(resolvePath(config.cwd().toString()).toFile());
        }
        builder.environment().clear();
        builder.environment().putAll(env);
        Process started;
        try {
            started = builder.start();
        } catch (IOException error) {
            throw new HarnessException(
                    "Unable to start the dsh runtime: " + error.getMessage(), error);
        }
        process = started;
        readerThread = new Thread(() -> readerLoop(started), "dsh-runtime-reader");
        readerThread.setDaemon(true);
        stderrThread = new Thread(() -> stderrLoop(started), "dsh-runtime-stderr");
        stderrThread.setDaemon(true);
        readerThread.start();
        stderrThread.start();
    }

    @Override
    public void close() {
        List<QuestionTask> tasks;
        synchronized (lock) {
            closing = true;
            tasks = new ArrayList<>(questionTasks.values());
            for (QuestionTask task : tasks) {
                task.cancellation.cancel();
            }
        }
        Process proc = process;
        if (proc == null) {
            return;
        }
        boolean shutdownCompleted = false;
        try {
            requestRaw("shutdown", null, config.shutdownTimeoutSeconds(),
                    null, null, null);
            shutdownCompleted = true;
        } catch (Exception error) {
            appendStderr("shutdown request failed: " + messageOf(error));
        }
        try {
            proc.getOutputStream().close();
        } catch (Exception error) {
            appendStderr("stdin close failed: " + messageOf(error));
        }
        if (shutdownCompleted) {
            try {
                waitForProcess(proc, config.shutdownTimeoutSeconds());
            } catch (InterruptedException error) {
                Thread.currentThread().interrupt();
            }
        }
        if (proc.isAlive()) {
            proc.destroy();
        }
        if (proc.isAlive()) {
            try {
                boolean exited = waitForProcess(proc, config.shutdownTimeoutSeconds());
                if (!exited) {
                    proc.destroyForcibly();
                    proc.waitFor();
                }
            } catch (InterruptedException error) {
                Thread.currentThread().interrupt();
                proc.destroyForcibly();
            }
        }
        process = null;
        failWaiters(runtimeClosedError("dsh runtime closed"));
        joinQuietly(readerThread, 500);
        joinQuietly(stderrThread, 500);
        long deadline = System.nanoTime() + 500_000_000L;
        for (QuestionTask task : tasks) {
            if (task.thread == Thread.currentThread()) {
                continue;
            }
            long remaining = deadline - System.nanoTime();
            if (remaining <= 0) {
                break;
            }
            try {
                task.thread.join(Math.max(1L, TimeUnit.NANOSECONDS.toMillis(remaining)));
            } catch (InterruptedException error) {
                Thread.currentThread().interrupt();
                break;
            }
        }
    }

    public InitializeResponse initialize(String cwd, String provider, String model) {
        return initialize(cwd, provider, model, null, null, false);
    }

    public InitializeResponse initialize(
            String cwd,
            String provider,
            String model,
            String reasoningEffort,
            Integer maxTokens,
            boolean approvalRequests) {
        ObjectNode payload = object();
        payload.put("cwd", resolvePath(cwd).toString());
        payload.put("provider", provider);
        payload.put("model", model);
        if (approvalRequests) {
            payload.put("approvalRequests", true);
        }
        if (reasoningEffort != null) {
            payload.put("reasoningEffort", reasoningEffort);
        }
        if (maxTokens != null) {
            payload.put("maxTokens", maxTokens);
        }
        if (userQuestionHandler != null) {
            payload.putObject("capabilities").put("userQuestions", true);
        }
        try {
            ObjectNode result = request("initialize", payload,
                    config.initializeTimeoutSeconds(), null, null, null);
            return InitializeResponse.fromJson(result);
        } catch (HarnessTimeoutException error) {
            close();
            throw new HarnessTimeoutException(
                    error.getMessage() + "\nselected dsh profile '" + config.profile() + "'",
                    error);
        } catch (RuntimeException | Error error) {
            close();
            String diagnostics = runtimeDiagnostics();
            if (error instanceof JsonRpcException rpc && !diagnostics.isEmpty()) {
                throw new JsonRpcException(
                        rpc.code(), rpc.getMessage() + "\n" + diagnostics, rpc.data(), error);
            }
            throw error;
        }
    }

    public String sessionPrompt(
            String sessionId,
            List<? extends Map<String, ?>> contentBlocks) {
        return sessionPrompt(sessionId, contentBlocks, null, null, null);
    }

    public String sessionPrompt(
            String sessionId,
            List<? extends Map<String, ?>> contentBlocks,
            Consumer<Notification> onNotification,
            NotificationSubscription subscription,
            String timeZone) {
        ObjectNode payload = object();
        payload.put("sessionId", sessionId);
        payload.set("contentBlocks", MAPPER.valueToTree(contentBlocks));
        if (timeZone != null) {
            payload.put("timeZone", timeZone);
        }
        ObjectNode response = request("session/prompt", payload, null,
                onNotification, notificationBelongsToSessionTree(sessionId), subscription);
        JsonNode messageId = response.get("messageId");
        if (messageId == null || !messageId.isTextual()) {
            throw new ValidationException("session/prompt response requires a string messageId");
        }
        return messageId.asText();
    }

    public void resumeSession(String sessionId) {
        resumeSession(sessionId, null);
    }

    public void resumeSession(String sessionId, ResumeSessionOptions options) {
        ObjectNode params = object().put("sessionId", sessionId);
        if (options != null && options.permissionMode() != null) {
            params.put("permissionMode", options.permissionMode());
        }
        request("session/resume", params);
    }

    public String getWorkingDirectory(String sessionId) {
        ObjectNode response = request("session/working-directory/get",
                object().put("sessionId", sessionId));
        return requireCwd(response);
    }

    public String setWorkingDirectory(String sessionId, String path) {
        ObjectNode params = object().put("sessionId", sessionId).put("path", path);
        ObjectNode response = request("session/working-directory/set", params);
        return requireCwd(response);
    }

    public QueryResponse sessionQuery(String sessionId, String input, String timeZone) {
        return sessionQuery(sessionId, List.of(Map.of("type", "text", "text", input)), timeZone);
    }

    public QueryResponse sessionQuery(
            String sessionId,
            List<? extends Map<String, ?>> contentBlocks,
            String timeZone) {
        ObjectNode params = object();
        params.put("sessionId", sessionId);
        params.set("contentBlocks", MAPPER.valueToTree(contentBlocks));
        if (timeZone != null) {
            params.put("timeZone", timeZone);
        }
        JsonNode result = requestRaw("session/query", params, null, null, null, null);
        if (result != null && result.isObject()) {
            ObjectNode object = (ObjectNode) result;
            JsonNode kind = object.get("kind");
            if (kind != null && kind.isTextual() && kind.asText().equals("prompt")) {
                JsonNode messageId = object.get("messageId");
                if (messageId != null && messageId.isTextual() && !messageId.asText().isEmpty()) {
                    return new QueryResponse.Prompt(messageId.asText());
                }
            }
            if (kind != null && kind.isTextual() && kind.asText().equals("command")) {
                try {
                    return new QueryResponse.Command(
                            CommandExecution.fromJson(object.get("execution")));
                } catch (ValidationException error) {
                    throw new SdkProtocolException(
                            "session/query returned an invalid command result", error);
                }
            }
        }
        throw new SdkProtocolException(
                "session/query requires a prompt messageId or command execution result");
    }

    public ObjectNode request(String method, JsonNode params) {
        return request(method, params, null, null, null, null);
    }

    public ObjectNode request(
            String method,
            JsonNode params,
            Double timeoutSeconds,
            Consumer<Notification> onNotification,
            NotificationFilter notificationFilter,
            NotificationSubscription notificationSubscription) {
        JsonNode result = requestRaw(method, params, timeoutSeconds,
                onNotification, notificationFilter, notificationSubscription);
        if (result == null || !result.isObject()) {
            throw new ValidationException(method + " response must be a JSON object");
        }
        return (ObjectNode) result;
    }

    public void notify(String method, ObjectNode params) {
        ObjectNode message = object().put("jsonrpc", "2.0").put("method", method);
        if (params != null) {
            message.set("params", params);
        }
        writeMessage(message);
    }

    public Notification nextNotification() {
        try {
            return NotificationSubscription.unwrap(notifications.take());
        } catch (InterruptedException error) {
            Thread.currentThread().interrupt();
            throw new HarnessException("interrupted while waiting for an SDK notification", error);
        }
    }

    public NotificationSubscription subscribeNotifications() {
        return subscribeNotifications(null);
    }

    public NotificationSubscription subscribeNotifications(NotificationFilter filter) {
        String subscriptionId = UUID.randomUUID().toString();
        NotificationSubscription subscription = new NotificationSubscription(
                this, subscriptionId, new LinkedBlockingQueue<>());
        synchronized (lock) {
            notificationSubscribers.put(subscriptionId,
                    new Subscriber(subscriptionId, subscription, filter));
        }
        return subscription;
    }

    public NotificationSubscription subscribeSessionNotifications(String sessionId) {
        return subscribeNotifications(notificationBelongsToSessionTree(sessionId));
    }

    public IncomingRequest nextRequest() {
        try {
            Object item = requests.take();
            if (item instanceof IncomingRequest request) {
                return request;
            }
            throw Rethrows.rethrow((Throwable) item);
        } catch (InterruptedException error) {
            Thread.currentThread().interrupt();
            throw new HarnessException("interrupted while waiting for an SDK request", error);
        }
    }

    public void respond(JsonNode requestId, JsonNode result) {
        ObjectNode message = object().put("jsonrpc", "2.0");
        message.set("id", requestId == null ? NullNode.instance : requestId.deepCopy());
        message.set("result", result == null ? NullNode.instance : result.deepCopy());
        writeMessage(message);
    }

    public void respondError(JsonNode requestId, int code, String message) {
        respondError(requestId, code, message, null);
    }

    public void respondError(JsonNode requestId, int code, String message, JsonNode data) {
        ObjectNode frame = object().put("jsonrpc", "2.0");
        frame.set("id", requestId == null ? NullNode.instance : requestId.deepCopy());
        ObjectNode error = object().put("code", code).put("message", message);
        if (data != null) {
            error.set("data", data);
        }
        frame.set("error", error);
        writeMessage(frame);
    }

    public Optional<SavedRoute> savedRoute() {
        return savedRoute(SAVED_ROUTE_TIMEOUT_SECONDS);
    }

    public Optional<SavedRoute> savedRoute(double timeoutSeconds) {
        Map<String, String> env = mergedEnv();
        Process child = null;
        try {
            String executable = resolveDshBin(env);
            ProcessBuilder builder = new ProcessBuilder(List.of(executable, "data", "models"));
            if (config.cwd() != null) {
                builder.directory(resolvePath(config.cwd().toString()).toFile());
            }
            builder.environment().clear();
            builder.environment().putAll(env);
            builder.redirectError(ProcessBuilder.Redirect.DISCARD);
            child = builder.start();
            child.getOutputStream().close();
            final Process probe = child;
            CompletableFuture<String> output = CompletableFuture.supplyAsync(() -> {
                try {
                    return new String(probe.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
                } catch (IOException error) {
                    return "";
                }
            });
            boolean finished = child.waitFor(toNanos(timeoutSeconds), TimeUnit.NANOSECONDS);
            if (!finished) {
                child.destroyForcibly();
                child.waitFor();
            }
            String stdout = output.get(1, TimeUnit.SECONDS);
            if (!finished || child.exitValue() != 0) {
                return Optional.empty();
            }
            JsonNode rows;
            try {
                rows = MAPPER.readTree(stdout);
            } catch (JsonProcessingException error) {
                return Optional.empty();
            }
            if (rows == null || !rows.isArray()) {
                return Optional.empty();
            }
            for (JsonNode row : rows) {
                if (row.isObject()
                        && row.path("default").isBoolean()
                        && row.path("default").asBoolean()
                        && row.path("provider").isTextual()
                        && row.path("id").isTextual()) {
                    String provider = row.get("provider").asText();
                    String model = row.get("id").asText();
                    if (!provider.strip().isEmpty() && !model.strip().isEmpty()) {
                        return Optional.of(new SavedRoute(provider, model));
                    }
                }
            }
            return Optional.empty();
        } catch (Exception error) {
            if (error instanceof InterruptedException) {
                Thread.currentThread().interrupt();
            }
            if (child != null && child.isAlive()) {
                child.destroyForcibly();
            }
            return Optional.empty();
        }
    }

    // ---------------------------------------------------------------------
    // Request/response transport
    // ---------------------------------------------------------------------

    private JsonNode requestRaw(
            String method,
            JsonNode params,
            Double timeoutSeconds,
            Consumer<Notification> onNotification,
            NotificationFilter notificationFilter,
            NotificationSubscription notificationSubscription) {
        String requestId = UUID.randomUUID().toString();
        CompletableFuture<JsonNode> waiter = new CompletableFuture<>();
        NotificationSubscription temporary = null;
        NotificationSubscription subscription = notificationSubscription;
        synchronized (lock) {
            responses.put(requestId, waiter);
        }
        try {
            if (onNotification != null && subscription == null) {
                temporary = subscribeNotifications(notificationFilter);
                subscription = temporary;
            }
            ObjectNode message = object().put("jsonrpc", "2.0")
                    .put("id", requestId).put("method", method);
            if (params != null) {
                message.set("params", params);
            }
            writeMessage(message);
            Double timeout = timeoutSeconds != null
                    ? timeoutSeconds : config.requestTimeoutSeconds();
            Long deadline = timeout == null ? null : System.nanoTime() + toNanos(timeout);
            JsonNode item;
            while (true) {
                if (onNotification != null && subscription != null) {
                    subscription.drain(onNotification);
                }
                Double waitSeconds = onNotification != null ? 0.05 : null;
                if (deadline != null) {
                    long remaining = deadline - System.nanoTime();
                    if (remaining <= 0) {
                        synchronized (lock) {
                            responses.remove(requestId);
                        }
                        String diagnostics = runtimeDiagnostics();
                        String suffix = diagnostics.isEmpty() ? "" : "\n" + diagnostics;
                        throw new HarnessTimeoutException(
                                method + " timed out waiting for dsh runtime" + suffix);
                    }
                    double remainingSeconds = remaining / 1_000_000_000.0;
                    waitSeconds = waitSeconds == null
                            ? remainingSeconds : Math.min(waitSeconds, remainingSeconds);
                }
                try {
                    if (waitSeconds == null) {
                        item = waiter.get();
                    } else {
                        long waitNanos = Math.max(1L, toNanos(waitSeconds));
                        try {
                            item = waiter.get(waitNanos, TimeUnit.NANOSECONDS);
                        } catch (TimeoutException pollingTimeout) {
                            continue;
                        }
                    }
                    if (onNotification != null && subscription != null) {
                        subscription.drain(onNotification);
                    }
                    break;
                } catch (InterruptedException error) {
                    Thread.currentThread().interrupt();
                    throw new HarnessException("interrupted waiting for dsh runtime", error);
                } catch (ExecutionException error) {
                    throw Rethrows.rethrow(error.getCause() == null ? error : error.getCause());
                }
            }
            return item;
        } catch (RuntimeException | Error error) {
            synchronized (lock) {
                responses.remove(requestId);
            }
            throw error;
        } finally {
            if (temporary != null) {
                temporary.close();
            }
        }
    }

    private void writeMessage(ObjectNode message) {
        Process proc = process;
        if (proc == null) {
            throw new TransportClosedException("dsh runtime is not running");
        }
        try {
            byte[] payload = (MAPPER.writeValueAsString(message) + "\n")
                    .getBytes(StandardCharsets.UTF_8);
            synchronized (writeLock) {
                OutputStream output = proc.getOutputStream();
                output.write(payload);
                output.flush();
            }
        } catch (Exception error) {
            throw runtimeClosedError("Failed to write to dsh runtime", error);
        }
    }

    // ---------------------------------------------------------------------
    // Reader, stderr and message routing
    // ---------------------------------------------------------------------

    private void readerLoop(Process proc) {
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(
                proc.getInputStream(), StandardCharsets.UTF_8))) {
            String line;
            while ((line = reader.readLine()) != null) {
                if (line.trim().isEmpty()) {
                    continue;
                }
                JsonNode message;
                try {
                    message = MAPPER.readTree(line);
                } catch (JsonProcessingException ignored) {
                    continue;
                }
                handleMessage(message);
            }
        } catch (Throwable error) {
            failWaiters(error);
        } finally {
            failWaiters(runtimeClosedError("dsh runtime stdout closed"));
        }
    }

    private void stderrLoop(Process proc) {
        try (BufferedReader reader = new BufferedReader(new InputStreamReader(
                proc.getErrorStream(), StandardCharsets.UTF_8))) {
            String line;
            while ((line = reader.readLine()) != null) {
                String text = line.stripTrailing();
                appendStderr(text);
                RUNTIME_LOGGER.info("dsh runtime[" + proc.pid() + "] stderr: " + text);
            }
        } catch (IOException ignored) {
        }
    }

    void handleMessage(JsonNode message) {
        if (message == null || !message.isObject()) {
            return;
        }
        ObjectNode object = (ObjectNode) message;
        JsonNode idNode = object.get("id");
        boolean hasId = idNode != null && (idNode.isTextual() || idNode.isIntegralNumber());
        JsonNode methodNode = object.get("method");
        boolean hasMethod = methodNode != null && methodNode.isTextual();
        JsonNode paramsNode = object.get("params");
        if (hasId && hasMethod) {
            String method = methodNode.asText();
            ObjectNode payload = paramsNode != null && paramsNode.isObject()
                    ? (ObjectNode) paramsNode.deepCopy() : object();
            IncomingRequest request = new IncomingRequest(
                    idNode.deepCopy(), method, payload);
            if (method.equals("user-question/ask") && userQuestionHandler != null) {
                startUserQuestion(request);
            } else {
                requests.offer(request);
            }
            return;
        }
        if (hasId) {
            String key = idKey(idNode);
            CompletableFuture<JsonNode> waiter;
            synchronized (lock) {
                waiter = responses.remove(key);
            }
            if (waiter == null) {
                return;
            }
            JsonNode error = object.get("error");
            if (error != null && error.isObject()) {
                JsonNode codeNode = error.get("code");
                Integer code = codeNode != null && codeNode.isIntegralNumber()
                        && codeNode.canConvertToInt() ? codeNode.intValue() : null;
                String errorMessage = errorMessage(error.get("message"));
                JsonNode data = error.get("data");
                waiter.completeExceptionally(new JsonRpcException(code, errorMessage, data));
            } else {
                waiter.complete(object.get("result"));
            }
            return;
        }
        if (hasMethod) {
            String method = methodNode.asText();
            ObjectNode payload = paramsNode != null && paramsNode.isObject()
                    ? (ObjectNode) paramsNode.deepCopy() : object();
            Notification notification = new Notification(method, payload);
            List<Subscriber> snapshot;
            synchronized (lock) {
                if (method.equals("user-question.cancelled")) {
                    JsonNode requestId = payload.get("requestId");
                    String key = requestId != null && (requestId.isTextual() || requestId.isIntegralNumber())
                            ? idKey(requestId) : null;
                    QuestionTask task = key == null ? null : questionTasks.get(key);
                    if (task != null) {
                        task.cancellation.cancel();
                    }
                }
                recordSessionRelationshipLocked(notification);
                snapshot = new ArrayList<>();
                for (Map.Entry<String, Subscriber> entry : notificationSubscribers.entrySet()) {
                    snapshot.add(new Subscriber(entry.getKey(), entry.getValue()));
                }
            }
            boolean delivered = false;
            for (Subscriber subscriber : snapshot) {
                boolean matches;
                try {
                    NotificationFilter filter = subscriber.filter;
                    matches = filter == null || filter.matches(notification);
                } catch (Throwable error) {
                    synchronized (lock) {
                        Subscriber current = notificationSubscribers.get(subscriber.id);
                        if (current != null && current.subscription == subscriber.subscription) {
                            notificationSubscribers.remove(subscriber.id);
                        }
                    }
                    subscriber.subscription.offer(error);
                    continue;
                }
                if (matches) {
                    subscriber.subscription.offer(notification);
                    delivered = true;
                }
            }
            if (!delivered) {
                notifications.offer(notification);
            }
        }
    }

    private static String idKey(JsonNode id) {
        return id.asText();
    }

    private static String errorMessage(JsonNode node) {
        if (node == null) {
            return "JSON-RPC error";
        }
        if (node.isNull()) {
            return "None";
        }
        if (node.isTextual()) {
            return node.asText();
        }
        return node.toString();
    }

    private void recordSessionRelationshipLocked(Notification notification) {
        if (!notification.method().equals("subagent.started")) {
            return;
        }
        JsonNode parent = notification.payload().get("parentSessionId");
        JsonNode child = notification.payload().get("childSessionId");
        if (parent != null && parent.isTextual() && !parent.asText().isEmpty()
                && child != null && child.isTextual() && !child.asText().isEmpty()
                && !parent.asText().equals(child.asText())) {
            sessionParents.put(child.asText(), parent.asText());
        }
    }

    private NotificationFilter notificationBelongsToSessionTree(String sessionId) {
        return notification -> {
            ObjectNode payload = notification.payload();
            if (notification.method().equals("subagent.started")
                    || notification.method().equals("subagent.finished")) {
                JsonNode parent = payload.get("parentSessionId");
                if (parent != null && parent.isTextual()
                        && sessionIsDescendantOf(parent.asText(), sessionId)) {
                    return true;
                }
                JsonNode child = payload.get("childSessionId");
                return child != null && child.isTextual()
                        && child.asText().equals(sessionId);
            }
            JsonNode related = payload.get("sessionId");
            return related != null && related.isTextual()
                    && sessionIsDescendantOf(related.asText(), sessionId);
        };
    }

    private boolean sessionIsDescendantOf(String sessionId, String rootSessionId) {
        String current = sessionId;
        Set<String> visited = new HashSet<>();
        while (!visited.contains(current)) {
            if (current.equals(rootSessionId)) {
                return true;
            }
            visited.add(current);
            String parent = sessionParents.get(current);
            if (parent == null) {
                return false;
            }
            current = parent;
        }
        return false;
    }

    // ---------------------------------------------------------------------
    // User question workers
    // ---------------------------------------------------------------------

    private void startUserQuestion(IncomingRequest incoming) {
        UserQuestionHandler handler = userQuestionHandler;
        Process proc = process;
        UserQuestionRequest request;
        try {
            request = UserQuestionRequest.fromJson(incoming.payload());
            for (ObjectNode question : request.questions()) {
                JsonNode id = question.get("id");
                JsonNode text = question.get("question");
                if (id == null || !id.isTextual() || text == null || !text.isTextual()) {
                    throw new ValidationException("questions require id and question strings");
                }
            }
        } catch (ValidationException error) {
            respondError(incoming.id(), -32602, "invalid user-question/ask parameters");
            return;
        }
        CancellationSignal cancellation = new CancellationSignal();
        Thread worker = new Thread(
                () -> answerUserQuestion(handler, proc, incoming, request, cancellation),
                "dsh-user-question");
        worker.setDaemon(true);
        synchronized (lock) {
            if (closing) {
                return;
            }
            if (questionTasks.containsKey(request.requestId())) {
                respondError(incoming.id(), -32602, "duplicate user-question requestId");
                return;
            }
            questionTasks.put(request.requestId(), new QuestionTask(cancellation, worker));
            try {
                worker.start();
            } catch (Throwable error) {
                questionTasks.remove(request.requestId());
                cancellation.cancel();
                throw error;
            }
        }
    }

    private void answerUserQuestion(
            UserQuestionHandler handler,
            Process proc,
            IncomingRequest incoming,
            UserQuestionRequest request,
            CancellationSignal cancellation) {
        try {
            if (cancellation.isCancelled() || handler == null) {
                return;
            }
            Object result = handler.handle(request, cancellation);
            JsonNode wireResult;
            if (result instanceof UserQuestionAnswer answer) {
                wireResult = answer.toJson();
            } else if (result instanceof JsonNode node) {
                wireResult = node;
            } else {
                wireResult = MAPPER.valueToTree(result);
                if (wireResult == null) {
                    wireResult = NullNode.instance;
                }
            }
            synchronized (lock) {
                if (!cancellation.isCancelled() && process == proc) {
                    respond(incoming.id(), wireResult);
                }
            }
        } catch (Exception error) {
            synchronized (lock) {
                if (!cancellation.isCancelled() && process == proc) {
                    try {
                        respondError(incoming.id(), -32603, messageOf(error));
                    } catch (TransportClosedException closed) {
                        cancellation.cancel();
                    }
                }
            }
        } finally {
            synchronized (lock) {
                QuestionTask current = questionTasks.get(request.requestId());
                if (current != null && current.cancellation == cancellation) {
                    questionTasks.remove(request.requestId());
                }
            }
        }
    }

    // ---------------------------------------------------------------------
    // Failure diagnostics and subscription cleanup
    // ---------------------------------------------------------------------

    private void failWaiters(Throwable exc) {
        List<CompletableFuture<JsonNode>> waiters;
        List<NotificationSubscription> subscribers;
        synchronized (lock) {
            for (QuestionTask task : questionTasks.values()) {
                task.cancellation.cancel();
            }
            waiters = new ArrayList<>(responses.values());
            responses.clear();
            subscribers = new ArrayList<>();
            for (Subscriber subscriber : notificationSubscribers.values()) {
                subscribers.add(subscriber.subscription);
            }
            notificationSubscribers.clear();
        }
        for (CompletableFuture<JsonNode> waiter : waiters) {
            waiter.completeExceptionally(exc);
        }
        for (NotificationSubscription subscriber : subscribers) {
            subscriber.offer(exc);
        }
        notifications.offer(exc);
        requests.offer(exc);
    }

    void unsubscribeNotifications(String subscriptionId) {
        synchronized (lock) {
            notificationSubscribers.remove(subscriptionId);
        }
    }

    private TransportClosedException runtimeClosedError(String reason) {
        String diagnostics = runtimeDiagnostics();
        return new TransportClosedException(
                diagnostics.isEmpty() ? reason : reason + "\n" + diagnostics);
    }

    private TransportClosedException runtimeClosedError(String reason, Throwable cause) {
        String diagnostics = runtimeDiagnostics();
        return new TransportClosedException(
                diagnostics.isEmpty() ? reason : reason + "\n" + diagnostics, cause);
    }

    private String runtimeDiagnostics() {
        Process proc = process;
        Thread stderr = stderrThread;
        if (proc != null && !proc.isAlive() && stderr != null && stderr.isAlive()
                && Thread.currentThread() != stderr) {
            joinQuietly(stderr, 100);
        }
        List<String> parts = new ArrayList<>();
        if (proc != null) {
            try {
                if (!proc.isAlive()) {
                    parts.add("exit code: " + proc.exitValue());
                }
            } catch (IllegalThreadStateException ignored) {
            }
        }
        List<String> lines;
        synchronized (lock) {
            lines = new ArrayList<>(stderrLines);
        }
        if (!lines.isEmpty()) {
            parts.add("stderr tail:\n" + String.join("\n", lines));
        }
        return String.join("\n", parts);
    }

    private void appendStderr(String line) {
        synchronized (lock) {
            if (stderrLines.size() == STDERR_TAIL_LIMIT) {
                stderrLines.removeFirst();
            }
            stderrLines.addLast(line);
        }
    }

    // ---------------------------------------------------------------------
    // Launch resolution
    // ---------------------------------------------------------------------

    private Map<String, String> mergedEnv() {
        Map<String, String> env = new LinkedHashMap<>(System.getenv());
        if (config.env() != null) {
            env.putAll(config.env());
        }
        return env;
    }

    private String resolveDshBin(Map<String, String> env) {
        if (config.dshBin() != null) {
            String requested = config.dshBin().strip();
            if (requested.isEmpty()) {
                throw new IllegalArgumentException("HarnessConfig requires a non-empty dsh_bin");
            }
            String expanded = expandUser(requested);
            Path path = Path.of(expanded);
            if (path.isAbsolute() || Files.exists(path)
                    || requested.contains("/") || requested.contains("\\")) {
                return resolvePath(expanded).toString();
            }
            return requested;
        }
        String executable = which("dsh-pi", env.get("PATH"));
        if (executable == null) {
            throw new HarnessException(
                    "Unable to locate the `dsh-pi` runtime. "
                            + "Install @deepseek-harness-pi/dsh-pi or pass dsh_bin explicitly.");
        }
        return executable;
    }

    private static String which(String command, String path) {
        if (path == null || path.isEmpty()) {
            return null;
        }
        boolean windows = System.getProperty("os.name", "")
                .toLowerCase().contains("win");
        List<String> candidates = windows
                ? List.of(command + ".exe", command + ".cmd", command + ".bat", command)
                : List.of(command);
        for (String entry : path.split(java.util.regex.Pattern.quote(File.pathSeparator))) {
            Path directory = entry.isEmpty() ? Path.of("") : Path.of(entry);
            for (String candidate : candidates) {
                Path executable = directory.resolve(candidate);
                if (Files.isRegularFile(executable) && Files.isExecutable(executable)) {
                    return executable.toAbsolutePath().normalize().toString();
                }
            }
        }
        return null;
    }

    private List<String> defaultLaunchArgs(Map<String, String> env) {
        List<String> args = new ArrayList<>();
        args.add(resolveDshBin(env));
        if (config.dshHome() != null) {
            if (config.dshHome().strip().isEmpty()) {
                throw new IllegalArgumentException("HarnessConfig requires a non-empty dsh_home");
            }
            env.put("DSH_HOME", resolvePath(config.dshHome()).toString());
        }
        args.add("--profile");
        args.add(config.profile());
        for (String patch : config.patches()) {
            args.add("--patch");
            args.add(resolvePath(patch).toString());
        }
        return args;
    }

    private static String expandUser(String value) {
        String home = System.getProperty("user.home", "");
        if (value.equals("~")) {
            return home;
        }
        if (value.startsWith("~/") || value.startsWith("~\\")) {
            return home + value.substring(1);
        }
        return value;
    }

    private static Path resolvePath(String value) {
        Path path = Path.of(expandUser(value)).toAbsolutePath().normalize();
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

    private static String requireCwd(ObjectNode response) {
        JsonNode cwd = response.get("cwd");
        if (cwd == null || !cwd.isTextual()) {
            throw new ValidationException("working-directory response requires a string cwd");
        }
        return cwd.asText();
    }

    private static long toNanos(double seconds) {
        if (Double.isNaN(seconds) || seconds <= 0) {
            return 0L;
        }
        double nanos = seconds * 1_000_000_000.0;
        if (nanos >= Long.MAX_VALUE) {
            return Long.MAX_VALUE;
        }
        return (long) Math.ceil(nanos);
    }

    private static boolean waitForProcess(Process process, Double timeoutSeconds)
            throws InterruptedException {
        if (timeoutSeconds == null) {
            process.waitFor();
            return true;
        }
        return process.waitFor(toNanos(timeoutSeconds), TimeUnit.NANOSECONDS);
    }

    private static void joinQuietly(Thread thread, long millis) {
        if (thread == null || !thread.isAlive() || thread == Thread.currentThread()) {
            return;
        }
        try {
            thread.join(millis);
        } catch (InterruptedException error) {
            Thread.currentThread().interrupt();
        }
    }

    private static String messageOf(Throwable error) {
        String message = error.getMessage();
        return message == null ? error.toString() : message;
    }

    private static ObjectNode object() {
        return JSON.objectNode();
    }

    // ---------------------------------------------------------------------
    // Package-private probes for layer tests and white-box contract tests
    // ---------------------------------------------------------------------

    int pendingResponseCount() {
        synchronized (lock) {
            return responses.size();
        }
    }

    int activeSubscriberCount() {
        synchronized (lock) {
            return notificationSubscribers.size();
        }
    }

    int pendingGlobalNotificationCount() {
        return notifications.size();
    }

    Process processForTests() {
        return process;
    }

    List<Thread> questionWorkerThreadsForTests() {
        synchronized (lock) {
            List<Thread> threads = new ArrayList<>();
            for (QuestionTask task : questionTasks.values()) {
                threads.add(task.thread);
            }
            return threads;
        }
    }

    private static final class Subscriber {
        final String id;
        final NotificationSubscription subscription;
        final NotificationFilter filter;

        Subscriber(String id, NotificationSubscription subscription, NotificationFilter filter) {
            this.id = id;
            this.subscription = subscription;
            this.filter = filter;
        }

        Subscriber(String id, Subscriber source) {
            this(id, source.subscription, source.filter);
        }
    }

    private static final class QuestionTask {
        final CancellationSignal cancellation;
        final Thread thread;

        QuestionTask(CancellationSignal cancellation, Thread thread) {
            this.cancellation = cancellation;
            this.thread = thread;
        }
    }

    private static final class Rethrows {
        private Rethrows() {
        }

        static RuntimeException rethrow(Throwable error) {
            if (error instanceof RuntimeException runtimeException) {
                throw runtimeException;
            }
            if (error instanceof Error err) {
                throw err;
            }
            throw new HarnessException(
                    error == null ? "unknown runtime failure" : messageOf(error), error);
        }
    }
}
