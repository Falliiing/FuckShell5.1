/**
 * FuckShell5.1 — DSH 宿主端（C++ 原生引擎的 JS 适配层）。
 *
 * 作用：让 DSH 的 AI 默认使用 PowerShell 7（Windows PowerShell 7，pwsh.exe），
 * 而不是 Windows PowerShell 5.1。
 *
 * 全部核心逻辑（探测、候选查找、下载/校验/安装、状态机与全部文案）已用 C++
 * 重构到 native/src/*.cpp，并编译为 native/fuckshell51-core.win32-x64-gnu.node。
 * 本文件只保留 DSH 插件协议必需的部分：
 *   - 只覆盖当前 PowerShell 执行器的路径访问器，卸载时恢复；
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

import { AsyncLocalStorage } from 'node:async_hooks'
import { win32 } from 'node:path'
import { core, INSTALL_METHODS, PROBE_COMMAND, installPowerShell7 } from './pwsh7.js'

export const name = 'dsh-fuckshell51'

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

/** argv(spec) → program.executable → pwshPath。探测路径只在该次异步调用内可见。 */
function installPatch(shell) {
  if (shell?.program?.dialect !== 'pwsh') return undefined
  const key = findAccessor(shell, 'pwshPath')?.get ? 'pwshPath' : 'program'
  const original = findAccessor(shell, key)
  const own = Object.getOwnPropertyDescriptor(shell, key)
  if (!original?.get || own?.configurable === false || (!own && !Object.isExtensible(shell))) return undefined
  const local = new AsyncLocalStorage()
  const patch = {
    path: undefined,
    originalProgram: () => local.run(null, () => shell.program),
    activate(path) {
      if (!path || Object.getOwnPropertyDescriptor(shell, key)?.get !== getPath) throw new Error('执行器路径已被更改。')
      patch.path = path
      if (shell.program?.executable !== path) throw new Error('执行器未采用候选路径。')
    },
    withCandidate: (path, task) => local.run(path, () => {
      if (!path || shell.program?.executable !== path) throw new Error('执行器未采用候选路径。')
      return task()
    }),
    dispose() {
      patch.path = undefined
      local.disable()
      if (Object.getOwnPropertyDescriptor(shell, key)?.get !== getPath) return
      if (own) Object.defineProperty(shell, key, own)
      else delete shell[key]
    },
  }
  function getPath() {
    const override = local.getStore()
    const path = override === undefined ? patch.path : override
    if (!path) return original.get.call(this)
    return key === 'pwshPath' ? path : { ...original.get.call(this), executable: path }
  }
  Object.defineProperty(shell, key, { ...original, configurable: true, get: getPath })
  return patch
}

export function apply(ctx, input) {
  if (!core) {
    if (process.platform === 'win32') ctx.logger(name).warn(`原生模块仅支持 Windows x64，当前架构：${process.arch}。`)
    return
  }
  const config = JSON.parse(core.readConfig(input))
  const engine = new core.Engine(config)
  const log = ctx.logger(name)
  const lifetime = new AbortController()
  let mount
  let installing
  let manualScan
  let chain = Promise.resolve()
  ctx.effect(() => async () => {
    lifetime.abort()
    await Promise.allSettled([chain, installing])
  })

  /** 使用宿主执行器原有的 resolve、沙箱策略和超时设置。 */
  async function probeThroughShell(shell, signal) {
    let execution
    try {
      const spec = shell.resolve({
        command: PROBE_COMMAND,
        signal,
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
    if (result.aborted || result.timedOut || result.sandbox?.denied) {
      return { ok: false, error: result.aborted ? '已取消' : result.timedOut ? '探测超时' : '沙箱拒绝执行' }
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

  const statusText = () => engine.statusText()
  const snapshot = () => JSON.parse(engine.snapshotJson())
  const failure = (text) => ({ ok: false, text })

  // 手动请求共享同一轮验证。启动和安装后探测保持独立，不能继承自动安装行为。
  function scheduleRefresh(reason, callerSignal) {
    if (!reason.endsWith('-rescan')) return queueRefresh(reason, callerSignal)
    if (callerSignal?.aborted || lifetime.signal.aborted) return Promise.resolve(failure('探测已取消。'))
    if (installing) return Promise.resolve(failure('正在安装，请稍后再探测。'))
    if (!manualScan || manualScan.owner !== mount || manualScan.controller.signal.aborted) {
      const controller = new AbortController()
      const scan = { owner: mount, controller, clients: 0 }
      scan.task = queueRefresh(reason, controller.signal).finally(() => {
        if (manualScan === scan) manualScan = undefined
      })
      manualScan = scan
    }
    const scan = manualScan
    scan.clients++
    // 取消只影响本调用者。最后一个调用者退出时才取消实际探测。
    return new Promise((resolve, reject) => {
      let done = false
      const finish = (settle, result) => {
        if (done) return
        done = true
        callerSignal?.removeEventListener('abort', cancel)
        scan.clients--
        settle(result)
      }
      const cancel = () => {
        finish(resolve, failure('探测已取消。'))
        if (!scan.clients) scan.controller.abort()
      }
      callerSignal?.addEventListener('abort', cancel, { once: true })
      scan.task.then(value => finish(resolve, value), error => finish(reject, error))
    })
  }

  // Cordis 每次 get 都可能返回新代理；以注入作用域为准，不比较代理对象。
  function queueRefresh(reason, callerSignal) {
    const owner = mount
    const signal = AbortSignal.any([lifetime.signal, owner?.controller.signal, callerSignal].filter(Boolean))
    const task = chain.then(async () => {
      if (signal.aborted || owner !== mount) return failure('探测已取消。')
      if (!config.enabled || (engine.phase === 'installing' && reason !== 'after-install')) return failure(engine.message)
      try {
        await refresh(owner, reason, signal)
        if (signal.aborted || owner !== mount) return failure('探测已取消。')
        return { ok: engine.phase === 'active', text: statusText() }
      } catch (error) {
        if (owner !== mount || lifetime.signal.aborted) return failure('探测已取消。')
        if (owner?.patch) owner.patch.path = undefined
        const text = engine.markFailed(signal.aborted ? '探测已取消。' : `探测失败：${messageOf(error)}`)
        log.warn(text)
        return failure(text)
      }
    })
    // 一个请求失败时不阻断后续刷新，也不向当前请求伪报成功。
    chain = task.catch((error) => log.error(`任务失败：${messageOf(error)}`))
    return task
  }

  async function refresh(owner, reason, signal) {
    if (!owner) return log.warn(engine.markFailedNoShell())
    const { shell, patch } = owner
    if (!patch) return log.warn(engine.markFailedBadShell())
    const first = JSON.parse(engine.beginRefresh(reason))
    if (first.done) {
      if (first.deactivate) patch.path = undefined
      log.warn(first.log)
      return
    }
    const program = patch.originalProgram()
    const scan = JSON.parse(await engine.scan(program?.executable ?? null, signal))
    signal.throwIfAborted()
    const verified = Array.isArray(scan.verified) ? scan.verified : []

    if (verified.length === 0) {
      patch.path = undefined
      const info = JSON.parse(engine.markMissing())
      log.warn(info.log)
      // 只有显式配置的启动安装可自动执行。重新探测不会隐式触发装机。
      if (reason === 'shell-mounted' && info.autoInstall) startInstall(info.autoInstall)
      return
    }

    if (config.verify) {
      let chosen
      const { candidates } = snapshot()
      for (const index of verified) {
        const candidate = engine.candidatePath(index)
        const e2e = await patch.withCandidate(candidate, () => probeThroughShell(shell, signal))
        signal.throwIfAborted()
        const expected = candidates[index]
        // Store 别名与真实进程路径可能不同，只比较两次 Get-Process 的结果。
        const normalize = path => win32.normalize(path).toLowerCase()
        if (e2e.ok && expected && (expected.version !== e2e.version ||
          (expected.resolved && e2e.resolved && normalize(expected.resolved) !== normalize(e2e.resolved)))) {
          e2e.ok = false
          e2e.error = '执行器实际启动的 PowerShell 与候选程序不一致。'
        }
        const record = JSON.parse(
          engine.recordE2E(index, e2e.ok === true, typeof e2e.error === 'string' ? e2e.error : null),
        )
        if (record.chosen) {
          chosen = candidate
          break
        }
        if (typeof record.warn === 'string' && record.warn !== '') log.warn(record.warn)
      }
      if (!chosen) {
        patch.path = undefined
        log.error(engine.markFailedVerify())
        return
      }
      patch.activate(chosen)
      const info = JSON.parse(engine.activateVerified())
      log.info(info.info)
    } else {
      const index = verified[0]
      const candidate = engine.candidatePath(index)
      patch.activate(candidate)
      const info = JSON.parse(engine.activateNoVerify(index))
      log.warn(info.warn)
    }
    log.debug(`刷新原因：${reason}`)
  }

  function installProblem(method) {
    if (lifetime.signal.aborted) return '插件已卸载。'
    if (!config.enabled || engine.phase === 'unsupported') return engine.message
    if (!INSTALL_METHODS.includes(method)) return '安装方式只能是 winget、msi 或 zip。'
    if (installing) return '已有安装任务在进行，请稍后再试。'
    if (engine.phase === 'starting') return '正在探测 PowerShell，请稍后再试。'
    if (!mount?.patch) return '请先启用兼容的 DSH PowerShell 执行器。'
    return undefined
  }

  /** 同步返回受理结果；工具和命令等待完成，设置页通过 GET 轮询。 */
  function startInstall(method = 'zip', callerSignal) {
    const problem = installProblem(method)
    if (problem) return failure(problem)
    const signal = callerSignal ? AbortSignal.any([lifetime.signal, callerSignal]) : lifetime.signal
    if (signal.aborted) return failure('安装已取消。')
    const started = JSON.parse(engine.beginInstall(method))
    if (!started.ok) return failure(started.text)
    installing = runInstall(started.method, signal).catch((error) => {
      const text = `安装任务异常：${messageOf(error)}`
      log.error(text)
      return failure(text)
    }).finally(() => { installing = undefined })
    return { ok: true, done: installing, text: `已开始安装（${started.method}）。` }
  }

  async function runInstall(chosen, signal) {
    const logLine = (line) => {
      if (lifetime.signal.aborted) return
      const text = engine.pushInstallLog(line)
      if (text !== '') log.info(`[install:${chosen}] ${text}`)
    }
    let problem
    try {
      const result = await installPowerShell7(chosen, { portableDir: engine.portableDir, log: logLine, signal })
      logLine(result.summary)
      engine.markInstallSuccess()
    } catch (error) {
      problem = messageOf(error)
      engine.markInstallFailed()
      logLine(`失败：${problem}`)
    }
    if (lifetime.signal.aborted) return failure('插件已卸载。')
    if (signal.aborted) {
      if (mount?.patch) mount.patch.path = undefined
      return failure(engine.markFailed('安装任务已取消，请重新探测 Shell。'))
    }
    const refreshed = await scheduleRefresh('after-install', signal)
    if (!refreshed.ok && engine.phase === 'installing' && !lifetime.signal.aborted) {
      engine.markFailed('安装后的探测已取消，请重新探测 Shell。')
    }
    return JSON.parse(problem === undefined ? engine.installSuccessOutcome() : engine.installFailureOutcome(chosen, problem))
  }

  if (config.enabled) {
    ctx.inject(['shell'], (scope) => {
      const shell = scope.get('shell')
      const owner = { shell, controller: new AbortController() }
      mount = owner
      scope.effect(() => () => {
        owner.controller.abort()
        owner.patch?.dispose()
        if (mount === owner) {
          mount = undefined
          if (engine.phase !== 'installing') engine.markFailedNoShell()
        }
      })
      try {
        owner.patch = installPatch(shell)
      } catch (error) {
        log.error(`执行器初始化失败：${messageOf(error)}`)
      }
      void scheduleRefresh('shell-mounted')
    })
    if (!ctx.get('shell')) log.warn(engine.markFailedNoShell())
  } else {
    log.info(engine.message)
  }

  if (config.enabled && config.systemPrompt) {
    ctx.inject(['systemPrompt'], (scope) => {
      scope.effect(() => scope.get('systemPrompt').section({
        name: SECTION_NAME,
        order: SECTION_ORDER,
        interpolate: false,
        text: () => engine.promptText(),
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
          '仅在用户要求时申请安装；需 DSH 批准。保留 Windows PowerShell 5.1，安装完成后重新探测。',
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
          if (action === 'rescan') return scheduleRefresh('tool-rescan', exec.signal)
          if (action === 'install') {
            const { method = 'zip' } = args
            const problem = installProblem(method)
            if (problem) return failure(problem)
            const approval = scope.get('approval')
            if (!approval || !exec.agent) return failure('无法获取安装批准，请在插件设置页手动安装。')
            const outcome = await approval.request({
              agent: exec.agent, callId: exec.callId, toolName: TOOL_NAME, signal: exec.signal,
              reason: `通过 ${method} 在本机安装 PowerShell 7，安装后重新探测并切换 DSH 执行器。`,
            })
            if (outcome !== 'allowed-once') return failure('未获批准，未执行安装。')
            const started = startInstall(method, exec.signal)
            return started.done ?? started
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
          const [verb, method, extra] = invocation.rawInput.trim().split(/\s+/).filter(Boolean)
          try {
            if (verb === undefined || verb === 'status') return { kind: 'success', text: statusText() }
            if (verb === 'rescan') {
              const result = await scheduleRefresh('command-rescan', invocation.signal)
              return { kind: result.ok ? 'success' : 'error', text: result.text }
            }
            if (verb === 'install' && !extra) {
              const started = startInstall(method, invocation.signal)
              const result = await (started.done ?? started)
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
              if (!config.enabled) return jsonResponse(403, failure(engine.message))
              let body = {}
              try {
                body = await request.json()
              } catch {
                body = {}
              }
              const action = body !== null && typeof body === 'object' ? body.action : undefined
              if (action === 'rescan') {
                if (installing) return jsonResponse(409, failure('正在安装，请稍后再探测。'))
                const result = await scheduleRefresh('ui-rescan', request.signal)
                return jsonResponse(200, { ...result, status: snapshot() })
              }
              if (action === 'install') {
                const { ok, text } = startInstall(body.method)
                const code = ok ? 202 : installing || engine.phase === 'starting' ? 409 : 400
                return jsonResponse(code, { ok, started: ok, status: snapshot(), text })
              }
              return jsonResponse(400, { ok: false, text: '未知 action（可用：rescan / install）。' })
            } catch (error) {
              return jsonResponse(500, { ok: false, text: messageOf(error) })
            }
          },
        })
        return dispose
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
