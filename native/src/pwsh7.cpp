#include "pwsh7.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <regex>
#include <stdexcept>
#include <string>

#include "http.h"
#include "json.h"
#include "sha256.h"
#include "util.h"

namespace fs51 {

const char* const kInstallMethods[3] = {"winget", "msi", "zip"};
const char* const kProbeCommand =
    "$OutputEncoding = [Console]::OutputEncoding = [Text.Encoding]::UTF8; $PSVersionTable.PSVersion.ToString() + "
    "'|' + (Get-Process -Id $PID).Path";

namespace {

const char* const kUserAgent = "dsh-fuckshell51";
constexpr unsigned long long kMaxDownloadBytes = 700ULL * 1024 * 1024;
const char* const kReleaseApi = "https://api.github.com/repos/PowerShell/PowerShell/releases/latest";
const char* const kReleasesApi = "https://api.github.com/repos/PowerShell/PowerShell/releases";
const char* const kReleasePrefix = "https://github.com/PowerShell/PowerShell/releases/download/";
const char* const kAkaMs = "https://aka.ms/powershell-release";

const char* const kMsiScript =
    "param([Parameter(Mandatory = $true)][string]$Msi)\n"
    "$ErrorActionPreference = 'Stop'\n"
    "$arguments = @('/i', '\"' + $Msi + '\"', '/qn', '/norestart', 'ADD_EXPLORER_CONTEXT_MENU_OPENPOWERSHELL=1', "
    "'ENABLE_PSREMOTING=1', 'REGISTER_MANIFEST=1', 'USE_MU=0', 'ENABLE_MU=0')\n"
    "$process = Start-Process -FilePath 'msiexec.exe' -ArgumentList $arguments -Verb RunAs -Wait -PassThru\n"
    "Write-Output ('MSI_EXIT=' + $process.ExitCode)\n"
    "exit $process.ExitCode\n";

std::string last12(const std::string& text) { return text.size() > 12 ? text.substr(0, 12) : text; }

std::string candidateSourceLabel(const std::string& source) {
  if (source == "configured") return "插件配置 pwshPath";
  if (source == "current") return "DSH 当前解析到的 pwsh";
  if (source == "msi") return "官方 MSI 安装（Program Files\\PowerShell\\7）";
  if (source == "portable") return "插件下载的官方 ZIP 便携版";
  if (source == "preview") return "PowerShell 7 Preview";
  if (source == "store") return "Microsoft Store 安装";
  if (source == "path") return "PATH 中的 pwsh.exe";
  return "";
}

bool splitPathListImpl(const std::string& value, std::vector<std::string>& out);

std::string expandEnv(const std::string& value) {
  std::string result;
  size_t i = 0;
  while (i < value.size()) {
    if (value[i] == '%') {
      size_t close = value.find('%', i + 1);
      if (close != std::string::npos && close > i + 1) {
        std::string name = value.substr(i + 1, close - i - 1);
        std::string replacement = envGet(name);
        if (!replacement.empty()) {
          result += replacement;
          i = close + 1;
          continue;
        }
      }
    }
    result.push_back(value[i]);
    ++i;
  }
  return result;
}

std::vector<std::string> splitPathList(const std::string& value) {
  std::vector<std::string> entries;
  splitPathListImpl(value, entries);
  return entries;
}

bool splitPathListImpl(const std::string& value, std::vector<std::string>& out) {
  size_t start = 0;
  while (start <= value.size()) {
    size_t semicolon = value.find(';', start);
    std::string entry = semicolon == std::string::npos ? value.substr(start) : value.substr(start, semicolon - start);
    entry = trim(expandEnv(trim(entry)));
    if (entry.size() >= 2 && entry.front() == '"' && entry.back() == '"') {
      entry = trim(entry.substr(1, entry.size() - 2));
    }
    if (!entry.empty()) out.push_back(entry);
    if (semicolon == std::string::npos) break;
    start = semicolon + 1;
  }
  return true;
}

std::vector<std::string> registryPathEntries() {
  const char* keys[2] = {"HKLM\\SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", "HKCU\\Environment"};
  std::vector<std::string> entries;
  for (const char* key : keys) {
    ProcessResult result = runProcess("reg.exe", {"query", key, "/v", "Path"}, 10000, nullptr);
    for (const std::string& rawLine : splitLines(result.output)) {
      std::string line = rawLine;
      size_t position = 0;
      while (position < line.size() && (line[position] == ' ' || line[position] == '\t')) ++position;
      line = line.substr(position);
      if (toLowerAscii(line.substr(0, 4)) != "path") continue;
      size_t afterName = 4;
      if (afterName >= line.size() || (line[afterName] != ' ' && line[afterName] != '\t')) continue;
      while (afterName < line.size() && (line[afterName] == ' ' || line[afterName] == '\t')) ++afterName;
      std::string rest = line.substr(afterName);
      std::string lowerRest = toLowerAscii(rest.substr(0, 14));
      if (lowerRest.compare(0, 6, "reg_sz") == 0) {
        rest = rest.substr(6);
      } else if (lowerRest.compare(0, 12, "reg_expand_sz") == 0) {
        rest = rest.substr(12);
      } else {
        continue;
      }
      while (!rest.empty() && (rest[0] == ' ' || rest[0] == '\t')) rest.erase(rest.begin());
      std::vector<std::string> parts = splitPathList(rest);
      entries.insert(entries.end(), parts.begin(), parts.end());
      break;  // one Path value per key
    }
  }
  return entries;
}

std::string joinPath(const std::string& a, const std::string& b) { return pathJoin(a, b); }

// --- HTTP helpers -----------------------------------------------------------

std::string curlPath() {
  std::string candidate = pathJoin(pathJoin(systemRoot(), "System32"), "curl.exe");
  return existsAny(candidate) ? candidate : std::string();
}

std::string httpGetText(const std::string& url, CancelToken* cancel, int timeoutMs = 30000) {
  std::string curl = curlPath();
  if (!curl.empty()) {
    int maxTime = static_cast<int>((timeoutMs + 999) / 1000);
    ProcessResult result = runProcess(
        curl, {"-sS", "-L", "--fail", "--max-time", std::to_string(maxTime), "-A", kUserAgent, url}, timeoutMs, cancel);
    if (result.code == 0 && !trim(result.stdoutText).empty()) return result.stdoutText;
  }
  HttpResult response = winHttpRequest(url, "GET", true, timeoutMs, cancel);
  if (!response.transportOk) {
    throw std::runtime_error("请求失败：" + response.error + "（" + url + "）");
  }
  if (response.status < 200 || response.status >= 300) {
    throw std::runtime_error("请求失败：HTTP " + std::to_string(response.status) + "（" + url + "）");
  }
  return decodeOutputBytes(response.body);
}

void downloadFile(const std::string& url, const std::string& destination,
                  const std::function<void(const std::string&)>& log, CancelToken* cancel) {
  if (!startsWith(url, kReleasePrefix) && !startsWith(url, kAkaMs)) {
    throw std::runtime_error("拒绝非官方下载地址：" + url);
  }
  std::string curl = curlPath();
  if (!curl.empty()) {
    ProcessResult result = runProcess(
        curl,
        {"-sS", "-L", "--fail", "--retry", "2", "--max-time", "1800", "-A", kUserAgent, "-o", destination, url},
        1900000, cancel);
    if (result.code == 0 && existsAny(destination)) {
      if (log) log("下载完成");
      return;
    }
  }
  DownloadOutcome outcome = winHttpDownload(url, destination, 1900000, cancel, log);
  if (!outcome.ok) throw std::runtime_error(outcome.error.empty() ? "下载失败" : outcome.error);
}

void verifyAsset(const std::string& file, const std::string& assetName, bool hasHashesUrl,
                 const std::string& hashesUrl, const std::function<void(const std::string&)>& log, CancelToken* cancel) {
  if (!hasHashesUrl) {
    if (log) log("官方未提供校验文件，跳过 SHA-256 校验。");
    return;
  }
  try {
    std::string text = httpGetText(hashesUrl, cancel);
    std::string expected;
    if (!parseHashes(text, assetName, &expected)) {
      if (log) log("校验文件里没有 " + assetName + " 的哈希，跳过校验。");
      return;
    }
    std::string actual = sha256FileHex(file);
    if (actual != expected) {
      throw std::runtime_error("SHA-256 不匹配（期望 " + last12(expected) + "…，实际 " + last12(actual) + "…）");
    }
    if (log) log("SHA-256 校验通过。");
  } catch (const std::exception& error) {
    std::string message = error.what();
    if (startsWith(message, "SHA-256 不匹配")) throw;
    if (log) log("无法完成 SHA-256 校验（" + message + "），继续安装。");
  }
}

bool urlExists(const std::string& url, CancelToken* cancel) {
  std::string curl = curlPath();
  if (!curl.empty()) {
    ProcessResult result =
        runProcess(curl, {"-sS", "-I", "-L", "--fail", "--max-time", "30", "-A", kUserAgent, url}, 40000, cancel);
    return result.code == 0;
  }
  HttpResult response = winHttpRequest(url, "HEAD", true, 40000, cancel);
  return response.transportOk && response.status >= 200 && response.status < 300;
}

std::string resolveUrl(const std::string& base, const std::string& location) {
  std::string loc = trim(location);
  if (loc.empty()) return base;
  // Absolute URL with scheme.
  bool hasScheme = false;
  if (!loc.empty() && ((loc[0] >= 'a' && loc[0] <= 'z') || (loc[0] >= 'A' && loc[0] <= 'Z'))) {
    size_t i = 1;
    while (i < loc.size() && ((loc[i] >= 'a' && loc[i] <= 'z') || (loc[i] >= 'A' && loc[i] <= 'Z') ||
                              (loc[i] >= '0' && loc[i] <= '9') || loc[i] == '+' || loc[i] == '-' || loc[i] == '.')) {
      ++i;
    }
    if (i < loc.size() && loc[i] == ':') {
      size_t slash = loc.find('/', i + 1);
      if (slash == std::string::npos || loc.compare(i + 1, 2, "//") == 0) hasScheme = true;
    }
  }
  if (hasScheme) return loc;
  size_t schemeEnd = base.find("://");
  std::string scheme = schemeEnd == std::string::npos ? "https" : base.substr(0, schemeEnd);
  if (loc.compare(0, 2, "//") == 0) return scheme + ":" + loc;
  size_t hostStart = schemeEnd == std::string::npos ? 0 : schemeEnd + 3;
  size_t pathStart = base.find('/', hostStart);
  std::string origin = pathStart == std::string::npos ? base : base.substr(0, pathStart);
  if (!loc.empty() && loc[0] == '/') return origin + loc;
  std::string basePath = pathStart == std::string::npos ? "/" : base.substr(pathStart);
  size_t query = basePath.find_first_of("?#");
  if (query != std::string::npos) basePath = basePath.substr(0, query);
  size_t lastSlash = basePath.find_last_of('/');
  std::string directory = lastSlash == std::string::npos ? "/" : basePath.substr(0, lastSlash + 1);
  return origin + directory + loc;
}

std::string followRedirects(const std::string& start, CancelToken* cancel) {
  std::string url = start;
  for (int hop = 0; hop < 8; ++hop) {
    bool hasLocation = false;
    std::string location;
    try {
      HttpResult response = winHttpRequest(url, "GET", false, 30000, cancel);
      if (!response.transportOk) throw std::runtime_error(response.error);
      location = trim(response.location);
      hasLocation = !location.empty();
    } catch (...) {
      std::string curl = curlPath();
      ProcessResult result = runProcess(curl.empty() ? "curl.exe" : curl,
                                        {"-sS", "-I", "--max-time", "30", "-A", kUserAgent, url}, 40000, cancel);
      std::regex pattern("^location:\\s*(.+)$", std::regex::icase);
      std::smatch match;
      std::vector<std::string> lines = splitLines(result.output);
      for (const std::string& line : lines) {
        if (std::regex_search(line, match, pattern)) {
          location = trim(match[1].str());
          hasLocation = !location.empty();
          break;
        }
      }
    }
    if (!hasLocation) return url;
    url = resolveUrl(url, location);
  }
  return url;
}

const JsonValue* findAsset(const JsonValue& release, const std::string& name) {
  const JsonValue* assets = release.get("assets");
  if (assets == nullptr || !assets->isArray()) return nullptr;
  for (const JsonValue& asset : assets->array) {
    if (!asset.isObject()) continue;
    const JsonValue* assetName = asset.get("name");
    if (assetName != nullptr && assetName->isString() && assetName->string == name) return &asset;
  }
  return nullptr;
}

struct MsiCandidate {
  bool found = false;
  std::string version;
  std::string url;
  bool hasHashes = false;
  std::string hashes;
};

MsiCandidate newestMsiRelease(const std::string& arch, CancelToken* cancel) {
  MsiCandidate result;
  try {
    std::string body = httpGetText(std::string(kReleasesApi) + "?per_page=20", cancel);
    JsonValue parsed;
    if (!parseJson(body, parsed) || !parsed.isArray()) return result;
    for (const JsonValue& release : parsed.array) {
      if (!release.isObject()) continue;
      if (release.boolOr("draft", false) || release.boolOr("prerelease", false)) continue;
      std::string version = release.stringOr("tag_name");
      if (!version.empty() && version[0] == 'v') version = version.substr(1);
      if (version.empty()) continue;
      const JsonValue* msi = findAsset(release, "PowerShell-" + version + "-" + arch + ".msi");
      if (msi == nullptr) continue;
      const JsonValue* hashes = findAsset(release, "hashes.sha256");
      result.found = true;
      result.version = version;
      result.url = msi->stringOr("browser_download_url");
      if (hashes != nullptr) {
        result.hasHashes = true;
        result.hashes = hashes->stringOr("browser_download_url");
      }
      return result;
    }
  } catch (...) {
    // No MSI available: caller decides how to report it.
  }
  return result;
}

struct DownloadedAsset {
  std::string dir;
  std::string file;
  std::string name;
  std::string version;
};

DownloadedAsset downloadAsset(const ReleaseInfo& release, bool isMsi, const std::function<void(const std::string&)>& log,
                              CancelToken* cancel) {
  std::string version = isMsi ? (release.hasMsiVersion ? release.msiVersion : release.version) : release.version;
  std::string url = isMsi ? (release.hasMsi ? release.msi : std::string()) : release.zip;
  if (url.empty()) {
    if (isMsi) {
      throw std::runtime_error("官方发布页没有找到可用的 Windows MSI 安装包（最新版本 v" + release.version +
                               "），请改用 winget 或 zip。");
    }
    throw std::runtime_error("没有解析到官方 ZIP 地址。");
  }
  std::string name = "PowerShell-" + version + "-" + assetArch() + "." + (isMsi ? "msi" : "zip");
  if (!startsWith(url, kReleasePrefix)) throw std::runtime_error("拒绝非官方下载地址：" + url);
  DownloadedAsset asset;
  asset.dir = makeTempDir("fuckshell51-");
  asset.file = pathJoin(asset.dir, name);
  asset.name = name;
  asset.version = version;
  if (log) log("从官方发布页下载 " + name + "（" + release.source + "）…");
  downloadFile(url, asset.file, log, cancel);
  bool hasHashes = isMsi ? release.hasMsiHashes : release.hasHashes;
  std::string hashesUrl = isMsi ? release.msiHashes : release.hashes;
  verifyAsset(asset.file, name, hasHashes, hashesUrl, log, cancel);
  return asset;
}

void cleanupDir(const std::string& dir) { removeAll(dir); }

void appendProcessTail(const ProcessResult& result, size_t count, const std::function<void(const std::string&)>& log) {
  std::string tail = lastLines(result.output, count);
  if (!tail.empty() && log) log(tail);
}

InstallResult installWinget(const std::function<void(const std::string&)>& log, CancelToken* cancel) {
  std::string local = envGet("LOCALAPPDATA");
  std::vector<std::string> candidates;
  if (!local.empty()) {
    std::string localWinget = pathJoin(pathJoin(pathJoin(local, "Microsoft"), "WindowsApps"), "winget.exe");
    if (fileExists(localWinget)) candidates.push_back(localWinget);
  }
  std::string systemWinget = pathJoin(pathJoin(systemRoot(), "System32"), "winget.exe");
  if (fileExists(systemWinget)) candidates.push_back(systemWinget);
  if (candidates.empty()) {
    throw std::runtime_error("未找到 winget（需要「应用安装程序」）。请改用 msi 或 zip 方式。");
  }
  if (log) log("正在通过 winget 安装 Microsoft.PowerShell（不会移除 Windows PowerShell 5.1）…");
  std::vector<std::string> args = {"install", "--id",          "Microsoft.PowerShell", "--source",
                                   "winget",  "--accept-package-agreements", "--accept-source-agreements",
                                   "--silent", "--disable-interactivity"};
  auto alreadyInstalled = [](const std::string& text) {
    return containsIgnoreCaseAscii(text, "already installed") || containsBytes(text, "已安装");
  };
  auto staleSource = [](const std::string& text) {
    return containsIgnoreCaseAscii(text, "no package found") || containsBytes(text, "找不到与输入条件匹配的包");
  };
  ProcessResult result = runProcess(candidates[0], args, 30 * 60 * 1000, cancel);
  appendProcessTail(result, 8, log);
  if (result.code != 0 && !alreadyInstalled(result.output) && staleSource(result.output)) {
    if (log) log("winget 源索引可能已过期，正在更新 winget 源后重试…");
    ProcessResult update = runProcess(candidates[0], {"source", "update", "--name", "winget", "--accept-source-agreements"},
                                      10 * 60 * 1000, cancel);
    appendProcessTail(update, 4, log);
    result = runProcess(candidates[0], args, 30 * 60 * 1000, cancel);
    appendProcessTail(result, 8, log);
  }
  if (alreadyInstalled(result.output)) return {"winget", "winget 报告 PowerShell 7 已安装。"};
  if (result.code != 0) throw std::runtime_error("winget 退出码 " + std::to_string(result.code) + "（可改用 msi 或 zip 方式）");
  return {"winget", "winget 安装完成。"};
}

InstallResult installMsi(const std::function<void(const std::string&)>& log, CancelToken* cancel) {
  ReleaseInfo release = resolveRelease(kReleaseApi, cancel);
  if (release.hasMsiVersion && release.msiVersion != release.version) {
    if (log) {
      log("官方最新版本 v" + release.version + " 没有附带 Windows MSI，改用最新的带 MSI 的正式版 v" + release.msiVersion +
          "。");
    }
  }
  DownloadedAsset asset = downloadAsset(release, true, log, cancel);
  try {
    std::string script = pathJoin(asset.dir, "install.ps1");
    if (!writeTextFile(script, kMsiScript)) throw std::runtime_error("无法写入 MSI 安装脚本");
    if (log) log("正在以管理员权限静默安装 MSI（如弹出 UAC，请选择「是」）…");
    ProcessResult result = runProcess("powershell.exe",
                                      {"-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", script,
                                       asset.file},
                                      20 * 60 * 1000, cancel);
    appendProcessTail(result, 6, log);
    int code = result.code;
    std::regex exitPattern("MSI_EXIT=(-?[0-9]+)");
    std::smatch match;
    if (std::regex_search(result.output, match, exitPattern)) {
      code = std::atoi(match[1].str().c_str());
    }
    if (code != 0 && code != 3010) {
      if (code == 1) throw std::runtime_error("MSI 安装未完成（可能未授予管理员权限）。");
      throw std::runtime_error("msiexec 退出码 " + std::to_string(code));
    }
    InstallResult out;
    out.method = "msi";
    out.summary = "MSI 安装完成（" + asset.version + "）。";
    cleanupDir(asset.dir);
    return out;
  } catch (...) {
    cleanupDir(asset.dir);
    throw;
  }
}

InstallResult installZip(const std::string& portableDir, const std::function<void(const std::string&)>& log,
                         CancelToken* cancel) {
  ReleaseInfo release = resolveRelease(kReleaseApi, cancel);
  DownloadedAsset asset = downloadAsset(release, false, log, cancel);
  std::string parent = pathDirname(portableDir);
  std::string pid = std::to_string(GetCurrentProcessId());
  std::string staging = pathJoin(parent, ".staging-" + pid);
  try {
    removeAll(staging);
    mkdirAll(staging);
    std::string tar = pathJoin(pathJoin(systemRoot(), "System32"), "tar.exe");
    if (log) log("正在解压官方 ZIP…");
    ProcessResult result;
    if (existsAny(tar)) {
      result = runProcess(tar, {"-xf", asset.file, "-C", staging}, 15 * 60 * 1000, cancel);
    } else {
      std::string escapedFile = replaceAll(asset.file, "'", "''");
      std::string escapedStaging = replaceAll(staging, "'", "''");
      std::string command = "Expand-Archive -LiteralPath '" + escapedFile + "' -DestinationPath '" + escapedStaging +
                            "' -Force";
      result = runProcess("powershell.exe", {"-NoProfile", "-NonInteractive", "-Command", command}, 20 * 60 * 1000,
                          cancel);
    }
    if (result.code != 0 || !existsAny(pathJoin(staging, "pwsh.exe"))) {
      throw std::runtime_error("解压失败（退出码 " + std::to_string(result.code) + "）");
    }
    mkdirAll(parent);
    if (!removeAll(portableDir)) {
      // The old portable directory is still in use: move it aside, then replace.
      std::string trash = pathJoin(parent, ".old-" + pid);
      removeAll(trash);
      if (renamePath(portableDir, trash)) cleanupDir(trash);
    } else if (existsAny(portableDir)) {
      std::string trash = pathJoin(parent, ".old-" + pid);
      removeAll(trash);
      if (renamePath(portableDir, trash)) cleanupDir(trash);
    }
    if (!renamePath(staging, portableDir)) {
      throw std::runtime_error("无法将便携版移动到 " + portableDir);
    }
    InstallResult out;
    out.method = "zip";
    out.path = pathJoin(portableDir, "pwsh.exe");
    out.hasPath = true;
    out.summary = "ZIP 便携版已安装到 " + portableDir + "（" + release.version + "）。";
    cleanupDir(asset.dir);
    return out;
  } catch (...) {
    cleanupDir(asset.dir);
    removeAll(staging);
    throw;
  }
}

}  // namespace

const std::string& probeCommand() {
  static const std::string value(kProbeCommand);
  return value;
}

std::string sourceLabel(const std::string& source) { return candidateSourceLabel(source); }

std::string sourceLabelMapJson() {
  static const char* const keys[7] = {"configured", "current", "msi", "portable", "preview", "store", "path"};
  std::string json = "{";
  for (int i = 0; i < 7; ++i) {
    if (i > 0) json += ",";
    json += jsonString(keys[i]) + ":" + jsonString(candidateSourceLabel(keys[i]));
  }
  json += "}";
  return json;
}

std::string osRelease() {
  typedef LONG(WINAPI * RtlGetVersionFn)(PRTL_OSVERSIONINFOW);
  HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
  if (ntdll != nullptr) {
    RtlGetVersionFn rtlGetVersion = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
    if (rtlGetVersion != nullptr) {
      RTL_OSVERSIONINFOW info;
      ZeroMemory(&info, sizeof(info));
      info.dwOSVersionInfoSize = sizeof(info);
      if (rtlGetVersion(&info) == 0) {
        return std::to_string(info.dwMajorVersion) + "." + std::to_string(info.dwMinorVersion) + "." +
               std::to_string(info.dwBuildNumber);
      }
    }
  }
  return "10.0.0";
}

std::string processArch() {
#if defined(_M_ARM64) || defined(__aarch64__)
  return "arm64";
#elif defined(_M_IX86) || defined(__i386__)
  return "ia32";
#else
  return "x64";
#endif
}

std::string assetArch() {
  std::string arch = processArch();
  if (arch == "arm64") return "win-arm64";
  if (arch == "ia32") return "win-x86";
  return "win-x64";
}

std::string portableRoot() {
  std::string base = envGet("LOCALAPPDATA");
  if (base.empty()) base = envGet("USERPROFILE");
  if (base.empty()) {
    std::string drive = envGet("HOMEDRIVE");
    std::string homePath = envGet("HOMEPATH");
    base = drive + homePath;
  }
  return pathJoin(pathJoin(base, "FuckShell5.1"), "Windows PowerShell 7");
}

std::string WindowsInfo::toJson() const {
  std::string json = "{";
  json += "\"windows\":" + std::string(windows ? "true" : "false");
  json += ",\"supported\":" + std::string(supported ? "true" : "false");
  json += ",\"release\":" + jsonString(release);
  if (windows) json += ",\"build\":" + std::to_string(build);
  json += ",\"arch\":" + jsonString(arch);
  json += ",\"reason\":" + jsonString(reason);
  json += "}";
  return json;
}

WindowsInfo windowsInfo() {
  WindowsInfo info;
  info.windows = true;
  info.release = osRelease();
  std::vector<std::string> parts;
  {
    size_t start = 0;
    while (start <= info.release.size()) {
      size_t dot = info.release.find('.', start);
      parts.push_back(dot == std::string::npos ? info.release.substr(start) : info.release.substr(start, dot - start));
      if (dot == std::string::npos) break;
      start = dot + 1;
    }
  }
  int major = parts.size() > 0 ? std::atoi(parts[0].c_str()) : 0;
  info.build = parts.size() > 2 ? std::atoi(parts[2].c_str()) : 0;
  info.arch = processArch();
  bool archOk = info.arch == "x64" || info.arch == "arm64" || info.arch == "ia32";
  bool buildOk = major == 10 && info.build >= kMinWindowsBuild;
  if (!buildOk) {
    info.reason = "当前系统版本 " + info.release +
                  " 低于 PowerShell 7 所需的 Windows 10 1607 / Windows Server 2016（10.0." +
                  std::to_string(kMinWindowsBuild) + "）及以上；AI 继续使用 Windows PowerShell 5.1。";
  } else if (!archOk) {
    info.reason = "当前 CPU 架构 " + info.arch + " 没有官方 PowerShell 7 安装包；AI 继续使用 Windows PowerShell 5.1。";
  }
  info.supported = buildOk && archOk;
  return info;
}

bool parseProbe(const std::string& text, ProbeResult& out) {
  std::vector<std::string> lines = splitLines(text);
  std::string found;
  bool hasLine = false;
  for (const std::string& raw : lines) {
    std::string line = trim(raw);
    size_t i = 0;
    while (i < line.size() && line[i] >= '0' && line[i] <= '9') ++i;
    if (i > 0 && i + 1 < line.size() && line[i] == '.' && line[i + 1] >= '0' && line[i + 1] <= '9') {
      found = line;
      hasLine = true;
      break;
    }
  }
  if (!hasLine) return false;
  size_t separator = found.find('|');
  std::string version = trim(separator == std::string::npos ? found : found.substr(0, separator));
  std::string resolved;
  bool hasResolved = false;
  if (separator != std::string::npos) {
    resolved = trim(found.substr(separator + 1));
    hasResolved = !resolved.empty();
  }
  size_t dot = version.find('.');
  std::string majorText = dot == std::string::npos ? version : version.substr(0, dot);
  if (majorText.empty()) return false;
  for (char c : majorText) {
    if (c < '0' || c > '9') return false;
  }
  int major = std::atoi(majorText.c_str());
  out.version = version;
  out.major = major;
  out.seven = major >= 7;
  out.hasResolved = hasResolved;
  out.resolved = resolved;
  return true;
}

std::string ProbeVersionResult::toJson() const {
  std::string json = "{";
  json += "\"ok\":" + std::string(ok ? "true" : "false");
  json += ",\"seven\":" + std::string(seven ? "true" : "false");
  if (ok) {
    if (hasVersion) json += ",\"version\":" + jsonString(version);
    if (hasMajor) json += ",\"major\":" + std::to_string(major);
    if (hasResolved) json += ",\"resolved\":" + jsonString(resolved);
  } else {
    json += ",\"error\":" + jsonString(error);
  }
  json += "}";
  return json;
}

static std::string describeFailure(const ProcessResult& result) {
  // Mirrors `result.output.trim().split(/\r?\n/).slice(-4).join(' | ')`.
  std::vector<std::string> lines = splitLines(trim(result.output));
  if (lines.size() > 4) lines.erase(lines.begin(), lines.end() - 4);
  std::string text = joinStrings(lines, " | ");
  if (result.code == 0) return text.empty() ? "没有输出版本号" : text;
  return "退出码 " + std::to_string(result.code) + (text.empty() ? "" : "：" + text);
}

ProbeVersionResult probeVersion(const std::string& executable, int timeoutMs) {
  ProcessResult result = runProcess(
      executable, {"-NoLogo", "-NoProfile", "-NonInteractive", "-Command", kProbeCommand}, timeoutMs, nullptr);
  ProbeResult parsed;
  bool hasParsed = parseProbe(result.stdoutText, parsed);
  if (!hasParsed) hasParsed = parseProbe(result.output, parsed);
  ProbeVersionResult out;
  if (!hasParsed) {
    out.ok = false;
    out.seven = false;
    out.error = describeFailure(result);
    return out;
  }
  out.ok = true;
  out.seven = parsed.seven;
  out.hasVersion = true;
  out.version = parsed.version;
  out.hasMajor = true;
  out.major = parsed.major;
  out.hasResolved = parsed.hasResolved;
  out.resolved = parsed.resolved;
  return out;
}

std::vector<Candidate> findCandidates(const std::string& configured, const std::string& current,
                                      const std::string& portableDir) {
  std::vector<Candidate> all;
  std::map<std::string, bool> seen;
  auto add = [&](const std::string& candidate, const std::string& source) {
    if (candidate.empty()) return;
    std::string target = trim(candidate);
    if (target.empty()) return;
    std::string key = toLowerAscii(target);
    if (seen.count(key) != 0) return;
    seen[key] = true;
    all.push_back({target, source});
  };

  add(configured, "configured");
  if (!current.empty() && toLowerAscii(pathBasename(current)) == "pwsh.exe") add(current, "current");

  std::string programFiles = envGet("ProgramW6432");
  if (programFiles.empty()) programFiles = envGet("ProgramFiles");
  if (programFiles.empty()) programFiles = "C:\\Program Files";
  add(pathJoin(pathJoin(pathJoin(programFiles, "PowerShell"), "7"), "pwsh.exe"), "msi");
  if (!portableDir.empty()) add(pathJoin(portableDir, "pwsh.exe"), "portable");
  add(pathJoin(pathJoin(pathJoin(programFiles, "PowerShell"), "7-preview"), "pwsh.exe"), "preview");
  std::string localAppData = envGet("LOCALAPPDATA");
  if (!localAppData.empty()) {
    add(pathJoin(pathJoin(pathJoin(localAppData, "Microsoft"), "WindowsApps"), "pwsh.exe"), "store");
  }
  for (const std::string& dir : splitPathList(envGet("PATH"))) add(pathJoin(dir, "pwsh.exe"), "path");
  for (const std::string& dir : registryPathEntries()) add(pathJoin(dir, "pwsh.exe"), "path");

  std::vector<Candidate> existing;
  for (const Candidate& candidate : all) {
    if (fileExists(candidate.path)) existing.push_back(candidate);
  }
  return existing;
}

bool parseHashes(const std::string& text, const std::string& assetName, std::string* outHash) {
  std::string wanted = toLowerAscii(assetName);
  std::regex openssl("^SHA256 \\((.+)\\) = ([0-9a-fA-F]{64})$");
  std::regex gnu("^([0-9a-fA-F]{64}) [ *](.+)$");
  for (const std::string& raw : splitLines(text)) {
    std::string line;
    for (char c : raw) {
      if (c != '\0') line.push_back(c);
    }
    line = trim(line);
    std::smatch match;
    if (std::regex_match(line, match, openssl)) {
      if (toLowerAscii(match[1].str()) == wanted) {
        if (outHash) *outHash = toLowerAscii(match[2].str());
        return true;
      }
      continue;
    }
    if (std::regex_match(line, match, gnu)) {
      if (toLowerAscii(trim(match[2].str())) == wanted) {
        if (outHash) *outHash = toLowerAscii(match[1].str());
        return true;
      }
    }
  }
  return false;
}

std::string ReleaseInfo::toJson() const {
  std::string json = "{";
  json += "\"version\":" + jsonString(version);
  json += ",\"zip\":" + jsonString(zip);
  if (hasHashes) json += ",\"hashes\":" + jsonString(hashes);
  if (hasMsi) json += ",\"msi\":" + jsonString(msi);
  if (hasMsiVersion) json += ",\"msiVersion\":" + jsonString(msiVersion);
  if (hasMsiHashes) json += ",\"msiHashes\":" + jsonString(msiHashes);
  json += ",\"source\":" + jsonString(source);
  json += "}";
  return json;
}

ReleaseInfo resolveRelease(const std::string& api, CancelToken* cancel) {
  std::string arch = assetArch();
  std::string apiUrl = api.empty() ? std::string(kReleaseApi) : api;
  try {
    std::string body = httpGetText(apiUrl, cancel);
    JsonValue json;
    if (parseJson(body, json) && json.isObject()) {
      std::string version = json.stringOr("tag_name");
      if (!version.empty() && version[0] == 'v') version = version.substr(1);
      if (!version.empty()) {
        const JsonValue* zipAsset = findAsset(json, "PowerShell-" + version + "-" + arch + ".zip");
        const JsonValue* msiAsset = findAsset(json, "PowerShell-" + version + "-" + arch + ".msi");
        const JsonValue* hashesAsset = findAsset(json, "hashes.sha256");
        if (zipAsset != nullptr) {
          MsiCandidate msiFallback;
          if (msiAsset == nullptr) msiFallback = newestMsiRelease(arch, cancel);
          ReleaseInfo out;
          out.version = version;
          out.zip = zipAsset->stringOr("browser_download_url");
          if (hashesAsset != nullptr) {
            out.hasHashes = true;
            out.hashes = hashesAsset->stringOr("browser_download_url");
          }
          if (msiAsset != nullptr) {
            out.hasMsi = true;
            out.msi = msiAsset->stringOr("browser_download_url");
            out.hasMsiVersion = true;
            out.msiVersion = version;
            if (hashesAsset != nullptr) {
              out.hasMsiHashes = true;
              out.msiHashes = hashesAsset->stringOr("browser_download_url");
            }
          } else {
            out.hasMsi = msiFallback.found;
            out.msi = msiFallback.url;
            out.hasMsiVersion = msiFallback.found;
            out.msiVersion = msiFallback.version;
            out.hasMsiHashes = msiFallback.found && msiFallback.hasHashes;
            out.msiHashes = msiFallback.hashes;
          }
          out.source = "GitHub API";
          return out;
        }
      }
    }
  } catch (...) {
    // Anonymous API rate limit or restricted network: fall back to aka.ms redirect.
  }

  std::string narrowArch = arch;
  if (startsWith(narrowArch, "win-")) narrowArch = narrowArch.substr(4);
  std::string redirectUrl = std::string(kAkaMs) + "?tag=stable&os=win&arch=" + narrowArch;
  std::string finalUrl = followRedirects(redirectUrl, cancel);
  std::string version;
  bool foundVersion = false;
  {
    std::regex assetPattern("/download/v?([\\d.]+)/PowerShell-([\\d.]+)-win-(x64|arm64|x86)\\.(?:msi|zip)$",
                            std::regex::icase);
    std::smatch match;
    if (std::regex_search(finalUrl, match, assetPattern)) {
      version = match[2].str();
      foundVersion = true;
    }
  }
  if (!foundVersion) {
    std::regex tagPattern("/releases/tag/v?([\\d.]+)(?:[/?#]|$)", std::regex::icase);
    std::smatch match;
    if (std::regex_search(finalUrl, match, tagPattern)) {
      version = match[1].str();
      foundVersion = true;
    }
  }
  if (!foundVersion) throw std::runtime_error("无法从官方地址解析最新版本，请检查网络后重试。");

  std::string msiUrl = std::string(kReleasePrefix) + "v" + version + "/PowerShell-" + version + "-" + arch + ".msi";
  MsiCandidate msi;
  if (urlExists(msiUrl, cancel)) {
    msi.found = true;
    msi.version = version;
    msi.url = msiUrl;
    msi.hasHashes = true;
    msi.hashes = std::string(kReleasePrefix) + "v" + version + "/hashes.sha256";
  } else {
    msi = newestMsiRelease(arch, cancel);
  }
  ReleaseInfo out;
  out.version = version;
  out.zip = std::string(kReleasePrefix) + "v" + version + "/PowerShell-" + version + "-" + arch + ".zip";
  out.hasHashes = true;
  out.hashes = std::string(kReleasePrefix) + "v" + version + "/hashes.sha256";
  out.hasMsi = msi.found;
  out.msi = msi.url;
  out.hasMsiVersion = msi.found;
  out.msiVersion = msi.version;
  out.hasMsiHashes = msi.found && msi.hasHashes;
  out.msiHashes = msi.hashes;
  out.source = "aka.ms 官方跳转";
  return out;
}

std::string InstallResult::toJson() const {
  std::string json = "{";
  json += "\"method\":" + jsonString(method);
  if (hasPath) json += ",\"path\":" + jsonString(path);
  json += ",\"summary\":" + jsonString(summary);
  json += "}";
  return json;
}

InstallResult installPowerShell7(const std::string& method, const std::string& portableDir,
                                 const std::function<void(const std::string&)>& log, CancelToken* cancel) {
  std::string dir = portableDir.empty() ? portableRoot() : portableDir;
  if (method == "winget") return installWinget(log, cancel);
  if (method == "msi") return installMsi(log, cancel);
  if (method == "zip") return installZip(dir, log, cancel);
  throw std::runtime_error("未知安装方式：" + method);
}

}  // namespace fs51