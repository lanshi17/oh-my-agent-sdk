package io.github.lanshi17.ohmyagent.sdk.runtime;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.NullNode;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessException;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;
import io.github.lanshi17.ohmyagent.sdk.domain.models.UserQuestionAnswer;
import io.github.lanshi17.ohmyagent.sdk.domain.models.UserQuestionRequest;

import java.util.concurrent.atomic.AtomicReference;
import java.util.function.Consumer;
import java.util.logging.Logger;

/** Java callback object invoked by the JNI adapter. */
public final class NativeCallbackContext {
    private static final ObjectMapper MAPPER = new ObjectMapper();
    private static final JsonNodeFactory JSON = JsonNodeFactory.instance;
    private static final Logger RUNTIME_LOGGER = Logger.getLogger("oh_my_agent_sdk.runtime");

    static {
        RUNTIME_LOGGER.setUseParentHandlers(false);
    }

    private final UserQuestionHandler userQuestionHandler;
    private final NotificationFilter notificationFilter;
    private final Consumer<Notification> notificationConsumer;
    private final Consumer<String> logSink;
    private final AtomicReference<Throwable> pendingError = new AtomicReference<>();

    private NativeCallbackContext(UserQuestionHandler questionHandler,
                                  NotificationFilter filter,
                                  Consumer<Notification> consumer,
                                  Consumer<String> logSink) {
        this.userQuestionHandler = questionHandler;
        this.notificationFilter = filter;
        this.notificationConsumer = consumer;
        this.logSink = logSink;
    }

    public static NativeCallbackContext client(UserQuestionHandler handler) {
        return new NativeCallbackContext(handler, null, null,
                line -> RUNTIME_LOGGER.info(line));
    }

    public static NativeCallbackContext observer(Consumer<Notification> notificationConsumer,
                                          NotificationFilter filter) {
        return new NativeCallbackContext(null, filter, notificationConsumer, null);
    }

    static NativeCallbackContext filter(NotificationFilter filter) {
        return new NativeCallbackContext(null, filter, null, null);
    }

    // ---- methods invoked from JNI ----
    public void onLog(String line) {
        if (logSink != null) {
            try {
                logSink.accept(line);
            } catch (Throwable ignored) {
            }
        }
    }

    public String handleUserQuestion(String requestJson, long cancellationHandle) throws Exception {
        UserQuestionHandler handler = userQuestionHandler;
        if (handler == null) {
            throw new HarnessException("no user-question handler configured");
        }
        UserQuestionRequest request = UserQuestionRequest.fromJson(MAPPER.readTree(requestJson));
        CancellationSignal cancellation = new CancellationSignal(cancellationHandle);
        Object result = handler.handle(request, cancellation);
        JsonNode node;
        if (result instanceof UserQuestionAnswer answer) {
            node = answer.toJson();
        } else if (result instanceof JsonNode json) {
            node = json;
        } else {
            node = MAPPER.valueToTree(result);
            if (node == null) {
                node = NullNode.instance;
            }
        }
        return node.toString();
    }

    public int filterNotification(String notificationJson) {
        try {
            NotificationFilter filter = notificationFilter;
            if (filter == null) {
                return 1;
            }
            return filter.matches(parseNotification(MAPPER.readTree(notificationJson))) ? 1 : 0;
        } catch (Throwable error) {
            pendingError.set(error);
            throw new CallbackFailure(messageOf(error));
        }
    }

    public void onNotification(String notificationJson) {
        try {
            Consumer<Notification> consumer = notificationConsumer;
            if (consumer != null) {
                consumer.accept(parseNotification(MAPPER.readTree(notificationJson)));
            }
        } catch (Throwable error) {
            pendingError.set(error);
            throw new CallbackFailure(messageOf(error));
        }
    }

    public boolean filterEnabled() {
        return notificationFilter != null;
    }

    Throwable takeError() {
        return pendingError.getAndSet(null);
    }

    public RuntimeException rethrow(NativeCallbackError fallback) {
        Throwable error = takeError();
        if (error instanceof RuntimeException runtime) {
            return runtime;
        }
        if (error instanceof Error failure) {
            throw failure;
        }
        if (error != null) {
            return new HarnessException(messageOf(error), error);
        }
        return fallback;
    }

    private static Notification parseNotification(JsonNode node) {
        String method = node.path("method").asText();
        JsonNode payload = node.get("payload");
        ObjectNode object = payload != null && payload.isObject()
                ? (ObjectNode) payload.deepCopy() : JSON.objectNode();
        return new Notification(method, object);
    }

    public static String messageOf(Throwable error) {
        if (error == null) {
            return "callback failed";
        }
        String message = error.getMessage();
        return message == null ? error.toString() : message;
    }

    private static final class CallbackFailure extends RuntimeException {
        CallbackFailure(String message) {
            super(message);
        }
    }
}
