"""Compatibility facade for the domain error vocabulary."""

from .domain.errors import HarnessError, JsonRpcError, SdkProtocolError, TransportClosedError

__all__ = ["HarnessError", "JsonRpcError", "SdkProtocolError", "TransportClosedError"]
