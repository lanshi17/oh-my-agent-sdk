package io.github.lanshi17.ohmyagent.sdk.domain.runs;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.SdkProtocolException;
import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;
import org.junit.jupiter.api.Test;

import java.util.ArrayList;
import java.util.List;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;

class RunsTest {
    private static final ObjectMapper MAPPER = new ObjectMapper();

    private static ObjectNode json(String source) {
        try {
            return (ObjectNode) MAPPER.readTree(source);
        } catch (Exception error) {
            throw new AssertionError(error);
        }
    }

    private static Notification notification(String method, String params) {
        return new Notification(method, json(params));
    }

    private static ObjectNode event(int seq, String type, String data) {
        ObjectNode event = json("{\"type\":\"" + type + "\",\"seq\":" + seq + ",\"time\":0}");
        event.set("data", json(data));
        return event;
    }

    @Test
    void finalResponseUsesLatestAssistantTextAndSupportsContentFallbacks() {
        List<ObjectNode> events = List.of(
                event(0, "assistant/message", """
                        {"message":{"role":"assistant","content":[
                          {"type":"text","text":"first "},
                          {"type":"image","data":"AQ=="},
                          {"type":"text","text":"message"}
                        ]}}
                        """),
                event(1, "turn/end", """
                        {"turn":1,"reason":{"kind":"completed"}}
                        """),
                event(2, "assistant/message", """
                        {"message":{"role":"assistant","content":[{"type":"text","text":"latest"}]}}
                        """));
        assertEquals("latest", RunProjection.finalResponse(events));

        List<ObjectNode> dataContent = List.of(event(0, "assistant/message", """
                {"content":[{"type":"text","text":"plain"}],"role":"assistant"}
                """));
        assertEquals("plain", RunProjection.finalResponse(dataContent));
        assertEquals("", RunProjection.finalResponse(List.of()));
    }

    @Test
    void finishReasonUsesLastTurnEndAndRejectsMalformedReason() {
        List<ObjectNode> events = List.of(
                event(0, "turn/end", """
                        {"turn":1,"reason":{"kind":"completed"}}
                        """),
                event(1, "turn/end", """
                        {"turn":2,"reason":{"kind":"max-tokens"}}
                        """),
                event(2, "session/status", "{}"));
        assertEquals("max-tokens", RunProjection.finishReason(events));
        assertNull(RunProjection.finishReason(List.of()));
        List<ObjectNode> malformed = List.of(event(0, "turn/end", """
                {"turn":1,"reason":{}}
                """));
        SdkProtocolException error = assertThrows(
                SdkProtocolException.class, () -> RunProjection.finishReason(malformed));
        assertEquals("turn/end event requires a string data.reason.kind", error.getMessage());
    }

    @Test
    void promptActivityRecordsOnlyAfterMatchingInboxReceipt() {
        List<Notification> observed = new ArrayList<>();
        RunActivity activity = new RunActivity("main", RunActivity.Kind.PROMPT, "message-1");
        assertFalse(activity.record(notification("session.status", """
                {"sessionId":"main","status":"running"}
                """), observed::add));
        assertFalse(activity.record(notification("session.event", """
                {"sessionId":"other","event":{"type":"agent/inbox/spliced","data":{"inserted":[{"id":"message-1"}]}}}
                """), observed::add));
        assertTrue(activity.record(notification("session.event", """
                {"sessionId":"main","event":{"type":"agent/inbox/spliced","data":{"inserted":[{"id":"message-1"}]}}}
                """), observed::add));
        assertFalse(activity.record(notification("session.query.completed", """
                {"sessionId":"main","commandId":"command-1","finalResponse":"x","finishReason":"completed"}
                """), observed::add));
        assertTrue(activity.record(notification("session.event", """
                {"sessionId":"main","event":{"type":"assistant/message","data":{"content":[{"type":"text","text":"answer"}]}}}
                """), observed::add));
        assertEquals(2, observed.size());
        assertEquals(2, activity.notifications().size());
        assertEquals(2, activity.events().size());
        RunResult result = activity.result();
        assertEquals("main", result.sessionId());
        assertEquals("answer", result.finalResponse());
        assertNull(result.finishReason());
    }

    @Test
    void commandActivityWaitsForLifecycleAndAcceptsEarlyFailureCompletion() {
        RunActivity activity = new RunActivity("main", RunActivity.Kind.COMMAND, "command-1");
        assertTrue(activity.record(notification("session.event", """
                {"sessionId":"main","event":{"type":"command/run","data":{"commandId":"command-1"}}}
                """), null));
        assertFalse(activity.commandDone());
        assertTrue(activity.record(notification("session.event", """
                {"sessionId":"main","event":{"type":"command/done","data":{"commandId":"other","kind":"success"}}}
                """), null));
        assertFalse(activity.commandDone());
        ObjectNode completed = json("""
                {"sessionId":"main","commandId":"command-1","finalResponse":"goal service unloaded","finishReason":"error"}
                """);
        SdkProtocolException missingLifecycle = assertThrows(
                SdkProtocolException.class, () -> activity.result(completed));
        assertEquals("Command completion is missing matching lifecycle events", missingLifecycle.getMessage());
        assertTrue(activity.record(notification("session.event", """
                {"sessionId":"main","event":{"type":"command/done","data":{"commandId":"command-1","kind":"success"}}}
                """), null));
        assertTrue(activity.commandDone());
        RunResult result = activity.result(completed);
        assertEquals("goal service unloaded", result.finalResponse());
        assertEquals("error", result.finishReason());
        assertEquals(List.of("command/run", "command/done", "command/done"),
                result.events().stream().map(item -> item.get("type").asText()).toList());
    }
}
