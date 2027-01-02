package io.github.lanshi17.ohmyagent.sdk.runtime;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.NullNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.HarnessTimeoutException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.JsonRpcException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.SdkProtocolException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.TransportClosedException;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.ValidationException;

import java.io.File;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.Locale;

/** JNI bridge over the stable C ABI in interfaces/c. */
public final class NativeBridge {
    private static final ObjectMapper MAPPER = new ObjectMapper();
    private static final JsonNodeFactory JSON = JsonNodeFactory.instance;

    private NativeBridge() {
    }

    static {
        loadNativeLibrary();
    }

    private static void loadNativeLibrary() {
        String explicit = System.getProperty("oh.my.agent.sdk.native");
        if (explicit != null && !explicit.isBlank()) {
            System.load(new File(explicit).getAbsolutePath());
            return;
        }
        String directory = System.getProperty("oh.my.agent.sdk.native.dir");
        if (directory != null && !directory.isBlank()) {
            File candidate = new File(directory, System.mapLibraryName("oh_my_agent_sdk_jni"));
            if (candidate.isFile()) {
                System.load(candidate.getAbsolutePath());
                return;
            }
        }
        try {
            System.loadLibrary("oh_my_agent_sdk_jni");
            return;
        } catch (UnsatisfiedLinkError ignored) {
        }
        String os = System.getProperty("os.name", "").toLowerCase(Locale.ROOT);
        String arch = System.getProperty("os.arch", "").toLowerCase(Locale.ROOT);
        String platform = platformTag(os, arch);
        String libraryName = System.mapLibraryName("oh_my_agent_sdk_jni");
        InputStream tagged = NativeBridge.class.getResourceAsStream(
                "/native/" + platform + "/" + libraryName);
        final InputStream input = tagged != null
                ? tagged : NativeBridge.class.getResourceAsStream("/native/" + libraryName);
        if (input == null) {
            throw new UnsatisfiedLinkError(
                    "Native library " + libraryName
                            + " not found; build the JNI binding or set oh.my.agent.sdk.native");
        }
        try (input) {
            Path extracted = Files.createTempFile("oh_my_agent_sdk_jni", ".so");
            Files.copy(input, extracted, StandardCopyOption.REPLACE_EXISTING);
            extracted.toFile().deleteOnExit();
            System.load(extracted.toAbsolutePath().toString());
        } catch (Exception error) {
            throw new UnsatisfiedLinkError(
                    "Unable to load oh_my_agent_sdk_jni: " + error.getMessage());
        }
    }

    private static String platformTag(String os, String arch) {
        String osPart = os.contains("linux") ? "linux"
                : os.contains("mac") || os.contains("darwin") ? "macos"
                : os.contains("windows") ? "windows" : os.replace(' ', '-');
        String archPart = switch (arch) {
            case "amd64", "x86_64" -> osPart.equals("windows") ? "x64" : "x86_64";
            case "aarch64", "arm64" -> osPart.equals("windows") ? "arm64" : "aarch64";
            default -> arch;
        };
        return osPart + "-" + archPart;
    }

    // ---- native entry points ----
    private static native int nativeAbiVersion();
    private static native String nativeVersion();
    private static native boolean nativeCancellationIsSet(long handle);
    private static native boolean nativeCancellationWait(long handle, double timeoutSeconds);
    private static native void nativeCancellationSet(long handle);
    private static native String nativeClientCreate(String configJson, NativeCallbackContext callbacks,
                                                    boolean hasUserQuestion);
    private static native String nativeClientStart(long handle);
    private static native String nativeClientClose(long handle);
    private static native String nativeClientDestroy(long handle);
    private static native String nativeClientInitialize(long handle, String optionsJson);
    private static native String nativeClientSessionPrompt(long handle, String requestJson,
                                                           NativeCallbackContext observer,
                                                           long subscriptionHandle);
    private static native String nativeClientResumeSession(long handle, String requestJson);
    private static native String nativeClientSessionQuery(long handle, String requestJson);
    private static native String nativeClientGetWorkingDirectory(long handle, String sessionId);
    private static native String nativeClientSetWorkingDirectory(long handle, String sessionId, String path);
    private static native String nativeClientRequest(long handle, String method, String paramsJson,
                                                     boolean hasTimeout, double timeoutSeconds,
                                                     NativeCallbackContext observer,
                                                     long subscriptionHandle);
    private static native String nativeClientNotify(long handle, String method, String paramsJson);
    private static native String nativeClientNextNotification(long handle);
    private static native String nativeClientSubscriptionCreate(long clientHandle, String sessionId,
                                                               NativeCallbackContext callbacks);
    private static native String nativeSubscriptionNext(long handle, boolean hasTimeout,
                                                        double timeoutSeconds);
    private static native String nativeSubscriptionDestroy(long handle);
    private static native String nativeClientNextRequest(long handle);
    private static native String nativeClientRespond(long handle, String requestIdJson, String resultJson);
    private static native String nativeClientRespondError(long handle, String requestIdJson, int code,
                                                          String message, String dataJson);
    private static native String nativeClientSavedRoute(long handle, boolean hasTimeout,
                                                        double timeoutSeconds);
    private static native String nativeClientSetRequestTimeout(long handle, boolean hasValue,
                                                               double timeoutSeconds);
    private static native String nativeClientIsRunning(long handle);
    private static native String nativeClientProcessId(long handle);
    private static native String nativeClientPendingRequestCount(long handle);
    private static native String nativeClientActiveSubscriptionCount(long handle);
    private static native String nativeClientPendingNotificationCount(long handle);
    private static native String nativeHarnessCreate(String configJson, NativeCallbackContext callbacks,
                                                     boolean hasUserQuestion);
    private static native String nativeHarnessStart(long handle);
    private static native String nativeHarnessClose(long handle);
    private static native String nativeHarnessDestroy(long handle);
    private static native String nativeHarnessClient(long handle);
    private static native String nativeHarnessStartSession(long handle, String sessionId);
    private static native String nativeHarnessResumeSession(long handle, String sessionId,
                                                            String optionsJson);
    private static native String nativeHarnessRun(long handle, String requestJson,
                                                  NativeCallbackContext observer);
    private static native String nativeSessionId(long handle);
    private static native String nativeSessionGetWorkingDirectory(long handle);
    private static native String nativeSessionSetWorkingDirectory(long handle, String path);
    private static native String nativeSessionRun(long handle, String requestJson,
                                                  NativeCallbackContext observer);
    private static native String nativeSessionDestroy(long handle);

    // ---- envelope decoding ----
    private static JsonNode decode(String envelope) {
        JsonNode root;
        try {
            root = MAPPER.readTree(envelope);
        } catch (Exception error) {
            throw new HarnessException("invalid native response", error);
        }
        if (root.path("ok").asBoolean(false)) {
            JsonNode value = root.get("value");
            return value == null ? NullNode.instance : value;
        }
        JsonNode error = root.path("error");
        int code = error.path("code").asInt(10);
        int jsonrpcCode = error.path("jsonrpcCode").asInt(0);
        String message = error.path("message").asText("native call failed");
        JsonNode data = error.get("data");
        throw mapError(code, jsonrpcCode, message, data == null ? NullNode.instance : data);
    }

    private static RuntimeException mapError(int code, int jsonrpcCode, String message, JsonNode data) {
        return switch (code) {
            case 2 -> new TransportClosedException(message);
            case 3 -> new ValidationException(message);
            case 4 -> new HarnessTimeoutException(message);
            case 5 -> new SdkProtocolException(message);
            case 6 -> new JsonRpcException(Integer.valueOf(jsonrpcCode), message, data);
            case 7 -> new IllegalArgumentException(message);
            case 9 -> new NativeCallbackError(message);
            default -> new HarnessException(message);
        };
    }

    public static int abiVersion() {
        return nativeAbiVersion();
    }

    public static String version() {
        return nativeVersion();
    }

    public static boolean cancellationIsSet(long handle) {
        return nativeCancellationIsSet(handle);
    }

    public static boolean cancellationWait(long handle, double timeoutSeconds) {
        return nativeCancellationWait(handle, timeoutSeconds);
    }

    public static void cancellationSet(long handle) {
        nativeCancellationSet(handle);
    }

    public static long clientCreate(String configJson, NativeCallbackContext callbacks, boolean hasUserQuestion) {
        return decode(nativeClientCreate(configJson, callbacks, hasUserQuestion)).asLong();
    }

    public static void clientStart(long handle) {
        decode(nativeClientStart(handle));
    }

    public static void clientClose(long handle) {
        decode(nativeClientClose(handle));
    }

    public static void clientDestroyQuietly(long handle) {
        try {
            decode(nativeClientDestroy(handle));
        } catch (Throwable ignored) {
        }
    }

    public static JsonNode clientInitialize(long handle, String optionsJson) {
        return decode(nativeClientInitialize(handle, optionsJson));
    }

    public static String clientSessionPrompt(long handle, String requestJson, NativeCallbackContext observer,
                                      long subscriptionHandle) {
        return decode(nativeClientSessionPrompt(handle, requestJson, observer, subscriptionHandle)).asText();
    }

    public static void clientResumeSession(long handle, String requestJson) {
        decode(nativeClientResumeSession(handle, requestJson));
    }

    public static JsonNode clientSessionQuery(long handle, String requestJson) {
        return decode(nativeClientSessionQuery(handle, requestJson));
    }

    public static String clientGetWorkingDirectory(long handle, String sessionId) {
        return decode(nativeClientGetWorkingDirectory(handle, sessionId)).asText();
    }

    public static String clientSetWorkingDirectory(long handle, String sessionId, String path) {
        return decode(nativeClientSetWorkingDirectory(handle, sessionId, path)).asText();
    }

    public static JsonNode clientRequest(long handle, String method, String paramsJson, boolean hasTimeout,
                                  double timeoutSeconds, NativeCallbackContext observer,
                                  long subscriptionHandle) {
        return decode(nativeClientRequest(handle, method, paramsJson, hasTimeout, timeoutSeconds,
                observer, subscriptionHandle));
    }

    public static void clientNotify(long handle, String method, String paramsJson) {
        decode(nativeClientNotify(handle, method, paramsJson));
    }

    public static JsonNode clientNextNotification(long handle) {
        return decode(nativeClientNextNotification(handle));
    }

    public static long clientSubscriptionCreate(long clientHandle, String sessionId,
                                         NativeCallbackContext callbacks) {
        return decode(nativeClientSubscriptionCreate(clientHandle, sessionId, callbacks)).asLong();
    }

    public static JsonNode subscriptionNext(long handle, boolean hasTimeout, double timeoutSeconds) {
        return decode(nativeSubscriptionNext(handle, hasTimeout, timeoutSeconds));
    }

    public static void subscriptionDestroyQuietly(long handle) {
        try {
            decode(nativeSubscriptionDestroy(handle));
        } catch (Throwable ignored) {
        }
    }

    public static JsonNode clientNextRequest(long handle) {
        return decode(nativeClientNextRequest(handle));
    }

    public static void clientRespond(long handle, String requestIdJson, String resultJson) {
        decode(nativeClientRespond(handle, requestIdJson, resultJson));
    }

    public static void clientRespondError(long handle, String requestIdJson, int code,
                                   String message, String dataJson) {
        decode(nativeClientRespondError(handle, requestIdJson, code, message, dataJson));
    }

    public static JsonNode clientSavedRoute(long handle, boolean hasTimeout, double timeoutSeconds) {
        return decode(nativeClientSavedRoute(handle, hasTimeout, timeoutSeconds));
    }

    public static void clientSetRequestTimeout(long handle, boolean hasValue, double timeoutSeconds) {
        decode(nativeClientSetRequestTimeout(handle, hasValue, timeoutSeconds));
    }

    public static boolean clientIsRunning(long handle) {
        return decode(nativeClientIsRunning(handle)).asBoolean();
    }

    public static long clientProcessId(long handle) {
        return decode(nativeClientProcessId(handle)).asLong();
    }

    public static int clientPendingRequestCount(long handle) {
        return decode(nativeClientPendingRequestCount(handle)).asInt();
    }

    public static int clientActiveSubscriptionCount(long handle) {
        return decode(nativeClientActiveSubscriptionCount(handle)).asInt();
    }

    public static int clientPendingNotificationCount(long handle) {
        return decode(nativeClientPendingNotificationCount(handle)).asInt();
    }

    public static long harnessCreate(String configJson, NativeCallbackContext callbacks,
                              boolean hasUserQuestion) {
        return decode(nativeHarnessCreate(configJson, callbacks, hasUserQuestion)).asLong();
    }

    public static void harnessStart(long handle) {
        decode(nativeHarnessStart(handle));
    }

    public static void harnessClose(long handle) {
        decode(nativeHarnessClose(handle));
    }

    public static void harnessDestroyQuietly(long handle) {
        try {
            decode(nativeHarnessDestroy(handle));
        } catch (Throwable ignored) {
        }
    }

    public static long harnessClient(long handle) {
        return decode(nativeHarnessClient(handle)).asLong();
    }

    public static long harnessStartSession(long handle, String sessionId) {
        return decode(nativeHarnessStartSession(handle, sessionId)).asLong();
    }

    public static long harnessResumeSession(long handle, String sessionId, String optionsJson) {
        return decode(nativeHarnessResumeSession(handle, sessionId, optionsJson)).asLong();
    }

    public static JsonNode harnessRun(long handle, String requestJson, NativeCallbackContext observer) {
        return decode(nativeHarnessRun(handle, requestJson, observer));
    }

    public static String sessionId(long handle) {
        return decode(nativeSessionId(handle)).asText();
    }

    public static String sessionGetWorkingDirectory(long handle) {
        return decode(nativeSessionGetWorkingDirectory(handle)).asText();
    }

    public static String sessionSetWorkingDirectory(long handle, String path) {
        return decode(nativeSessionSetWorkingDirectory(handle, path)).asText();
    }

    public static JsonNode sessionRun(long handle, String requestJson, NativeCallbackContext observer) {
        return decode(nativeSessionRun(handle, requestJson, observer));
    }

    public static void sessionDestroyQuietly(long handle) {
        try {
            decode(nativeSessionDestroy(handle));
        } catch (Throwable ignored) {
        }
    }
}
