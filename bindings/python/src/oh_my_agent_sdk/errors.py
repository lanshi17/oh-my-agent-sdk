"""Compatibility facade for the exception vocabulary."""

from .exceptions import HarnessError, JsonRpcError, SdkProtocolError, TransportClosedError

__all__ = ["HarnessError", "JsonRpcError", "SdkProtocolError", "TransportClosedError"]
