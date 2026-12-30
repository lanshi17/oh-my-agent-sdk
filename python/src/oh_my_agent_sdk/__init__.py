"""Public composition root for the layered SDK."""

from .domain.errors import HarnessError, JsonRpcError, SdkProtocolError, TransportClosedError
from .domain.models import (
    ApprovalRequestParams,
    ApprovalRequestResult,
    CommandExecution,
    IncomingRequest,
    InitializeResponse,
    JsonObject,
    Notification,
    ResumeSessionOptions,
    ServerInfo,
    UserQuestionAnswer,
    UserQuestionAnswerItem,
    UserQuestionRequest,
)
from .domain.runs import RunResult
from .interface.client import HarnessClient, HarnessConfig, UserQuestionHandler
from .service.harness import AgentHarness, AgentHarnessConfig, Session

__all__ = [
    "AgentHarness",
    "AgentHarnessConfig",
    "Session",
    "RunResult",
    "ResumeSessionOptions",
    "HarnessClient",
    "HarnessConfig",
    "UserQuestionHandler",
    "UserQuestionRequest",
    "UserQuestionAnswer",
    "UserQuestionAnswerItem",
    "HarnessError",
    "JsonRpcError",
    "TransportClosedError",
    "SdkProtocolError",
    "ApprovalRequestParams",
    "ApprovalRequestResult",
    "IncomingRequest",
    "InitializeResponse",
    "CommandExecution",
    "JsonObject",
    "Notification",
    "ServerInfo",
]
