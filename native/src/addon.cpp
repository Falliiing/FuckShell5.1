// FuckShell5.1 — Node-API binding layer for the C++ core.
//
// Every computation (probing, candidate discovery, downloads, hashing,
// installation, state machine, status/prompt/snapshot text) lives in the C++
// modules next to this file. This file only marshals JS values and manages the
// async worker threads.

#include <windows.h>

#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "engine.h"
#include "http.h"
#include "json.h"
#include "napi_dyn.h"
#include "process.h"
#include "pwsh7.h"
#include "sha256.h"
#include "util.h"

using namespace fs51;

namespace {

// --- small N-API helpers ----------------------------------------------------

napi_value makeUndefined(napi_env env) {
  napi_value value = nullptr;
  napi_get_undefined(env, &value);
  return value;
}

napi_value makeString(napi_env env, const std::string& text) {
  napi_value value = nullptr;
  napi_create_string_utf8(env, text.data(), text.size(), &value);
  return value;
}

napi_valuetype typeOf(napi_env env, napi_value value) {
  napi_valuetype type = napi_undefined;
  if (value != nullptr) napi_typeof(env, value, &type);
  return type;
}

void clearPendingException(napi_env env) {
  bool pending = false;
  napi_is_exception_pending(env, &pending);
  if (pending) {
    napi_value ignored = nullptr;
    napi_get_and_clear_last_exception(env, &ignored);
  }
}

std::string readJsString(napi_env env, napi_value value) {
  napi_valuetype type = typeOf(env, value);
  if (type == napi_undefined || type == napi_null || value == nullptr) return std::string();
  if (type != napi_string) {
    napi_value coerced = nullptr;
    if (napi_coerce_to_string(env, value, &coerced) != napi_ok) {
      clearPendingException(env);
      return std::string();
    }
    value = coerced;
    type = typeOf(env, value);
    if (type != napi_string) return std::string();
  }
  size_t length = 0;
  napi_get_value_string_utf8(env, value, nullptr, 0, &length);
  std::vector<char> buffer(length + 1, '\0');
  size_t copied = 0;
  napi_get_value_string_utf8(env, value, buffer.data(), buffer.size(), &copied);
  return std::string(buffer.data(), copied);
}

std::string stringProperty(napi_env env, napi_value object, const char* key) {
  if (object == nullptr || typeOf(env, object) != napi_object) return std::string();
  napi_value value = nullptr;
  if (napi_get_named_property(env, object, key, &value) != napi_ok) {
    clearPendingException(env);
    return std::string();
  }
  return readJsString(env, value);
}

std::optional<std::string> stringPropertyIfString(napi_env env, napi_value object, const char* key) {
  if (object == nullptr || typeOf(env, object) != napi_object) return std::nullopt;
  napi_value value = nullptr;
  if (napi_get_named_property(env, object, key, &value) != napi_ok) {
    clearPendingException(env);
    return std::nullopt;
  }
  if (typeOf(env, value) != napi_string) return std::nullopt;
  return readJsString(env, value);
}

bool boolProperty(napi_env env, napi_value object, const char* key, bool fallback) {
  if (object == nullptr || typeOf(env, object) != napi_object) return fallback;
  napi_value value = nullptr;
  if (napi_get_named_property(env, object, key, &value) != napi_ok) {
    clearPendingException(env);
    return fallback;
  }
  if (typeOf(env, value) != napi_boolean) return fallback;
  bool result = fallback;
  napi_get_value_bool(env, value, &result);
  return result;
}

int32_t intArg(napi_env env, napi_value value, int32_t fallback) {
  if (value == nullptr || typeOf(env, value) != napi_number) return fallback;
  int32_t result = fallback;
  napi_get_value_int32(env, value, &result);
  return result;
}

double doubleArg(napi_env env, napi_value value, double fallback) {
  if (value == nullptr || typeOf(env, value) != napi_number) return fallback;
  double result = fallback;
  napi_get_value_double(env, value, &result);
  return result;
}

bool boolArg(napi_env env, napi_value value, bool fallback) {
  if (value == nullptr || typeOf(env, value) != napi_boolean) return fallback;
  bool result = fallback;
  napi_get_value_bool(env, value, &result);
  return result;
}

// --- config parsing ---------------------------------------------------------

Config readConfigFromJs(napi_env env, napi_value input) {
  Config config;
  bool isObject = input != nullptr && typeOf(env, input) == napi_object;
  auto text = [&](const char* key, const std::string& fallback) -> std::string {
    if (!isObject) return fallback;
    napi_value value = nullptr;
    napi_get_named_property(env, input, key, &value);
    if (typeOf(env, value) != napi_string) return fallback;
    std::string trimmed = trim(readJsString(env, value));
    return trimmed.empty() ? fallback : trimmed;
  };
  auto flag = [&](const char* key, bool fallback) -> bool {
    if (!isObject) return fallback;
    napi_value value = nullptr;
    napi_get_named_property(env, input, key, &value);
    if (typeOf(env, value) != napi_boolean) return fallback;
    bool result = fallback;
    napi_get_value_bool(env, value, &result);
    return result;
  };
  config.enabled = flag("enabled", true);
  config.pwshPath = text("pwshPath", "");
  std::string autoMethod = toLowerAscii(text("autoInstall", "off"));
  if (autoMethod == "winget" || autoMethod == "msi" || autoMethod == "zip") {
    config.autoInstall = autoMethod;
  } else {
    config.autoInstall = "off";
  }
  config.verify = flag("verify", true);
  config.systemPrompt = flag("systemPrompt", true);
  config.tool = flag("tool", true);
  config.command = flag("command", true);
  config.route = flag("route", true);
  return config;
}

// --- async job infrastructure ----------------------------------------------

struct Job {
  std::thread worker;
  napi_deferred deferred = nullptr;
  napi_threadsafe_function tsfn = nullptr;
  napi_ref logRef = nullptr;
  napi_ref signalRef = nullptr;
  napi_ref handlerRef = nullptr;
  std::shared_ptr<CancelToken> cancel = std::make_shared<CancelToken>();
  std::string result;
  std::string error;
  bool hasLog = false;
};

void postJobLog(Job* job, const std::string& text) {
  if (!job->hasLog || !job->tsfn) return;
  auto* msg = new std::string(text);
  napi_status status = napi_call_threadsafe_function(job->tsfn, msg, napi_tsfn_nonblocking);
  if (status != napi_ok) delete msg;
  if (status == napi_closing) {
    // The worker's TSFN participation ended; do not call or release it again.
    job->tsfn = nullptr;
    job->cancel->cancelled.store(true);
  }
}

void finishJob(napi_env env, Job* job) {
  if (job->error.empty()) {
    napi_value value = makeString(env, job->result);
    napi_resolve_deferred(env, job->deferred, value);
  } else {
    napi_value message = makeString(env, job->error);
    napi_value error = nullptr;
    napi_create_error(env, nullptr, message, &error);
    napi_reject_deferred(env, job->deferred, error);
  }
  job->deferred = nullptr;

  if (job->signalRef != nullptr && job->handlerRef != nullptr) {
    napi_value signal = nullptr;
    napi_value handler = nullptr;
    napi_get_reference_value(env, job->signalRef, &signal);
    napi_get_reference_value(env, job->handlerRef, &handler);
    if (signal != nullptr && handler != nullptr) {
      napi_value removeFn = nullptr;
      if (napi_get_named_property(env, signal, "removeEventListener", &removeFn) == napi_ok &&
          typeOf(env, removeFn) == napi_function) {
        napi_value name = makeString(env, "abort");
        napi_value argv[2] = {name, handler};
        napi_value ret = nullptr;
        if (napi_call_function(env, signal, removeFn, 2, argv, &ret) != napi_ok) clearPendingException(env);
      } else {
        clearPendingException(env);
      }
    }
  }
}

void NAPI_CDECL jobCallJs(napi_env env, napi_value /*js_callback*/, void* context, void* data) {
  // A null payload marks completion. At teardown only drain queued strings;
  // the context may already have been finalized by Node.
  std::unique_ptr<std::string> line(static_cast<std::string*>(data));
  if (!env) return;
  Job* job = static_cast<Job*>(context);
  if (!line) {
    finishJob(env, job);
    return;
  }
  napi_value fn = nullptr;
  if (job->logRef && napi_get_reference_value(env, job->logRef, &fn) == napi_ok && fn) {
    napi_value arg = makeString(env, *line);
    napi_value ret = nullptr;
    if (napi_call_function(env, makeUndefined(env), fn, 1, &arg, &ret) != napi_ok) clearPendingException(env);
  }
}

void NAPI_CDECL jobFinalize(napi_env env, void* data, void* /*hint*/) {
  std::unique_ptr<Job> job(static_cast<Job*>(data));
  job->cancel->cancelled.store(true);
  if (job->worker.joinable()) job->worker.join();
  if (!env) return;
  if (job->deferred && job->tsfn) finishJob(env, job.get());
  if (job->logRef) napi_delete_reference(env, job->logRef);
  if (job->handlerRef) napi_delete_reference(env, job->handlerRef);
  if (job->signalRef) napi_delete_reference(env, job->signalRef);
}

void NAPI_CDECL cancelFinalize(napi_env /*env*/, void* data, void* /*hint*/) {
  delete static_cast<std::shared_ptr<CancelToken>*>(data);
}

napi_value NAPI_CDECL abortHandler(napi_env env, napi_callback_info info) {
  size_t argc = 0;
  void* data = nullptr;
  napi_get_cb_info(env, info, &argc, nullptr, nullptr, &data);
  static_cast<CancelToken*>(data)->cancelled.store(true);
  return makeUndefined(env);
}

napi_value launchJob(napi_env env, napi_value logFn, napi_value signal, std::function<std::string(Job&)> work) {
  auto owner = std::make_unique<Job>();
  Job* job = owner.get();
  napi_value promise = nullptr;
  if (napi_create_promise(env, &job->deferred, &promise) != napi_ok) return nullptr;
  if (boolProperty(env, signal, "aborted", false)) {
    job->error = "已取消";
    finishJob(env, job);
    return promise;
  }

  napi_value resourceName = makeString(env, "dsh-fuckshell51");
  napi_status status = napi_create_threadsafe_function(env, nullptr, nullptr, resourceName, 0, 1, job, jobFinalize, job,
                                                       jobCallJs, &job->tsfn);
  if (status != napi_ok) {
    job->error = "无法创建后台任务";
    finishJob(env, job);
    return promise;
  }
  owner.release();  // From here only jobFinalize owns the job.
  job->hasLog = typeOf(env, logFn) == napi_function && napi_create_reference(env, logFn, 1, &job->logRef) == napi_ok;

  // A retained listener must remain harmless even if removal fails.
  if (signal != nullptr && typeOf(env, signal) == napi_object) {
    napi_value addFn = nullptr;
    if (napi_get_named_property(env, signal, "addEventListener", &addFn) == napi_ok &&
        typeOf(env, addFn) == napi_function) {
      napi_value handler = nullptr;
      auto token = std::make_unique<std::shared_ptr<CancelToken>>(job->cancel);
      if (napi_create_function(env, "onAbort", NAPI_AUTO_LENGTH, abortHandler, token->get(), &handler) != napi_ok ||
          napi_wrap(env, handler, token.get(), cancelFinalize, nullptr, nullptr) != napi_ok) {
        clearPendingException(env);
        job->error = "无法创建取消监听器";
        finishJob(env, job);
        napi_release_threadsafe_function(job->tsfn, napi_tsfn_release);
        return promise;
      }
      token.release();
      napi_create_reference(env, handler, 1, &job->handlerRef);
      napi_create_reference(env, signal, 1, &job->signalRef);
      napi_value name = makeString(env, "abort");
      napi_value argv[2] = {name, handler};
      napi_value ret = nullptr;
      if (napi_call_function(env, signal, addFn, 2, argv, &ret) != napi_ok) clearPendingException(env);
    } else {
      clearPendingException(env);
    }
  }

  try {
    job->worker = std::thread([job, work = std::move(work)]() {
      try {
        throwIfCancelled(job->cancel.get());
        job->result = work(*job);
      } catch (const std::exception& error) {
        job->error = error.what();
      } catch (...) {
        job->error = "unknown error";
      }
      auto tsfn = job->tsfn;
      if (!tsfn) return;
      if (napi_call_threadsafe_function(tsfn, nullptr, napi_tsfn_nonblocking) == napi_closing) {
        job->tsfn = nullptr;
        return;
      }
      napi_release_threadsafe_function(tsfn, napi_tsfn_release);
    });
  } catch (...) {
    job->error = "无法启动后台线程";
    finishJob(env, job);
    napi_release_threadsafe_function(job->tsfn, napi_tsfn_release);
  }

  return promise;
}

// --- top-level exported functions ------------------------------------------

napi_value NAPI_CDECL jsConstants(napi_env env, napi_callback_info /*info*/) {
  std::string json = "{";
  json += "\"INSTALL_METHODS\":[\"winget\",\"msi\",\"zip\"]";
  json += ",\"PROBE_COMMAND\":" + jsonString(kProbeCommand);
  json += ",\"MIN_WINDOWS_BUILD\":" + std::to_string(kMinWindowsBuild);
  json += ",\"SOURCE_LABEL\":" + sourceLabelMapJson();
  json += "}";
  return makeString(env, json);
}

napi_value NAPI_CDECL jsReadConfig(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value argv[4] = {nullptr, nullptr, nullptr, nullptr};
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  Config config = readConfigFromJs(env, argc > 0 ? argv[0] : nullptr);
  return makeString(env, config.toJson());
}

napi_value NAPI_CDECL jsWindowsInfo(napi_env env, napi_callback_info /*info*/) {
  return makeString(env, windowsInfo().toJson());
}

napi_value NAPI_CDECL jsPortableRoot(napi_env env, napi_callback_info /*info*/) {
  return makeString(env, portableRoot());
}

napi_value NAPI_CDECL jsAssetArch(napi_env env, napi_callback_info /*info*/) {
  return makeString(env, assetArch());
}

napi_value NAPI_CDECL jsParseProbe(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value argv[4] = {nullptr, nullptr, nullptr, nullptr};
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  std::string text = argc > 0 ? readJsString(env, argv[0]) : std::string();
  ProbeResult result;
  if (!parseProbe(text, result)) return makeString(env, "null");
  std::string json = "{";
  json += "\"version\":" + jsonString(result.version);
  json += ",\"major\":" + std::to_string(result.major);
  json += ",\"seven\":" + std::string(result.seven ? "true" : "false");
  if (result.hasResolved) json += ",\"resolved\":" + jsonString(result.resolved);
  json += "}";
  return makeString(env, json);
}

napi_value NAPI_CDECL jsParseHashes(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value argv[4] = {nullptr, nullptr, nullptr, nullptr};
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  std::string text = argc > 0 ? readJsString(env, argv[0]) : std::string();
  std::string assetName = argc > 1 ? readJsString(env, argv[1]) : std::string();
  std::string hash;
  if (!parseHashes(text, assetName, &hash)) return makeUndefined(env);
  return makeString(env, hash);
}

napi_value NAPI_CDECL jsInterpretShellProbe(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value argv[4] = {nullptr, nullptr, nullptr, nullptr};
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  napi_value input = argc > 0 ? argv[0] : nullptr;
  std::string exitCodeText = stringProperty(env, input, "exitCodeText");
  bool isZero = boolProperty(env, input, "isZero", false);
  std::string stdoutText = stringProperty(env, input, "stdoutText");
  std::string stderrText = stringProperty(env, input, "stderrText");
  bool runnerFailed = boolProperty(env, input, "runnerFailed", false);

  std::string text = stdoutText + "\n" + stderrText;
  ProbeResult parsed;
  if (isZero && !runnerFailed && parseProbe(stdoutText, parsed) && parsed.seven) {
    std::string json = "{\"ok\":true,\"version\":" + jsonString(parsed.version);
    if (parsed.hasResolved) json += ",\"resolved\":" + jsonString(parsed.resolved);
    json += "}";
    return makeString(env, json);
  }
  std::string trimmed = trim(text);
  std::vector<std::string> lines = splitLines(trimmed);
  if (lines.size() > 3) lines.erase(lines.begin(), lines.end() - 3);
  std::string detail = joinStrings(lines, " | ");
  std::string sandbox = runnerFailed ? "（沙箱运行器启动失败）" : "";
  std::string error = "退出码 " + exitCodeText + sandbox + (detail.empty() ? "" : "：" + detail);
  return makeString(env, "{\"ok\":false,\"error\":" + jsonString(error) + "}");
}

napi_value NAPI_CDECL jsProbeVersion(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value argv[4] = {nullptr, nullptr, nullptr, nullptr};
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  std::string executable = argc > 0 ? readJsString(env, argv[0]) : std::string();
  double timeoutValue = argc > 1 ? doubleArg(env, argv[1], 20000.0) : 20000.0;
  if (!(timeoutValue > 0)) timeoutValue = 20000.0;
  int timeoutMs = static_cast<int>(timeoutValue);
  return launchJob(env, nullptr, nullptr, [executable, timeoutMs](Job& job) {
    return probeVersion(executable, timeoutMs, job.cancel.get()).toJson();
  });
}

napi_value NAPI_CDECL jsFindCandidates(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value argv[4] = {nullptr, nullptr, nullptr, nullptr};
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  napi_value options = argc > 0 ? argv[0] : nullptr;
  auto configuredOpt = stringPropertyIfString(env, options, "configured");
  auto currentOpt = stringPropertyIfString(env, options, "current");
  auto portableOpt = stringPropertyIfString(env, options, "portableDir");
  std::string configured = configuredOpt.value_or("");
  std::string current = currentOpt.value_or("");
  std::string portableDir = portableOpt.value_or("");
  return launchJob(env, nullptr, nullptr, [configured, current, portableDir](Job&) {
    std::vector<Candidate> candidates = findCandidates(configured, current, portableDir);
    std::string json = "[";
    for (size_t i = 0; i < candidates.size(); ++i) {
      if (i > 0) json += ",";
      json += "{\"path\":" + jsonString(candidates[i].path) + ",\"source\":" + jsonString(candidates[i].source) + "}";
    }
    json += "]";
    return json;
  });
}

napi_value NAPI_CDECL jsResolveRelease(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value argv[4] = {nullptr, nullptr, nullptr, nullptr};
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  std::string api;
  if (argc > 0 && typeOf(env, argv[0]) == napi_string) api = readJsString(env, argv[0]);
  napi_value signal = (argc > 1 && typeOf(env, argv[1]) == napi_object) ? argv[1] : nullptr;
  return launchJob(env, nullptr, signal, [api](Job& job) {
    return resolveRelease(api, job.cancel.get()).toJson();
  });
}

napi_value NAPI_CDECL jsInstallPowerShell7(napi_env env, napi_callback_info info) {
  size_t argc = 6;
  napi_value argv[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  std::string method = argc > 0 ? readJsString(env, argv[0]) : std::string("undefined");
  std::string portableDir;
  if (argc > 1 && typeOf(env, argv[1]) == napi_string) portableDir = readJsString(env, argv[1]);
  napi_value logFn = (argc > 2 && typeOf(env, argv[2]) == napi_function) ? argv[2] : nullptr;
  napi_value signal = (argc > 3 && typeOf(env, argv[3]) == napi_object) ? argv[3] : nullptr;
  return launchJob(env, logFn, signal, [method, portableDir](Job& job) {
    std::function<void(const std::string&)> log = [&job](const std::string& line) { postJobLog(&job, line); };
    return installPowerShell7(method, portableDir, log, job.cancel.get()).toJson();
  });
}

// --- Engine class -----------------------------------------------------------

using EnginePtr = std::shared_ptr<Engine>;

void NAPI_CDECL engineFinalize(napi_env /*env*/, void* data, void* /*hint*/) {
  delete static_cast<EnginePtr*>(data);
}

EnginePtr unwrapEngine(napi_env env, napi_callback_info info, size_t* argc, napi_value* argv, size_t maxArgs) {
  napi_value thisArg = nullptr;
  size_t actual = maxArgs;
  napi_get_cb_info(env, info, &actual, argv, &thisArg, nullptr);
  if (argc != nullptr) *argc = actual;
  void* pointer = nullptr;
  if (thisArg == nullptr || napi_unwrap(env, thisArg, &pointer) != napi_ok || pointer == nullptr) return nullptr;
  return *static_cast<EnginePtr*>(pointer);
}

napi_value NAPI_CDECL engineConstructor(napi_env env, napi_callback_info info) {
  size_t argc = 4;
  napi_value argv[4] = {nullptr, nullptr, nullptr, nullptr};
  napi_value thisArg = nullptr;
  napi_get_cb_info(env, info, &argc, argv, &thisArg, nullptr);
  Config config = readConfigFromJs(env, argc > 0 ? argv[0] : nullptr);
  auto engine = std::make_unique<EnginePtr>(std::make_shared<Engine>(config));
  if (napi_wrap(env, thisArg, engine.get(), engineFinalize, nullptr, nullptr) != napi_ok) {
    napi_throw_error(env, nullptr, "无法创建原生引擎");
    return nullptr;
  }
  engine.release();
  return thisArg;
}

#define ENGINE_ARGS(n)                                        \
  size_t argc = 0;                                            \
  napi_value argv[n] = {};                                    \
  auto engine = unwrapEngine(env, info, &argc, argv, n);      \
  if (engine == nullptr) return makeUndefined(env)

napi_value NAPI_CDECL engineBeginRefresh(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  std::string reason = argc > 0 ? readJsString(env, argv[0]) : std::string();
  return makeString(env, engine->beginRefresh(reason));
}

napi_value NAPI_CDECL engineScan(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  bool hasDefault = argc > 0 && typeOf(env, argv[0]) == napi_string;
  std::string defaultExecutable = hasDefault ? readJsString(env, argv[0]) : std::string();
  napi_value signal = argc > 1 ? argv[1] : nullptr;
  return launchJob(env, nullptr, signal, [engine, hasDefault, defaultExecutable](Job& job) {
    return engine->scanWork(defaultExecutable, hasDefault, job.cancel.get());
  });
}

napi_value NAPI_CDECL engineMarkFailed(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->markFailed(argc > 0 ? readJsString(env, argv[0]) : std::string()));
}

napi_value NAPI_CDECL engineMarkMissing(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->markMissing());
}

napi_value NAPI_CDECL engineMarkFailedNoShell(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->markFailedNoShell());
}

napi_value NAPI_CDECL engineMarkFailedBadShell(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->markFailedBadShell());
}

napi_value NAPI_CDECL engineCandidatePath(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  int index = argc > 0 ? intArg(env, argv[0], -1) : -1;
  return makeString(env, engine->candidatePath(index));
}

napi_value NAPI_CDECL engineRecordE2E(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(6);
  int index = argc > 0 ? intArg(env, argv[0], -1) : -1;
  bool ok = argc > 1 && boolArg(env, argv[1], false);
  bool hasError = argc > 2 && typeOf(env, argv[2]) == napi_string;
  std::string error = hasError ? readJsString(env, argv[2]) : std::string();
  return makeString(env, engine->recordE2E(index, ok, hasError, error));
}

napi_value NAPI_CDECL engineMarkFailedVerify(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->markFailedVerify());
}

napi_value NAPI_CDECL engineActivateVerified(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->activateVerified());
}

napi_value NAPI_CDECL engineActivateNoVerify(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  int index = argc > 0 ? intArg(env, argv[0], -1) : -1;
  return makeString(env, engine->activateNoVerify(index));
}

napi_value NAPI_CDECL engineBeginInstall(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  std::string method = argc > 0 ? readJsString(env, argv[0]) : std::string();
  return makeString(env, engine->beginInstall(method));
}

napi_value NAPI_CDECL enginePushInstallLog(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  std::string line = argc > 0 ? readJsString(env, argv[0]) : std::string();
  return makeString(env, engine->pushInstallLog(line));
}

napi_value NAPI_CDECL engineMarkInstallSuccess(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  engine->markInstallSuccess();
  return makeUndefined(env);
}

napi_value NAPI_CDECL engineMarkInstallFailed(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  engine->markInstallFailed();
  return makeUndefined(env);
}

napi_value NAPI_CDECL engineInstallSuccessOutcome(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->installSuccessOutcome());
}

napi_value NAPI_CDECL engineInstallFailureOutcome(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  std::string chosen = argc > 0 ? readJsString(env, argv[0]) : std::string();
  std::string message = argc > 1 ? readJsString(env, argv[1]) : std::string();
  return makeString(env, engine->installFailureOutcome(chosen, message));
}

napi_value NAPI_CDECL engineStatusText(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->statusText());
}

napi_value NAPI_CDECL enginePromptText(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->promptText());
}

napi_value NAPI_CDECL engineSnapshotJson(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->snapshotJson());
}

napi_value NAPI_CDECL engineGetPhase(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->phase());
}

napi_value NAPI_CDECL engineGetMessage(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->message());
}

napi_value NAPI_CDECL engineGetPortableDir(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->portableDir());
}

napi_value NAPI_CDECL engineGetInstallMethod(napi_env env, napi_callback_info info) {
  ENGINE_ARGS(4);
  return makeString(env, engine->installMethodForDisplay());
}

#undef ENGINE_ARGS

// --- module registration ----------------------------------------------------

void defineMethod(napi_env env, napi_value exports, const char* name, napi_callback callback) {
  napi_property_descriptor desc = {name, nullptr, callback, nullptr, nullptr, nullptr, napi_default_method, nullptr};
  napi_define_properties(env, exports, 1, &desc);
}

void defineValue(napi_env env, napi_value exports, const char* name, napi_value value) {
  napi_property_descriptor desc = {name, nullptr, nullptr, nullptr, nullptr, value, napi_default_jsproperty, nullptr};
  napi_define_properties(env, exports, 1, &desc);
}

napi_value initModule(napi_env env, napi_value exports) {
  napi_property_descriptor engineMethods[] = {
      {"beginRefresh", nullptr, engineBeginRefresh, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"scan", nullptr, engineScan, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"markFailed", nullptr, engineMarkFailed, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"markMissing", nullptr, engineMarkMissing, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"markFailedNoShell", nullptr, engineMarkFailedNoShell, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"markFailedBadShell", nullptr, engineMarkFailedBadShell, nullptr, nullptr, nullptr, napi_default_method,
       nullptr},
      {"candidatePath", nullptr, engineCandidatePath, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"recordE2E", nullptr, engineRecordE2E, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"markFailedVerify", nullptr, engineMarkFailedVerify, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"activateVerified", nullptr, engineActivateVerified, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"activateNoVerify", nullptr, engineActivateNoVerify, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"beginInstall", nullptr, engineBeginInstall, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"pushInstallLog", nullptr, enginePushInstallLog, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"markInstallSuccess", nullptr, engineMarkInstallSuccess, nullptr, nullptr, nullptr, napi_default_method,
       nullptr},
      {"markInstallFailed", nullptr, engineMarkInstallFailed, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"installSuccessOutcome", nullptr, engineInstallSuccessOutcome, nullptr, nullptr, nullptr, napi_default_method,
       nullptr},
      {"installFailureOutcome", nullptr, engineInstallFailureOutcome, nullptr, nullptr, nullptr, napi_default_method,
       nullptr},
      {"statusText", nullptr, engineStatusText, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"promptText", nullptr, enginePromptText, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"snapshotJson", nullptr, engineSnapshotJson, nullptr, nullptr, nullptr, napi_default_method, nullptr},
      {"phase", nullptr, nullptr, engineGetPhase, nullptr, nullptr, napi_default_jsproperty, nullptr},
      {"message", nullptr, nullptr, engineGetMessage, nullptr, nullptr, napi_default_jsproperty, nullptr},
      {"portableDir", nullptr, nullptr, engineGetPortableDir, nullptr, nullptr, napi_default_jsproperty, nullptr},
      {"installMethod", nullptr, nullptr, engineGetInstallMethod, nullptr, nullptr, napi_default_jsproperty, nullptr},
  };

  napi_value engineClass = nullptr;
  napi_define_class(env, "Engine", NAPI_AUTO_LENGTH, engineConstructor, nullptr,
                    sizeof(engineMethods) / sizeof(engineMethods[0]), engineMethods, &engineClass);
  defineValue(env, exports, "Engine", engineClass);

  defineMethod(env, exports, "constantsJson", jsConstants);
  defineMethod(env, exports, "readConfig", jsReadConfig);
  defineMethod(env, exports, "windowsInfoJson", jsWindowsInfo);
  defineMethod(env, exports, "portableRoot", jsPortableRoot);
  defineMethod(env, exports, "assetArch", jsAssetArch);
  defineMethod(env, exports, "parseProbeJson", jsParseProbe);
  defineMethod(env, exports, "parseHashes", jsParseHashes);
  defineMethod(env, exports, "interpretShellProbe", jsInterpretShellProbe);
  defineMethod(env, exports, "probeVersion", jsProbeVersion);
  defineMethod(env, exports, "findCandidates", jsFindCandidates);
  defineMethod(env, exports, "resolveRelease", jsResolveRelease);
  defineMethod(env, exports, "installPowerShell7", jsInstallPowerShell7);
  return exports;
}

}  // namespace

extern "C" {

__declspec(dllexport) int32_t NAPI_CDECL node_api_module_get_api_version_v1(void) { return 8; }

__declspec(dllexport) napi_value NAPI_CDECL napi_register_module_v1(napi_env env, napi_value exports) {
  const char* missing = nullptr;
  if (!napi_dyn_load(nullptr, &missing)) {
    if (p_napi_throw_error != nullptr) {
      std::string message = std::string("FuckShell5.1 native core: missing N-API entry point ") +
                            (missing != nullptr ? missing : "unknown");
      p_napi_throw_error(env, nullptr, message.c_str());
    }
    return exports;
  }
  return initModule(env, exports);
}

}  // extern "C"
