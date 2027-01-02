package io.github.lanshi17.ohmyagent.sdk.service;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import io.github.lanshi17.ohmyagent.sdk.domain.runs.RunResult;
import org.junit.jupiter.api.Test;
import org.junit.jupiter.api.io.TempDir;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;

/** Cross-language integration fixture shared with the Python and C++ tests. */
class IntegrationFixtureTest {
    private static final ObjectMapper MAPPER = new ObjectMapper();

    @TempDir
    Path tempDir;

    @Test
    void sharedIntegrationFixtureMatchesExpectedRun() throws Exception {
        Path root = Path.of(System.getProperty("user.dir"), "..", "..", "tests", "integration")
                .normalize();
        Path fixture = root.resolve("fixture_runtime.py");
        Path expectedPath = root.resolve("expected_run.json");
        assertTrue(Files.isRegularFile(fixture), "missing shared fixture " + fixture);
        JsonNode expected = MAPPER.readTree(expectedPath.toFile());
        AgentHarnessConfig config = AgentHarnessConfig.builder()
                .dshBin(fixture.toString())
                .cwd(tempDir)
                .provider("mock")
                .model("mock")
                .build();
        RunResult result;
        try (AgentHarness harness = new AgentHarness(config)) {
            result = harness.run(List.of(Map.of("type", "text", "text", "hello integration")),
                    "integration-1");
        }
        assertEquals(expected.get("sessionId").asText(), result.sessionId());
        assertEquals(expected.get("finalResponse").asText(), result.finalResponse());
        assertEquals(expected.get("finishReason").asText(), result.finishReason());
        assertEquals(expected.get("eventTypes").size(), result.events().size());
        for (int index = 0; index < expected.get("eventTypes").size(); index++) {
            assertEquals(expected.get("eventTypes").get(index).asText(),
                    result.events().get(index).get("type").asText());
        }
        assertEquals(expected.get("notificationMethods").size(), result.notifications().size());
        for (int index = 0; index < expected.get("notificationMethods").size(); index++) {
            assertEquals(expected.get("notificationMethods").get(index).asText(),
                    result.notifications().get(index).method());
        }
    }
}
