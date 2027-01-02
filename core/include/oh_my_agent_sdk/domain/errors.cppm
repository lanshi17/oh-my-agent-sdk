// Domain error vocabulary mirrored from the Python SDK.
module;

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

export module oh_my_agent_sdk.domain.errors;

import cppan.json;

export namespace oh_my_agent_sdk::domain {

/// Base exception for SDK and runtime failures.
class HarnessError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

/// Raised when the runtime subprocess exits or closes stdout.
class TransportClosedError : public HarnessError {
 public:
  using HarnessError::HarnessError;
};

/// Raised when decoded wire data violates the domain model contract.
class ValidationError : public HarnessError {
 public:
  using HarnessError::HarnessError;
};

/// Raised when a runtime operation exceeds its configured timeout.
class TimeoutError : public HarnessError {
 public:
  using HarnessError::HarnessError;
};

/// Raised when the runtime sends data outside the SDK protocol.
class SdkProtocolError : public HarnessError {
 public:
  using HarnessError::HarnessError;
};

/// Raised when the runtime returns a JSON-RPC error response.
class JsonRpcError : public HarnessError {
 public:
  JsonRpcError(std::optional<std::int64_t> code, const std::string& message,
               cppan::Json data = cppan::Json::null())
      : HarnessError(message),
        code_(code),
        message_(message),
        data_(std::move(data)) {}

  [[nodiscard]] std::optional<std::int64_t> code() const noexcept {
    return code_;
  }

  [[nodiscard]] const std::string& message() const noexcept {
    return message_;
  }

  [[nodiscard]] const cppan::Json& data() const noexcept {
    return data_;
  }

 private:
  std::optional<std::int64_t> code_;
  std::string message_;
  cppan::Json data_;
};

}  // namespace oh_my_agent_sdk::domain
