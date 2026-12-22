#ifndef FUCKSHELL51_PWSH7_H_
#define FUCKSHELL51_PWSH7_H_

#include <functional>
#include <string>
#include <vector>

#include "process.h"

namespace fs51 {

constexpr int kMinWindowsBuild = 14393;
extern const char* const kInstallMethods[3];  // winget, msi, zip
extern const char* const kProbeCommand;
extern const char* const kSourceLabelMsi;
extern const char* const kSourceLabelPortable;

const std::string& probeCommand();
std::string sourceLabel(const std::string& source);  // returns "" when unknown
std::string sourceLabelMapJson();

struct WindowsInfo {
  bool windows = true;
  bool supported = false;
  std::string release;
  int build = 0;
  std::string arch;
  std::string reason;
  std::string toJson() const;
};

std::string osRelease();
std::string processArch();
std::string assetArch();
std::string portableRoot();
WindowsInfo windowsInfo();

struct ProbeResult {
  std::string version;
  int major = 0;
  bool seven = false;
  bool hasResolved = false;
  std::string resolved;
};

bool parseProbe(const std::string& text, ProbeResult& out);

struct ProbeVersionResult {
  bool ok = false;
  bool seven = false;
  bool hasVersion = false;
  std::string version;
  bool hasMajor = false;
  int major = 0;
  bool hasResolved = false;
  std::string resolved;
  std::string error;
  std::string toJson() const;
};

ProbeVersionResult probeVersion(const std::string& executable, int timeoutMs = 20000, CancelToken* cancel = nullptr);

struct Candidate {
  std::string path;
  std::string source;
};

std::vector<Candidate> findCandidates(const std::string& configured, const std::string& current,
                                      const std::string& portableDir);

bool parseHashes(const std::string& text, const std::string& assetName, std::string* outHash);

struct ReleaseInfo {
  std::string version;
  std::string zip;
  std::string hashes;
  std::string msi;
  std::string msiVersion;
  std::string msiHashes;
  std::string source;
  bool hasHashes = false;
  bool hasMsi = false;
  bool hasMsiVersion = false;
  bool hasMsiHashes = false;
  std::string toJson() const;
};

ReleaseInfo resolveRelease(const std::string& api, CancelToken* cancel);

struct InstallResult {
  std::string method;
  std::string summary;
  std::string path;
  bool hasPath = false;
  std::string toJson() const;
};

InstallResult installPowerShell7(const std::string& method, const std::string& portableDir,
                                 const std::function<void(const std::string&)>& log, CancelToken* cancel);

}  // namespace fs51

#endif  // FUCKSHELL51_PWSH7_H_
