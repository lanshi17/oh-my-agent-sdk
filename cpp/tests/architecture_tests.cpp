// Architecture gate for the C++ SDK layers.
//
// - domain/ stays free of transport, filesystem, process, thread and logging
//   facilities and never depends on runtime/, service/ or experimental modules.
// - runtime/ owns process/transport facilities, may depend on domain/, and
//   never depends on service/ or experimental modules.
// - service/ may depend on domain/ and runtime/ and never depends on
//   experimental modules.
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;

const std::vector<std::string_view> kDomainForbiddenIncludes = {
    "<fstream>",      "<filesystem>", "<thread>",     "<mutex>",
    "<future>",       "<condition_variable>", "<iostream>", "<cstdio>",
    "<chrono>",       "<ctime>",      "<sys/",        "<netinet/",
    "<arpa/",         "<unistd.h>",   "<windows.h>",  "<pthread.h>",
    "<queue>",        "<socket",      "<signal.h>",
};

int failures = 0;

void fail(const fs::path& file, std::string_view message) {
  ++failures;
  std::cerr << "FAIL: " << file.string() << ": " << message << "\n";
}

void check_file(const fs::path& path, const fs::path& root,
                std::string_view layer) {
  std::ifstream input(path);
  if (!input) {
    fail(path, "cannot read file");
    return;
  }
  const bool domain = layer == "domain";
  const bool runtime = layer == "runtime";
  const bool service = layer == "service";
  const bool experimental =
      fs::relative(path, root).generic_string().find("domain/experimental") !=
      std::string::npos;
  std::string line;
  std::size_t line_number = 0;
  while (std::getline(input, line)) {
    ++line_number;
    if (line.find("#include") == std::string::npos) continue;
    if (!experimental &&
        line.find("oh_my_agent_sdk/domain/experimental") !=
        std::string::npos) {
      fail(path, "stable layer includes experimental at line " +
                     std::to_string(line_number));
    }
    if (domain) {
      if (line.find("oh_my_agent_sdk/runtime/") != std::string::npos ||
          line.find("oh_my_agent_sdk/service/") != std::string::npos) {
        fail(path, "domain layer includes outward layer at line " +
                       std::to_string(line_number));
      }
      for (const std::string_view forbidden : kDomainForbiddenIncludes) {
        if (line.find(forbidden) != std::string::npos) {
          fail(path, "forbidden I/O or concurrency include " +
                         std::string(forbidden) + " at line " +
                         std::to_string(line_number));
        }
      }
    }
    if (runtime &&
        line.find("oh_my_agent_sdk/service/") != std::string::npos) {
      fail(path, "runtime layer includes service layer at line " +
                     std::to_string(line_number));
    }
    (void)service;
  }
}

void scan_directory(const fs::path& directory, const fs::path& root,
                    std::string_view layer, bool recursive) {
  if (!fs::exists(directory)) {
    fail(directory, "layer directory is missing");
    return;
  }
  if (recursive) {
    for (const fs::directory_entry& entry :
         fs::recursive_directory_iterator(directory)) {
      if (!entry.is_regular_file()) continue;
      const fs::path& path = entry.path();
      if (path.extension() != ".hpp" && path.extension() != ".cpp") continue;
      check_file(path, root, layer);
    }
    return;
  }
  for (const fs::directory_entry& entry :
       fs::directory_iterator(directory)) {
    if (!entry.is_regular_file()) continue;
    const fs::path& path = entry.path();
    if (path.extension() != ".hpp" && path.extension() != ".cpp") continue;
    check_file(path, root, layer);
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: architecture_tests <cpp-source-dir>\n";
    return 2;
  }
  const fs::path root = argv[1];
  const fs::path sdk_root = root / "include" / "oh_my_agent_sdk";
  scan_directory(sdk_root / "domain", root, "domain", true);
  scan_directory(root / "src" / "domain", root, "domain", true);
  check_file(root / "src" / "port.cpp", root, "domain");
  scan_directory(sdk_root / "runtime", root, "runtime", true);
  scan_directory(root / "src" / "runtime", root, "runtime", true);
  scan_directory(sdk_root / "service", root, "service", true);
  scan_directory(root / "src" / "service", root, "service", true);
  if (failures != 0) {
    std::cerr << failures << " architecture failure(s)\n";
    return 1;
  }
  std::cout << "cpp architecture checks passed\n";
  return 0;
}
