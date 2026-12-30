package io.github.lanshi17.ohmyagent.sdk.runtime;

import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Configuration for launching a dsh-compatible SDK runtime. */
public record HarnessConfig(
        String dshBin,
        String profile,
        List<String> patches,
        String dshHome,
        Path cwd,
        Map<String, String> env,
        double initializeTimeoutSeconds,
        Double requestTimeoutSeconds,
        Double shutdownTimeoutSeconds,
        UserQuestionHandler onUserQuestion) {

    public static final String DEFAULT_PROFILE = "sdk";
    public static final double DEFAULT_INITIALIZE_TIMEOUT_SECONDS = 30.0;
    public static final double DEFAULT_SHUTDOWN_TIMEOUT_SECONDS = 1.0;

    public HarnessConfig {
        profile = profile == null ? DEFAULT_PROFILE : profile;
        patches = patches == null ? List.of() : List.copyOf(patches);
        env = env == null || env.isEmpty()
                ? Map.of()
                : Collections.unmodifiableMap(new LinkedHashMap<>(env));
    }

    public static Builder builder() {
        return new Builder();
    }

    public static HarnessConfig defaults() {
        return builder().build();
    }

    public static final class Builder {
        private String dshBin;
        private String profile = DEFAULT_PROFILE;
        private List<String> patches = List.of();
        private String dshHome;
        private Path cwd;
        private Map<String, String> env = Map.of();
        private double initializeTimeoutSeconds = DEFAULT_INITIALIZE_TIMEOUT_SECONDS;
        private Double requestTimeoutSeconds;
        private Double shutdownTimeoutSeconds = DEFAULT_SHUTDOWN_TIMEOUT_SECONDS;
        private UserQuestionHandler onUserQuestion;

        private Builder() {
        }

        public Builder dshBin(String value) {
            this.dshBin = value;
            return this;
        }

        public Builder profile(String value) {
            this.profile = value;
            return this;
        }

        public Builder patches(List<String> value) {
            this.patches = value == null ? List.of() : new ArrayList<>(value);
            return this;
        }

        public Builder patches(String... values) {
            return patches(List.of(values));
        }

        public Builder dshHome(String value) {
            this.dshHome = value;
            return this;
        }

        public Builder cwd(Path value) {
            this.cwd = value;
            return this;
        }

        public Builder cwd(String value) {
            this.cwd = value == null ? null : Path.of(value);
            return this;
        }

        public Builder env(Map<String, String> value) {
            this.env = value == null ? Map.of() : new LinkedHashMap<>(value);
            return this;
        }

        public Builder initializeTimeoutSeconds(double value) {
            this.initializeTimeoutSeconds = value;
            return this;
        }

        public Builder requestTimeoutSeconds(Double value) {
            this.requestTimeoutSeconds = value;
            return this;
        }

        public Builder shutdownTimeoutSeconds(Double value) {
            this.shutdownTimeoutSeconds = value;
            return this;
        }

        public Builder onUserQuestion(UserQuestionHandler value) {
            this.onUserQuestion = value;
            return this;
        }

        public HarnessConfig build() {
            return new HarnessConfig(
                    dshBin, profile, patches, dshHome, cwd, env,
                    initializeTimeoutSeconds, requestTimeoutSeconds,
                    shutdownTimeoutSeconds, onUserQuestion);
        }
    }
}
