#ifndef FUCKSHELL51_PROCESS_H_
#define FUCKSHELL51_PROCESS_H_

#include <atomic>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs51 {

struct CancelToken {
  std::atomic<bool> cancelled{false};
};

inline void throwIfCancelled(const CancelToken* cancel) {
  if (cancel && cancel->cancelled.load()) throw std::runtime_error("已取消");
}

struct ProcessResult {
  int code = -1;
  std::string stdoutText;
  std::string stderrText;
  std::string output;
};

// Spawns a child process without a console window, captures stdout/stderr,
// enforces `timeoutMs` (<= 0 disables) and observes `cancel` (optional).
ProcessResult runProcess(const std::string& command, const std::vector<std::string>& args, int64_t timeoutMs = 600000,
                         CancelToken* cancel = nullptr);

}  // namespace fs51

#endif  // FUCKSHELL51_PROCESS_H_
