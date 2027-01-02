package io.github.lanshi17.ohmyagent.sdk.testing;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.charset.StandardCharsets;

public final class FakeDshPi {
    private FakeDshPi() {
    }

    public static Path install(Path directory, String scenario) throws IOException {
        Files.createDirectories(directory);
        Path script = directory.resolve("dsh-pi");
        Path java = Path.of(System.getProperty("java.home"), "bin", "java");
        String classpath = System.getProperty("java.class.path");
        String content;
        if (scenario.equals("hang-init")) {
            // Emit diagnostics before any JVM startup delay so the timeout test is
            // about protocol timeout handling, not child startup latency.
            content = "#!/bin/sh\n"
                    + "echo 'bridge is still starting' >&2\n"
                    + "exec sleep 60\n";
        } else {
            content = "#!/bin/sh\n"
                    + "exec \"" + java + "\" -cp \"" + classpath + "\" "
                    + FakeRuntime.class.getName() + " \"" + scenario + "\" \"$@\"\n";
        }
        Files.writeString(script, content, StandardCharsets.UTF_8);
        if (!script.toFile().setExecutable(true)) {
            throw new IOException("cannot mark fake dsh-pi executable: " + script);
        }
        return script;
    }
}
