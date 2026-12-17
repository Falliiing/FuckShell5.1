/**
 * FuckShell5.1 — DSH 宿主端（C++ 原生引擎的 JS 适配层）。
 *
 * 作用：让 DSH 的 AI 默认使用 PowerShell 7（Windows PowerShell 7，pwsh.exe），
 * 而不是 Windows PowerShell 5.1。
 *
 * 全部核心逻辑（探测、候选查找、下载/校验/安装、状态机与全部文案）已用 C++
 * 重构到 native/src/*.cpp，并编译为 native/fuckshell51-core.win32-x64-gnu.node。
 * 本文件只保留 DSH 插件协议必需的部分：
 *   - 覆盖 DSH shell 执行器实例上的 program / pwshPath / argv 访问器；
 *   - 通过 DSH 自己的执行器运行一次探测命令（端到端确认）；
 *   - 注册 systemPrompt 段落、AI 工具 `fuckshell`、斜杠命令 `/fuckshell`、HTTP 路由 `/api/fuckshell`。
 *
 * 入口配置（cordis.patch.yml 里 `dsh-fuckshell51` 条目的 config）：
 *   enabled: true            总开关
 *   pwshPath: ""             手动指定 pwsh.exe 路径（留空则自动探测）
 *   autoInstall: "off"       宿主机没有 PowerShell 7 时自动安装：off | winget | msi | zip
 *   verify: true             通过 DSH 执行器做端到端确认
 *   systemPrompt: true       向 AI 注入当前 Shell 说明
 *   tool: true               注册 AI 工具 `fuckshell`
 *   command: true            注册斜杠命令 `/fuckshell`
 *   route: true              注册设置页使用的 HTTP 路由 `/api/fuckshell`
 */

import { createRequire } from 'node:module'
import { INSTALL_METHODS, PROBE_COMMAND, installPowerShell7 } from './pwsh7.js'

const require = createRequire(import.meta.url)
const core = require('./native/fuckshell51-core.win32-x64-gnu.node')

export const name = 'dsh-fuckshell51'

const PATCH = Symbol.for('dsh-fuckshell51.executor')
const SECTION_NAME = 'fuckshell51.shell'
const SECTION_ORDER = 1011
const ROUTE_PATH = '/api/fuckshell'
const TOOL_NAME = 'fuckshell'
const COMMAND_NAME = 'fuckshell'

function messageOf(error) {
  return error instanceof Error ? error.message : String(error)
}

/** 在原型链上找到执行器自带的访问器。 */
function findAccessor(target, key) {
  for (let owner = target; owner !== null && owner !== Object.prototype; owner = Object.getPrototypeOf(owner)) {
    const descriptor = Object.getOwnPropertyDescriptor(owner, key)
    if (descriptor !== undefined) return descriptor
  }
  return undefined
}

/**
 * 在执行器实例上安装「强制使用 PowerShell 7」的补丁。
 *
 * `dsh-pwsh-local` / `dsh-pwsh-sandbox` 通过 `get pwshPath()` → `get program()`
 * 决定每次命令启动的可执行文件。这里在实例上覆盖这两个访问器：未激活时原样委托给
 * 原实现，激活时返回强制路径。执行器、工具、命令台环境页读到的都是同一个 program。
 */
function installPatch(shell) {
  if (shell === null || typeof shell !== 'object') return undefined
  const existing = shell[PATCH]
  if (existing !== undefined) return existing
  const programAccessor = findAccessor(shell, 'program')
  const pathAccessor = findAccessor(shell, 'pwshPath')
  if (programAccessor?.get === undefined && pathAccessor?.get === undefined) return undefined
  const holder = { active: false, path: undefined }
  Object.defineProperty(shell, PATCH, { value: holder, configurable: true, enumerable: false, writable: true })
  if (programAccessor?.get !== undefined) {
    const original = programAccessor.get
    Object.defineProperty(shell, 'program', {
      configurable: true,
      enumerable: false,
      get() {
        const program = original.call(this)
        if (!holder.active) return program
        return { ...program, dialect: 'pwsh', executable: holder.path }
      },
    })
  }
  if (pathAccessor?.get !== undefined) {
    const original = pathAccessor.get
    Object.defineProperty(shell, 'pwshPath', {
      configurable: true,
      enumerable: false,
      get() {
        return holder.active ? holder.path : original.call(this)
      },
    })
  }
  // 第三道保险：即使以后 program 的读取方式变了，只要 argv[0] 仍是 PowerShell，就替换成强制路径。
  const originalArgv = typeof shell.argv === 'function' ? shell.argv : undefined
  if (originalArgv !== undefined) {
    Object.defineProperty(shell, 'argv', {
      configurable: true,
      enumerable: false,
      writable: true,
      value: function patchedArgv(spec) {
        const argv = originalArgv.call(this, spec)
        if (!holder.active || !Array.isArray(argv) || argv.length === 0) return argv
        const head = String(argv[0] ?? '')
        const name = head.split(/[\\/]/).pop()?.toLowerCase()
        if (name === 'pwsh.exe' || name === 'powershell.exe') argv[0] = holder.path
        return argv
      },
    })
  }
  return holder
}

function removePatch(shell) {
  if (shell === null || typeof shell !== 'object' || shell[PATCH] === undefined) return
  delete shell.program
  delete shell.pwshPath
  delete shell.argv
  delete shell[PATCH]
}

function activate(shell, executable) {
  const holder = installPatch(shell)
  if (holder === undefined) return false
  holder.path = executable
  holder.active = true
  return true
}

function deactivate(shell) {
  const holder = shell !== null && typeof shell === 'object' ? shell[PATCH] : undefined
  if (holder === undefined) return
  holder.active = false
  holder.path = undefined
}

/** 读取执行器「不带补丁」时的 program，用于展示 DSH 默认会用哪个 Shell。 */
function readDefaultProgram(shell) {
  if (shell === null || typeof shell !== 'object') return undefined
  const holder = shell[PATCH]
  const wasActive = holder?.active === true
  if (holder !== undefined) holder.active = false
  try {
    const program = shell.program
    if (program === null || typeof program !== 'object') return undefined
    return {
      dialect: typeof program.dialect === 'string' ? program.dialect : undefined,
      executable: typeof program.executable === 'string' ? program.executable : undefined,
    }
  } catch {
    return undefined
  } finally {
    if (holder !== undefined) holder.active = wasActive
  }
}

export function apply(ctx, input) {
  const config = JSON.parse(core.readConfig(input))
  const engine = new core.Engine(config)
  const log = ctx.logger(name)

  let chain = Promise.resolve()
  const enqueue = (task) => {
    chain = chain.then(task).catch((error) => {
      log.error(`任务失败：${messageOf(error)}`)
    })
    return chain
  }

  const currentShell = () => {
    try {
      return ctx.get('shell')
    } catch {
      return undefined
    }
  }

  /** 通过 DSH 自己的执行器运行探测命令，确认 AI 实际用的是哪个 PowerShell。 */
  async function probeThroughShell(shell) {
    let execution
    try {
      const spec = shell.resolve({
        command: PROBE_COMMAND,
        workdir: process.cwd(),
        timeoutMs: 30_000,
        onExpiry: 'kill',
      })
      execution = await shell.execute(spec)
    } catch (error) {
      return { ok: false, error: `无法通过 DSH 执行器运行探测命令：${messageOf(error)}` }
    }
    let result
    try {
      result = await execution.result()
    } catch (error) {
      return { ok: false, error: `探测命令未产生进程：${messageOf(error)}` }
    }
    return JSON.parse(
      core.interpretShellProbe({
        exitCodeText: String(result.exitCode),
        isZero: result.exitCode === 0,
        stdoutText: result.stdout?.text ?? '',
        stderrText: result.stderr?.text ?? '',
        runnerFailed: result.sandbox?.runnerFailed === true,
      }),
    )
  }

  async function refresh(reason) {
    const shell = currentShell()
    const program = readDefaultProgram(shell)
    const first = JSON.parse(engine.beginRefresh(reason))
    if (first.done) {
      deactivate(shell)
      log.warn(first.log)
      return
    }

    const defaultExecutable = program !== undefined && program.executable !== undefined ? program.executable : null
    const scan = JSON.parse(await engine.scan(defaultExecutable))
    const verified = Array.isArray(scan.verified) ? scan.verified : []

    if (verified.length === 0) {
      deactivate(shell)
      const info = JSON.parse(engine.markMissing())
      log.warn(info.log)
      if (typeof info.autoInstall === 'string') void runInstall(info.autoInstall)
      return
    }

    if (shell === undefined || shell === null) {
      log.error(engine.markFailedNoShell())
      return
    }
    if (installPatch(shell) === undefined) {
      deactivate(shell)
      log.error(engine.markFailedBadShell())
      return
    }

    if (config.verify) {
      let chosen = false
      for (const index of verified) {
        activate(shell, engine.candidatePath(index))
        const e2e = await probeThroughShell(shell)
        const record = JSON.parse(
          engine.recordE2E(index, e2e.ok === true, typeof e2e.error === 'string' ? e2e.error : null),
        )
        if (record.chosen) {
          chosen = true
          break
        }
        if (typeof record.warn === 'string' && record.warn !== '') log.warn(record.warn)
      }
      if (!chosen) {
        deactivate(shell)
        log.error(engine.markFailedVerify())
        return
      }
      const info = JSON.parse(engine.activateVerified())
      log.info(info.info)
    } else {
      const index = verified[0]
      activate(shell, engine.candidatePath(index))
      const info = JSON.parse(engine.activateNoVerify(index))
      log.warn(info.warn)
    }
    log.debug(`刷新原因：${reason}`)
  }

  /** 安装 Windows PowerShell 7，成功后立即重新探测并切换（不删除 5.1）。 */
  async function runInstall(method, signal) {
    let methodArg = ''
    if (typeof method === 'string') methodArg = method
    else if (method !== undefined && method !== null) methodArg = String(method)
    const started = JSON.parse(engine.beginInstall(methodArg))
    if (!started.ok) return { ok: false, text: started.text }
    const chosen = started.method
    const logLine = (line) => {
      const text = engine.pushInstallLog(line)
      if (text !== '') log.info(`[install:${chosen}] ${text}`)
    }
    try {
      const result = await installPowerShell7(chosen, { portableDir: engine.portableDir, log: logLine, signal })
      logLine(result.summary)
      engine.markInstallSuccess()
      await enqueue(() => refresh('after-install'))
      const outcome = JSON.parse(engine.installSuccessOutcome())
      return { ok: outcome.ok === true, text: outcome.text }
    } catch (error) {
      const message = messageOf(error)
      engine.markInstallFailed()
      logLine(`失败：${message}`)
      await enqueue(() => refresh('after-failed-install'))
      const outcome = JSON.parse(engine.installFailureOutcome(chosen, message))
      return { ok: false, text: outcome.text }
    }
  }

  const statusText = () => engine.statusText()
  const snapshot = () => JSON.parse(engine.snapshotJson())
  const promptText = () => engine.promptText()

  if (config.enabled) {
    // 执行器被重新挂载（配置热更新等）时重新打补丁并刷新。
    ctx.inject(['shell'], (scope) => {
      const shell = scope.get('shell')
      const holder = installPatch(shell)
      scope.effect(() => () => removePatch(shell))
      if (holder === undefined) {
        log.error('DSH 执行器结构与预期不符，无法安装 PowerShell 7 强制补丁。')
      }
      void enqueue(() => refresh('shell-mounted'))
    })
    if (currentShell() === undefined) void enqueue(() => refresh('startup'))
  } else {
    log.info(engine.message)
  }

  if (config.enabled && config.systemPrompt) {
    ctx.inject(['systemPrompt'], (scope) => {
      scope.effect(() => scope.get('systemPrompt').section({
        name: SECTION_NAME,
        order: SECTION_ORDER,
        interpolate: false,
        text: () => promptText(),
        retirement: 'The FuckShell5.1 shell note is no longer active; rely on the shell facts reported by the tools.',
      }))
    })
  }

  if (config.enabled && config.tool) {
    ctx.inject(['tools'], (scope) => {
      scope.effect(() => scope.get('tools').register({
        name: TOOL_NAME,
        description: [
          '查看 DSH 的 AI 当前实际使用的 PowerShell（版本与路径），或在宿主机没有 PowerShell 7 时安装它。',
          'action=status 查看当前状态；action=rescan 重新探测并切换；action=install 安装 Windows PowerShell 7。',
          '安装方式 method：winget（winget 安装）、msi（官网 MSI，需要管理员权限）、zip（官网 ZIP 便携版，无需管理员）。',
          '安装不会删除 Windows PowerShell 5.1；安装完成后 AI 立即改用 PowerShell 7，无需重启。',
        ].join('\n'),
        parameters: {
          type: 'object',
          additionalProperties: false,
          required: ['action'],
          properties: {
            action: {
              type: 'string',
              enum: ['status', 'rescan', 'install'],
              description: 'status=查看状态；rescan=重新探测并切换；install=安装 Windows PowerShell 7。',
            },
            method: {
              type: 'string',
              enum: INSTALL_METHODS,
              description: '仅 action=install 时使用；缺省为 zip。',
            },
          },
        },
        output: {
          schema: {
            type: 'object',
            additionalProperties: false,
            required: ['ok', 'text'],
            properties: {
              ok: { type: 'boolean' },
              text: { type: 'string' },
            },
          },
          render: (_args, value) => [{ type: 'text', text: value.text }],
        },
        timeoutMs: 30 * 60_000,
        async execute(args, exec) {
          const action = args !== null && typeof args === 'object' ? args.action : undefined
          if (action === 'status') return { ok: true, text: statusText() }
          if (action === 'rescan') {
            await enqueue(() => refresh('tool-rescan'))
            return { ok: engine.phase === 'active', text: statusText() }
          }
          if (action === 'install') {
            const method = args !== null && typeof args === 'object' ? args.method : undefined
            return await runInstall(method, exec.signal)
          }
          return { ok: false, text: `未知 action：${String(action)}（可用：status / rescan / install）` }
        },
      }))
    })
  }

  if (config.enabled && config.command) {
    ctx.inject(['commands'], (scope) => {
      scope.effect(() => scope.get('commands').register({
        name: COMMAND_NAME,
        description: '查看 AI 当前使用的 PowerShell；rescan 重新探测；install winget|msi|zip 安装 PowerShell 7',
        input: { hint: 'status | rescan | install winget|msi|zip' },
        async handler(invocation) {
          const [verb, method] = invocation.rawInput.trim().split(/\s+/).filter(Boolean)
          try {
            if (verb === undefined || verb === 'status') return { kind: 'success', text: statusText() }
            if (verb === 'rescan') {
              await enqueue(() => refresh('command-rescan'))
              return { kind: 'success', text: statusText() }
            }
            if (verb === 'install') {
              const result = await runInstall(method ?? 'zip', invocation.signal)
              return { kind: result.ok ? 'success' : 'error', text: result.text }
            }
            return {
              kind: 'error',
              text: `用法：/fuckshell [status] | /fuckshell rescan | /fuckshell install winget|msi|zip`,
            }
          } catch (error) {
            return { kind: 'error', text: messageOf(error) }
          }
        },
      }))
    })
  }

  if (config.route) {
    ctx.inject(['connection'], (scope) => {
      scope.effect(() => {
        const connection = scope.get('connection')
        const dispose = connection.fetch.register({
          path: ROUTE_PATH,
          methods: ['GET', 'POST'],
          requestBody: 'buffered',
          fetch: async (request) => {
            try {
              if (request.method === 'GET') return jsonResponse(200, snapshot())
              let body = {}
              try {
                body = await request.json()
              } catch {
                body = {}
              }
              const action = body !== null && typeof body === 'object' ? body.action : undefined
              if (action === 'rescan') {
                await enqueue(() => refresh('ui-rescan'))
                return jsonResponse(200, { ok: engine.phase === 'active', status: snapshot(), text: statusText() })
              }
              if (action === 'install') {
                if (!config.enabled) return jsonResponse(400, { ok: false, text: engine.message })
                // 安装可能持续数分钟：后台执行，前端轮询 GET 状态。
                void runInstall(body.method)
                return jsonResponse(202, {
                  ok: true,
                  started: true,
                  status: snapshot(),
                  text: `已开始安装（${String(engine.installMethod)}）。`,
                })
              }
              return jsonResponse(400, { ok: false, text: '未知 action（可用：rescan / install）。' })
            } catch (error) {
              return jsonResponse(500, { ok: false, text: messageOf(error) })
            }
          },
        })
        return () => {
          void dispose?.()
        }
      })
    })
  }
}

function jsonResponse(status, payload) {
  return new Response(JSON.stringify(payload), {
    status,
    headers: { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' },
  })
}