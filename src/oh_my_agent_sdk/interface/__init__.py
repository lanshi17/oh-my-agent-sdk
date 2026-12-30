"""Interface layer: runtime process ownership and stdio JSON-RPC protocol."""

from .client import (
    HarnessClient,
    HarnessConfig,
    NotificationFilter,
    NotificationSubscription,
    UserQuestionHandler,
)

__all__ = [
    "HarnessClient",
    "HarnessConfig",
    "NotificationFilter",
    "NotificationSubscription",
    "UserQuestionHandler",
]
