#ifndef FUCKSHELL51_UTIL_H_
#define FUCKSHELL51_UTIL_H_

#include <cstdint>
#include <string>
#include <vector>

namespace fs51 {

// --- encoding ---------------------------------------------------------------
std::wstring utf8ToWide(const std::string& text);
std::string wideToUtf8(const std::wstring& text);
// Decodes child process output: UTF-16LE / UTF-16BE when a BOM is present,
// otherwise treats the bytes as UTF-8 (same rule as the original JS plugin).
std::string decodeOutputBytes(const std::string& bytes);

// --- strings ----------------------------------------------------------------
std::string trim(const std::string& text);
std::string toLowerAscii(std::string text);
bool startsWith(const std::string& text, const std::string& prefix);
bool endsWith(const std::string& text, const std::string& suffix);
bool containsIgnoreCaseAscii(const std::string& haystack, const std::string& needle);
bool containsBytes(const std::string& haystack, const std::string& needle);
std::vector<std::string> splitLines(const std::string& text);  // split on /\r?\n/
std::string lastLines(const std::string& text, size_t count);
std::string joinStrings(const std::vector<std::string>& items, const std::string& separator);
std::string replaceAll(std::string text, const std::string& from, const std::string& to);
std::string toFixed1(double value);

// --- environment / filesystem ----------------------------------------------
// Reads an environment variable case-insensitively (Windows semantics).
std::string envGet(const std::string& name);
bool fileExists(const std::string& path);   // lstatSync: regular file or symlink/reparse point
bool existsAny(const std::string& path);    // existsSync

std::string pathJoin(const std::string& base, const std::string& child);
std::string pathBasename(const std::string& path);
std::string pathDirname(const std::string& path);
std::string systemRoot();
std::string tempDir();
std::string makeTempDir(const std::string& prefix);
bool mkdirAll(const std::string& path);
bool removeAll(const std::string& path);
bool renamePath(const std::string& from, const std::string& to);
bool writeTextFile(const std::string& path, const std::string& content);
std::string win32ErrorMessage(unsigned long code);

// --- time -------------------------------------------------------------------
int64_t nowMs();
std::string localTimeHms();

// --- misc -------------------------------------------------------------------
std::wstring quoteWindowsArg(const std::wstring& arg);
std::string jsonEscape(const std::string& text);
std::string jsonString(const std::string& text);

}  // namespace fs51

#endif  // FUCKSHELL51_UTIL_H_