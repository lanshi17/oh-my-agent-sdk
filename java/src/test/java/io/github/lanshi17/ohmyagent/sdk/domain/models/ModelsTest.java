package io.github.lanshi17.ohmyagent.sdk.domain.models;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.JsonNodeFactory;
import com.fasterxml.jackson.databind.node.ObjectNode;
import io.github.lanshi17.ohmyagent.sdk.domain.errors.ValidationException;
import org.junit.jupiter.api.Test;

import java.util.List;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;

class ModelsTest {
    private static final ObjectMapper MAPPER = new ObjectMapper();

    private static ObjectNode json(String source) {
        try {
            return (ObjectNode) MAPPER.readTree(source);
        } catch (Exception error) {
            throw new AssertionError(error);
        }
    }

    @Test
    void initializeResponseParsesOptionalServerInfo() {
        InitializeResponse response = InitializeResponse.fromJson(json("""
                {"serverInfo":{"name":"fake-runtime","version":"1"}}
                """));
        assertEquals("fake-runtime", response.serverInfo().name());
        assertEquals("1", response.serverInfo().version());
        assertNull(InitializeResponse.fromJson(json("{}")).serverInfo());
        assertNull(InitializeResponse.fromJson(json("""
                {"serverInfo":null}
                """)).serverInfo());
        assertThrows(ValidationException.class,
                () -> InitializeResponse.fromJson(JsonNodeFactory.instance.arrayNode()));
        assertThrows(ValidationException.class, () -> InitializeResponse.fromJson(json("""
                {"serverInfo":{"name":4}}
                """)));
    }

    @Test
    void commandExecutionParsesSuccessAndErrorResults() {
        CommandExecution success = CommandExecution.fromJson(json("""
                {"commandId":"command-1","result":{"kind":"success","text":"Compacted.","sourceEventSeq":0}}
                """));
        assertEquals("command-1", success.commandId());
        assertTrue(success.result() instanceof CommandSuccessResult);
        CommandSuccessResult successResult = (CommandSuccessResult) success.result();
        assertEquals("Compacted.", successResult.text());
        assertEquals(0L, successResult.sourceEventSeq());
        assertEquals("success", successResult.kind());

        CommandExecution upperBound = CommandExecution.fromJson(json("""
                {"commandId":"command-1","result":{"kind":"success","sourceEventSeq":9007199254740991}}
                """));
        assertEquals(9007199254740991L, ((CommandSuccessResult) upperBound.result()).sourceEventSeq());

        CommandExecution error = CommandExecution.fromJson(json("""
                {"commandId":"custom-command","result":{"kind":"error","text":"The agent is busy."}}
                """));
        assertTrue(error.result() instanceof CommandErrorResult);
        assertEquals("error", error.result().kind());
        assertEquals("The agent is busy.", error.result().text());
    }

    @Test
    void commandExecutionRejectsMalformedPayloads() {
        List<String> invalid = List.of(
                "{}",
                """
                {"commandId":"" ,"result":{"kind":"success"}}
                """,
                """
                {"commandId":"c"}
                """,
                """
                {"commandId":"c","result":{"kind":"unknown"}}
                """,
                """
                {"commandId":"c","result":{"kind":"error"}}
                """,
                """
                {"commandId":"c","result":{"kind":"error","text":""}}
                """,
                """
                {"commandId":"c","result":{"kind":"error","text":" \\t\\n"}}
                """,
                """
                {"commandId":"c","result":{"kind":"success","text":null}}
                """,
                """
                {"commandId":"c","result":{"kind":"success","sourceEventSeq":null}}
                """,
                """
                {"commandId":"c","result":{"kind":"success","sourceEventSeq":"4"}}
                """,
                """
                {"commandId":"c","result":{"kind":"success","sourceEventSeq":true}}
                """,
                """
                {"commandId":"c","result":{"kind":"success","sourceEventSeq":-1}}
                """,
                """
                {"commandId":"c","result":{"kind":"success","sourceEventSeq":9007199254740992}}
                """,
                """
                {"commandId":"c","result":{"kind":"success","sourceEventSeq":1.0}}
                """,
                """
                {"commandId":"c","result":{"kind":"success","text":3}}
                """
        );
        for (String payload : invalid) {
            assertThrows(ValidationException.class, () -> CommandExecution.fromJson(json(payload)), payload);
        }
    }

    @Test
    void approvalModelsValidateRequestAndOneOperationDecision() {
        ApprovalRequestParams params = ApprovalRequestParams.fromJson(json("""
                {"sessionId":"main","toolName":"bash","reason":"write"}
                """));
        assertEquals("main", params.sessionId());
        assertEquals("bash", params.toolName());
        assertNull(params.callId());
        assertEquals("write", params.reason());
        assertThrows(ValidationException.class, () -> ApprovalRequestParams.fromJson(json("""
                {"toolName":"bash"}
                """)));
        assertThrows(ValidationException.class, () -> ApprovalRequestParams.fromJson(json("""
                {"sessionId":"main","toolName":true}
                """)));
        assertEquals("allowed-once", ApprovalRequestResult.fromJson(json("""
                {"outcome":"allowed-once"}
                """)).outcome());
        assertThrows(ValidationException.class, () -> ApprovalRequestResult.fromJson(json("""
                {"outcome":"allow-always"}
                """)));
        assertThrows(ValidationException.class, () -> new ApprovalRequestResult("allow-always"));
    }

    @Test
    void userQuestionModelsPreserveMetadataAndOmitNullCustomOnWire() {
        UserQuestionRequest request = UserQuestionRequest.fromJson(json("""
                {"requestId":"host-1","sessionId":"main","questions":[
                  {"id":"format","question":"Which format?","detail":"Plan to review",
                   "options":[{"label":"CSV"}],"intent":{"kind":"plan-review","approve":"CSV"}}
                ]}
                """));
        assertEquals("host-1", request.requestId());
        assertTrue(request.questions().get(0).get("intent").isObject());
        assertEquals("CSV", request.questions().get(0).get("intent").get("approve").asText());
        assertThrows(ValidationException.class, () -> UserQuestionRequest.fromJson(json("""
                {"requestId":"","sessionId":"main","questions":[{}]}
                """)));
        assertThrows(ValidationException.class, () -> UserQuestionRequest.fromJson(json("""
                {"requestId":"host-1","sessionId":"main","questions":[]}
                """)));
        assertThrows(ValidationException.class, () -> UserQuestionRequest.fromJson(json("""
                {"requestId":"host-1","sessionId":"main","questions":["nope"]}
                """)));

        UserQuestionAnswer answer = UserQuestionAnswer.fromJson(json("""
                {"answers":[{"id":"format","selected":["CSV"]}]}
                """));
        assertEquals(List.of("CSV"), answer.answers().get(0).selected());
        assertNull(answer.answers().get(0).custom());
        ObjectNode wire = answer.toJson();
        assertFalse(wire.get("answers").get(0).has("custom"));
        assertEquals("CSV", wire.get("answers").get(0).get("selected").get(0).asText());
        assertThrows(ValidationException.class, () -> UserQuestionAnswer.fromJson(json("""
                {"answers":[{"id":"format","selected":[],"custom":7}]}
                """)));
        assertThrows(ValidationException.class, () -> UserQuestionAnswer.fromJson(json("""
                {"answers":[{"id":"format","selected":null}]}
                """)));
    }
}
