// Small standalone benchmark for C ABI boundary overhead and version handshake.
#include <chrono>
#include <cstdio>

#include "oh_my_agent_sdk/c_api.h"

int main() {
  const int iterations = 200000;
  const auto start = std::chrono::steady_clock::now();
  std::uint32_t sum = 0;
  for (int i = 0; i < iterations; ++i) {
    sum += oms_abi_version();
  }
  const auto end = std::chrono::steady_clock::now();
  const auto nanos =
      std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
  std::printf("abi_version calls=%d ns/call=%.1f sum=%u\n", iterations,
              static_cast<double>(nanos) / iterations, sum);
  return 0;
}
