package io.github.lanshi17.ohmyagent.sdk.domain.models;

/** Options applied before a restored session resumes execution. */
public record ResumeSessionOptions(String permissionMode) {
    public static ResumeSessionOptions empty() {
        return new ResumeSessionOptions(null);
    }
}
