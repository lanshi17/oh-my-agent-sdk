package io.github.lanshi17.ohmyagent.sdk.runtime;

import io.github.lanshi17.ohmyagent.sdk.domain.models.CommandExecution;

import java.util.Objects;

/** Typed outcome of the runtime's unified session/query routing. */
public sealed interface QueryResponse permits QueryResponse.Prompt, QueryResponse.Command {
    record Prompt(String messageId) implements QueryResponse {
        public Prompt {
            Objects.requireNonNull(messageId, "messageId");
        }
    }

    record Command(CommandExecution execution) implements QueryResponse {
        public Command {
            Objects.requireNonNull(execution, "execution");
        }
    }
}
