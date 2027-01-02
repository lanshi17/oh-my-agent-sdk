// Port of oh_my_agent_sdk.domain.runs (python) to C++23.
//
// The Python unit projects wire events into a final response and finish reason.
// The functions are deliberately strict about malformed data: non-object events
// fail the same way Python's `.get` calls do, and a malformed `turn/end` reason
// is an SdkProtocolError rather than a silent None.
module;

#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

module oh_my_agent_sdk_domain_runs.port;

import cppan.json;
import cppan.wire;

namespace {

using cppan::Json;
using cppan::PortError;

[[nodiscard]] std::string_view python_type_name(const Json& value) {
  switch (value.kind()) {
    case Json::Kind::Null:
      return "NoneType";
    case Json::Kind::Bool:
      return "bool";
    case Json::Kind::Int:
      return "int";
    case Json::Kind::Real:
      return "float";
    case Json::Kind::String:
      return "str";
    case Json::Kind::Array:
      return "list";
    case Json::Kind::Object:
      return "dict";
  }
  return "object";
}

[[nodiscard]] PortError attribute_error(const Json& value) {
  return PortError{"AttributeError", std::string(python_type_name(value)) +
                                        " object has no attribute 'get'"};
}

// Python's `str(float)` (and `repr(float)`): shortest round-trip digits, fixed
// notation for decimal exponents in [-4, 16), scientific notation otherwise
// with a signed, zero-padded at-least-two-digit exponent.
[[nodiscard]] std::string python_float_str(double value) {
  if (std::isnan(value)) return "nan";
  if (std::isinf(value)) return value > 0 ? "inf" : "-inf";
  if (value == 0.0) return std::signbit(value) ? "-0.0" : "0.0";

  char buffer[64];
  const auto result = std::to_chars(buffer, buffer + sizeof buffer, value);
  std::string_view text(buffer, static_cast<std::size_t>(result.ptr - buffer));

  bool negative = false;
  if (!text.empty() && text.front() == '-') {
    negative = true;
    text.remove_prefix(1);
  }
  std::string_view mantissa = text;
  long long exponent = 0;
  if (const std::size_t e = text.find_first_of("eE"); e != std::string_view::npos) {
    mantissa = text.substr(0, e);
    const std::string_view rest = text.substr(e + 1);
    bool negative_exponent = false;
    std::size_t at = 0;
    if (!rest.empty() && (rest.front() == '+' || rest.front() == '-')) {
      negative_exponent = rest.front() == '-';
      at = 1;
    }
    for (; at < rest.size(); ++at) {
      if (rest[at] < '0' || rest[at] > '9') break;
      exponent = exponent * 10 + (rest[at] - '0');
    }
    if (negative_exponent) exponent = -exponent;
  }
  std::string digits;
  long long scale = exponent;
  if (const std::size_t dot = mantissa.find('.'); dot != std::string_view::npos) {
    const std::string_view whole = mantissa.substr(0, dot);
    const std::string_view fraction = mantissa.substr(dot + 1);
    digits = std::string(whole);
    digits += fraction;
    scale -= static_cast<long long>(fraction.size());
  } else {
    digits = std::string(mantissa);
  }
  const std::size_t first = digits.find_first_not_of('0');
  if (first == std::string::npos) return "0.0";
  digits.erase(0, first);
  while (digits.size() > 1 && digits.back() == '0') {
    digits.pop_back();
    ++scale;
  }
  const long long decimal_exponent = scale + static_cast<long long>(digits.size()) - 1;

  std::string out;
  if (negative) out += '-';
  if (decimal_exponent >= -4 && decimal_exponent < 16) {
    if (decimal_exponent >= 0) {
      const std::size_t point = static_cast<std::size_t>(decimal_exponent) + 1;
      if (digits.size() <= point) {
        out += digits;
        out.append(point - digits.size(), '0');
        out += ".0";
      } else {
        out += digits.substr(0, point);
        out += '.';
        out += digits.substr(point);
      }
    } else {
      out += "0.";
      out.append(static_cast<std::size_t>(-decimal_exponent) - 1, '0');
      out += digits;
    }
  } else {
    out += digits[0];
    if (digits.size() > 1) {
      out += '.';
      out += digits.substr(1);
    }
    out += 'e';
    out += decimal_exponent < 0 ? '-' : '+';
    std::string magnitude = std::to_string(decimal_exponent < 0 ? -decimal_exponent
                                                                : decimal_exponent);
    if (magnitude.size() < 2) magnitude.insert(0, "0");
    out += magnitude;
  }
  return out;
}

[[nodiscard]] std::string python_string_repr(std::string_view value) {
  const bool has_single = value.find('\'') != std::string_view::npos;
  const bool has_double = value.find('"') != std::string_view::npos;
  const char quote = has_single && !has_double ? '"' : '\'';
  std::string out;
  out.reserve(value.size() + 2);
  out += quote;
  for (const char ch : value) {
    switch (ch) {
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      case '\b':
        out += "\\b";
        break;
      case '\f':
        out += "\\f";
        break;
      case '\v':
        out += "\\v";
        break;
      default:
        if (ch == quote) {
          out += '\\';
          out += quote;
        } else if (static_cast<unsigned char>(ch) < 0x20 ||
                   static_cast<unsigned char>(ch) == 0x7f) {
          char escaped[5];
          const auto result = std::to_chars(escaped, escaped + sizeof escaped,
                                            static_cast<unsigned>(static_cast<unsigned char>(ch)),
                                            16);
          out += "\\x";
          const std::string_view hex(escaped, static_cast<std::size_t>(result.ptr - escaped));
          if (hex.size() < 2) out += '0';
          out += hex;
        } else {
          out += ch;
        }
        break;
    }
  }
  out += quote;
  return out;
}

[[nodiscard]] std::string python_repr(const Json& value);

[[nodiscard]] std::string python_scalar_or_repr(const Json& value) {
  switch (value.kind()) {
    case Json::Kind::Null:
      return "None";
    case Json::Kind::Bool:
      return value.as_bool() ? "True" : "False";
    case Json::Kind::Int:
      return std::to_string(value.as_int());
    case Json::Kind::Real:
      return python_float_str(value.as_real());
    case Json::Kind::String:
      return python_string_repr(value.as_string());
    case Json::Kind::Array:
    case Json::Kind::Object:
      return python_repr(value);
  }
  return "";
}

[[nodiscard]] std::string python_repr(const Json& value) {
  if (value.is_array()) {
    std::string out = "[";
    bool first = true;
    for (const Json& item : value.as_array()) {
      if (!first) out += ", ";
      first = false;
      out += python_scalar_or_repr(item);
    }
    out += ']';
    return out;
  }
  if (value.is_object()) {
    std::string out = "{";
    bool first = true;
    for (const auto& [key, item] : value.as_object()) {
      if (!first) out += ", ";
      first = false;
      out += python_string_repr(key);
      out += ": ";
      out += python_scalar_or_repr(item);
    }
    out += '}';
    return out;
  }
  return python_scalar_or_repr(value);
}

[[nodiscard]] std::string python_str(const Json& value) {
  if (value.is_string()) return value.as_string();
  return python_scalar_or_repr(value);
}

[[nodiscard]] bool python_truthy(const Json& value) {
  switch (value.kind()) {
    case Json::Kind::Null:
      return false;
    case Json::Kind::Bool:
      return value.as_bool();
    case Json::Kind::Int:
      return value.as_int() != 0;
    case Json::Kind::Real:
      return value.as_real() != 0.0;
    case Json::Kind::String:
      return !value.as_string().empty();
    case Json::Kind::Array:
      return !value.as_array().empty();
    case Json::Kind::Object:
      return !value.as_object().empty();
  }
  return false;
}

[[nodiscard]] const Json* field(const Json& object, std::string_view key) {
  if (!object.is_object()) return nullptr;
  return object.find(key);
}

[[nodiscard]] bool has_type(const Json& object, std::string_view wanted) {
  const Json* type = field(object, "type");
  return type != nullptr && type->is_string() && type->as_string() == wanted;
}

}  // namespace

namespace oh_my_agent_sdk_domain_runs {

// risk: isinstance() dispatch has no direct C++ equivalent
[[nodiscard]] cppan::Result<std::string> final_response(const cppan::Json& events) {
  if (!events.is_array()) {
    return cppan::unexpected(PortError{"TypeError", "events must be a list"});
  }
  const auto& list = events.as_array();
  for (auto it = list.rbegin(); it != list.rend(); ++it) {
    const Json& event = *it;
    if (!event.is_object()) return cppan::unexpected(attribute_error(event));
    if (!has_type(event, "assistant/message")) continue;
    const Json* data = field(event, "data");
    if (data == nullptr || !data->is_object()) continue;
    const Json* message = field(*data, "message");
    const Json& content_owner =
        message != nullptr && message->is_object() ? *message : *data;
    const Json* content = field(content_owner, "content");
    if (content == nullptr || !content->is_array()) continue;
    std::string response;
    for (const Json& block : content->as_array()) {
      if (!block.is_object() || !has_type(block, "text")) continue;
      const Json* text = field(block, "text");
      if (text != nullptr && python_truthy(*text)) response += python_str(*text);
    }
    return response;
  }
  return std::string{};
}

// finish_reason: Return the last turn-ending kind.
// risk: isinstance() dispatch has no direct C++ equivalent
[[nodiscard]] cppan::Result<std::optional<std::string>> finish_reason(
    const cppan::Json& events) {
  if (!events.is_array()) {
    return cppan::unexpected(PortError{"TypeError", "events must be a list"});
  }
  const auto& list = events.as_array();
  for (auto it = list.rbegin(); it != list.rend(); ++it) {
    const Json& event = *it;
    if (!event.is_object()) return cppan::unexpected(attribute_error(event));
    if (!has_type(event, "turn/end")) continue;
    const Json* data = field(event, "data");
    const Json* reason =
        data != nullptr && data->is_object() ? data->find("reason") : nullptr;
    const Json* kind =
        reason != nullptr && reason->is_object() ? reason->find("kind") : nullptr;
    if (kind == nullptr || !kind->is_string()) {
      return cppan::unexpected(PortError{
          "SdkProtocolError", "turn/end event requires a string data.reason.kind"});
    }
    return std::optional<std::string>{kind->as_string()};
  }
  return std::optional<std::string>{};
}

}  // namespace oh_my_agent_sdk_domain_runs
