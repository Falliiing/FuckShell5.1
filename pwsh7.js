/**
 * FuckShell5.1 — PowerShell 7 探测与安装（C++ 原生核心的 JS 薄封装）。
 *
 * 原有 pwsh7.js 的全部逻辑已用 C++ 重构到 native/src/*.cpp 并编译为
 * native/fuckshell51-core.win32-x64-gnu.node（Node-API 原生模块）。
 * 这里只负责加载原生模块并把 JSON 结果还原成原有的 JS 形状。
 *
 * @module dsh-fuckshell51/pwsh7
 */

import { createRequire } from 'node:module'

const require = createRequire(import.meta.url)
// Do not attempt to load a Windows x64 DLL when DSH enumerates bundles on another platform.
export const core = process.platform === 'win32' && process.arch === 'x64'
  ? require('./native/fuckshell51-core.win32-x64-gnu.node')
  : undefined
const constants = core ? JSON.parse(core.constantsJson()) : {}

/** 插件支持的安装方式：winget、官方 MSI、官方 ZIP。 */
export const INSTALL_METHODS = constants.INSTALL_METHODS

/** 探测命令：输出「版本|当前进程路径」，两端都用它确认实际跑的是哪个 PowerShell。 */
export const PROBE_COMMAND = constants.PROBE_COMMAND

/** PowerShell 7 当前版本要求 Windows 10 1607 / Windows Server 2016 及以上（内部版本 14393）。 */
export const MIN_WINDOWS_BUILD = constants.MIN_WINDOWS_BUILD

/** 候选来源的中文说明。 */
export const SOURCE_LABEL = constants.SOURCE_LABEL

/** 插件管理的便携版安装目录：%LOCALAPPDATA%\FuckShell5.1\Windows PowerShell 7。 */
export function portableRoot() {
  return core.portableRoot()
}

/** 当前系统的 Windows 版本与是否支持 PowerShell 7。 */
export function windowsInfo() {
  return JSON.parse(core.windowsInfoJson())
}

/** 官方发布包架构后缀：win-x64 / win-arm64 / win-x86。 */
export function assetArch() {
  return core.assetArch()
}

/**
 * 列出宿主机上所有可能的 pwsh.exe（按优先级去重）。
 * @param {{ configured?: string, current?: string, portableDir?: string }} options
 * @returns {Promise<{ path: string, source: string }[]>}
 */
export function findCandidates(options = {}) {
  const opts = options !== null && typeof options === 'object' ? options : {}
  return core.findCandidates(opts).then((json) => JSON.parse(json))
}

/** 解析探测输出：第一行形如 `7.7.1|C:\...\pwsh.exe`。 */
export function parseProbe(text) {
  const value = JSON.parse(core.parseProbeJson(text === undefined || text === null ? '' : String(text)))
  if (value === null) return undefined
  return { version: value.version, major: value.major, seven: value.seven, resolved: value.resolved }
}

/**
 * 直接运行一个 PowerShell 可执行文件，确认它的版本。
 * @returns {Promise<{ ok: boolean, seven: boolean, version?: string, major?: number, resolved?: string, error?: string }>}
 */
export function probeVersion(executable, timeoutMs = 20_000) {
  return core.probeVersion(String(executable), timeoutMs).then((json) => {
    const value = JSON.parse(json)
    if (value.ok === true) {
      return { ok: true, seven: value.seven, version: value.version, major: value.major, resolved: value.resolved }
    }
    return value
  })
}

/** 解析官方 hashes.sha256：兼容 `SHA256 (文件) = 哈希` 与 `哈希 *文件` 两种格式。 */
export function parseHashes(text, assetName) {
  const value = core.parseHashes(text === undefined || text === null ? '' : String(text), String(assetName))
  return typeof value === 'string' ? value : undefined
}

/**
 * 解析官方最新稳定版及其 ZIP / MSI / 校验文件地址。
 * @param {{ signal?: AbortSignal, api?: string }} options
 */
export function resolveRelease(options = {}) {
  const opts = options !== null && typeof options === 'object' ? options : {}
  const api = typeof opts.api === 'string' ? opts.api : null
  const signal = opts.signal !== null && typeof opts.signal === 'object' ? opts.signal : null
  return core.resolveRelease(api, signal).then((json) => JSON.parse(json))
}

/**
 * 安装 Windows PowerShell 7。
 * @param {'winget'|'msi'|'zip'} method
 * @param {{ portableDir?: string, log?: (line: string) => void, signal?: AbortSignal }} options
 */
export function installPowerShell7(method, options = {}) {
  const opts = options !== null && typeof options === 'object' ? options : {}
  const methodText = method === undefined ? 'undefined' : String(method)
  let portableDir = null
  if (opts.portableDir !== undefined && opts.portableDir !== null) portableDir = String(opts.portableDir)
  const log = typeof opts.log === 'function' ? opts.log : null
  const signal = opts.signal !== null && typeof opts.signal === 'object' ? opts.signal : null
  return core.installPowerShell7(methodText, portableDir, log, signal).then((json) => JSON.parse(json))
}
