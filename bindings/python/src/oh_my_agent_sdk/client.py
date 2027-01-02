"""Python binding: language API over the stable C ABI and C++ core.

This module contains only adapter code: config/JSON marshalling, callback
bridging and exception mapping. Protocol routing, run projection and Session
lifecycle semantics live in the native core.
"""

from __future__ import annotations

import json
import logging
import os
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, TypeAlias, TypeVar

from pydantic import BaseModel

from ._native import _core
from .exceptions import TransportClosedError
from .models import (
    CommandExecution,
    IncomingRequest,
    InitializeResponse,
    JsonObject,
    JsonValue,
    Notification,
    RunResult,
    UserQuestionAnswer,
    UserQuestionRequest,
)

ModelT = TypeVar("ModelT", bound=BaseModel)
_runtime_logger = logging.getLogger("oh_my_agent_sdk.runtime")
_SAVED_ROUTE_TIMEOUT_SECONDS = 30.0
NotificationFilter: TypeAlias = Callable[[Notification], bool]
UserQuestionHandler: TypeAlias = Callable[
    [UserQuestionRequest, _core.CancellationToken], UserQuestionAnswer | JsonObject
]


@dataclass
class HarnessConfig:
    """Configuration for launching a dsh-compatible SDK runtime."""

    dsh_bin: str | None = None
    profile: str = "sdk"
    patches: tuple[str, ...] = ()
    dsh_home: str | None = None
    cwd: str | None = None
    env: dict[str, str] | None = None
    initialize_timeout_seconds: float = 30.0
    request_timeout_seconds: float | None = None
    shutdown_timeout_seconds: float | None = 1.0
    on_user_question: UserQuestionHandler | None = None

    def __setattr__(self, name: str, value: object) -> None:
        object.__setattr__(self, name, value)
        if name == "request_timeout_seconds":
            callback = self.__dict__.get("_on_change")
            if callback is not None:
                callback(value)


@dataclass
class AgentHarnessConfig:
    """Configuration for launching a local dsh-compatible SDK runtime."""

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


def _parse_notification(raw_json: str) -> Notification:
    value = json.loads(raw_json)
    payload = value.get("payload")
    return Notification(value["method"], payload if isinstance(payload, dict) else {})


def _parse_incoming_request(raw_json: str) -> IncomingRequest:
    value = json.loads(raw_json)
    payload = value.get("payload")
    return IncomingRequest(value["id"], value["method"], payload if isinstance(payload, dict) else {})


def _parse_run_result(raw_json: str) -> RunResult:
    value = json.loads(raw_json)
    finish_reason = value.get("finish_reason")
    notifications = [
        Notification(item["method"], item.get("payload") or {})
        for item in value.get("notifications", [])
    ]
    return RunResult(
        session_id=value["session_id"],
        final_response=value["final_response"],
        finish_reason=finish_reason if finish_reason is not None else None,
        events=list(value.get("events", [])),
        notifications=notifications,
    )


def _resume_options_json(options: object) -> str:
    if options is None:
        return "{}"
    if not isinstance(options, dict):
        raise TypeError("resume_session options must be a dict or None")
    for key in options:
        if key != "permission_mode":
            raise TypeError(
                f"unknown resume_session option {key!r}; expected 'permission_mode'"
            )
    if "permission_mode" in options and options["permission_mode"] is not None:
        return json.dumps({"permission_mode": options["permission_mode"]})
    return "{}"


def _make_user_question_adapter(
    handler_getter: Callable[[], UserQuestionHandler | None],
) -> Callable[[str, _core.CancellationToken], str]:
    def handle(request_json: str, cancellation: _core.CancellationToken) -> str:
        handler = handler_getter()
        if handler is None:
            raise RuntimeError("no user-question handler configured")
        request = UserQuestionRequest.model_validate(json.loads(request_json))
        result = handler(request, cancellation)
        if isinstance(result, BaseModel):
            result = result.model_dump(by_alias=True, exclude_none=True)
        return json.dumps(result)

    return handle


def _make_observer(
    on_notification: Callable[[Notification], None] | None,
    notification_filter: NotificationFilter | None,
) -> _core.Observer | None:
    if on_notification is None and notification_filter is None:
        return None
    notification_adapter = (
        (lambda raw: on_notification(_parse_notification(raw)))
        if on_notification is not None
        else None
    )
    filter_adapter = (
        (lambda raw: bool(notification_filter(_parse_notification(raw))))
        if notification_filter is not None
        else None
    )
    return _core.Observer(
        on_notification=notification_adapter, filter=filter_adapter
    )


def _make_log_adapter() -> Callable[[str], None]:
    def write(line: str) -> None:
        _runtime_logger.info(line)

    return write


class NotificationSubscription:
    """One live notification subscription owned by a HarnessClient."""

    def __init__(self, client: "HarnessClient", native: _core.Subscription) -> None:
        self._client = client
        self._native = native

    def __enter__(self) -> "NotificationSubscription":
        return self

    def __exit__(self, _exc_type, _exc, _tb) -> None:
        self.close()

    def close(self) -> None:
        self._native.close()

    def next(self, timeout_seconds: float | None = None) -> Notification:
        """Read one notification; an optional timeout stops only this local wait."""
        return _parse_notification(self._native.next(timeout_seconds))

    def drain(self, on_notification: Callable[[Notification], None]) -> None:
        while True:
            try:
                raw = self._native.next(0.0)
            except TimeoutError:
                return
            on_notification(_parse_notification(raw))


class HarnessClient:
    """Synchronous JSON-RPC client for the SDK runtime over stdio."""

    def __init__(
        self,
        config: HarnessConfig | None = None,
        *,
        _launch_args: tuple[str, ...] | None = None,
    ) -> None:
        self.config = config or HarnessConfig()
        self._launch_args = tuple(_launch_args) if _launch_args is not None else None
        runtime_command: list[str] | None = None
        launch_args: list[str] | None = None
        env_override = dict(self.config.env or {})
        if self._launch_args is not None:
            launch_args = list(self._launch_args)
        elif self.config.dsh_bin is None:
            merged = self._merged_env()
            bundled = self._resolve_bundled_launch(merged)
            if bundled is not None:
                runtime_command = list(bundled)
                if "DSH_PI_DSH" in merged and "DSH_PI_DSH" not in env_override:
                    env_override["DSH_PI_DSH"] = merged["DSH_PI_DSH"]
        client_json = {
            "dsh_bin": self.config.dsh_bin,
            "profile": self.config.profile,
            "patches": list(self.config.patches),
            "dsh_home": self.config.dsh_home,
            "cwd": self.config.cwd,
            "env": env_override,
            "initialize_timeout_seconds": self.config.initialize_timeout_seconds,
            "request_timeout_seconds": self.config.request_timeout_seconds,
            "shutdown_timeout_seconds": self.config.shutdown_timeout_seconds,
            "runtime_command": runtime_command,
            "launch_args": launch_args,
        }
        question_adapter = (
            _make_user_question_adapter(lambda: self.config.on_user_question)
            if self.config.on_user_question is not None
            else None
        )
        self._native = _core.Client(
            json.dumps(client_json),
            on_log=_make_log_adapter(),
            on_user_question=question_adapter,
        )
        object.__setattr__(self.config, "_on_change", self._native.set_request_timeout)
        self._pending_for_tests = {}

    @classmethod
    def _from_native(cls, native: _core.Client, config: HarnessConfig) -> "HarnessClient":
        instance = cls.__new__(cls)
        instance.config = config
        instance._launch_args = None
        instance._native = native
        instance._pending_for_tests = {}
        object.__setattr__(config, "_on_change", native.set_request_timeout)
        return instance

    def __enter__(self) -> "HarnessClient":
        self.start()
        return self

    def __exit__(self, _exc_type, _exc, _tb) -> None:
        self.close()

    def _merged_env(self) -> dict[str, str]:
        env = os.environ.copy()
        if self.config.env:
            env.update(self.config.env)
        return env

    def _resolve_bundled_launch(self, env: dict[str, str]) -> tuple[str, ...] | None:
        try:
            from oh_my_agent_sdk_runtime import resolve_bundled_runtime
        except ImportError:
            return None
        try:
            runtime = resolve_bundled_runtime()
        except (FileNotFoundError, ValueError):
            return None
        env.setdefault("DSH_PI_DSH", runtime.host_command)
        return runtime.launch_args

    def start(self) -> None:
        self._native.start()

    def close(self) -> None:
        """Close the runtime after a bounded opportunity to flush durable state."""
        self._native.close()

    def initialize(
        self,
        *,
        cwd: str,
        provider: str,
        model: str,
        reasoning_effort: str | None = None,
        max_tokens: int | None = None,
        approval_requests: bool = False,
    ) -> InitializeResponse:
        options = {
            "cwd": str(cwd),
            "provider": provider,
            "model": model,
            "reasoning_effort": reasoning_effort,
            "max_tokens": max_tokens,
            "approval_requests": approval_requests,
        }
        raw = self._native.initialize(json.dumps(options))
        return InitializeResponse.model_validate(json.loads(raw))

    def session_prompt(
        self,
        session_id: str,
        content_blocks: list[JsonObject],
        *,
        on_notification: Callable[[Notification], None] | None = None,
        notification_subscription: "NotificationSubscription | None" = None,
        time_zone: str | None = None,
    ) -> str:
        request = {
            "session_id": session_id,
            "content_blocks": content_blocks,
            "time_zone": time_zone,
        }
        observer = _make_observer(on_notification, None)
        if observer is None and notification_subscription is not None:
            observer = _core.Observer()
        native_subscription = (
            notification_subscription._native
            if notification_subscription is not None
            else None
        )
        raw = self._native.session_prompt(
            json.dumps(request), observer=observer, subscription=native_subscription
        )
        return json.loads(raw)

    def resume_session(self, session_id: str, options: object = None) -> None:
        """Restore history; an explicit permission preset replaces saved permissions."""
        options_json = _resume_options_json(options)
        payload = json.loads(options_json)
        payload["session_id"] = session_id
        self._native.resume_session(json.dumps(payload))

    def _query(
        self,
        session_id: str,
        input: str | list[JsonObject],
        time_zone: str | None = None,
    ) -> str | CommandExecution:
        blocks = (
            [{"type": "text", "text": input}]
            if isinstance(input, str)
            else list(input)
        )
        request = {
            "session_id": session_id,
            "content_blocks": blocks,
            "time_zone": time_zone,
        }
        raw = self._native.session_query(json.dumps(request))
        result = json.loads(raw)
        if result.get("kind") == "prompt":
            return result["messageId"]
        if result.get("kind") == "command":
            return CommandExecution.model_validate(result["execution"])
        raise RuntimeError("native session_query returned an unknown response")

    def get_working_directory(self, session_id: str) -> str:
        """Read the effective directory, recovering a missing directory to the Session origin."""
        raw = self._native.get_working_directory(session_id)
        return json.loads(raw)

    def set_working_directory(self, session_id: str, path: str) -> str:
        """Enter an absolute or Session-relative directory; the origin is unchanged."""
        raw = self._native.set_working_directory(session_id, path)
        return json.loads(raw)

    def request(
        self,
        method: str,
        params: JsonObject | None,
        *,
        response_model: type[ModelT],
        timeout_seconds: float | None = None,
        on_notification: Callable[[Notification], None] | None = None,
        notification_filter: NotificationFilter | None = None,
        notification_subscription: "NotificationSubscription | None" = None,
    ) -> ModelT:
        observer = _make_observer(on_notification, notification_filter)
        if observer is None and notification_subscription is not None:
            observer = _core.Observer()
        raw = self._native.request(
            method,
            json.dumps(params) if params is not None else "null",
            timeout_seconds,
            observer,
            notification_subscription._native
            if notification_subscription is not None
            else None,
        )
        result = json.loads(raw)
        if not isinstance(result, dict):
            raise TypeError(f"{method} response must be a JSON object")
        return response_model.model_validate(result)

    def notify(self, method: str, params: JsonObject | None = None) -> None:
        self._native.notify(method, json.dumps(params) if params is not None else "null")

    def next_notification(self) -> Notification:
        return _parse_notification(self._native.next_notification())

    def subscribe_notifications(
        self,
        notification_filter: NotificationFilter | None = None,
    ) -> NotificationSubscription:
        filter_adapter = (
            (lambda raw: bool(notification_filter(_parse_notification(raw))))
            if notification_filter is not None
            else None
        )
        native = self._native.subscription_create(None, filter_adapter)
        return NotificationSubscription(self, native)

    def subscribe_session_notifications(self, session_id: str) -> NotificationSubscription:
        """Subscribe to a session and descendants discovered from subagent lifecycle edges."""
        native = self._native.subscription_create(session_id, None)
        return NotificationSubscription(self, native)

    def next_request(self) -> IncomingRequest:
        return _parse_incoming_request(self._native.next_request())

    def respond(self, request_id: str | int, result: JsonValue) -> None:
        self._native.respond(json.dumps(request_id), json.dumps(result))

    def respond_error(
        self,
        request_id: str | int,
        *,
        code: int,
        message: str,
        data: JsonValue | None = None,
    ) -> None:
        self._native.respond_error(
            json.dumps(request_id), code, message, "" if data is None else json.dumps(data)
        )

    def saved_route(
        self, *, timeout_seconds: float = _SAVED_ROUTE_TIMEOUT_SECONDS
    ) -> tuple[str, str] | None:
        """Return the launcher's saved default ``(provider, model)`` route, when available."""
        raw = self._native.saved_route(timeout_seconds)
        if raw is None:
            return None
        route = json.loads(raw)
        return route["provider"], route["model"]

    # Private probes used by binding tests and diagnostics.
    def _pending_request_count(self) -> int:
        return self._native.pending_request_count()

    def _active_subscription_count(self) -> int:
        return self._native.active_subscription_count()

    def _pending_notification_count(self) -> int:
        return self._native.pending_notification_count()

    def _process_id(self) -> int:
        return self._native.process_id()

    def _is_running(self) -> bool:
        return self._native.is_running()

    def __del__(self) -> None:
        # Native handle destruction closes the runtime if still running.
        try:
            self._native = None
        except Exception:
            pass


class Session:
    def __init__(self, harness: "AgentHarness", native: _core.Session) -> None:
        self.harness = harness
        self._native = native
        self.id = native.id()

    def get_working_directory(self) -> str:
        """Read the effective directory, recovering a missing directory to the Session origin."""
        raw = self._native.get_working_directory()
        return json.loads(raw)

    def set_working_directory(self, path: str) -> str:
        """Change the effective directory while existing processes retain their own directories."""
        raw = self._native.set_working_directory(path)
        return json.loads(raw)

    def run(
        self,
        input: str | list[JsonObject],
        *,
        on_notification: Callable[[Notification], None] | None = None,
        time_zone: str | None = None,
    ) -> RunResult:
        """Run text or content blocks through native input routing."""
        blocks = (
            [{"type": "text", "text": input}]
            if isinstance(input, str)
            else list(input)
        )
        request = {"content_blocks": blocks, "time_zone": time_zone}
        observer = _make_observer(on_notification, None)
        raw = self._native.run(json.dumps(request), observer)
        return _parse_run_result(raw)


class AgentHarness:
    """Reusable synchronous SDK for running dsh-pi agent turns."""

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
        self._launch_args = tuple(_launch_args) if _launch_args is not None else None
        runtime_command: list[str] | None = None
        launch_args: list[str] | None = None
        env_override = dict(self.config.env)
        if self.config.base_url is not None:
            env_override["DEEPSEEK_BASE_URL"] = self.config.base_url
        if self.config.api_key is not None:
            env_override["DEEPSEEK_API_KEY"] = self.config.api_key
        if self._launch_args is not None:
            launch_args = list(self._launch_args)
        elif self.config.dsh_bin is None:
            merged = os.environ.copy()
            merged.update(self.config.env)
            bundled = HarnessClient._resolve_bundled_launch(self, merged)
            if bundled is not None:
                runtime_command = list(bundled)
                if "DSH_PI_DSH" in merged and "DSH_PI_DSH" not in env_override:
                    env_override["DSH_PI_DSH"] = merged["DSH_PI_DSH"]
        self._client_env_override = env_override
        harness_json = {
            "provider": self.config.provider,
            "model": self.config.model,
            "reasoning_effort": self.config.reasoning_effort,
            "max_tokens": self.config.max_tokens,
            "cwd": self.config.cwd,
            "runtime_cwd": self.config.runtime_cwd,
            "dsh_bin": self.config.dsh_bin,
            "profile": self.config.profile,
            "patches": list(self.config.patches),
            "dsh_home": self.config.dsh_home,
            "env": env_override,
            "initialize_timeout_seconds": self.config.initialize_timeout_seconds,
            "request_timeout_seconds": self.config.request_timeout_seconds,
            "shutdown_timeout_seconds": self.config.shutdown_timeout_seconds,
            "base_url": self.config.base_url,
            "api_key": self.config.api_key,
            "approval_requests": self.config.approval_requests,
            "runtime_command": runtime_command,
            "launch_args": launch_args,
        }
        question_adapter = (
            _make_user_question_adapter(lambda: self.config.on_user_question)
            if self.config.on_user_question is not None
            else None
        )
        self._native = _core.Harness(
            json.dumps(harness_json),
            on_log=_make_log_adapter(),
            on_user_question=question_adapter,
        )
        self._client_wrapper: HarnessClient | None = None

    def __enter__(self) -> "AgentHarness":
        self.start()
        return self

    def __exit__(self, _exc_type, _exc, _tb) -> None:
        self.close()

    @property
    def client(self) -> HarnessClient:
        if self._client_wrapper is None:
            resolved_cwd = (
                str(Path(self.config.runtime_cwd).resolve())
                if self.config.runtime_cwd is not None
                else str(Path(self.config.cwd or Path.cwd()).resolve())
            )
            mirror = HarnessConfig(
                dsh_bin=self.config.dsh_bin,
                profile=self.config.profile,
                patches=self.config.patches,
                dsh_home=self.config.dsh_home,
                cwd=resolved_cwd,
                env=dict(self._client_env_override),
                initialize_timeout_seconds=self.config.initialize_timeout_seconds,
                request_timeout_seconds=self.config.request_timeout_seconds,
                shutdown_timeout_seconds=self.config.shutdown_timeout_seconds,
                on_user_question=self.config.on_user_question,
            )
            self._client_wrapper = HarnessClient._from_native(
                self._native.client(), mirror
            )
        return self._client_wrapper

    def start(self) -> None:
        self._native.start()

    def close(self) -> None:
        self._native.close()

    def start_session(self, session_id: str | None = None) -> Session:
        native_session = self._native.start_session(
            session_id if session_id else None
        )
        return Session(self, native_session)

    def resume_session(
        self, session_id: str, options: object = None
    ) -> Session:
        """Restore persisted history without sending input."""
        options_json = _resume_options_json(options)
        native_session = self._native.resume_session(session_id, options_json)
        return Session(self, native_session)

    def run(
        self,
        input: str | list[JsonObject],
        *,
        session_id: str | None = None,
        on_notification: Callable[[Notification], None] | None = None,
        time_zone: str | None = None,
    ) -> RunResult:
        """Run input to completion on a fresh or named Session and return its RunResult."""
        return self.start_session(session_id).run(
            input, on_notification=on_notification, time_zone=time_zone
        )

    def __del__(self) -> None:
        try:
            self._native = None
        except Exception:
            pass
