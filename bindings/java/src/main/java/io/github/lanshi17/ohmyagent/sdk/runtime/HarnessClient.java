package io.github.lanshi17.ohmyagent.sdk.runtime;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.ValidationException;
import io.github.lanshi17.ohmyagent.sdk.domain.models.CommandExecution;
import io.github.lanshi17.ohmyagent.sdk.domain.models.IncomingRequest;
import io.github.lanshi17.ohmyagent.sdk.domain.models.InitializeResponse;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;
import io.github.lanshi17.ohmyagent.sdk.domain.models.ResumeSessionOptions;

import java.lang.ref.Cleaner;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.Optional;
import java.util.function.Consumer;

/**
 * Synchronous JSON-RPC client for the SDK runtime over newline-delimited stdio.
 *
 * This Java class is an adapter over the stable C ABI; subprocess ownership,
 * JSON-RPC framing, routing and subscriptions live in the native core/runtime.
 */
public final class HarnessClient implements AutoCloseable {
    private static final ObjectMapper MAPPER = new ObjectMapper();
    private static final JsonNodeFactory JSON = JsonNodeFactory.instance;
    private static final double SAVED_ROUTE_TIMEOUT_SECONDS = 30.0;
    private static final Cleaner CLEANER = Cleaner.create();

    private final HarnessConfig config;
    private final long handle;
    private final NativeCallbackContext callbacks;
    private final Cleaner.Cleanable cleanable;

    public HarnessClient() {
        this(HarnessConfig.defaults());
    }

    public HarnessClient(HarnessConfig config) {
        this.config = Objects.requireNonNull(config, "config");
        this.callbacks = NativeCallbackContext.client(config.onUserQuestion());
        ObjectNode payload = object();
        putNullable(payload, "dsh_bin", config.dshBin());
        payload.put("profile", config.profile());
        payload.set("patches", MAPPER.valueToTree(config.patches()));
        putNullable(payload, "dsh_home", config.dshHome());
        putNullable(payload, "cwd", config.cwd() == null ? null : config.cwd().toString());
        payload.set("env", MAPPER.valueToTree(config.env()));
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
        this.handle = NativeBridge.clientCreate(
                payload.toString(), callbacks, config.onUserQuestion() != null);
        this.cleanable = CLEANER.register(this, new ClientCleanup(handle));
    }

    public HarnessClient(long borrowedHandle, HarnessConfig config) {
        this.config = Objects.requireNonNull(config, "config");
        this.callbacks = null;
        this.handle = borrowedHandle;
        this.cleanable = CLEANER.register(this, new ClientCleanup(handle));
    }

    public HarnessConfig config() {
        return config;
    }

    public void start() {
        NativeBridge.clientStart(handle);
    }

    @Override
    public void close() {
        try {
            NativeBridge.clientClose(handle);
        } catch (Throwable ignored) {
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
        payload.put("cwd", Path.of(cwd).toAbsolutePath().normalize().toString());
        payload.put("provider", provider);
        payload.put("model", model);
        payload.put("approval_requests", approvalRequests);
        if (reasoningEffort != null) {
            payload.put("reasoning_effort", reasoningEffort);
        }
        if (maxTokens != null) {
            payload.put("max_tokens", maxTokens.intValue());
        }
        return InitializeResponse.fromJson(NativeBridge.clientInitialize(handle, payload.toString()));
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
        ObjectNode request = object();
        request.put("session_id", sessionId);
        request.set("content_blocks", MAPPER.valueToTree(contentBlocks));
        if (timeZone != null) {
            request.put("time_zone", timeZone);
        }
        NativeCallbackContext observer = onNotification == null ? null
                : NativeCallbackContext.observer(onNotification, null);
        long subscriptionHandle = subscription == null ? 0 : subscriptionHandle(subscription);
        try {
            return NativeBridge.clientSessionPrompt(
                    handle, request.toString(), observer, subscriptionHandle);
        } catch (NativeCallbackError error) {
            if (observer != null) {
                throw observer.rethrow(error);
            }
            throw error;
        }
    }

    public void resumeSession(String sessionId) {
        resumeSession(sessionId, null);
    }

    public void resumeSession(String sessionId, ResumeSessionOptions options) {
        ObjectNode request = object();
        request.put("session_id", sessionId);
        if (options != null && options.permissionMode() != null) {
            request.put("permission_mode", options.permissionMode());
        }
        NativeBridge.clientResumeSession(handle, request.toString());
    }

    public String getWorkingDirectory(String sessionId) {
        return NativeBridge.clientGetWorkingDirectory(handle, sessionId);
    }

    public String setWorkingDirectory(String sessionId, String path) {
        return NativeBridge.clientSetWorkingDirectory(handle, sessionId, path);
    }

    public QueryResponse sessionQuery(String sessionId, String input, String timeZone) {
        return sessionQuery(sessionId,
                List.of(Map.of("type", "text", "text", input)), timeZone);
    }

    public QueryResponse sessionQuery(
            String sessionId,
            List<? extends Map<String, ?>> contentBlocks,
            String timeZone) {
        ObjectNode request = object();
        request.put("session_id", sessionId);
        request.set("content_blocks", MAPPER.valueToTree(contentBlocks));
        if (timeZone != null) {
            request.put("time_zone", timeZone);
        }
        JsonNode result = NativeBridge.clientSessionQuery(handle, request.toString());
        if (result.isObject()) {
            JsonNode kind = result.get("kind");
            if (kind != null && kind.isTextual() && kind.asText().equals("prompt")) {
                JsonNode messageId = result.get("messageId");
                if (messageId != null && messageId.isTextual() && !messageId.asText().isEmpty()) {
                    return new QueryResponse.Prompt(messageId.asText());
                }
            }
            if (kind != null && kind.isTextual() && kind.asText().equals("command")) {
                return new QueryResponse.Command(
                        CommandExecution.fromJson(result.get("execution")));
            }
        }
        throw new HarnessException("session/query requires a prompt messageId or command execution result");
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
        NativeCallbackContext observer = null;
        if (onNotification != null || notificationFilter != null) {
            observer = NativeCallbackContext.observer(onNotification, notificationFilter);
        }
        long subscriptionHandle = notificationSubscription == null
                ? 0 : subscriptionHandle(notificationSubscription);
        boolean hasTimeout = timeoutSeconds != null;
        JsonNode result;
        try {
            result = NativeBridge.clientRequest(
                    handle, method,
                    params == null ? "null" : params.toString(),
                    hasTimeout, hasTimeout ? timeoutSeconds : 0.0,
                    observer, subscriptionHandle);
        } catch (NativeCallbackError error) {
            if (observer != null) {
                throw observer.rethrow(error);
            }
            throw error;
        }
        if (result == null || !result.isObject()) {
            throw new ValidationException(method + " response must be a JSON object");
        }
        return (ObjectNode) result;
    }

    public void notify(String method, ObjectNode params) {
        NativeBridge.clientNotify(handle, method, params == null ? "null" : params.toString());
    }

    public Notification nextNotification() {
        return Notification.fromJson(NativeBridge.clientNextNotification(handle));
    }

    public NotificationSubscription subscribeNotifications() {
        return subscribeNotifications(null);
    }

    public NotificationSubscription subscribeNotifications(NotificationFilter filter) {
        NativeCallbackContext context = filter == null ? null : NativeCallbackContext.filter(filter);
        long subscriptionHandle = NativeBridge.clientSubscriptionCreate(handle, null, context);
        return new NotificationSubscription(this, subscriptionHandle, context);
    }

    public NotificationSubscription subscribeSessionNotifications(String sessionId) {
        long subscriptionHandle = NativeBridge.clientSubscriptionCreate(handle, sessionId, null);
        return new NotificationSubscription(this, subscriptionHandle, null);
    }

    public IncomingRequest nextRequest() {
        return IncomingRequest.fromJson(NativeBridge.clientNextRequest(handle));
    }

    public void respond(JsonNode requestId, JsonNode result) {
        NativeBridge.clientRespond(handle, requestId.toString(),
                result == null ? "null" : result.toString());
    }

    public void respondError(JsonNode requestId, int code, String message) {
        respondError(requestId, code, message, null);
    }

    public void respondError(JsonNode requestId, int code, String message, JsonNode data) {
        NativeBridge.clientRespondError(handle, requestId.toString(), code, message,
                data == null ? "" : data.toString());
    }

    public Optional<SavedRoute> savedRoute() {
        return savedRoute(SAVED_ROUTE_TIMEOUT_SECONDS);
    }

    public Optional<SavedRoute> savedRoute(double timeoutSeconds) {
        JsonNode value = NativeBridge.clientSavedRoute(handle, true, timeoutSeconds);
        if (value == null || value.isNull()) {
            return Optional.empty();
        }
        JsonNode provider = value.get("provider");
        JsonNode model = value.get("model");
        if (provider == null || !provider.isTextual() || model == null || !model.isTextual()) {
            return Optional.empty();
        }
        return Optional.of(new SavedRoute(provider.asText(), model.asText()));
    }

    // ---- package-private probes for binding tests ----
    int pendingResponseCount() {
        return NativeBridge.clientPendingRequestCount(handle);
    }

    int activeSubscriberCount() {
        return NativeBridge.clientActiveSubscriptionCount(handle);
    }

    int pendingGlobalNotificationCount() {
        return NativeBridge.clientPendingNotificationCount(handle);
    }

    long processIdForTests() {
        return NativeBridge.clientProcessId(handle);
    }

    boolean isRunningForTests() {
        return NativeBridge.clientIsRunning(handle);
    }

    private static long subscriptionHandle(NotificationSubscription subscription) {
        return subscription.nativeHandle();
    }

    private static ObjectNode object() {
        return JSON.objectNode();
    }

    private static void putNullable(ObjectNode object, String field, String value) {
        if (value == null) {
            object.putNull(field);
        } else {
            object.put(field, value);
        }
    }

    private static final class ClientCleanup implements Runnable {
        private final long handle;

        ClientCleanup(long handle) {
            this.handle = handle;
        }

        @Override
        public void run() {
            NativeBridge.clientDestroyQuietly(handle);
        }
    }
}
