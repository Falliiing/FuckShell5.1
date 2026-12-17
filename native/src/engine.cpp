#include "engine.h"

#include <algorithm>

#include "util.h"

namespace fs51 {

namespace {

const char* const kShell51Name = "Windows PowerShell";
const char* const kShell7Name = "Windows PowerShell 7";

std::string boolJson(bool value) { return value ? "true" : "false"; }

std::string optString(bool present, const std::string& value) { return present ? jsonString(value) : std::string(); }

}  // namespace

Config configFromJsonFields(bool enabled, const std::string& pwshPath, const std::string& autoInstall, bool verify,
                            bool systemPrompt, bool tool, bool command, bool route) {
  Config config;
  config.enabled = enabled;
  config.pwshPath = pwshPath;
  config.autoInstall = autoInstall;
  config.verify = verify;
  config.systemPrompt = systemPrompt;
  config.tool = tool;
  config.command = command;
  config.route = route;
  return config;
}

std::string Config::toJson() const {
  std::string json = "{";
  json += "\"enabled\":" + boolJson(enabled);
  json += ",\"pwshPath\":" + jsonString(pwshPath);
  json += ",\"autoInstall\":" + jsonString(autoInstall);
  json += ",\"verify\":" + boolJson(verify);
  json += ",\"systemPrompt\":" + boolJson(systemPrompt);
  json += ",\"tool\":" + boolJson(tool);
  json += ",\"command\":" + boolJson(command);
  json += ",\"route\":" + boolJson(route);
  json += "}";
  return json;
}

Engine::Engine(Config config) : config_(std::move(config)) {
  portableDir_ = portableRoot();
  os_ = windowsInfo();
  phase_ = config_.enabled ? "starting" : "disabled";
  message_ = config_.enabled ? "正在探测 PowerShell 7…" : "插件已在配置中禁用（enabled: false）。";
  updatedAt_ = nowMs();
}

void Engine::setPhaseLocked(const std::string& phase, const std::string& message) {
  phase_ = phase;
  message_ = message;
  updatedAt_ = nowMs();
}

void Engine::clearActiveLocked() {
  hasPath_ = false;
  path_.clear();
  hasVersion_ = false;
  version_.clear();
  hasSource_ = false;
  source_.clear();
  verified_ = false;
}

std::string Engine::sourceLabelOrRaw(const std::string& source) {
  std::string label = sourceLabel(source);
  return label.empty() ? source : label;
}

std::string Engine::phase() {
  std::lock_guard<std::mutex> lock(mutex_);
  return phase_;
}

std::string Engine::message() {
  std::lock_guard<std::mutex> lock(mutex_);
  return message_;
}

std::string Engine::portableDir() {
  std::lock_guard<std::mutex> lock(mutex_);
  return portableDir_;
}

std::string Engine::installMethodForDisplay() {
  std::lock_guard<std::mutex> lock(mutex_);
  return install_.hasMethod ? install_.method : "undefined";
}

std::string Engine::beginRefresh(const std::string& /*reason*/) {
  std::lock_guard<std::mutex> lock(mutex_);
  updatedAt_ = nowMs();
  os_ = windowsInfo();
  if (!os_.windows || !os_.supported) {
    clearActiveLocked();
    candidates_.clear();
    setPhaseLocked("unsupported", os_.reason);
    return "{\"done\":true,\"deactivate\":true,\"log\":" + jsonString(os_.reason) + "}";
  }
  return "{\"done\":false}";
}

std::string Engine::scanWork(const std::string& defaultExecutable, bool hasDefaultExecutable) {
  if (hasDefaultExecutable) {
    ProbeVersionResult probe = probeVersion(defaultExecutable);
    std::lock_guard<std::mutex> lock(mutex_);
    dshDefault_.present = true;
    dshDefault_.executable = defaultExecutable;
    dshDefault_.hasVersion = probe.ok && probe.hasVersion;
    dshDefault_.version = probe.version;
    dshDefault_.seven = probe.seven;
    dshDefault_.name = probe.seven ? kShell7Name : kShell51Name;
  } else {
    std::lock_guard<std::mutex> lock(mutex_);
    dshDefault_ = DefaultProgram();
  }

  std::string configured;
  std::string current;
  std::string portableDir;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    configured = config_.pwshPath;
    portableDir = portableDir_;
  }
  if (hasDefaultExecutable) current = defaultExecutable;

  std::vector<Candidate> found = findCandidates(configured, current, portableDir);
  {
    std::lock_guard<std::mutex> lock(mutex_);
    candidates_.clear();
    chosenIndex_ = -1;
  }
  std::vector<int> verifiedIndices;
  for (const Candidate& candidate : found) {
    ProbeVersionResult probe = probeVersion(candidate.path);
    CandidateRow row;
    row.path = candidate.path;
    row.source = candidate.source;
    row.ok = probe.ok;
    row.seven = probe.seven;
    row.hasVersion = probe.hasVersion;
    row.version = probe.version;
    row.hasMajor = probe.hasMajor;
    row.major = probe.major;
    row.hasResolved = probe.hasResolved;
    row.resolved = probe.resolved;
    row.hasError = !probe.ok && !probe.error.empty();
    row.error = probe.error;
    std::lock_guard<std::mutex> lock(mutex_);
    candidates_.push_back(row);
    if (probe.ok && probe.seven) verifiedIndices.push_back(static_cast<int>(candidates_.size()) - 1);
  }

  std::string json = "{\"verified\":[";
  for (size_t i = 0; i < verifiedIndices.size(); ++i) {
    if (i > 0) json += ",";
    json += std::to_string(verifiedIndices[i]);
  }
  json += "]}";
  return json;
}

std::string Engine::markMissing() {
  std::lock_guard<std::mutex> lock(mutex_);
  clearActiveLocked();
  setPhaseLocked("missing", "宿主机上没有找到 PowerShell 7（pwsh.exe），AI 当前使用 Windows PowerShell 5.1。");
  std::string logWarn = message_ + " 可在插件设置页、斜杠命令 /fuckshell 或让 AI 调用 fuckshell 工具安装。";
  std::string autoInstall = "null";
  if (config_.autoInstall != "off" && !autoInstallTried_) {
    autoInstallTried_ = true;
    autoInstall = jsonString(config_.autoInstall);
  }
  return "{\"log\":" + jsonString(logWarn) + ",\"autoInstall\":" + autoInstall + "}";
}

std::string Engine::markFailedNoShell() {
  std::lock_guard<std::mutex> lock(mutex_);
  clearActiveLocked();
  setPhaseLocked("failed", "没有找到 DSH 的 shell 执行器（ctx.shell），无法强制切换到 PowerShell 7。");
  return message_;
}

std::string Engine::markFailedBadShell() {
  std::lock_guard<std::mutex> lock(mutex_);
  clearActiveLocked();
  setPhaseLocked("failed", "DSH 执行器结构与预期不符，无法强制切换到 PowerShell 7；AI 仍使用 DSH 默认 Shell。");
  return message_;
}

std::string Engine::candidatePath(int index) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (index < 0 || index >= static_cast<int>(candidates_.size())) return std::string();
  return candidates_[static_cast<size_t>(index)].path;
}

std::string Engine::recordE2E(int index, bool ok, bool hasError, const std::string& error) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (index < 0 || index >= static_cast<int>(candidates_.size())) return "{\"chosen\":false}";
  CandidateRow& row = candidates_[static_cast<size_t>(index)];
  row.hasE2e = true;
  row.e2eOk = ok;
  row.e2eHasError = hasError;
  row.e2eError = error;
  if (ok) {
    verified_ = true;
    chosenIndex_ = index;
    return "{\"chosen\":true}";
  }
  std::string warning = "候选 " + row.path + " 无法通过 DSH 执行器运行：" + row.e2eError;
  return "{\"chosen\":false,\"warn\":" + jsonString(warning) + "}";
}

std::string Engine::markFailedVerify() {
  std::lock_guard<std::mutex> lock(mutex_);
  clearActiveLocked();
  std::vector<std::string> details;
  std::vector<std::string> versions;
  for (const CandidateRow& row : candidates_) {
    if (!(row.ok && row.seven)) continue;
    versions.push_back(row.version);
    std::string reason = (row.hasE2e && row.e2eHasError && !row.e2eError.empty()) ? row.e2eError : "未知错误";
    details.push_back(row.path + " → " + reason);
  }
  std::string detail = joinStrings(details, "；");
  std::string versionText = joinStrings(versions, " / ");
  std::string message = std::string("找到 ") + kShell7Name + "（pwsh " + versionText +
                        "），但没有一个能通过 DSH 执行器实际运行，AI 仍使用 DSH 默认 Shell。原因：" + detail +
                        "。可改用 winget 或 MSI 方式安装后重新探测，或在插件配置里关闭 verify。";
  setPhaseLocked("failed", message);
  return message_;
}

std::string Engine::activateVerified() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (chosenIndex_ < 0 || chosenIndex_ >= static_cast<int>(candidates_.size())) {
    return "{\"info\":\"\"}";
  }
  const CandidateRow& chosen = candidates_[static_cast<size_t>(chosenIndex_)];
  hasPath_ = true;
  path_ = chosen.path;
  hasVersion_ = true;
  version_ = chosen.version;
  hasSource_ = true;
  source_ = chosen.source;
  updatedAt_ = nowMs();
  verified_ = true;
  setPhaseLocked("active", std::string("AI 的命令现在运行在 ") + kShell7Name + "（pwsh " + chosen.version + "）。");
  std::string label = sourceLabelOrRaw(chosen.source);
  std::string info = std::string("AI 默认使用 ") + kShell7Name + "：" + chosen.path + "（" + label +
                     "），已通过 DSH 执行器确认。";
  return "{\"info\":" + jsonString(info) + "}";
}

std::string Engine::activateNoVerify(int index) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (index < 0 || index >= static_cast<int>(candidates_.size())) return "{\"warn\":\"\"}";
  const CandidateRow& chosen = candidates_[static_cast<size_t>(index)];
  hasPath_ = true;
  path_ = chosen.path;
  hasVersion_ = true;
  version_ = chosen.version;
  hasSource_ = true;
  source_ = chosen.source;
  verified_ = false;
  setPhaseLocked("active",
                 std::string("AI 的命令指向 ") + kShell7Name + "（pwsh " + chosen.version + "）；已按配置跳过执行器验证。");
  std::string label = sourceLabelOrRaw(chosen.source);
  std::string warning = "已把执行器指向 " + chosen.path + "（" + label + "）；verify 已关闭，未做端到端确认。";
  return "{\"warn\":" + jsonString(warning) + "}";
}

std::string Engine::beginInstall(const std::string& method) {
  std::lock_guard<std::mutex> lock(mutex_);
  std::string chosen = "zip";
  if (method == "winget" || method == "msi" || method == "zip") chosen = method;
  if (!os_.windows || !os_.supported) {
    return "{\"ok\":false,\"text\":" + jsonString("无法安装：" + os_.reason) + "}";
  }
  if (install_.running) {
    std::string current = install_.hasMethod ? install_.method : "undefined";
    return "{\"ok\":false,\"text\":" +
           jsonString("已有安装任务在进行（" + current + "），请稍后再试。") + "}";
  }
  install_.running = true;
  install_.hasMethod = true;
  install_.method = chosen;
  install_.hasStartedAt = true;
  install_.startedAt = nowMs();
  install_.hasFinishedAt = false;
  install_.finishedAt = 0;
  install_.ok = -1;
  install_.log.clear();
  setPhaseLocked("installing", std::string("正在安装 ") + kShell7Name + "（" + chosen + "）…");
  return "{\"ok\":true,\"method\":" + jsonString(chosen) + "}";
}

std::string Engine::pushInstallLog(const std::string& line) {
  std::string text = trim(line);
  if (text.empty()) return std::string();
  std::vector<std::string> rawLines = splitLines(text);
  std::vector<std::string> lines;
  for (const std::string& part : rawLines) {
    // splitLines already removed the \r of \r\n; JS split(/\r?\n/) keeps a lone \r only as content.
    lines.push_back(part);
  }
  std::lock_guard<std::mutex> lock(mutex_);
  std::string timestamp = localTimeHms();
  for (const std::string& part : lines) {
    install_.log.push_back("[" + timestamp + "] " + part);
  }
  if (install_.log.size() > 200) {
    install_.log.erase(install_.log.begin(), install_.log.begin() + (install_.log.size() - 200));
  }
  return text;
}

void Engine::markInstallSuccess() {
  std::lock_guard<std::mutex> lock(mutex_);
  install_.ok = 1;
  install_.running = false;
  install_.hasFinishedAt = true;
  install_.finishedAt = nowMs();
}

void Engine::markInstallFailed() {
  std::lock_guard<std::mutex> lock(mutex_);
  install_.ok = 0;
  install_.running = false;
  install_.hasFinishedAt = true;
  install_.finishedAt = nowMs();
}

std::string Engine::statusTextLocked() {
  std::vector<std::string> lines;
  if (phase_ == "active") {
    lines.push_back(std::string("AI 当前使用：") + kShell7Name + "（pwsh " + version_ + "）");
    lines.push_back("路径：" + path_);
    lines.push_back("来源：" + sourceLabelOrRaw(source_));
    lines.push_back(verified_ ? "确认：已通过 DSH 执行器实际运行验证。" : "确认：已按配置跳过执行器验证（verify=false）。");
  } else if (phase_ == "missing") {
    lines.push_back("AI 当前使用：Windows PowerShell 5.1（宿主机没有 PowerShell 7）");
    if (dshDefault_.present) lines.push_back("DSH 默认路径：" + dshDefault_.executable);
    lines.push_back(std::string("可安装 ") + kShell7Name +
                    "：winget（winget 安装）、msi（官网 MSI，需管理员）、zip（官网 ZIP 便携版，无需管理员）。");
    lines.push_back("安装不会删除 Windows PowerShell 5.1；安装完成后 AI 立即改用 PowerShell 7。");
  } else if (phase_ == "unsupported") {
    lines.push_back("AI 当前使用：Windows PowerShell 5.1");
    lines.push_back(os_.reason);
  } else if (phase_ == "installing") {
    lines.push_back(std::string("正在安装 ") + kShell7Name + "（" + (install_.hasMethod ? install_.method : "undefined") +
                    "），完成后 AI 会立即切换。");
    lines.push_back("安装期间 AI 仍使用：Windows PowerShell 5.1");
  } else {
    lines.push_back(message_.empty() ? "插件尚未完成探测。" : message_);
  }
  if (dshDefault_.present && phase_ != "missing") {
    std::string line = std::string("DSH 默认（未加载本插件时）：") + dshDefault_.name + " " +
                       (dshDefault_.hasVersion ? dshDefault_.version : "") + " → " + dshDefault_.executable;
    lines.push_back(trim(line));
  }
  if (!install_.log.empty() && phase_ != "installing") {
    lines.push_back("最近安装（" + (install_.hasMethod ? install_.method : "undefined") + "，" +
                    (install_.ok == 1 ? "成功" : "失败") + "）：");
    size_t count = std::min<size_t>(6, install_.log.size());
    std::vector<std::string> tail(install_.log.end() - static_cast<std::ptrdiff_t>(count), install_.log.end());
    lines.push_back(joinStrings(tail, "\n"));
  }
  return joinStrings(lines, "\n");
}

std::string Engine::statusText() {
  std::lock_guard<std::mutex> lock(mutex_);
  return statusTextLocked();
}

std::string Engine::promptTextLocked() {
  if (phase_ == "active") {
    std::vector<std::string> lines;
    lines.push_back("Shell: every command you run through the `pwsh` tool executes in Windows PowerShell 7 (pwsh " +
                    version_ + ") at `" + path_ + "`, not in Windows PowerShell 5.1.");
    lines.push_back(
        "Write PowerShell 7 syntax by default (ternary `? :`, null-coalescing `??`, pipeline chain operators `&&` / "
        "`||`, `ForEach-Object -Parallel`, `Join-String`, `-ErrorAction` with `&&`).");
    lines.push_back("Do not add 5.1-only workarounds. If you need a nested PowerShell, start `pwsh`, never "
                    "`powershell.exe` (that one is 5.1).");
    if (!verified_) {
      lines.push_back(
          "Caveat: end-to-end confirmation through the host shell runner was skipped by configuration (verify=false); "
          "if a PowerShell 7-only feature fails, fall back to 5.1-compatible syntax and mention it.");
    }
    return joinStrings(lines, "\n");
  }
  if (phase_ == "installing") {
    return "Shell: Windows PowerShell 7 is being installed right now; until it finishes your commands run in Windows "
           "PowerShell 5.1. Use 5.1-compatible syntax for now.";
  }
  if (phase_ == "missing") {
    return "Shell: the host has NO PowerShell 7, so your commands run in Windows PowerShell 5.1. Use only "
           "5.1-compatible syntax (no ternary `? :`, no `??`, no `&&` / `||` pipelines).\n"
           "If the user wants PowerShell 7, tell them it can be installed with the `fuckshell` tool (action \"install\", "
           "method \"winget\" | \"msi\" | \"zip\"); installation keeps Windows PowerShell 5.1 and the AI switches to "
           "PowerShell 7 immediately afterwards. Install only when the user asks.";
  }
  if (phase_ == "unsupported") {
    return "Shell: your commands run in Windows PowerShell 5.1. " + os_.reason + " Use only 5.1-compatible syntax.";
  }
  if (phase_ == "failed") {
    return "Shell: this host could not switch its shell to PowerShell 7, so commands run in whatever the harness "
           "resolved (possibly Windows PowerShell 5.1). Use 5.1-compatible syntax.";
  }
  return "";
}

std::string Engine::promptText() {
  std::lock_guard<std::mutex> lock(mutex_);
  return promptTextLocked();
}

std::string Engine::candidateRowToJson(const CandidateRow& row) {
  std::string json = "{";
  json += "\"path\":" + jsonString(row.path);
  json += ",\"source\":" + jsonString(row.source);
  json += ",\"ok\":" + boolJson(row.ok && row.seven);
  if (row.hasVersion) json += ",\"version\":" + jsonString(row.version);
  if (row.hasError) json += ",\"error\":" + jsonString(row.error);
  if (row.hasE2e) {
    json += ",\"e2e\":" + boolJson(row.e2eOk);
    if (row.e2eHasError) json += ",\"e2eError\":" + jsonString(row.e2eError);
  }
  json += "}";
  return json;
}

std::string Engine::snapshotJson() {
  std::lock_guard<std::mutex> lock(mutex_);
  bool active = phase_ == "active";
  std::string json = "{";
  json += "\"phase\":" + jsonString(phase_);
  json += ",\"message\":" + jsonString(message_);

  json += ",\"shell\":{";
  json += "\"name\":" + jsonString(active ? kShell7Name : kShell51Name);
  json += ",\"version\":" + jsonString(active ? version_ : "5.1");
  if (active) {
    if (hasPath_) json += ",\"path\":" + jsonString(path_);
  } else if (dshDefault_.present) {
    json += ",\"path\":" + jsonString(dshDefault_.executable);
  }
  if (active && hasSource_) json += ",\"source\":" + jsonString(sourceLabelOrRaw(source_));
  json += ",\"verified\":" + boolJson(active ? verified_ : false);
  json += "}";

  if (dshDefault_.present) {
    json += ",\"dshDefault\":{";
    json += "\"executable\":" + jsonString(dshDefault_.executable);
    if (dshDefault_.hasVersion) json += ",\"version\":" + jsonString(dshDefault_.version);
    json += ",\"seven\":" + boolJson(dshDefault_.seven);
    json += ",\"name\":" + jsonString(dshDefault_.name);
    json += "}";
  }

  json += ",\"os\":" + os_.toJson();

  json += ",\"candidates\":[";
  for (size_t i = 0; i < candidates_.size(); ++i) {
    if (i > 0) json += ",";
    json += candidateRowToJson(candidates_[i]);
  }
  json += "]";

  json += ",\"install\":{";
  json += "\"running\":" + boolJson(install_.running);
  if (install_.hasMethod) json += ",\"method\":" + jsonString(install_.method);
  if (install_.ok == 0) json += ",\"ok\":false";
  if (install_.ok == 1) json += ",\"ok\":true";
  if (install_.hasStartedAt) json += ",\"startedAt\":" + std::to_string(install_.startedAt);
  if (install_.hasFinishedAt) json += ",\"finishedAt\":" + std::to_string(install_.finishedAt);
  json += ",\"log\":[";
  size_t logCount = std::min<size_t>(40, install_.log.size());
  for (size_t i = install_.log.size() - logCount, n = 0; i < install_.log.size(); ++i, ++n) {
    if (n > 0) json += ",";
    json += jsonString(install_.log[i]);
  }
  json += "]}";

  json += ",\"methods\":[\"winget\",\"msi\",\"zip\"]";
  json += ",\"portableDir\":" + jsonString(portableDir_);
  json += ",\"config\":" + config_.toJson();
  json += ",\"updatedAt\":" + std::to_string(updatedAt_);
  json += "}";
  return json;
}

std::string Engine::installSuccessOutcome() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (phase_ != "active") {
    return "{\"ok\":false,\"text\":" +
           jsonString("安装已完成，但 AI 还没有切换到 PowerShell 7：" + message_ + "\n\n" + statusTextLocked()) + "}";
  }
  return "{\"ok\":true,\"text\":" +
         jsonString(std::string(kShell7Name) + " 安装完成，AI 已立即切换（无需重启 DSH）。\n\n" + statusTextLocked()) +
         "}";
}

std::string Engine::installFailureOutcome(const std::string& chosen, const std::string& message) {
  std::lock_guard<std::mutex> lock(mutex_);
  size_t count = std::min<size_t>(10, install_.log.size());
  std::vector<std::string> tail(install_.log.end() - static_cast<std::ptrdiff_t>(count), install_.log.end());
  std::string text = "安装失败（" + chosen + "）：" + message + "\n" + joinStrings(tail, "\n");
  return "{\"ok\":false,\"text\":" + jsonString(text) + "}";
}

}  // namespace fs51