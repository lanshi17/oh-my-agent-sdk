"""Python exception vocabulary mapped from C ABI error codes."""

from __future__ import annotations

import json

from pydantic import ValidationError


class HarnessError(Exception):
    """Base exception for SDK and runtime failures."""


class TransportClosedError(HarnessError):
    """Raised when the runtime subprocess exits or closes stdout."""


class SdkProtocolError(HarnessError):
    """Raised when the runtime sends data outside the SDK protocol."""


class JsonRpcError(HarnessError):
    """Raised when the runtime returns a JSON-RPC error response."""

    def __init__(self, code: int | None, message: str, data: object | None = None) -> None:
        super().__init__(message)
        self.code = code
        self.message = message
        self.data = data


# Stable C ABI error codes (interfaces/c/include/oh_my_agent_sdk/c_api.h).
OMS_ERROR_HARNESS = 1
OMS_ERROR_TRANSPORT_CLOSED = 2
OMS_ERROR_VALIDATION = 3
OMS_ERROR_TIMEOUT = 4
OMS_ERROR_PROTOCOL = 5
OMS_ERROR_JSON_RPC = 6
OMS_ERROR_ARGUMENT = 7
OMS_ERROR_NOT_FOUND = 8
OMS_ERROR_CALLBACK = 9
OMS_ERROR_INTERNAL = 10


def _validation_error(message: str) -> ValidationError:
    return ValidationError.from_exception_data(
        "oh_my_agent_sdk",
        [{"type": "value_error", "loc": (), "input": None, "ctx": {"error": message}}],
    )


def from_native(code: int, message: str, jsonrpc_code: int = 0, data_json: str = "") -> BaseException:
    """Turn one C ABI error into the language-level exception."""
    if code == OMS_ERROR_VALIDATION:
        return _validation_error(message)
    if code == OMS_ERROR_JSON_RPC:
        data = json.loads(data_json) if data_json else None
        return JsonRpcError(jsonrpc_code, message, data)
    if code == OMS_ERROR_TRANSPORT_CLOSED:
        return TransportClosedError(message)
    if code == OMS_ERROR_PROTOCOL:
        return SdkProtocolError(message)
    if code == OMS_ERROR_TIMEOUT:
        return TimeoutError(message)
    if code == OMS_ERROR_ARGUMENT:
        return ValueError(message)
    if code == OMS_ERROR_NOT_FOUND:
        return FileNotFoundError(message)
    if code == OMS_ERROR_CALLBACK:
        return RuntimeError(message)
    return HarnessError(message)
