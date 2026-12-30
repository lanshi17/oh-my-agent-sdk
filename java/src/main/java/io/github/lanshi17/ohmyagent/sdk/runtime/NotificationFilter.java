package io.github.lanshi17.ohmyagent.sdk.runtime;

import io.github.lanshi17.ohmyagent.sdk.domain.models.Notification;

/** Predicate deciding whether one notification belongs to a subscription. */
@FunctionalInterface
public interface NotificationFilter {
    boolean matches(Notification notification);
}
