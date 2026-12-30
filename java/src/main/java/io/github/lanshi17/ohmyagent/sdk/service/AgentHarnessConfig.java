package io.github.lanshi17.ohmyagent.sdk.service;

import io.github.lanshi17.ohmyagent.sdk.runtime.UserQuestionHandler;

import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Configuration for launching a local dsh-compatible SDK runtime through AgentHarness. */
public record AgentHarnessConfig(
        String provider,
        String model,
        String reasoningEffort,
        Integer maxTokens,
        Path cwd,
        Path runtimeCwd,
        String dshBin,
        String profile,
        List<String> patches,
        String dshHome,
        Map<String, String> env,
        double initializeTimeoutSeconds,
        Double requestTimeoutSeconds,
        Double shutdownTimeoutSeconds,
        String baseUrl,
        String apiKey,
        UserQuestionHandler onUserQuestion,
        boolean approvalRequests) {

    public AgentHarnessConfig {
        profile = profile == null ? "sdk" : profile;
        patches = patches == null ? List.of() : List.copyOf(patches);
        env = env == null || env.isEmpty()
                ? Map.of()
                : Collections.unmodifiableMap(new LinkedHashMap<>(env));
    }

    public static Builder builder() {
        return new Builder();
    }

    public static AgentHarnessConfig defaults() {
        return builder().build();
    }

    public static final class Builder {
        private String provider;
        private String model;
        private String reasoningEffort;
        private Integer maxTokens;
        private Path cwd;
        private Path runtimeCwd;
        private String dshBin;
        private String profile = "sdk";
        private List<String> patches = List.of();
        private String dshHome;
        private Map<String, String> env = Map.of();
        private double initializeTimeoutSeconds = 30.0;
        private Double requestTimeoutSeconds;
        private Double shutdownTimeoutSeconds = 1.0;
        private String baseUrl;
        private String apiKey;
        private UserQuestionHandler onUserQuestion;
        private boolean approvalRequests;

        private Builder() {
        }

        public Builder provider(String value) {
            this.provider = value;
            return this;
        }

        public Builder model(String value) {
            this.model = value;
            return this;
        }

        public Builder reasoningEffort(String value) {
            this.reasoningEffort = value;
            return this;
        }

        public Builder maxTokens(Integer value) {
            this.maxTokens = value;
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

        public Builder runtimeCwd(Path value) {
            this.runtimeCwd = value;
            return this;
        }

        public Builder runtimeCwd(String value) {
            this.runtimeCwd = value == null ? null : Path.of(value);
            return this;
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

        public Builder baseUrl(String value) {
            this.baseUrl = value;
            return this;
        }

        public Builder apiKey(String value) {
            this.apiKey = value;
            return this;
        }

        public Builder onUserQuestion(UserQuestionHandler value) {
            this.onUserQuestion = value;
            return this;
        }

        public Builder approvalRequests(boolean value) {
            this.approvalRequests = value;
            return this;
        }

        public AgentHarnessConfig build() {
            return new AgentHarnessConfig(
                    provider, model, reasoningEffort, maxTokens, cwd, runtimeCwd,
                    dshBin, profile, patches, dshHome, env,
                    initializeTimeoutSeconds, requestTimeoutSeconds, shutdownTimeoutSeconds,
                    baseUrl, apiKey, onUserQuestion, approvalRequests);
        }
    }
}
