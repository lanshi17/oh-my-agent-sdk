package io.github.lanshi17.ohmyagent.sdk.runtime;

import io.github.lanshi17.ohmyagent.sdk.domain.models.UserQuestionRequest;

/**
 * Handles a runtime question batch on its own thread.
 *
 * Return a {@link io.github.lanshi17.ohmyagent.sdk.domain.models.UserQuestionAnswer}
 * or a JSON-serializable object shaped as {@code {"answers":[...]}}; return
 * {@code {"cancelled":true}} to dismiss.
 */
@FunctionalInterface
public interface UserQuestionHandler {
    Object handle(UserQuestionRequest request, CancellationSignal cancellation) throws Exception;
}
