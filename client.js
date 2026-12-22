/**
 * FuckShell5.1 — DSH 客户端（设置 → 插件 → FuckShell5.1 的配置页）。
 *
 * 通过宿主端注册的 HTTP 路由 `/api/fuckshell` 读取状态、重新探测、发起安装。
 * 外部插件只能使用 React 本身，所以这里用 React.createElement + 内联样式，不依赖任何 DSH UI 包。
 */

window.__ModuleLoader__.load({
  id: 'dsh-fuckshell51',
  factory(require) {
    const React = require('react')
    const h = React.createElement

    /** 插件页按「包名#行 id」派发到这一行；行 id 见 cordis.patch.yml。 */
    const ROW_KEY = 'dsh-fuckshell51#dsh-fuckshell51'
    const API = '/api/fuckshell'

    const SHELL_51 = 'Windows PowerShell'
    const SHELL_7 = 'PowerShell 7'

    const styles = {
      root: { display: 'flex', flexDirection: 'column', gap: 12, fontSize: 13, lineHeight: 1.6 },
      summary: { fontSize: 12, opacity: 0.85 },
      head: { display: 'flex', alignItems: 'flex-start', gap: 8 },
      dot: { width: 10, height: 10, borderRadius: 5, marginTop: 5, flex: '0 0 auto' },
      title: { fontSize: 14, fontWeight: 600 },
      note: { opacity: 0.8 },
      error: { color: '#c62828', whiteSpace: 'pre-wrap', wordBreak: 'break-word' },
      table: { display: 'grid', gridTemplateColumns: 'max-content 1fr', gap: '4px 12px', alignItems: 'baseline' },
      key: { opacity: 0.7 },
      value: { wordBreak: 'break-all' },
      row: { display: 'flex', flexWrap: 'wrap', gap: 8, alignItems: 'center' },
      button: {
        font: 'inherit', fontSize: 12, padding: '5px 12px', borderRadius: 8, cursor: 'pointer',
        border: '1px solid rgba(128,128,128,0.45)', background: 'transparent', color: 'inherit',
      },
      primary: {
        font: 'inherit', fontSize: 12, padding: '5px 12px', borderRadius: 8, cursor: 'pointer',
        border: '1px solid #2f6feb', background: '#2f6feb', color: '#fff',
      },
      disabled: { opacity: 0.5, cursor: 'not-allowed' },
      section: { fontSize: 12, fontWeight: 600, opacity: 0.75, marginTop: 4 },
      list: { display: 'flex', flexDirection: 'column', gap: 4 },
      item: { display: 'flex', gap: 8, alignItems: 'baseline', wordBreak: 'break-all' },
      tag: { fontSize: 11, padding: '0 6px', borderRadius: 6, border: '1px solid rgba(128,128,128,0.45)', flex: '0 0 auto' },
      log: {
        margin: 0, padding: 8, borderRadius: 8, maxHeight: 220, overflow: 'auto',
        background: 'rgba(128,128,128,0.12)', fontSize: 11, lineHeight: 1.5,
        whiteSpace: 'pre-wrap', wordBreak: 'break-all',
      },
    }

    const PHASE_COLOR = {
      active: '#2e7d32',
      installing: '#2f6feb',
      starting: '#9e9e9e',
      missing: '#ef6c00',
      unsupported: '#ef6c00',
      failed: '#c62828',
      disabled: '#9e9e9e',
    }

    const SOURCE_LABEL = {
      configured: '插件配置 pwshPath',
      current: 'DSH 当前解析到的 pwsh',
      msi: '官方 MSI 安装',
      portable: '插件下载的官方 ZIP 便携版',
      preview: 'PowerShell 7 Preview',
      store: 'Microsoft Store 安装',
      path: 'PATH 中的 pwsh.exe',
    }

    const METHOD_LABEL = {
      winget: 'winget 安装',
      msi: '官网 MSI 安装（需管理员）',
      zip: '官网 ZIP 便携版（免管理员）',
    }

    function summaryText(status) {
      if (status === null || status === undefined) return '正在读取 Shell 状态…'
      switch (status.phase) {
        case 'active':
          return `AI 默认使用 ${SHELL_7}（pwsh ${String(status.shell?.version ?? '')}）`
        case 'installing':
          return status.install?.running ? `正在安装 ${SHELL_7}` : '正在确认安装后的 Shell…'
        case 'missing':
          return `未找到可用的 ${SHELL_7}，保留 DSH 默认 Shell`
        case 'unsupported':
          return `当前系统不支持 ${SHELL_7}`
        case 'failed':
          return '未能把 AI 的 Shell 切换到 PowerShell 7'
        case 'disabled':
          return '插件已在配置中禁用'
        default:
          return '正在探测 PowerShell 7…'
      }
    }

    // 摘要和详情共享一次读取、一个定时器和同一份状态。写操作不由视图卸载取消。
    const idle = { status: null, readError: '', actionError: '', busy: '' }
    const listeners = new Set()
    const requestOptions = { mode: 'same-origin', redirect: 'error', cache: 'no-store', credentials: 'same-origin' }
    let state = idle
    let timer
    let reading
    const snapshot = () => state
    function publish(patch) {
      state = { ...state, ...patch }
      for (const notify of listeners) notify()
    }
    function stopReading() {
      clearTimeout(timer)
      const active = reading
      reading = undefined
      active?.abort()
    }
    function schedule() {
      clearTimeout(timer)
      const s = state.status
      if (!listeners.size || document.hidden || state.busy || reading) return
      if (s?.phase === 'starting' || s?.phase === 'installing' || s?.install?.running) {
        timer = setTimeout(reload, 1500)
      }
    }
    async function reload() {
      if (!listeners.size || document.hidden || reading || state.busy) return
      clearTimeout(timer)
      const current = reading = new AbortController()
      const timeout = setTimeout(() => current.abort(), 15000)
      try {
        const response = await fetch(API, { ...requestOptions, method: 'GET', signal: current.signal })
        if (!response.ok) throw new Error('HTTP ' + response.status)
        const status = await response.json()
        if (reading === current) publish({ status, readError: '' })
      } catch (failure) {
        if (reading === current) publish({ readError: '无法读取插件状态：' + (failure.message ?? String(failure)) })
      } finally {
        clearTimeout(timeout)
        if (reading === current) {
          reading = undefined
          schedule()
        }
      }
    }
    async function post(body) {
      if (state.busy || !listeners.size) return
      stopReading()
      publish({ busy: body.method ?? body.action, actionError: '' })
      let update = {}
      try {
        const response = await fetch(API, {
          ...requestOptions, method: 'POST',
          headers: { 'content-type': 'application/json' }, body: JSON.stringify(body),
        })
        const data = await response.json()
        if (data.status) update = { status: data.status, readError: '' }
        if (!response.ok || data.ok !== true) update.actionError = data.text || '请求失败：HTTP ' + response.status
      } catch (failure) {
        update.actionError = '请求失败：' + (failure.message ?? String(failure))
      } finally {
        if (listeners.size) {
          publish({ ...update, busy: '' })
          if (!update.status && !state.status) void reload()
          else schedule()
        } else state = idle
      }
    }
    function visibilityChanged() {
      if (document.hidden) stopReading()
      else void reload()
    }
    function subscribe(notify) {
      listeners.add(notify)
      if (listeners.size === 1) {
        document.addEventListener('visibilitychange', visibilityChanged)
        void reload()
      }
      return () => {
        listeners.delete(notify)
        if (!listeners.size) {
          document.removeEventListener('visibilitychange', visibilityChanged)
          stopReading()
          if (!state.busy) state = idle
        }
      }
    }
    function useStatus() {
      const { status, readError, actionError, busy } = React.useSyncExternalStore(subscribe, snapshot)
      return { status, error: readError || actionError, busy, reload, post }
    }

    function Summary({ status, error }) {
      return h('span', { style: styles.summary }, error || summaryText(status))
    }

    function Field({ label, children }) {
      return h(React.Fragment, null,
        h('span', { style: styles.key }, label),
        h('span', { style: styles.value }, children))
    }

    function Page({ status, error, busy, reload, post }) {
      if (status === null || status === undefined) {
        return h('div', { style: styles.root },
          error ? h('div', { role: 'alert', style: styles.error }, error) : h('div', { style: styles.note }, '正在读取 Shell 状态…'),
          !error ? null : h('div', { style: styles.row },
            h('button', { type: 'button', style: styles.button, onClick: () => { void reload() } }, '重试')))
      }

      const active = status.phase === 'active'
      const installing = status.install?.running === true
      const blocked = Boolean(busy) || installing || ['starting', 'installing', 'disabled', 'unsupported'].includes(status.phase)
      const canInstall = status.phase === 'missing' || (status.phase === 'failed' && status.candidates?.some(row => row.e2e === false))
      const methods = Array.isArray(status.methods) ? status.methods : ['winget', 'msi', 'zip']
      const candidates = Array.isArray(status.candidates) ? status.candidates : []
      const log = status.install !== undefined && Array.isArray(status.install.log) ? status.install.log : []
      const shellName = status.shell?.version ? `${status.shell.name}（${status.shell.version}）` : 'DSH 默认 Shell（版本待确认）'
      const shellPath = status.shell?.path ?? status.dshDefault?.executable
      const actions = [status.config?.command && '斜杠命令 /fuckshell', status.config?.tool && 'AI 工具 fuckshell'].filter(Boolean)

      return h('div', { style: styles.root },
        h('div', { style: styles.head },
          h('span', { style: { ...styles.dot, background: PHASE_COLOR[status.phase] ?? '#9e9e9e' } }),
          h('div', null,
            h('div', { role: 'status', style: styles.title }, summaryText(status)),
            h('div', { style: styles.note }, status.message ?? ''))),

        h('div', { style: styles.table },
          h(Field, { label: 'AI 当前使用' }, shellName),
          h(Field, { label: '可执行文件' }, shellPath ?? '（未知）'),
          active ? h(Field, { label: '来源' }, status.shell?.source ?? '（未知）') : null,
          active
            ? h(Field, { label: '端到端确认' }, status.shell?.verified === true ? '已通过 DSH 执行器实际运行验证' : '已按配置跳过执行器验证')
            : null,
          status.dshDefault?.executable !== undefined
            ? h(Field, { label: 'DSH 默认（未加载本插件时）' },
              `${status.dshDefault.name ?? ''} ${status.dshDefault.version ?? ''} → ${status.dshDefault.executable}`.trim())
            : null,
          h(Field, { label: '系统版本' }, `${String(status.os?.release ?? '')}（${String(status.os?.arch ?? '')}）`),
          h(Field, { label: '便携版目录' }, status.portableDir ?? '')),

        error === '' ? null : h('div', { role: 'alert', style: styles.error }, error),

        h('div', { style: styles.row },
          h('button', {
            type: 'button',
            style: blocked ? { ...styles.button, ...styles.disabled } : styles.button,
            disabled: blocked,
            onClick: () => { void post({ action: 'rescan' }) },
          }, busy === 'rescan' || status.phase === 'starting' ? '探测中…' : '重新探测'),
          canInstall
            ? methods.map((method) => h('button', {
              key: method,
              type: 'button',
              style: blocked ? { ...styles.primary, ...styles.disabled } : styles.primary,
              disabled: blocked,
              onClick: () => { void post({ action: 'install', method }) },
            }, busy === method ? '正在启动安装…' : METHOD_LABEL[method] ?? method))
            : null),

        status.phase === 'missing'
          ? h('div', { style: styles.note },
            `安装保留 ${SHELL_51} 5.1。完成后自动重新探测，切换结果以页面状态为准。`)
          : null,
        status.phase === 'unsupported'
          ? h('div', { style: styles.note }, status.os?.reason ?? '当前系统不支持 PowerShell 7。')
          : null,
        active
          ? h('div', { style: styles.note }, `AI 的命令已固定在 ${SHELL_7}；${SHELL_51} 5.1 保持原样未做任何改动。`)
          : null,

        log.length > 0
          ? h(React.Fragment, null,
            h('div', { style: styles.section },
              `安装日志（${String(status.install?.method ?? '')}${installing ? '，进行中' : status.install?.ok === true ? '，成功' : status.install?.ok === false ? '，失败' : ''}）`),
            h('pre', { style: styles.log }, log.join('\n')))
          : null,

        h('div', { style: styles.section }, '探测到的 pwsh.exe'),
        candidates.length === 0
          ? h('div', { style: styles.note }, status.phase === 'missing' ? '未找到 pwsh.exe。' : '暂无探测结果。')
          : h('div', { style: styles.list }, candidates.map((candidate, index) => h('div', { key: `${String(candidate.path)}#${index}`, style: styles.item },
            h('span', { style: styles.tag }, SOURCE_LABEL[candidate.source] ?? String(candidate.source)),
            h('span', null,
              `${String(candidate.path)}`,
              candidate.ok === true ? ` · pwsh ${String(candidate.version ?? '')}` : ` · 不可用${candidate.error === undefined ? '' : `（${String(candidate.error)}）`}`,
              candidate.e2e === true ? ' · 已通过执行器验证' : candidate.e2e === false ? ` · 执行器验证失败（${String(candidate.e2eError ?? '')}）` : '')))),

        actions.length && status.config?.enabled ? h('div', { style: styles.note },
          `也可通过${actions.join('或')}查看状态、重新探测和安装。`) : null)
    }

    function ConfigEntry(props) {
      const view = props !== null && typeof props === 'object' && props.view === 'summary' ? 'summary' : 'page'
      const { status, error, busy, reload, post } = useStatus()
      if (view === 'summary') return h(Summary, { status, error })
      return h(Page, { status, error, busy, reload, post })
    }

    const exports = {}
    exports.name = 'dsh-fuckshell51'
    exports.inject = ['slots']
    exports.apply = function apply(ctx) {
      ctx.slots.inject('plugins.row.config', () => ctx.slots.register({
        name: 'plugins.row.config',
        key: ROW_KEY,
      }, ConfigEntry))
    }
    return exports
  },
})
