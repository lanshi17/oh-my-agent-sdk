package io.github.lanshi17.ohmyagent.sdk.architecture;

import org.junit.jupiter.api.Test;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.stream.Stream;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;

/** Java layer boundaries for domain, runtime interface and orchestration-service code. */
class ArchitectureTest {
    private static final String BASE_PACKAGE = "io.github.lanshi17.ohmyagent.sdk";
    private static final Path SOURCE_ROOT = Path.of(
            System.getProperty("basedir", System.getProperty("user.dir")),
            "src", "main", "java", "io", "github", "lanshi17", "ohmyagent", "sdk");
    private static final Set<String> LAYERS = Set.of("domain", "runtime", "service");
    private static final Map<String, Set<String>> ALLOWED_INTERNAL_IMPORTS = Map.of(
            "domain", Set.of("domain"),
            "runtime", Set.of("domain", "runtime"),
            "service", Set.of("domain", "runtime", "service"));
    private static final List<String> BANNED_DOMAIN_IMPORTS = List.of(
            "java.io.", "java.nio.", "java.net.", "java.sql.", "java.util.concurrent.",
            "java.util.logging.", "javax.net.");
    private static final Pattern PACKAGE = Pattern.compile("^package\\s+([\\w.]+);", Pattern.MULTILINE);
    private static final Pattern IMPORT = Pattern.compile(
            "^\\s*import\\s+(?:static\\s+)?([\\w.]+);", Pattern.MULTILINE);

    private static List<Path> mainSources() throws IOException {
        try (Stream<Path> stream = Files.walk(SOURCE_ROOT)) {
            return stream.filter(Files::isRegularFile)
                    .filter(path -> path.toString().endsWith(".java"))
                    .sorted()
                    .toList();
        }
    }

    private static String layerOf(Path file) {
        String relative = SOURCE_ROOT.relativize(file).toString().replace('\\', '/');
        int slash = relative.indexOf('/');
        return slash < 0 ? "" : relative.substring(0, slash);
    }

    private static List<String> imports(Path file) throws IOException {
        String source = Files.readString(file, StandardCharsets.UTF_8);
        List<String> result = new ArrayList<>();
        Matcher matcher = IMPORT.matcher(source);
        while (matcher.find()) {
            result.add(matcher.group(1));
        }
        return result;
    }

    @Test
    void layersExistWithExpectedEntryClasses() {
        assertTrue(Files.isDirectory(SOURCE_ROOT), "missing source root " + SOURCE_ROOT);
        Set<String> expected = Set.of(
                "domain/errors/HarnessException.java",
                "domain/errors/JsonRpcException.java",
                "domain/errors/SdkProtocolException.java",
                "domain/errors/TransportClosedException.java",
                "domain/errors/ValidationException.java",
                "domain/models/Notification.java",
                "domain/models/IncomingRequest.java",
                "domain/models/InitializeResponse.java",
                "domain/models/CommandExecution.java",
                "domain/models/ApprovalRequestParams.java",
                "domain/models/ApprovalRequestResult.java",
                "domain/models/UserQuestionRequest.java",
                "domain/models/UserQuestionAnswer.java",
                "domain/models/ResumeSessionOptions.java",
                "domain/runs/RunResult.java",
                "runtime/HarnessConfig.java",
                "runtime/NativeBridge.java",
                "runtime/NativeCallbackContext.java",
                "runtime/NativeCallbackError.java",
                "runtime/HarnessClient.java",
                "runtime/NotificationSubscription.java",
                "runtime/UserQuestionHandler.java",
                "runtime/QueryResponse.java",
                "service/AgentHarnessConfig.java",
                "service/AgentHarness.java",
                "service/Session.java",
                "domain/experimental/package-info.java");
        List<String> missing = expected.stream()
                .filter(path -> !Files.isRegularFile(SOURCE_ROOT.resolve(path)))
                .sorted()
                .toList();
        assertEquals(List.of(), missing, "missing layered classes: " + missing);
        Set<String> rootDirectories;
        try (Stream<Path> stream = Files.list(SOURCE_ROOT)) {
            rootDirectories = new HashSet<>();
            for (Path path : stream.toList()) {
                if (Files.isDirectory(path)) {
                    assertEquals(true, LAYERS.contains(path.getFileName().toString()),
                            "unexpected layer package: " + path.getFileName());
                    rootDirectories.add(path.getFileName().toString());
                } else if (path.getFileName().toString().endsWith(".java")) {
                    throw new AssertionError("unlayered source file: " + path.getFileName());
                }
            }
        } catch (IOException error) {
            throw new AssertionError(error);
        }
        assertEquals(LAYERS, rootDirectories);
    }

    @Test
    void packageDeclarationsMatchLayerDirectoriesAndImportsPointInward() throws IOException {
        for (Path file : mainSources()) {
            String relative = SOURCE_ROOT.relativize(file).toString().replace('\\', '/');
            String layer = layerOf(file);
            assertTrue(LAYERS.contains(layer), "source outside known layer: " + relative);
            String source = Files.readString(file, StandardCharsets.UTF_8);
            Matcher packageMatcher = PACKAGE.matcher(source);
            assertTrue(packageMatcher.find(), "missing package declaration: " + relative);
            String expectedPackage = BASE_PACKAGE + "." + relative
                    .substring(0, relative.lastIndexOf('/')).replace('/', '.');
            assertEquals(expectedPackage, packageMatcher.group(1),
                    "package does not match directory: " + relative);
            Set<String> disallowed = new HashSet<>();
            for (String imported : imports(file)) {
                String target = internalLayer(imported);
                if (target == null) {
                    continue;
                }
                if (!ALLOWED_INTERNAL_IMPORTS.get(layer).contains(target)) {
                    disallowed.add(imported);
                }
            }
            assertEquals(Set.of(), disallowed,
                    relative + " imports outer layer(s): " + disallowed);
        }
    }

    private static String internalLayer(String imported) {
        if (!imported.startsWith(BASE_PACKAGE + ".")) {
            return null;
        }
        String rest = imported.substring(BASE_PACKAGE.length() + 1);
        int dot = rest.indexOf('.');
        return dot < 0 ? rest : rest.substring(0, dot);
    }

    @Test
    void domainLayerStaysPureAndIoFree() throws IOException {
        Map<String, List<String>> violations = new HashMap<>();
        for (Path file : mainSources()) {
            if (!layerOf(file).equals("domain")) {
                continue;
            }
            String relative = SOURCE_ROOT.relativize(file).toString().replace('\\', '/');
            List<String> problems = new ArrayList<>();
            for (String imported : imports(file)) {
                if (BANNED_DOMAIN_IMPORTS.stream().anyMatch(imported::startsWith)) {
                    problems.add("import " + imported);
                }
            }
            String source = Files.readString(file, StandardCharsets.UTF_8);
            for (String token : List.of(
                    "ProcessBuilder", "Runtime.getRuntime", "System.getenv",
                    "Thread", "Files.", "Socket", "Logger")) {
                if (source.contains(token)) {
                    problems.add("token " + token);
                }
            }
            if (!problems.isEmpty()) {
                violations.put(relative, problems);
            }
        }
        assertEquals(Map.of(), violations, "domain layer contains I/O: " + violations);
    }

    @Test
    void stableLayersNeverImportExperimental() throws IOException {
        List<String> violations = new ArrayList<>();
        for (Path file : mainSources()) {
            String relative = SOURCE_ROOT.relativize(file).toString().replace('\\', '/');
            if (relative.startsWith("domain/experimental/")) {
                continue;
            }
            for (String imported : imports(file)) {
                if (imported.equals(BASE_PACKAGE + ".domain.experimental")
                        || imported.startsWith(BASE_PACKAGE + ".domain.experimental.")) {
                    violations.add(relative + " imports " + imported);
                }
            }
        }
        assertEquals(List.of(), violations, "stable layers import experimental types: " + violations);
    }
}
