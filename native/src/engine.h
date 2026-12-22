#ifndef FUCKSHELL51_ENGINE_H_
#define FUCKSHELL51_ENGINE_H_

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "pwsh7.h"

namespace fs51 {

struct Config {
  bool enabled = true;
  std::string pwshPath;
  std::string autoInstall = "off";
  bool verify = true;
  bool systemPrompt = true;
  bool tool = true;
  bool command = true;
  bool route = true;
  std::string toJson() const;
};

struct CandidateRow {
  std::string path;
  std::string source;
  bool ok = false;
  bool seven = false;
  bool hasVersion = false;
  std::string version;
  bool hasMajor = false;
  int major = 0;
  bool hasResolved = false;
  std::string resolved;
  bool hasError = false;
  std::string error;
  bool hasE2e = false;
  bool e2eOk = false;
  bool e2eHasError = false;
  std::string e2eError;
};

struct DefaultProgram {
  bool present = false;
  std::string executable;
  bool hasVersion = false;
  std::string version;
  bool seven = false;
  std::string name;
};

struct InstallState {
  bool running = false;
  bool hasMethod = false;
  std::string method;
  bool hasStartedAt = false;
  int64_t startedAt = 0;
  bool hasFinishedAt = false;
  int64_t finishedAt = 0;
  int ok = -1;  // -1 = undefined, 0 = false, 1 = true
  std::vector<std::string> log;
};

class Engine {
 public:
  explicit Engine(Config config);

  // State snapshot helpers (all called on the JS thread).
  std::string phase();
  std::string message();
  std::string portableDir();
  std::string installMethodForDisplay();  // "undefined" when unset, matching String(undefined)
  std::string statusText();
  std::string promptText();
  std::string snapshotJson();

  // Refresh state machine (texts and transitions mirror index.js exactly).
  std::string beginRefresh(const std::string& reason);
  std::string scanWork(const std::string& defaultExecutable, bool hasDefaultExecutable, CancelToken* cancel = nullptr);
  std::string markMissing();
  std::string markFailed(const std::string& reason);
  std::string markFailedNoShell();
  std::string markFailedBadShell();
  std::string candidatePath(int index);
  std::string recordE2E(int index, bool ok, bool hasError, const std::string& error);
  std::string markFailedVerify();
  std::string activateVerified();
  std::string activateNoVerify(int index);

  // Install state machine.
  std::string beginInstall(const std::string& method);
  std::string pushInstallLog(const std::string& line);
  void markInstallSuccess();
  void markInstallFailed();
  std::string installSuccessOutcome();
  std::string installFailureOutcome(const std::string& chosen, const std::string& message);

  const Config& config() const { return config_; }

 private:
  Config config_;
  std::string portableDir_;
  WindowsInfo os_;
  std::string phase_;
  std::string message_;
  bool hasPath_ = false;
  std::string path_;
  bool hasVersion_ = false;
  std::string version_;
  bool hasSource_ = false;
  std::string source_;
  bool verified_ = false;
  DefaultProgram dshDefault_;
  std::vector<CandidateRow> candidates_;
  InstallState install_;
  int64_t updatedAt_ = 0;
  bool autoInstallTried_ = false;
  int chosenIndex_ = -1;
  std::mutex mutex_;

  void setPhaseLocked(const std::string& phase, const std::string& message);
  void clearActiveLocked();
  std::string statusTextLocked();
  std::string promptTextLocked();
  std::string sourceLabelOrRaw(const std::string& source);
  static std::string candidateRowToJson(const CandidateRow& row);
};

}  // namespace fs51

#endif  // FUCKSHELL51_ENGINE_H_
