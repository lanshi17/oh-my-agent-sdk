import io.github.lanshi17.ohmyagent.sdk.domain.runs.RunResult;
import io.github.lanshi17.ohmyagent.sdk.service.AgentHarness;
import io.github.lanshi17.ohmyagent.sdk.service.AgentHarnessConfig;

import java.nio.file.Path;

/** Run one turn through a dsh-pi SDK runtime and print the final response. */
public final class Minimal {
    private Minimal() {
    }

    public static void main(String[] args) {
        if (args.length < 1) {
            System.err.println("usage: Minimal <prompt> [workspace]");
            System.exit(2);
        }
        Path workspace = args.length > 1
                ? Path.of(args[1]).toAbsolutePath()
                : Path.of("").toAbsolutePath();
        AgentHarnessConfig config = AgentHarnessConfig.builder()
                .cwd(workspace)
                .build();
        try (AgentHarness harness = new AgentHarness(config)) {
            RunResult result = harness.run(args[0]);
            if (result.finishReason() != null
                    && !result.finishReason().equals("completed")) {
                throw new IllegalStateException("Input ended with "
                        + result.finishReason() + ": " + result.finalResponse());
            }
            System.out.println(result.finalResponse());
        }
    }
}
