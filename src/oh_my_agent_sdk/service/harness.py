"""

from __future__ import annotations

Orchestration service: high-level harness and session lifecycle.

The service composes the runtime interface (``HarnessClient``) with pure
run-domain projection. It owns lazy startup, session handles and command/prompt
activity loops; transport and wire parsing stay in the interface layer.
"""

import uuid
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable

from ..domain.errors import SdkProtocolError
from ..domain.models import CommandExecution, JsonObject, Notification, ResumeSessionOptions
from ..domain.runs import RunActivity, RunResult
from ..interface.client import HarnessClient, HarnessConfig, UserQuestionHandler


@dataclass(slots=True)
class AgentHarnessConfig:
    """Configuration for launching a local dsh-compatible SDK runtime.

    The runtime inherits the caller's environment by default, so existing
    DEEPSEEK_API_KEY and DEEPSEEK_BASE_URL settings keep working. Use ``env`` to
    intentionally override or inject variables for a subprocess.
    These values are startup input, not a live Session state mirror; Session
    commands do not rewrite this object.

    ``provider`` and ``model`` are optional. When omitted, initialization reads
    the launcher's saved default route through ``<dsh_bin> data models`` and
    falls back to ``deepseek-official`` / ``deepseek-flash``.
    """

    provider: str | None = None
    model: str | None = None
    reasoning_effort: str | None = None
    max_tokens: int | None = None
    cwd: str | None = None
    runtime_cwd: str | None = None
    dsh_bin: str | None = None
    profile: str = "sdk"
    patches: tuple[str, ...] = ()
    dsh_home: str | None = None
    env: dict[str, str] = field(default_factory=dict)
    initialize_timeout_seconds: float = 30.0
    request_timeout_seconds: float | None = None
    shutdown_timeout_seconds: float | None = 1.0
    base_url: str | None = None
    api_key: str | None = None
    on_user_question: UserQuestionHandler | None = None
    approval_requests: bool = False

DEFAULT_PROVIDER = "deepseek-official"
DEFAULT_MODEL = "deepseek-flash"


class AgentHarness:
    """Reusable synchronous SDK for running dsh-pi agent turns.

    The runtime subprocess starts lazily and remains owned by this instance
    across calls to :meth:`run`. Use the instance as a context manager, or call
    :meth:`close` explicitly when finished, so the subprocess is always reaped.
    """

    def __init__(
        self,
        config: AgentHarnessConfig | None = None,
        *,
        _launch_args: tuple[str, ...] | None = None,
        **kwargs: object,
    ) -> None:
        if config is not None and kwargs:
            raise TypeError("pass either AgentHarnessConfig or keyword options, not both")
        self.config = config or AgentHarnessConfig(**kwargs)
        cwd = str(Path(self.config.cwd or Path.cwd()).resolve())
        runtime_cwd = str(Path(self.config.runtime_cwd).resolve()) if self.config.runtime_cwd is not None else cwd
        self._cwd = cwd
        env = dict(self.config.env)
        if self.config.base_url is not None:
            env["DEEPSEEK_BASE_URL"] = self.config.base_url
        if self.config.api_key is not None:
            env["DEEPSEEK_API_KEY"] = self.config.api_key

        self._client = HarnessClient(
            HarnessConfig(
                dsh_bin=self.config.dsh_bin,
                profile=self.config.profile,
                patches=self.config.patches,
                dsh_home=self.config.dsh_home,
                cwd=runtime_cwd,
                env=env,
                initialize_timeout_seconds=self.config.initialize_timeout_seconds,
                request_timeout_seconds=self.config.request_timeout_seconds,
                shutdown_timeout_seconds=self.config.shutdown_timeout_seconds,
                on_user_question=self.config.on_user_question,
            ),
            _launch_args=_launch_args,
        )
        self._initialized = False

    def __enter__(self) -> "AgentHarness":
        self.start()
        return self

    def __exit__(self, _exc_type, _exc, _tb) -> None:
        self.close()

    @property
    def client(self) -> HarnessClient:
        return self._client

    def start(self) -> None:
        if self._initialized:
            return
        provider = self.config.provider
        model = self.config.model
        saved = None
        if provider is None or model is None:
            saved = self._client.saved_route()
        if provider is None:
            provider = saved[0] if saved is not None else DEFAULT_PROVIDER
        if model is None:
            model = saved[1] if saved is not None and saved[0] == provider else DEFAULT_MODEL
        if not provider.strip():
            raise ValueError("AgentHarness config requires a non-empty provider")
        if not model.strip():
            raise ValueError("AgentHarness config requires a non-empty model")
        self._client.start()
        self._client.initialize(
            cwd=self._cwd,
            provider=provider,
            model=model,
            reasoning_effort=self.config.reasoning_effort,
            max_tokens=self.config.max_tokens,
            approval_requests=self.config.approval_requests,
        )
        self._initialized = True

    def close(self) -> None:
        self._client.close()
        self._initialized = False

    def start_session(self, session_id: str | None = None) -> "Session":
        self.start()
        return Session(self, session_id or f"session-{uuid.uuid4().hex}")

    def resume_session(self, session_id: str, options: ResumeSessionOptions | None = None) -> "Session":
        """Restore persisted history without sending input.

        Omit options to retain saved permissions, or set options["permission_mode"] to a configured preset
        to persist before resumed execution. Invalid option keys raise TypeError. Unsupported presets or profiles raise.
        Missing, unreadable, incompatible, or occupied sessions raise instead of creating a new session.
        """
        self.start()
        self._client.resume_session(session_id, options)
        return Session(self, session_id)

    def run(
        self,
        input: str | list[JsonObject],
        *,
        session_id: str | None = None,
        on_notification: Callable[[Notification], None] | None = None,
        time_zone: str | None = None,
    ) -> RunResult:
        """Run input to completion on a fresh or named Session and return its RunResult."""
        return self.start_session(session_id).run(input, on_notification=on_notification, time_zone=time_zone)


class Session:
    def __init__(self, harness: AgentHarness, session_id: str) -> None:
        self.harness = harness
        self.id = session_id

    def get_working_directory(self) -> str:
        """Read the effective directory, recovering a missing directory to the Session origin."""
        self.harness.start()
        return self.harness.client.get_working_directory(self.id)

    def set_working_directory(self, path: str) -> str:
        """Change the effective directory while existing processes retain their own directories."""
        self.harness.start()
        return self.harness.client.set_working_directory(self.id, path)

    def run(
        self,
        input: str | list[JsonObject],
        *,
        on_notification: Callable[[Notification], None] | None = None,
        time_zone: str | None = None,
    ) -> RunResult:
        """Run text or content blocks through native input routing.

        Ordinary prompts finish at the next idle after their inbox receipt.
        State-only commands finish with their native outcome. Commands that
        submit model input wait for that activity; goal creation and resume wait
        through automatic rounds and the last reply after the goal stops.
        The first text block selects native commands. Matched commands require
        one text block with only encoded images beside it; native handlers decide
        which commands accept those images. Ordinary prompts retain block order
        and are queued through the existing prompt operation. Notifications retain
        wire order. Every result retains this Session id, its root events and
        Session-tree notifications, including overlapping work. Native refusals
        return finish_reason="error". Routing, transport and observer failures
        raise without rolling back work. ``time_zone`` is the user zone for an
        ordinary prompt, UTC or an IANA Area/Location name; omitted, the runtime
        samples its process zone. Native commands record no zone, and an invalid
        zone raises before routing.
        """
        self.harness.start()
        with self.harness.client.subscribe_session_notifications(self.id) as subscription:
            response = self.harness.client._query(self.id, input, time_zone)
            if isinstance(response, CommandExecution):
                activity = RunActivity(self.id, "command", response.command_id)
                while True:
                    notification = subscription.next()
                    payload = notification.payload
                    if notification.method == "session.query.completed" and payload.get("sessionId") == self.id:
                        if not isinstance(payload.get("commandId"), str) or not payload["commandId"]:
                            raise SdkProtocolError("Invalid session.query.completed command identity")
                        if payload["commandId"] != response.command_id:
                            continue
                        if (not isinstance(payload.get("finalResponse"), str)
                                or not isinstance(payload.get("finishReason"), str) or not payload["finishReason"]):
                            raise SdkProtocolError("Invalid session.query.completed result")
                        # Failure completion can precede handler settlement; its lifecycle precedes the RPC response.
                        while not activity.command_done:
                            try:
                                queued = subscription.next(timeout_seconds=0)
                            except TimeoutError:
                                break
                            activity.record(queued, on_notification)
                        return activity.result(payload)
                    activity.record(notification, on_notification)
            activity = RunActivity(self.id, "prompt", response)
            while True:
                notification = subscription.next()
                if not activity.record(notification, on_notification):
                    continue
                if (
                    notification.method == "session.status"
                    and notification.payload.get("sessionId") == self.id
                    and notification.payload.get("status") == "idle"
                ):
                    break

        return activity.result()
