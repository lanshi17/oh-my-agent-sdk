package io.github.lanshi17.ohmyagent.sdk.testing;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.ArrayNode;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.NullNode;
import com.fasterxml.jackson.databind.node.ObjectNode;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.UUID;

/**
 * Scriptable fake dsh-pi runtime for Java SDK tests.
 *
 * The launcher script passes the scenario as argv[0] and the original launcher
 * arguments after it. Protocol frames use newline-delimited JSON over stdio.
 */
public final class FakeRuntime {
    private static final ObjectMapper MAPPER = new ObjectMapper();
    private static final JsonNodeFactory JSON = JsonNodeFactory.instance;

    private final String scenario;
    private final Map<String, JsonNode> pendingQuestions = new LinkedHashMap<>();
    private long questionSerial;
    private long replies;
    private JsonNode capabilities;

    private FakeRuntime(String scenario) {
        this.scenario = scenario;
    }

    public static void main(String[] args) throws Exception {
        if (args.length < 1) {
            System.err.println("fake runtime requires a scenario");
            System.exit(2);
        }
        String scenario = args[0];
        String[] launcherArgs = Arrays.copyOfRange(args, 1, args.length);
        if (Arrays.equals(launcherArgs, new String[]{"data", "models"})) {
            handleDataModels();
            return;
        }
        if (System.getenv("ARGV_DUMP") != null) {
            ObjectNode dump = MAPPER.createObjectNode();
            ArrayNode argv = dump.putArray("argv");
            for (String arg : launcherArgs) {
                argv.add(arg);
            }
            putEnv(dump, "DSH_HOME");
            putEnv(dump, "DSH_CORDIS_CONFIG");
            writeJson(Path.of(System.getenv("ARGV_DUMP")), dump);
        }
        if (System.getenv("CWD_DUMP") != null) {
            ObjectNode dump = MAPPER.createObjectNode();
            dump.put("process", Path.of("").toAbsolutePath().toString());
            if (System.getenv("DSH_CWD") == null) {
                dump.putNull("environment");
            } else {
                dump.put("environment", System.getenv("DSH_CWD"));
            }
            writeJson(Path.of(System.getenv("CWD_DUMP")), dump);
        }
        FakeRuntime runtime = new FakeRuntime(scenario);
        switch (scenario) {
            case "crash" -> {
                System.err.println("fatal bridge exploded");
                System.err.flush();
                System.exit(42);
            }
            case "hang-init" -> {
                System.err.println("bridge is still starting");
                System.err.flush();
                Thread.sleep(60_000);
            }
            case "stderr-lines" -> {
                System.err.println("dsh: fatal load failure: TypeError: boom");
                System.err.println("    at node:internal/deps/undici/undici:6933:28");
                System.err.flush();
                System.exit(1);
            }
            default -> {
                if (System.getenv("STDOUT_NOISE") != null) {
                    System.out.println("node warning: experimental loader");
                    System.out.flush();
                }
                runtime.readLoop();
                if (scenario.equals("quiesce")) {
                    try {
                        Thread.sleep(50);
                    } catch (InterruptedException ignored) {
                        Thread.currentThread().interrupt();
                    }
                    String marker = System.getenv("QUIESCED_MARKER");
                    if (marker != null) {
                        Files.writeString(Path.of(marker), "quiesced", StandardCharsets.UTF_8);
                    }
                }
            }
        }
    }

    private static void handleDataModels() throws IOException {
        if (System.getenv("DATA_MODELS_FAIL") != null) {
            System.exit(2);
        }
        String log = System.getenv("DATA_MODELS_LOG");
        if (log != null) {
            Files.writeString(Path.of(log), "called", StandardCharsets.UTF_8);
        }
        String models = System.getenv("FAKE_MODELS");
        System.out.println(models == null ? "[]" : models);
        System.out.flush();
    }

    private static void putEnv(ObjectNode dump, String key) {
        String value = System.getenv(key);
        if (value == null) {
            dump.putNull(key);
        } else {
            dump.put(key, value);
        }
    }

    private void readLoop() {
        try (BufferedReader reader = new BufferedReader(
                new InputStreamReader(System.in, StandardCharsets.UTF_8))) {
            String line;
            while ((line = reader.readLine()) != null) {
                if (line.isBlank()) {
                    continue;
                }
                if (System.getenv("REQUEST_LOG") != null) {
                    Files.writeString(Path.of(System.getenv("REQUEST_LOG")), line + "\n",
                            StandardCharsets.UTF_8,
                            java.nio.file.StandardOpenOption.CREATE,
                            java.nio.file.StandardOpenOption.APPEND);
                }
                ObjectNode frame = (ObjectNode) MAPPER.readTree(line);
                boolean keepGoing = switch (scenario) {
                    case "queries" -> handleQueries(frame);
                    case "emit" -> handleEmit(frame);
                    case "bridge", "bridge-requests", "approval", "resume", "directory",
                         "launch", "turn-events", "subagent-basic", "subagent-tree", "late-idle",
                         "questions", "hang-shutdown", "quiesce", "reject-init",
                         "malformed-turn", "ignore-other" ->
                            handleGeneral(frame);
                    default -> throw new IOException("unknown fake runtime scenario: " + scenario);
                };
                if (!keepGoing) {
                    return;
                }
            }
        } catch (Exception error) {
            error.printStackTrace(System.err);
            System.exit(1);
        }
    }

    // ---------------------------------------------------------------------
    // Shared general scenarios
    // ---------------------------------------------------------------------

    private int turnCounter;
    private final Map<String, String> directories = new LinkedHashMap<>();
    private String originDirectory;

    private boolean handleGeneral(ObjectNode frame) throws IOException {
        String method = frame.path("method").asText("");
        JsonNode params = frame.path("params");
        switch (scenario) {
            case "bridge" -> {
                return handleBridge(frame, method, params);
            }
            case "bridge-requests" -> {
                return handleBridgeRequests(frame, method, params);
            }
            case "approval" -> {
                return handleApproval(frame, method, params);
            }
            case "resume" -> {
                return handleResume(frame, method, params);
            }
            case "directory" -> {
                return handleDirectory(frame, method, params);
            }
            case "launch" -> {
                if (method.equals("initialize")) {
                    if (System.getenv("INIT_DUMP") != null) {
                        writeJson(Path.of(System.getenv("INIT_DUMP")), params);
                    }
                    sendResult(frame, object().set("serverInfo", object()
                            .put("name", "dsh-pi-runtime")));
                } else if (method.equals("shutdown")) {
                    sendResult(frame, object());
                    return false;
                }
                return true;
            }
            case "turn-events" -> {
                return handleTurnEvents(frame, method, params);
            }
            case "subagent-basic" -> {
                return handleSubagentBasic(frame, method, params);
            }
            case "subagent-tree" -> {
                return handleSubagentTree(frame, method, params);
            }
            case "late-idle" -> {
                return handleLateIdle(frame, method, params);
            }
            case "questions" -> {
                return handleQuestions(frame, method, params);
            }
            case "malformed-turn" -> {
                if (method.equals("initialize")) {
                    sendResult(frame, object().set("serverInfo", object().put("name", "fake-runtime")));
                } else if (method.equals("session/query")) {
                    String sessionId = params.path("sessionId").asText();
                    sendNotification("session.event", object().put("sessionId", sessionId)
                            .set("event", event("agent/inbox/spliced",
                                    "{\"inserted\":[{\"id\":\"message-1\"}]}")));
                    sendResult(frame, object().put("kind", "prompt").put("messageId", "message-1"));
                    sendEvent(sessionId, "turn/end", "{\"turn\":1,\"reason\":{}}");
                    sendNotification("session.status", object()
                            .put("sessionId", sessionId).put("status", "idle"));
                } else if (method.equals("shutdown")) {
                    sendResult(frame, object());
                    return false;
                }
                return true;
            }
            case "ignore-other" -> {
                if (method.equals("initialize")) {
                    sendResult(frame, object().set("serverInfo", object().put("name", "fake-runtime")));
                } else if (method.equals("session/query")) {
                    String sessionId = params.path("sessionId").asText();
                    sendEvent("other", "assistant/message", """
                            {"content":[{"type":"text","text":"wrong session"}]}
                            """);
                    sendNotification("session.status", object()
                            .put("sessionId", "other").put("status", "idle"));
                    sendNotification("session.event", object().put("sessionId", sessionId)
                            .set("event", event("agent/inbox/spliced",
                                    "{\"inserted\":[{\"id\":\"message-1\"}]}")));
                    sendNotification("session.status", object()
                            .put("sessionId", sessionId).put("status", "running"));
                    sendResult(frame, object().put("kind", "prompt").put("messageId", "message-1"));
                    sendEvent(sessionId, "assistant/message", """
                            {"content":[{"type":"text","text":"right session"}]}
                            """);
                    sendNotification("session.status", object()
                            .put("sessionId", sessionId).put("status", "idle"));
                } else if (method.equals("shutdown")) {
                    sendResult(frame, object());
                    return false;
                }
                return true;
            }
            case "hang-shutdown" -> {
                if (method.equals("initialize")) {
                    sendResult(frame, object().set("serverInfo", object().put("name", "fake-dsh")));
                } else if (method.equals("shutdown")) {
                    try {
                        Thread.sleep(60_000);
                    } catch (InterruptedException ignored) {
                        Thread.currentThread().interrupt();
                    }
                }
                return true;
            }
            case "quiesce" -> {
                if (method.equals("initialize")) {
                    sendResult(frame, object().set("serverInfo", object().put("name", "fake-dsh")));
                } else if (method.equals("shutdown")) {
                    sendResult(frame, object());
                    return false;
                }
                return true;
            }
            case "reject-init" -> {
                if (method.equals("initialize")) {
                    System.err.println("initialize diagnostic");
                    System.err.flush();
                    sendError(frame, -32000, "bad initialize", null);
                } else if (method.equals("shutdown")) {
                    sendResult(frame, object());
                    return false;
                }
                return true;
            }
            default -> {
                return true;
            }
        }
    }

    private boolean handleBridge(ObjectNode frame, String method, JsonNode params) throws IOException {
        switch (method) {
            case "initialize" -> {
                if (System.getenv("INIT_DUMP") != null) {
                    writeJson(Path.of(System.getenv("INIT_DUMP")), params);
                }
                if (System.getenv("ENV_DUMP") != null) {
                    ObjectNode dump = object();
                    for (String key : List.of("DEEPSEEK_API_KEY", "DEEPSEEK_BASE_URL", "DSH_CWD",
                            "DSH_SESSION_ROOT", "DSH_CORDIS_CONFIG")) {
                        if (System.getenv(key) == null) {
                            dump.putNull(key);
                        } else {
                            dump.put(key, System.getenv(key));
                        }
                    }
                    writeJson(Path.of(System.getenv("ENV_DUMP")), dump);
                }
                sendResult(frame, object().set("serverInfo",
                        object().put("name", "fake-dsh")));
                if (System.getenv("BRIDGE_REQUEST") != null) {
                    sendIncoming("bridge-req-1", "llm.request",
                            object().put("requestId", "req-1").put("sessionId", "main")
                                    .put("model", "dsagent").set("messages", array()));
                }
            }
            case "session/prompt" -> {
                if (System.getenv("BRIDGE_ACCEPTED_FALSE") != null) {
                    sendResult(frame, object().put("accepted", false));
                } else {
                    sendNotification("llm/request", object().put("requestId", "req-1")
                            .put("sessionId", params.path("sessionId").asText())
                            .put("model", "dsagent").set("messages", array()));
                    sendResult(frame, object().put("messageId", "message-1"));
                }
            }
            case "emit-first", "emit-second" -> sendNotification("tick",
                    object().put("source", method));
            case "shutdown" -> {
                sendResult(frame, object());
                return false;
            }
            default -> {
                return true;
            }
        }
        return true;
    }

    private boolean handleBridgeRequests(ObjectNode frame, String method, JsonNode params)
            throws IOException {
        if (method.equals("initialize")) {
            sendResult(frame, object().set("serverInfo", object().put("name", "fake-dsh")));
            sendIncoming("bridge-req-1", "llm.request", object()
                    .put("requestId", "req-1").put("sessionId", "main")
                    .put("model", "dsagent").set("messages", array()));
        } else if (method.equals("shutdown")) {
            sendResult(frame, object());
            return false;
        } else if (frame.has("id") && !frame.has("method")) {
            ObjectNode paramsOut = object();
            paramsOut.set("result", frame.get("result"));
            sendNotification("response/seen", paramsOut);
        }
        return true;
    }

    private boolean handleApproval(ObjectNode frame, String method, JsonNode params)
            throws IOException {
        if (method.equals("initialize")) {
            sendResult(frame, object().set("serverInfo", object().put("name", "test")));
            sendNotification("capability", params.deepCopy());
            if (params.path("approvalRequests").asBoolean(false)) {
                sendIncoming("ask", "approval/request", object()
                        .put("sessionId", "main").put("toolName", "bash").put("reason", "write"));
            }
        } else if (frame.has("id") && !frame.has("method")
                && "ask".equals(frame.get("id").asText(""))) {
            sendNotification("decision", frame.get("result"));
        } else if (method.equals("shutdown")) {
            sendResult(frame, object());
            return false;
        }
        return true;
    }

    private boolean handleResume(ObjectNode frame, String method, JsonNode params)
            throws IOException {
        if (method.equals("initialize")) {
            sendResult(frame, object().set("serverInfo", object().put("name", "fake-runtime")));
        } else if (method.equals("session/resume")) {
            if ("missing".equals(System.getenv("OUTCOME"))) {
                sendError(frame, -32603, "session not found", null);
            } else {
                sendResult(frame, object());
            }
        } else if (method.equals("shutdown")) {
            sendResult(frame, object());
            return false;
        }
        return true;
    }

    private boolean handleDirectory(ObjectNode frame, String method, JsonNode params)
            throws IOException {
        switch (method) {
            case "initialize" -> {
                originDirectory = params.path("cwd").asText();
                sendResult(frame, object().set("serverInfo",
                        object().put("name", "directory-runtime").put("version", "1")));
            }
            case "session/working-directory/get" -> {
                String sessionId = params.path("sessionId").asText();
                sendResult(frame, object().put("cwd",
                        directories.getOrDefault(sessionId, originDirectory)));
            }
            case "session/working-directory/set" -> {
                String path = params.path("path").asText();
                if (Path.of(path).isAbsolute()) {
                    throw new AssertionError("client must preserve relative paths");
                }
                String sessionId = params.path("sessionId").asText();
                String previous = directories.getOrDefault(sessionId, originDirectory);
                Path current = Path.of(previous).resolve(path).normalize();
                directories.put(sessionId, current.toString());
                if (path.equals("malformed")) {
                    sendResult(frame, object().put("cwd", 7));
                } else {
                    sendResult(frame, object().put("cwd", current.toString()));
                }
            }
            case "shutdown" -> {
                sendResult(frame, object());
                return false;
            }
            default -> {
            }
        }
        return true;
    }

    private boolean handleTurnEvents(ObjectNode frame, String method, JsonNode params)
            throws IOException {
        if (method.equals("initialize")) {
            if (System.getenv("INIT_DUMP") != null) {
                writeJson(Path.of(System.getenv("INIT_DUMP")), params);
            }
            if (System.getenv("ENV_DUMP") != null) {
                ObjectNode dump = object();
                for (String key : List.of("DEEPSEEK_API_KEY", "DEEPSEEK_BASE_URL", "DSH_CWD",
                        "DSH_SESSION_ROOT", "DSH_CORDIS_CONFIG")) {
                    if (System.getenv(key) == null) {
                        dump.putNull(key);
                    } else {
                        dump.put(key, System.getenv(key));
                    }
                }
                writeJson(Path.of(System.getenv("ENV_DUMP")), dump);
            }
            sendResult(frame, object().set("serverInfo",
                    object().put("name", "fake-runtime")));
        } else if (method.equals("session/query")) {
            String sessionId = params.path("sessionId").asText();
            sendNotification("session.event", object().put("sessionId", sessionId)
                    .set("event", event("agent/inbox/spliced", "{\"target\":\"next-turn\",\"start\":0,\"inserted\":[{\"id\":\"message-1\"}]}")));
            sendNotification("session.status", object()
                    .put("sessionId", sessionId).put("status", "running"));
            sendResult(frame, object().put("kind", "prompt").put("messageId", "message-1"));
            sendEvent(sessionId, "tool/result", """
                    {"turn":1,"step":1,"message":{"source":{"kind":"tool","callId":"native-call"},
                    "content":[{"type":"tool-result","toolCallId":"native-call",
                    "content":[{"type":"text","text":"Error: blocked by policy"}],"isError":true}],
                    "role":"user","id":"native-result"},
                    "error":{"name":"AutoReviewDeniedError","code":"AUTO_REVIEW_DENIED",
                    "reason":" native raw\\nreason "}}
                    """);
            sendEvent(sessionId, "tool/ptc-dispatch-start", """
                    {"rootCallId":"run-code-call","parentCallId":"run-code-call",
                    "subCallId":"run-code-call:ptc:1","name":"bash",
                    "arguments":{"command":"git push --force"}}
                    """);
            sendEvent(sessionId, "tool/ptc-dispatch", """
                    {"rootCallId":"run-code-call","parentCallId":"run-code-call",
                    "subCallId":"run-code-call:ptc:1","name":"bash",
                    "arguments":{"command":"git push --force"},"isError":true,
                    "content":[{"type":"text","text":"Error: blocked by policy"}],
                    "meta":{"cwd":"/selected","path":"/selected/note.txt","view":{"line":3}},
                    "error":{"name":"AutoReviewDeniedError","code":"AUTO_REVIEW_DENIED",
                    "reason":" ptc raw\\nreason "}}
                    """);
            sendEvent(sessionId, "assistant/message", """
                    {"message":{"role":"assistant","content":[{"type":"text","text":"hello from runtime"}]}}
                    """);
            sendEvent(sessionId, "turn/end", """
                    {"turn":1,"reason":{"kind":"completed"}}
                    """);
            sendEvent(sessionId, "turn/end", """
                    {"turn":2,"reason":{"kind":"max-tokens"}}
                    """);
            sendNotification("session.status", object()
                    .put("sessionId", sessionId).put("status", "idle"));
        } else if (method.equals("shutdown")) {
            sendResult(frame, object());
            return false;
        }
        return true;
    }

    private boolean handleSubagentBasic(ObjectNode frame, String method, JsonNode params)
            throws IOException {
        if (method.equals("initialize")) {
            sendResult(frame, object().set("serverInfo", object().put("name", "fake-runtime")));
        } else if (method.equals("session/query")) {
            String sessionId = params.path("sessionId").asText();
            sendNotification("session.event", object().put("sessionId", sessionId)
                    .set("event", event("agent/inbox/spliced",
                            "{\"target\":\"next-turn\",\"start\":0,\"inserted\":[{\"id\":\"message-1\"}]}")));
            sendNotification("session.status", object()
                    .put("sessionId", sessionId).put("status", "running"));
            sendResult(frame, object().put("kind", "prompt").put("messageId", "message-1"));
            sendNotification("subagent.started", object()
                    .put("parentSessionId", sessionId).put("childSessionId", "child"));
            sendNotification("session.status", object()
                    .put("sessionId", sessionId).put("status", "idle"));
        } else if (method.equals("shutdown")) {
            sendResult(frame, object());
            return false;
        }
        return true;
    }

    private boolean handleSubagentTree(ObjectNode frame, String method, JsonNode params)
            throws IOException {
        if (method.equals("initialize")) {
            sendResult(frame, object().set("serverInfo", object().put("name", "fake-runtime")));
        } else if (method.equals("session/query")) {
            String root = params.path("sessionId").asText();
            sendNotification("session.event", object().put("sessionId", root)
                    .set("event", event("agent/inbox/spliced",
                            "{\"target\":\"next-turn\",\"start\":0,\"inserted\":[{\"id\":\"message-1\"}]}")));
            sendNotification("session.status", object().put("sessionId", root).put("status", "running"));
            sendResult(frame, object().put("kind", "prompt").put("messageId", "message-1"));
            sendNotification("subagent.started", object()
                    .put("parentSessionId", root).put("childSessionId", "child"));
            sendEvent("child", "assistant/message", """
                    {"content":[{"type":"text","text":"child response"}]}
                    """);
            sendNotification("subagent.started", object()
                    .put("parentSessionId", "child").put("childSessionId", "grandchild"));
            sendEvent("grandchild", "assistant/message", """
                    {"content":[{"type":"text","text":"grandchild response"}]}
                    """);
            sendNotification("subagent.finished", object()
                    .put("parentSessionId", "child").put("childSessionId", "grandchild")
                    .put("status", "ok"));
            sendNotification("subagent.finished", object()
                    .put("parentSessionId", root).put("childSessionId", "child")
                    .put("status", "ok"));
            sendEvent(root, "assistant/message", """
                    {"content":[{"type":"text","text":"root response"}]}
                    """);
            sendNotification("session.status", object().put("sessionId", root).put("status", "idle"));
        } else if (method.equals("shutdown")) {
            sendResult(frame, object());
            return false;
        }
        return true;
    }

    private boolean handleLateIdle(ObjectNode frame, String method, JsonNode params)
            throws IOException {
        if (method.equals("initialize")) {
            sendResult(frame, object().set("serverInfo", object().put("name", "fake-runtime")));
        } else if (method.equals("session/query")) {
            turnCounter++;
            String sessionId = params.path("sessionId").asText();
            String messageId = "message-" + turnCounter;
            sendNotification("session.event", object().put("sessionId", sessionId)
                    .set("event", event("agent/inbox/spliced",
                            "{\"target\":\"next-turn\",\"start\":0,\"inserted\":[{\"id\":\"" + messageId + "\"}]}")));
            sendNotification("session.status", object().put("sessionId", sessionId).put("status", "running"));
            sendResult(frame, object().put("kind", "prompt").put("messageId", messageId));
            if (turnCounter == 1) {
                sendEvent(sessionId, "assistant/message", """
                        {"content":[{"type":"text","text":"first"}]}
                        """);
                sendNotification("session.status", object()
                        .put("sessionId", sessionId).put("status", "idle"));
            } else {
                try {
                    Thread.sleep(50);
                } catch (InterruptedException ignored) {
                    Thread.currentThread().interrupt();
                }
                sendEvent(sessionId, "assistant/message", """
                        {"content":[{"type":"text","text":"second"}]}
                        """);
                sendNotification("session.status", object()
                        .put("sessionId", sessionId).put("status", "idle"));
            }
        } else if (method.equals("shutdown")) {
            sendResult(frame, object());
            return false;
        }
        return true;
    }

    // ---------------------------------------------------------------------
    // User question scenario
    // ---------------------------------------------------------------------

    private boolean handleQuestions(ObjectNode frame, String method, JsonNode params)
            throws IOException {
        if (!frame.has("method") && frame.has("id")) {
            replies++;
            JsonNode original = pendingQuestions.remove(frame.get("id").asText());
            if (original != null) {
                ObjectNode result = object();
                result.set("answer", frame.get("result"));
                result.set("error", frame.get("error"));
                sendResultForId(original, result);
            }
            return true;
        }
        switch (method) {
            case "initialize" -> {
                capabilities = params.get("capabilities");
                sendResult(frame, object().set("serverInfo",
                        object().put("name", "question-peer").put("version", "1")));
            }
            case "ask" -> {
                questionSerial++;
                String wireId = "host-" + questionSerial;
                String requestId = params.has("requestId")
                        ? params.get("requestId").asText() : wireId;
                pendingQuestions.put(wireId, frame.get("id"));
                JsonNode questions = params.has("questions")
                        ? params.get("questions")
                        : MAPPER.readTree("""
                                [{"id":"format","question":"Which format?","detail":"Plan to review",
                                  "options":[{"label":"CSV"}],
                                  "intent":{"kind":"plan-review","approve":"CSV"}}]
                                """);
                ObjectNode requestParams = object();
                requestParams.put("requestId", requestId);
                requestParams.put("sessionId", "main");
                requestParams.set("questions", questions.deepCopy());
                sendIncoming(wireId, "user-question/ask", requestParams);
            }
            case "cancel" -> {
                sendNotification("user-question.cancelled", object()
                        .put("requestId", params.path("requestId").asText())
                        .put("sessionId", "main"));
                for (JsonNode original : new ArrayList<>(pendingQuestions.values())) {
                    sendResultForId(original, object().put("cancelled", true));
                }
                pendingQuestions.clear();
                sendResult(frame, object());
            }
            case "disconnect" -> {
                return false;
            }
            case "stats" -> {
                ObjectNode result = object();
                result.put("replies", replies);
                if (capabilities == null) {
                    result.putNull("capabilities");
                } else {
                    result.set("capabilities", capabilities.deepCopy());
                }
                sendResult(frame, result);
            }
            case "shutdown" -> {
                sendResult(frame, object());
                return false;
            }
            default -> {
            }
        }
        return true;
    }

    // ---------------------------------------------------------------------
    // Emit scenario used by subscription routing tests
    // ---------------------------------------------------------------------

    private boolean handleEmit(ObjectNode frame) throws IOException {
        String method = frame.path("method").asText("");
        JsonNode params = frame.path("params");
        switch (method) {
            case "initialize" -> sendResult(frame, object().set("serverInfo",
                    object().put("name", "emit-runtime")));
            case "emit" -> {
                JsonNode payload = params.get("frame");
                if (payload != null && payload.isObject()) {
                    send((ObjectNode) payload.deepCopy());
                }
            }
            case "sync" -> sendResult(frame, object());
            case "shutdown" -> {
                sendResult(frame, object());
                return false;
            }
            default -> {
            }
        }
        return true;
    }

    // ---------------------------------------------------------------------
    // Queries scenario (unified prompts, commands and run lifecycle)
    // ---------------------------------------------------------------------

    private long querySerial;
    private final List<PendingPlan> pendingPlans = new ArrayList<>();
    private final List<PendingAction> pendingCommands = new ArrayList<>();
    private final List<ObjectNode> pendingPrompts = new ArrayList<>();

    private record PendingPlan(ObjectNode frame, String identity) {
    }

    private record PendingAction(ObjectNode frame, long serial) {
    }

    private boolean handleQueries(ObjectNode frame) throws IOException {
        String method = frame.path("method").asText("");
        JsonNode params = frame.path("params");
        switch (method) {
            case "initialize" -> {
                if (System.getenv("INIT_DUMP") != null) {
                    writeJson(Path.of(System.getenv("INIT_DUMP")), params);
                }
                sendResult(frame, object().set("serverInfo", object().put("name", "query-peer")));
            }
            case "session/prompt" -> sendResult(frame, object().put("messageId", "literal-input"));
            case "session/query" -> {
                querySerial++;
                String text = inputText(params.path("contentBlocks"));
                String sessionId = params.path("sessionId").asText();
                switch (text) {
                    case "/plan hold" -> {
                        String identity = "plan-" + querySerial;
                        sendEvent(sessionId, "command/run", "{\"commandId\":\"" + identity + "\"}");
                        sendEvent(sessionId, "command/done",
                                "{\"commandId\":\"" + identity + "\",\"kind\":\"success\"}");
                        sendResult(frame, object().put("kind", "command")
                                .set("execution", object().put("commandId", identity)
                                        .set("result", object().put("kind", "success")
                                                .put("text", "Plan enabled"))));
                        pendingPlans.add(new PendingPlan(frame.deepCopy(), identity));
                    }
                    case "hold-command" -> pendingCommands.add(new PendingAction(frame.deepCopy(), querySerial));
                    case "/compact", "/plan Describe this image." -> command(frame, querySerial);
                    case "missing-run", "missing-done", "missing-both", "unrelated-done", "invalid-done" -> {
                        if (!text.equals("missing-run") && !text.equals("missing-both")) {
                            sendEvent(sessionId, "command/run", "{\"commandId\":\"silent\"}");
                        }
                        if (text.equals("invalid-done")) {
                            sendNotification("session.event", object().put("sessionId", sessionId)
                                    .set("event", event("command/done", "null")));
                        } else if (!text.equals("missing-done") && !text.equals("missing-both")) {
                            String commandId = text.equals("unrelated-done") ? "another-command" : "silent";
                            sendEvent(sessionId, "command/done",
                                    "{\"commandId\":\"" + commandId + "\",\"kind\":\"success\"}");
                        }
                        sendQueryCompleted(sessionId, "silent", "", "completed", null);
                        sendResult(frame, object().put("kind", "command")
                                .set("execution", object().put("commandId", "silent")
                                        .set("result", object().put("kind", "success"))));
                    }
                    case "rpc-error" -> sendError(frame, -32602, "query rejected", null);
                    case "custom-response" -> {
                        JsonNode response = MAPPER.readTree(System.getenv("QUERY_RESPONSE"));
                        if (response.isObject()) {
                            JsonNode execution = response.get("execution");
                            if (execution != null && execution.isObject()
                                    && execution.get("result") != null
                                    && execution.get("result").isObject()) {
                                JsonNode result = execution.get("result");
                                String commandId = execution.path("commandId").asText();
                                sendEvent(sessionId, "command/run",
                                        "{\"commandId\":\"" + commandId + "\"}");
                                if (!"late-done".equals(System.getenv("QUERY_LIFECYCLE"))) {
                                    sendEvent(sessionId, "command/done",
                                            commandDoneData(commandId, result));
                                }
                                String completionEnv = System.getenv("QUERY_COMPLETION");
                                JsonNode completion = completionEnv == null
                                        ? object() : MAPPER.readTree(completionEnv);
                                ObjectNode completionParams = object()
                                        .put("sessionId", sessionId)
                                        .put("commandId", commandId)
                                        .put("finalResponse", result.path("text").asText(""))
                                        .put("finishReason",
                                                "error".equals(result.path("kind").asText()) ? "error" : "completed");
                                if (completion.isObject()) {
                                    completionParams.setAll((ObjectNode) completion);
                                }
                                sendNotification("session.query.completed", completionParams);
                                if ("late-done".equals(System.getenv("QUERY_LIFECYCLE"))) {
                                    sendEvent(sessionId, "command/done",
                                            commandDoneData(commandId, result));
                                }
                            }
                        }
                        sendResult(frame, response);
                    }
                    case "bad-route" -> sendResult(frame, object().put("kind", "unknown"));
                    case "bad-execution" -> sendResult(frame, object().put("kind", "command")
                            .set("execution", object().put("commandId", "c")));
                    default -> {
                        ObjectNode result = object().put("kind", "prompt")
                                .put("messageId", "input-" + querySerial);
                        if (text.equals("fast-prompt")) {
                            receipt(frame, querySerial);
                            finish(frame);
                            sendResult(frame, result);
                        } else {
                            sendResult(frame, result);
                            receipt(frame, querySerial);
                            if (text.equals("hold-prompt")) {
                                pendingPrompts.add(frame.deepCopy());
                            } else {
                                finish(frame);
                            }
                        }
                    }
                }
            }
            case "release" -> {
                for (PendingPlan plan : new ArrayList<>(pendingPlans)) {
                    finish(plan.frame());
                    sendQueryCompleted(plan.frame().path("params").path("sessionId").asText(),
                            plan.identity(), "Generated plan", "completed", null);
                }
                pendingPlans.clear();
                for (PendingAction action : new ArrayList<>(pendingCommands)) {
                    command(action.frame(), action.serial());
                }
                pendingCommands.clear();
                for (ObjectNode prompt : new ArrayList<>(pendingPrompts)) {
                    finish(prompt);
                }
                pendingPrompts.clear();
                sendResult(frame, object());
            }
            case "barrier" -> sendResult(frame, object());
            case "disconnect" -> {
                sendResult(frame, object());
                return false;
            }
            case "shutdown" -> {
                sendResult(frame, object());
                return false;
            }
            default -> throw new IOException("Unexpected protocol method in queries scenario: " + method);
        }
        return true;
    }

    private String commandDoneData(String commandId, JsonNode result) {
        ObjectNode data = object();
        data.put("commandId", commandId);
        data.setAll((ObjectNode) result);
        return data.toString();
    }

    private void command(ObjectNode frame, long serial) throws IOException {
        String sessionId = frame.path("params").path("sessionId").asText();
        String identity = "command-" + serial;
        sendEvent(sessionId, "command/run", "{\"commandId\":\"" + identity + "\"}");
        sendEvent(sessionId, "command/done",
                "{\"commandId\":\"" + identity + "\",\"kind\":\"success\"}");
        sendQueryCompleted(sessionId, identity, "command completed", "completed", null);
        sendResult(frame, object().put("kind", "command")
                .set("execution", object().put("commandId", identity)
                        .set("result", object().put("kind", "success")
                                .put("text", "command completed"))));
    }

    private void receipt(ObjectNode frame, long serial) throws IOException {
        String sessionId = frame.path("params").path("sessionId").asText();
        sendNotification("session.status", object().put("sessionId", sessionId).put("status", "idle"));
        sendEvent(sessionId, "agent/inbox/spliced",
                "{\"inserted\":[{\"id\":\"input-" + serial + "\"}]}");
    }

    private void finish(ObjectNode frame) throws IOException {
        String sessionId = frame.path("params").path("sessionId").asText();
        String text = "answer for " + inputText(frame.path("params").path("contentBlocks"));
        sendEvent(sessionId, "assistant/message",
                object().set("message", object().set("content", array()
                        .add(object().put("type", "text").put("text", text)))).toString());
        sendEvent(sessionId, "turn/end",
                "{\"turn\":1,\"reason\":{\"kind\":\"completed\"}}");
        sendNotification("session.status", object().put("sessionId", sessionId).put("status", "idle"));
    }

    private void sendQueryCompleted(String sessionId, String commandId, String finalResponse,
            String finishReason, ObjectNode extra) throws IOException {
        ObjectNode params = object()
                .put("sessionId", sessionId)
                .put("commandId", commandId)
                .put("finalResponse", finalResponse)
                .put("finishReason", finishReason);
        if (extra != null) {
            params.setAll(extra);
        }
        sendNotification("session.query.completed", params);
    }

    // ---------------------------------------------------------------------
    // Protocol helpers
    // ---------------------------------------------------------------------

    private static String inputText(JsonNode contentBlocks) {
        StringBuilder text = new StringBuilder();
        if (contentBlocks != null && contentBlocks.isArray()) {
            for (JsonNode block : contentBlocks) {
                if ("text".equals(block.path("type").asText())) {
                    text.append(block.path("text").asText(""));
                }
            }
        }
        return text.toString();
    }

    private static ObjectNode object() {
        return JSON.objectNode();
    }

    private static ArrayNode array() {
        return JSON.arrayNode();
    }

    private static ObjectNode event(String type, String dataJson) {
        ObjectNode event = object().put("type", type);
        try {
            event.set("data", MAPPER.readTree(dataJson));
        } catch (Exception error) {
            throw new IllegalArgumentException(error);
        }
        return event;
    }

    private void sendEvent(String sessionId, String type, String dataJson) throws IOException {
        ObjectNode params = object().put("sessionId", sessionId);
        params.set("event", event(type, dataJson));
        sendNotification("session.event", params);
    }

    private static void send(ObjectNode frame) throws IOException {
        System.out.println(MAPPER.writeValueAsString(frame));
        System.out.flush();
    }

    private static void sendNotification(String method, JsonNode params) throws IOException {
        ObjectNode frame = object().put("jsonrpc", "2.0").put("method", method);
        frame.set("params", params);
        send(frame);
    }

    private static void sendIncoming(String id, String method, JsonNode params) throws IOException {
        ObjectNode frame = object().put("jsonrpc", "2.0").put("id", id).put("method", method);
        frame.set("params", params);
        send(frame);
    }

    private void sendResult(ObjectNode request, JsonNode result) throws IOException {
        sendResultForId(request.get("id"), result);
    }

    private void sendResultForId(JsonNode id, JsonNode result) throws IOException {
        ObjectNode frame = object().put("jsonrpc", "2.0");
        frame.set("id", id.deepCopy());
        frame.set("result", result);
        send(frame);
    }

    private void sendError(ObjectNode request, int code, String message, JsonNode data)
            throws IOException {
        ObjectNode frame = object().put("jsonrpc", "2.0");
        frame.set("id", request.get("id").deepCopy());
        ObjectNode error = object().put("code", code).put("message", message);
        if (data != null) {
            error.set("data", data);
        }
        frame.set("error", error);
        send(frame);
    }

    private static void writeJson(Path path, JsonNode node) throws IOException {
        Files.writeString(path, MAPPER.writeValueAsString(node), StandardCharsets.UTF_8);
    }
}
