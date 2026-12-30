"""Pure run-domain semantics: event projection and activity state.

This layer owns what wire events mean for a completed input. It performs no
runtime I/O and imports only domain models, errors and the standard library.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Callable, Literal

from .errors import SdkProtocolError
from .models import JsonObject, Notification


@dataclass(slots=True)
class RunResult:
    """Completed input with result text, outcome, root events and Session-tree notifications."""

    session_id: str
    final_response: str
    """Final assistant text (empty when absent), native state-only result text, or a failure diagnostic."""
    finish_reason: str | None
    events: list[JsonObject]
    notifications: list[Notification]



class RunActivity:
    """Collect one input's root events and Session-tree notifications from its admission."""

    def __init__(self, session_id: str, receipt_kind: Literal["prompt", "command"], receipt_id: str) -> None:
        self.session_id = session_id
        self.receipt_kind = receipt_kind
        self.receipt_id = receipt_id
        self.received = False
        self.command_done = False
        self.events: list[JsonObject] = []
        self.notifications: list[Notification] = []

    def record(self, notification: Notification, on_notification: Callable[[Notification], None] | None = None) -> bool:
        if notification.method == "session.query.completed":
            return False
        if not self.received:
            if self.receipt_kind == "prompt":
                if not _is_inbox_receipt(notification, self.session_id, self.receipt_id):
                    return False
            elif not _is_command_event(notification, self.session_id, self.receipt_id, "command/run"):
                return False
            self.received = True
        event = notification.payload.get("event") if (
            notification.method == "session.event" and notification.payload.get("sessionId") == self.session_id
        ) else None
        if (self.receipt_kind == "command" and isinstance(event, dict) and event.get("type") == "command/done"
                and isinstance(event.get("data"), dict) and event["data"].get("commandId") == self.receipt_id):
            self.command_done = True
        self.notifications.append(notification)
        if on_notification is not None:
            on_notification(notification)
        if isinstance(event, dict):
            self.events.append(event)
        return True

    def result(self, completed: JsonObject | None = None) -> RunResult:
        if completed is not None and not self.command_done:
            raise SdkProtocolError("Command completion is missing matching lifecycle events")
        return RunResult(
            session_id=self.session_id,
            final_response=completed["finalResponse"] if completed is not None else final_response(self.events),
            finish_reason=completed["finishReason"] if completed is not None else finish_reason(self.events),
            events=self.events, notifications=self.notifications,
        )


def _is_inbox_receipt(notification: Notification, session_id: str, message_id: str) -> bool:
    if notification.method != "session.event" or notification.payload.get("sessionId") != session_id:
        return False
    event = notification.payload.get("event")
    if not isinstance(event, dict) or event.get("type") != "agent/inbox/spliced":
        return False
    data = event.get("data")
    inserted = data.get("inserted") if isinstance(data, dict) else None
    return isinstance(inserted, list) and any(
        isinstance(message, dict) and message.get("id") == message_id for message in inserted
    )


def _is_command_event(notification: Notification, session_id: str, command_id: str, event_type: str) -> bool:
    if notification.method != "session.event" or notification.payload.get("sessionId") != session_id:
        return False
    event = notification.payload.get("event")
    if not isinstance(event, dict) or event.get("type") != event_type:
        return False
    data = event.get("data")
    return isinstance(data, dict) and data.get("commandId") == command_id


def final_response(events: list[JsonObject]) -> str:
    for event in reversed(events):
        if event.get("type") != "assistant/message":
            continue
        data = event.get("data")
        if not isinstance(data, dict):
            continue
        message = data.get("message")
        content_owner = message if isinstance(message, dict) else data
        content = content_owner.get("content")
        if not isinstance(content, list):
            continue
        parts: list[str] = []
        for block in content:
            if isinstance(block, dict) and block.get("type") == "text":
                parts.append(str(block.get("text") or ""))
        return "".join(parts)
    return ""


def finish_reason(events: list[JsonObject]) -> str | None:
    """Return the last turn-ending kind.

    The input must contain root-session events from one owned run interval.

    Raises:
        SdkProtocolError: The last ``turn/end`` has no string reason kind.
    """
    for event in reversed(events):
        if event.get("type") != "turn/end":
            continue
        data = event.get("data")
        reason = data.get("reason") if isinstance(data, dict) else None
        kind = reason.get("kind") if isinstance(reason, dict) else None
        if not isinstance(kind, str):
            raise SdkProtocolError("turn/end event requires a string data.reason.kind")
        return kind
