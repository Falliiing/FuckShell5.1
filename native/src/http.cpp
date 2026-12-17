#include "http.h"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <vector>

#include "util.h"

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif
#ifndef WINHTTP_OPTION_REDIRECT_POLICY
#define WINHTTP_OPTION_REDIRECT_POLICY 88
#endif
#ifndef WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS
#define WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS 0
#endif
#ifndef WINHTTP_OPTION_REDIRECT_POLICY_NEVER
#define WINHTTP_OPTION_REDIRECT_POLICY_NEVER 1
#endif

namespace fs51 {

namespace {

const wchar_t* kUserAgent = L"dsh-fuckshell51";

struct WinHttpHandles {
  HINTERNET session = nullptr;
  HINTERNET connect = nullptr;
  HINTERNET request = nullptr;
  ~WinHttpHandles() {
    if (request != nullptr) WinHttpCloseHandle(request);
    if (connect != nullptr) WinHttpCloseHandle(connect);
    if (session != nullptr) WinHttpCloseHandle(session);
  }
};

bool crackUrl(const std::string& url, std::wstring* host, std::wstring* path, INTERNET_PORT* port, bool* secure) {
  const std::wstring wideUrl = utf8ToWide(url);
  URL_COMPONENTS components;
  ZeroMemory(&components, sizeof(components));
  components.dwStructSize = sizeof(components);
  wchar_t hostBuffer[512];
  wchar_t pathBuffer[8192];
  wchar_t extraBuffer[4096];
  wchar_t schemeBuffer[32];
  components.lpszHostName = hostBuffer;
  components.dwHostNameLength = sizeof(hostBuffer) / sizeof(wchar_t);
  components.lpszUrlPath = pathBuffer;
  components.dwUrlPathLength = sizeof(pathBuffer) / sizeof(wchar_t);
  components.lpszExtraInfo = extraBuffer;
  components.dwExtraInfoLength = sizeof(extraBuffer) / sizeof(wchar_t);
  components.lpszScheme = schemeBuffer;
  components.dwSchemeLength = sizeof(schemeBuffer) / sizeof(wchar_t);
  if (!WinHttpCrackUrl(wideUrl.c_str(), static_cast<DWORD>(wideUrl.size()), 0, &components)) return false;
  *host = std::wstring(hostBuffer, components.dwHostNameLength);
  *path = std::wstring(pathBuffer, components.dwUrlPathLength);
  if (components.dwExtraInfoLength > 0) path->append(extraBuffer, components.dwExtraInfoLength);
  if (path->empty()) *path = L"/";
  *port = components.nPort;
  *secure = components.nScheme == INTERNET_SCHEME_HTTPS;
  return true;
}

bool openRequest(const std::string& url, const std::string& method, bool followRedirects, int timeoutMs,
                 WinHttpHandles& handles) {
  std::wstring host;
  std::wstring path;
  INTERNET_PORT port = 0;
  bool secure = false;
  if (!crackUrl(url, &host, &path, &port, &secure)) return false;

  handles.session = WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                WINHTTP_NO_PROXY_BYPASS, 0);
  if (handles.session == nullptr) {
    handles.session = WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                  WINHTTP_NO_PROXY_BYPASS, 0);
  }
  if (handles.session == nullptr) return false;

  DWORD policy = followRedirects ? WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS : WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
  WinHttpSetOption(handles.session, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
  int connectTimeout = timeoutMs > 0 ? std::min(timeoutMs, 30000) : 30000;
  int ioTimeout = timeoutMs > 0 ? std::min(timeoutMs, 60000) : 60000;
  WinHttpSetTimeouts(handles.session, connectTimeout, connectTimeout, ioTimeout, ioTimeout);

  handles.connect = WinHttpConnect(handles.session, host.c_str(), port, 0);
  if (handles.connect == nullptr) return false;

  const std::wstring wideMethod = utf8ToWide(method);
  handles.request = WinHttpOpenRequest(handles.connect, wideMethod.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
  return handles.request != nullptr;
}

bool sendRequest(HINTERNET request, const std::string& acceptHeader) {
  if (!acceptHeader.empty()) {
    const std::wstring header = L"Accept: " + utf8ToWide(acceptHeader);
    WinHttpAddRequestHeaders(request, header.c_str(), static_cast<DWORD>(-1L),
                             WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
  }
  if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) return false;
  return WinHttpReceiveResponse(request, nullptr) != FALSE;
}

int queryStatus(HINTERNET request) {
  DWORD status = 0;
  DWORD size = sizeof(status);
  if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                           &status, &size, WINHTTP_NO_HEADER_INDEX)) {
    return 0;
  }
  return static_cast<int>(status);
}

std::string queryLocation(HINTERNET request) {
  DWORD size = 0;
  WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &size,
                      WINHTTP_NO_HEADER_INDEX);
  if (size == 0) return std::string();
  std::wstring buffer(size / sizeof(wchar_t) + 1, L'\0');
  if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, buffer.data(), &size,
                           WINHTTP_NO_HEADER_INDEX)) {
    return std::string();
  }
  buffer.resize(wcslen(buffer.c_str()));
  return trim(wideToUtf8(buffer));
}

bool queryContentLength(HINTERNET request, unsigned long long* length) {
  DWORD low = 0;
  DWORD size = sizeof(low);
  if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                           &low, &size, WINHTTP_NO_HEADER_INDEX)) {
    return false;
  }
  *length = low;
  return true;
}

std::string readBody(HINTERNET request) {
  std::string body;
  std::vector<char> buffer(64 * 1024);
  DWORD read = 0;
  while (WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &read) && read > 0) {
    body.append(buffer.data(), read);
  }
  return body;
}

}  // namespace

HttpResult winHttpRequest(const std::string& url, const std::string& method, bool followRedirects, int timeoutMs,
                          CancelToken* cancel) {
  HttpResult result;
  if (cancel != nullptr && cancel->cancelled.load()) {
    result.error = "已取消";
    return result;
  }
  WinHttpHandles handles;
  if (!openRequest(url, method, followRedirects, timeoutMs, handles)) {
    result.error = "WinHTTP 初始化失败";
    return result;
  }
  std::string accept = method == "HEAD" ? "" : "application/json";
  if (!sendRequest(handles.request, accept)) {
    result.error = "WinHTTP 请求失败：" + win32ErrorMessage(GetLastError());
    return result;
  }
  result.transportOk = true;
  result.status = queryStatus(handles.request);
  result.location = queryLocation(handles.request);
  if (method != "HEAD") {
    // For a manual redirect hop only the Location header is needed.
    if (!(followRedirects == false && result.status >= 300 && result.status < 400)) {
      result.body = readBody(handles.request);
    }
  }
  return result;
}

DownloadOutcome winHttpDownload(const std::string& url, const std::string& destination, int timeoutMs,
                                CancelToken* cancel, const std::function<void(const std::string&)>& onProgress) {
  DownloadOutcome outcome;
  constexpr unsigned long long kMaxDownloadBytes = 700ULL * 1024 * 1024;

  if (cancel != nullptr && cancel->cancelled.load()) {
    outcome.error = "已取消";
    return outcome;
  }
  WinHttpHandles handles;
  if (!openRequest(url, "GET", true, timeoutMs, handles)) {
    outcome.error = "WinHTTP 初始化失败";
    return outcome;
  }
  if (!sendRequest(handles.request, "application/octet-stream")) {
    outcome.error = "下载失败：WinHTTP 请求失败";
    return outcome;
  }
  int status = queryStatus(handles.request);
  if (status < 200 || status >= 300) {
    outcome.error = "下载失败：HTTP " + std::to_string(status) + "（" + url + "）";
    return outcome;
  }
  unsigned long long declared = 0;
  const bool hasDeclared = queryContentLength(handles.request, &declared);
  if (hasDeclared && declared > kMaxDownloadBytes) {
    outcome.error = "安装包超过大小限制，已拒绝下载";
    return outcome;
  }

  HANDLE file = CreateFileW(utf8ToWide(destination).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    outcome.error = "无法写入下载文件：" + win32ErrorMessage(GetLastError());
    return outcome;
  }

  std::vector<char> buffer(64 * 1024);
  unsigned long long received = 0;
  int64_t lastReport = 0;
  bool ok = true;
  while (true) {
    if (cancel != nullptr && cancel->cancelled.load()) {
      outcome.error = "已取消";
      ok = false;
      break;
    }
    DWORD read = 0;
    if (!WinHttpReadData(handles.request, buffer.data(), static_cast<DWORD>(buffer.size()), &read)) {
      outcome.error = "下载中断：" + win32ErrorMessage(GetLastError());
      ok = false;
      break;
    }
    if (read == 0) break;
    received += read;
    if (received > kMaxDownloadBytes) {
      outcome.error = "安装包超过大小限制，已中止下载";
      ok = false;
      break;
    }
    DWORD written = 0;
    if (!WriteFile(file, buffer.data(), read, &written, nullptr) || written != read) {
      outcome.error = "写入下载文件失败：" + win32ErrorMessage(GetLastError());
      ok = false;
      break;
    }
    if (hasDeclared && declared > 0) {
      int64_t now = nowMs();
      if (now - lastReport > 1000) {
        lastReport = now;
        double receivedMb = static_cast<double>(received) / 1048576.0;
        double declaredMb = static_cast<double>(declared) / 1048576.0;
        if (onProgress) onProgress("已下载 " + toFixed1(receivedMb) + " MB / " + toFixed1(declaredMb) + " MB");
      }
    }
  }
  CloseHandle(file);
  if (ok) {
    outcome.ok = true;
  } else {
    DeleteFileW(utf8ToWide(destination).c_str());
  }
  return outcome;
}

}  // namespace fs51