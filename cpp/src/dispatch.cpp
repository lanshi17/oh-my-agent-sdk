// Generated dispatch: one lambda per ported function. Never edit by hand.
//
// `cpp-anything refresh` regenerates it when a signature changes.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "cppan/wire.hpp"
#include "oh_my_agent_sdk_domain_runs/port.hpp"

namespace {

template <typename... Args>
[[noreturn]] void bad_arity(const char* fn, std::size_t got, std::size_t lowest,
                            std::size_t highest) {
  std::string expected = std::to_string(lowest);
  if (highest != lowest) expected += " to " + std::to_string(highest);
  throw cppan::PortError{"TypeError", std::string(fn) + "() takes " + expected +
                                            " arguments (" + std::to_string(got) + " given)"};
}

}  // namespace

void cppan_register(cppan::Registry& registry) {
  registry.add("final_response", [](const std::vector<cppan::Json>& args) -> cppan::Json {
    if (args.size() != 1) bad_arity("final_response", args.size(), 1, 1);
    const auto arg0 = cppan::decode<cppan::Json>(args.at(0), "final_response", 0);
    return cppan::encode_result(oh_my_agent_sdk_domain_runs::final_response(arg0));
  });

  registry.add("finish_reason", [](const std::vector<cppan::Json>& args) -> cppan::Json {
    if (args.size() != 1) bad_arity("finish_reason", args.size(), 1, 1);
    const auto arg0 = cppan::decode<cppan::Json>(args.at(0), "finish_reason", 0);
    return cppan::encode_result(oh_my_agent_sdk_domain_runs::finish_reason(arg0));
  });

}
