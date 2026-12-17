#include "process.h"

#include <windows.h>

#include <thread>

#include "util.h"

namespace fs51 {

namespace {

struct PipeHandles {
  HANDLE read = INVALID_HANDLE_VALUE;
  HANDLE write = INVALID_HANDLE_VALUE;
};

bool createInheritablePipe(PipeHandles& pipe) {
  SECURITY_ATTRIBUTES security;
  security.nLength = sizeof(security);
  security.lpSecurityDescriptor = nullptr;
  security.bInheritHandle = TRUE;
  if (!CreatePipe(&pipe.read, &pipe.write, &security, 0)) return false;
  SetHandleInformation(pipe.read, HANDLE_FLAG_INHERIT, 0);
  return true;
}

void readAllBytes(HANDLE handle, std::string* target) {
  char buffer[8192];
  DWORD read = 0;
  while (ReadFile(handle, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
    target->append(buffer, read);
  }
  CloseHandle(handle);
}

std::string spawnErrorText(const std::string& command, DWORD code) {
  if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) return "spawn " + command + " ENOENT";
  if (code == ERROR_ACCESS_DENIED) return "spawn " + command + " EACCES";
  return "spawn " + command + " " + win32ErrorMessage(code);
}

}  // namespace

ProcessResult runProcess(const std::string& command, const std::vector<std::string>& args, int64_t timeoutMs,
                         CancelToken* cancel) {
  ProcessResult result;

  std::wstring commandLine = quoteWindowsArg(utf8ToWide(command));
  for (const std::string& arg : args) {
    commandLine.push_back(L' ');
    commandLine += quoteWindowsArg(utf8ToWide(arg));
  }

  PipeHandles outPipe;
  PipeHandles errPipe;
  HANDLE nulInput = INVALID_HANDLE_VALUE;
  if (!createInheritablePipe(outPipe) || !createInheritablePipe(errPipe)) {
    if (outPipe.read != INVALID_HANDLE_VALUE) CloseHandle(outPipe.read);
    if (outPipe.write != INVALID_HANDLE_VALUE) CloseHandle(outPipe.write);
    if (errPipe.read != INVALID_HANDLE_VALUE) CloseHandle(errPipe.read);
    if (errPipe.write != INVALID_HANDLE_VALUE) CloseHandle(errPipe.write);
    result.stderrText = "spawn " + command + " pipe error";
    result.output = trim("\n" + result.stderrText);
    return result;
  }

  SECURITY_ATTRIBUTES security;
  security.nLength = sizeof(security);
  security.lpSecurityDescriptor = nullptr;
  security.bInheritHandle = TRUE;
  nulInput = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (nulInput == INVALID_HANDLE_VALUE) {
    CloseHandle(outPipe.read);
    CloseHandle(outPipe.write);
    CloseHandle(errPipe.read);
    CloseHandle(errPipe.write);
    result.stderrText = "spawn " + command + " NUL input error";
    result.output = trim("\n" + result.stderrText);
    return result;
  }

  STARTUPINFOEXW startup;
  ZeroMemory(&startup, sizeof(startup));
  startup.StartupInfo.cb = sizeof(startup);
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
  startup.StartupInfo.wShowWindow = SW_HIDE;
  startup.StartupInfo.hStdInput = nulInput;
  startup.StartupInfo.hStdOutput = outPipe.write;
  startup.StartupInfo.hStdError = errPipe.write;

  HANDLE inheritList[3] = {nulInput, outPipe.write, errPipe.write};
  SIZE_T attributeSize = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeSize);
  std::vector<unsigned char> attributeBuffer(attributeSize);
  LPPROC_THREAD_ATTRIBUTE_LIST attributes =
      reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeBuffer.data());
  bool attributesReady = InitializeProcThreadAttributeList(attributes, 1, 0, &attributeSize) != FALSE;
  if (attributesReady) {
    attributesReady = UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inheritList,
                                                sizeof(inheritList), nullptr, nullptr) != FALSE;
  }
  if (attributesReady) {
    startup.lpAttributeList = attributes;
  }

  PROCESS_INFORMATION processInfo;
  ZeroMemory(&processInfo, sizeof(processInfo));
  DWORD creationFlags = CREATE_NO_WINDOW | (attributesReady ? EXTENDED_STARTUPINFO_PRESENT : 0);
  std::vector<wchar_t> mutableCommandLine(commandLine.begin(), commandLine.end());
  mutableCommandLine.push_back(L'\0');

  BOOL created;
  if (attributesReady) {
    created = CreateProcessW(nullptr, mutableCommandLine.data(), nullptr, nullptr, TRUE, creationFlags, nullptr,
                             nullptr, &startup.StartupInfo, &processInfo);
    DeleteProcThreadAttributeList(attributes);
  } else {
    startup.StartupInfo.cb = sizeof(STARTUPINFOW);
    created = CreateProcessW(nullptr, mutableCommandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                             nullptr, &startup.StartupInfo, &processInfo);
  }

  CloseHandle(nulInput);
  CloseHandle(outPipe.write);
  CloseHandle(errPipe.write);

  if (!created) {
    DWORD error = GetLastError();
    CloseHandle(outPipe.read);
    CloseHandle(errPipe.read);
    result.code = -1;
    result.stderrText = spawnErrorText(command, error);
    result.output = trim(std::string("\n") + result.stderrText);
    return result;
  }

  std::string stdoutBytes;
  std::string stderrBytes;
  std::thread outReader(readAllBytes, outPipe.read, &stdoutBytes);
  std::thread errReader(readAllBytes, errPipe.read, &stderrBytes);

  std::vector<std::string> extras;
  bool aborted = false;
  bool timedOut = false;
  const ULONGLONG startedAt = GetTickCount64();
  const ULONGLONG killDeadlineSlack = 5000;
  ULONGLONG killedAt = 0;

  while (true) {
    DWORD wait = WaitForSingleObject(processInfo.hProcess, 40);
    if (wait == WAIT_OBJECT_0) break;
    if (!aborted && cancel != nullptr && cancel->cancelled.load()) {
      aborted = true;
      extras.push_back("\n[已取消]");
      TerminateProcess(processInfo.hProcess, 1);
      killedAt = GetTickCount64();
    }
    if (!timedOut && timeoutMs > 0 && static_cast<int64_t>(GetTickCount64() - startedAt) >= timeoutMs) {
      timedOut = true;
      extras.push_back("\n[超时 " + std::to_string(timeoutMs) + "ms，已终止]");
      TerminateProcess(processInfo.hProcess, 1);
      if (killedAt == 0) killedAt = GetTickCount64();
    }
    if (killedAt != 0 && GetTickCount64() - killedAt >= killDeadlineSlack) {
      // The target ignored termination; stop waiting for the process object.
      break;
    }
  }

  DWORD exitCode = 1;
  if (!GetExitCodeProcess(processInfo.hProcess, &exitCode)) exitCode = 1;
  CloseHandle(processInfo.hThread);
  CloseHandle(processInfo.hProcess);

  outReader.join();
  errReader.join();

  result.code = static_cast<int>(exitCode);
  if (aborted || timedOut) result.code = 1;  // terminated by us, matching Node's kill() code
  result.stdoutText = decodeOutputBytes(stdoutBytes);
  result.stderrText = decodeOutputBytes(stderrBytes);
  for (const std::string& extra : extras) result.stderrText += extra;
  result.output = trim(result.stdoutText + "\n" + result.stderrText);
  return result;
}

}  // namespace fs51