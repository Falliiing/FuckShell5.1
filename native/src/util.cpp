#include "util.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <random>
#include <sstream>

namespace fs51 {

std::wstring utf8ToWide(const std::string& text) {
  if (text.empty()) return std::wstring();
  int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  if (length <= 0) return std::wstring();
  std::wstring result(static_cast<size_t>(length), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
  return result;
}

std::string wideToUtf8(const std::wstring& text) {
  if (text.empty()) return std::string();
  int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
  if (length <= 0) return std::string();
  std::string result(static_cast<size_t>(length), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length, nullptr, nullptr);
  return result;
}

std::string decodeOutputBytes(const std::string& bytes) {
  if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xff &&
      static_cast<unsigned char>(bytes[1]) == 0xfe) {
    // UTF-16LE with BOM.
    const size_t units = (bytes.size() - 2) / 2;
    std::wstring wide(units, L'\0');
    for (size_t i = 0; i < units; ++i) {
      unsigned char lo = static_cast<unsigned char>(bytes[2 + i * 2]);
      unsigned char hi = static_cast<unsigned char>(bytes[2 + i * 2 + 1]);
      wide[i] = static_cast<wchar_t>(lo | (static_cast<unsigned int>(hi) << 8));
    }
    return wideToUtf8(wide);
  }
  if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xfe &&
      static_cast<unsigned char>(bytes[1]) == 0xff) {
    // UTF-16BE with BOM.
    const size_t units = (bytes.size() - 2) / 2;
    std::wstring wide(units, L'\0');
    for (size_t i = 0; i < units; ++i) {
      unsigned char hi = static_cast<unsigned char>(bytes[2 + i * 2]);
      unsigned char lo = static_cast<unsigned char>(bytes[2 + i * 2 + 1]);
      wide[i] = static_cast<wchar_t>(lo | (static_cast<unsigned int>(hi) << 8));
    }
    return wideToUtf8(wide);
  }
  return bytes;
}

namespace {

// Whitespace set of JavaScript's String.prototype.trim() (UTF-8 aware).
bool isJsWhitespace(unsigned int cp) {
  if (cp >= 0x09 && cp <= 0x0d) return true;
  if (cp == 0x20 || cp == 0xa0 || cp == 0x1680) return true;
  if (cp >= 0x2000 && cp <= 0x200a) return true;
  if (cp == 0x2028 || cp == 0x2029 || cp == 0x202f || cp == 0x205f || cp == 0x3000 || cp == 0xfeff) return true;
  return false;
}

size_t decodeCodepoint(const std::string& text, size_t i, unsigned int* cp) {
  unsigned char c = static_cast<unsigned char>(text[i]);
  if (c < 0x80) {
    *cp = c;
    return 1;
  }
  if ((c & 0xe0) == 0xc0 && i + 1 < text.size()) {
    unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
    if ((c1 & 0xc0) == 0x80) {
      *cp = ((c & 0x1f) << 6) | (c1 & 0x3f);
      return 2;
    }
  } else if ((c & 0xf0) == 0xe0 && i + 2 < text.size()) {
    unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
    unsigned char c2 = static_cast<unsigned char>(text[i + 2]);
    if ((c1 & 0xc0) == 0x80 && (c2 & 0xc0) == 0x80) {
      *cp = ((c & 0x0f) << 12) | ((c1 & 0x3f) << 6) | (c2 & 0x3f);
      return 3;
    }
  } else if ((c & 0xf8) == 0xf0 && i + 3 < text.size()) {
    unsigned char c1 = static_cast<unsigned char>(text[i + 1]);
    unsigned char c2 = static_cast<unsigned char>(text[i + 2]);
    unsigned char c3 = static_cast<unsigned char>(text[i + 3]);
    if ((c1 & 0xc0) == 0x80 && (c2 & 0xc0) == 0x80 && (c3 & 0xc0) == 0x80) {
      *cp = ((c & 0x07) << 18) | ((c1 & 0x3f) << 12) | ((c2 & 0x3f) << 6) | (c3 & 0x3f);
      return 4;
    }
  }
  *cp = c;
  return 1;
}

}  // namespace

std::string trim(const std::string& text) {
  size_t first = std::string::npos;
  size_t lastEnd = 0;
  size_t i = 0;
  while (i < text.size()) {
    unsigned int cp = 0;
    size_t length = decodeCodepoint(text, i, &cp);
    if (!isJsWhitespace(cp)) {
      if (first == std::string::npos) first = i;
      lastEnd = i + length;
    }
    i += length;
  }
  if (first == std::string::npos) return std::string();
  return text.substr(first, lastEnd - first);
}

std::string toLowerAscii(std::string text) {
  for (char& c : text) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return text;
}

bool startsWith(const std::string& text, const std::string& prefix) {
  return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

bool endsWith(const std::string& text, const std::string& suffix) {
  return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool containsIgnoreCaseAscii(const std::string& haystack, const std::string& needle) {
  if (needle.empty()) return true;
  const std::string lowerHay = toLowerAscii(haystack);
  const std::string lowerNeedle = toLowerAscii(needle);
  return lowerHay.find(lowerNeedle) != std::string::npos;
}

bool containsBytes(const std::string& haystack, const std::string& needle) {
  return haystack.find(needle) != std::string::npos;
}

std::vector<std::string> splitLines(const std::string& text) {
  std::vector<std::string> lines;
  size_t start = 0;
  size_t i = 0;
  while (i <= text.size()) {
    if (i == text.size()) {
      lines.push_back(text.substr(start));
      break;
    }
    if (text[i] == '\n') {
      size_t end = i;
      if (end > start && text[end - 1] == '\r') --end;
      lines.push_back(text.substr(start, end - start));
      start = i + 1;
    }
    ++i;
  }
  return lines;
}

std::string lastLines(const std::string& text, size_t count) {
  std::vector<std::string> lines = splitLines(text);
  if (lines.size() <= count) return joinStrings(lines, "\n");
  std::vector<std::string> tail(lines.end() - static_cast<std::ptrdiff_t>(count), lines.end());
  return joinStrings(tail, "\n");
}

std::string joinStrings(const std::vector<std::string>& items, const std::string& separator) {
  std::string result;
  for (size_t i = 0; i < items.size(); ++i) {
    if (i > 0) result += separator;
    result += items[i];
  }
  return result;
}

std::string replaceAll(std::string text, const std::string& from, const std::string& to) {
  if (from.empty()) return text;
  size_t position = 0;
  while ((position = text.find(from, position)) != std::string::npos) {
    text.replace(position, from.size(), to);
    position += to.size();
  }
  return text;
}

std::string toFixed1(double value) {
  char buffer[64];
  std::snprintf(buffer, sizeof(buffer), "%.1f", value);
  return std::string(buffer);
}

std::string envGet(const std::string& name) {
  const std::wstring wideName = utf8ToWide(name);
  DWORD needed = GetEnvironmentVariableW(wideName.c_str(), nullptr, 0);
  if (needed == 0) return std::string();
  std::wstring buffer(needed, L'\0');
  DWORD written = GetEnvironmentVariableW(wideName.c_str(), buffer.data(), needed);
  if (written == 0) return std::string();
  buffer.resize(written);
  return wideToUtf8(buffer);
}

bool fileExists(const std::string& path) {
  if (path.empty()) return false;
  DWORD attributes = GetFileAttributesW(utf8ToWide(path).c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES) return false;
  if (attributes & FILE_ATTRIBUTE_DIRECTORY) return false;
  // Regular files, symlinks and Microsoft Store reparse-point aliases all count.
  return true;
}

bool existsAny(const std::string& path) {
  if (path.empty()) return false;
  return GetFileAttributesW(utf8ToWide(path).c_str()) != INVALID_FILE_ATTRIBUTES;
}

static bool isSlash(char c) { return c == '\\' || c == '/'; }

std::string pathJoin(const std::string& base, const std::string& child) {
  if (base.empty()) return child;
  if (child.empty()) return base;
  std::string left = base;
  while (left.size() > 1 && isSlash(left.back())) {
    // Keep the backslash of a drive root such as "C:\".
    if (left.size() == 3 && left[1] == ':') break;
    left.pop_back();
  }
  if (left.empty()) return child;
  if (isSlash(left.back())) return left + child;
  return left + "\\" + child;
}

std::string pathBasename(const std::string& path) {
  std::string value = path;
  while (value.size() > 1 && isSlash(value.back())) value.pop_back();
  size_t position = value.find_last_of("\\/");
  if (position == std::string::npos) return value;
  return value.substr(position + 1);
}

std::string pathDirname(const std::string& path) {
  std::string value = path;
  while (value.size() > 1 && isSlash(value.back())) {
    if (value.size() == 3 && value[1] == ':') break;
    value.pop_back();
  }
  size_t position = value.find_last_of("\\/");
  if (position == std::string::npos) return ".";
  if (position == 0) return value.substr(0, 1);
  if (position == 2 && value[1] == ':') return value.substr(0, 3);
  return value.substr(0, position);
}

std::string systemRoot() {
  std::string value = envGet("SystemRoot");
  return value.empty() ? "C:\\Windows" : value;
}

std::string tempDir() {
  DWORD needed = GetTempPathW(0, nullptr);
  if (needed == 0) return "C:\\Windows\\Temp";
  std::wstring buffer(needed, L'\0');
  DWORD written = GetTempPathW(needed, buffer.data());
  if (written == 0) return "C:\\Windows\\Temp";
  buffer.resize(written);
  return wideToUtf8(buffer);
}

std::string makeTempDir(const std::string& prefix) {
  static const char alphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  std::random_device device;
  std::mt19937 generator(device());
  std::uniform_int_distribution<size_t> distribution(0, sizeof(alphabet) - 2);
  std::string root = tempDir();
  for (int attempt = 0; attempt < 100; ++attempt) {
    std::string suffix;
    for (int i = 0; i < 6; ++i) suffix.push_back(alphabet[distribution(generator)]);
    std::string candidate = pathJoin(root, prefix + suffix);
    if (CreateDirectoryW(utf8ToWide(candidate).c_str(), nullptr)) return candidate;
    if (GetLastError() != ERROR_ALREADY_EXISTS) {
      // Fall back to std::filesystem for unusual errors.
      std::error_code ec;
      if (std::filesystem::create_directories(std::filesystem::path(utf8ToWide(candidate)), ec) && !ec) {
        return candidate;
      }
    }
  }
  std::string fallback = pathJoin(root, prefix + "tmp");
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(utf8ToWide(fallback)), ec);
  return fallback;
}

bool mkdirAll(const std::string& path) {
  if (path.empty()) return false;
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(utf8ToWide(path)), ec);
  return !ec || existsAny(path);
}

bool removeAll(const std::string& path) {
  if (path.empty()) return true;
  std::error_code ec;
  std::filesystem::remove_all(std::filesystem::path(utf8ToWide(path)), ec);
  return !ec;
}

bool renamePath(const std::string& from, const std::string& to) {
  std::error_code ec;
  std::filesystem::rename(std::filesystem::path(utf8ToWide(from)), std::filesystem::path(utf8ToWide(to)), ec);
  return !ec;
}

bool writeTextFile(const std::string& path, const std::string& content) {
  HANDLE handle = CreateFileW(utf8ToWide(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
  if (handle == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  BOOL ok = WriteFile(handle, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);
  CloseHandle(handle);
  return ok && written == content.size();
}

std::string win32ErrorMessage(unsigned long code) {
  wchar_t* buffer = nullptr;
  DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
  std::string message;
  if (length != 0 && buffer != nullptr) {
    message = wideToUtf8(std::wstring(buffer, length));
    LocalFree(buffer);
  }
  while (!message.empty() && (message.back() == '\r' || message.back() == '\n' || message.back() == ' ')) {
    message.pop_back();
  }
  if (message.empty()) message = "Windows error " + std::to_string(code);
  return message;
}

int64_t nowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string localTimeHms() {
  SYSTEMTIME time;
  GetLocalTime(&time);
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%02u:%02u:%02u", static_cast<unsigned>(time.wHour),
                static_cast<unsigned>(time.wMinute), static_cast<unsigned>(time.wSecond));
  return std::string(buffer);
}

std::wstring quoteWindowsArg(const std::wstring& arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
  std::wstring result;
  result.push_back(L'"');
  for (size_t i = 0;; ++i) {
    size_t backslashes = 0;
    while (i < arg.size() && arg[i] == L'\\') {
      ++i;
      ++backslashes;
    }
    if (i == arg.size()) {
      result.append(backslashes * 2, L'\\');
      break;
    }
    if (arg[i] == L'"') {
      result.append(backslashes * 2 + 1, L'\\');
      result.push_back(L'"');
    } else {
      result.append(backslashes, L'\\');
      result.push_back(arg[i]);
    }
  }
  result.push_back(L'"');
  return result;
}

std::string jsonEscape(const std::string& text) {
  std::string result;
  result.reserve(text.size() + 8);
  for (unsigned char c : text) {
    switch (c) {
      case '"':
        result += "\\\"";
        break;
      case '\\':
        result += "\\\\";
        break;
      case '\b':
        result += "\\b";
        break;
      case '\f':
        result += "\\f";
        break;
      case '\n':
        result += "\\n";
        break;
      case '\r':
        result += "\\r";
        break;
      case '\t':
        result += "\\t";
        break;
      default:
        if (c < 0x20) {
          char buffer[8];
          std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
          result += buffer;
        } else {
          result.push_back(static_cast<char>(c));
        }
    }
  }
  return result;
}

std::string jsonString(const std::string& text) {
  return std::string("\"") + jsonEscape(text) + "\"";
}

}  // namespace fs51