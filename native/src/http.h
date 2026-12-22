#ifndef FUCKSHELL51_HTTP_H_
#define FUCKSHELL51_HTTP_H_

#include <functional>
#include <string>

#include "process.h"

namespace fs51 {

struct HttpResult {
  bool transportOk = false;  // request reached the server
  int status = 0;
  std::string location;
  std::string body;
  std::string error;
};

// One WinHTTP request. `followRedirects=false` returns the 3xx response's
// Location header untouched (used by followRedirects()).
HttpResult winHttpRequest(const std::string& url, const std::string& method, bool followRedirects, int timeoutMs,
                          CancelToken* cancel);

// Streaming download fallback (mirrors the Node fetch branch of downloadFile).
struct DownloadOutcome {
  bool ok = false;
  std::string error;
};

DownloadOutcome winHttpDownload(const std::string& url, const std::string& destination, int timeoutMs,
                                CancelToken* cancel, const std::function<void(const std::string&)>& onProgress);

}  // namespace fs51

#endif  // FUCKSHELL51_HTTP_H_