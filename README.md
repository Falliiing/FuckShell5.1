# FuckShell5.1

让 DSH 的 AI **默认使用 Windows PowerShell 7（`pwsh.exe`）**，而不是 Windows PowerShell 5.1。

- 包名：`dsh-fuckshell51`（插件显示名 **FuckShell5.1**）
- 适配 DSH 运行时 `0.3.0-rc.1` 和 `0.3.0-rc.4`。在 rc.4 上使用实际的本地与沙箱执行器做了离线契约验证。
- 实现方式：核心逻辑使用 **C++（Node-API 原生模块）** 重构，JS 只保留 DSH 插件协议与 React 设置页胶水
- 随包原生模块只支持 Windows x64；其他平台不加载原生模块、不修改执行器。

| | 5.1（原版，保留不动） | 7（本插件让 AI 使用） |
|---|---|---|
| 显示名 | Windows PowerShell | **Windows PowerShell 7** |
| 可执行文件 | `powershell.exe` | `pwsh.exe` |
| 常见路径 | `C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe` | `C:\Program Files\PowerShell\7\pwsh.exe`（MSI / winget）<br>`%LOCALAPPDATA%\Microsoft\WindowsApps\pwsh.exe`（Store）<br>`%LOCALAPPDATA%\FuckShell5.1\Windows PowerShell 7\pwsh.exe`（本插件下载的 ZIP 便携版） |

## 它到底做了什么

1. **探测**：依次检查手动路径、插件便携版、Store、DSH 当前默认、MSI、进程 PATH、注册表 PATH 和 Preview，去重后实际运行版本命令。只有进程正常退出且主版本 ≥ 7 才列为候选。
2. **验证**：默认通过 DSH 的 PowerShell 执行器单独试跑候选，核对版本和可用的实际进程路径。试跑期间其他命令仍使用原路径。
3. **切换**：验证通过后才切换；全部失败时保留 DSH 默认并说明原因。卸载时恢复原路径。关闭 `verify` 会跳过执行器试跑，但仍检查候选版本。
4. **安装服务**：提供 winget、官方 MSI 和官方 ZIP，不删除 Windows PowerShell 5.1。安装后立即重新探测。安装成功与执行器切换成功是两个独立结果。
5. **旧系统提示**：Windows 版本低于 10 1607（Build 14393）/ Server 2016 时，PowerShell 7 装不上，插件会明确提示并保持 5.1。

> 范围：当前宿主的 `pwsh-local` 或 `pwsh-sandbox` 执行器。验证采用宿主默认策略，不代表所有会话的沙箱策略、持久终端或远程主机。插件不改变沙箱权限。

## 安装插件

**方式一：图形界面**

1. 把 `FuckShell5.1.zip` 解压到任意目录。
2. 完全退出 DSH。
3. 打开 DSH → 插件 → 添加插件 → 选择解压后**包含 `package.json` 的那一层目录**（`FuckShell5.1`）。
4. 重新打开 DSH。

**方式二：命令行**（需先完全退出 DSH）

```powershell
dsh plugin --profile desktop add "link:C:\Users\Falling\Desktop\FuckShell5.1"
```

**方式三：手动挂载**（`link:` 报 `EBADF`、没有创建符号链接权限时用）

在 `%USERPROFILE%\.dsh\profiles\desktop\node_modules\dsh-fuckshell51` 建一个指向插件目录的**目录联接**（junction），再在 profile 的 `package.json` 的 `dependencies` 与 `dsh.profile.bundles` 里加上 `dsh-fuckshell51`，重启 DSH。

## 使用

在设置页同时显示摘要和详情时，两处共享一次状态读取。只有启动或安装期间会定时更新，窗口隐藏或页面关闭后暂停，重新显示时立即读取。多个入口同时要求重新探测时共享一轮验证，最后一个调用者取消时才停止探测。安装请求保持独立，启动与安装后的复查独立执行。


| 入口 | 作用 |
|---|---|
| 插件设置页 | 状态面板：AI 当前使用的 Shell、路径、来源、候选列表；按钮「重新探测」「安装 PowerShell 7」 |
| 斜杠命令 `/fuckshell` | `/fuckshell` 查看状态；`/fuckshell rescan` 重新探测；`/fuckshell install winget\|msi\|zip` 安装 |
| AI 工具 `fuckshell` | `action=status` / `rescan` / `install`（`method=winget\|msi\|zip`）。安装须经 DSH 审批，未获批准不执行。 |
| `GET /api/fuckshell` | 状态快照（JSON） |
| `POST /api/fuckshell` | `{"action":"rescan"}` 或 `{"action":"install","method":"zip"}` |

AI 的系统提示里也会注入当前 Shell 的说明（版本、路径、该用 PowerShell 7 语法还是 5.1 语法）。

未指定安装方式时默认为 `zip`；无效方式返回 `400`，禁用时的写请求返回 `403`，任务冲突返回 `409`。只有受理安装时返回 `202`，用 GET 查询最终状态。手动重新探测不会触发安装。

### 三种安装方式

| 方式 | 来源 | 权限 | 装到哪里 |
|---|---|---|---|
| `winget` | `winget install Microsoft.PowerShell`（微软官方源） | 普通用户即可（msix） | Store 应用目录，`pwsh` 别名 |
| `msi` | 官方 GitHub 发布页的 `PowerShell-<版本>-win-x64.msi`，带 SHA-256 校验 | 需要管理员 | `C:\Program Files\PowerShell\7\pwsh.exe` |
| `zip` | 官方 GitHub 发布页的 `PowerShell-<版本>-win-x64.zip`，带 SHA-256 校验 | 无需管理员 | `%LOCALAPPDATA%\FuckShell5.1\Windows PowerShell 7\pwsh.exe` |

- 只接受 `https://github.com/PowerShell/PowerShell/releases/download/` 与 `aka.ms` 官方地址。
- MSI 和 ZIP 必须通过同一版本的官方 SHA-256 校验；无法读取、找不到对应记录或哈希不一致都会停止安装。ZIP 更新在替换失败时尝试恢复旧目录。
- 版本从 GitHub 官方 API 获取，失败时回退到 `https://aka.ms/powershell-release` 跳转解析。
- 最新版本没有 MSI 时（目前 7.7.1 就是这样），MSI 方式会回退到最近一个带 MSI 的正式版。
- winget 源索引过期（`No package found`）时会自动 `winget source update` 后重试一次。

## 配置

以下是 `cordis.patch.yml` 里 `dsh-fuckshell51` 条目的 `config`。插件面板用于查看状态、探测和安装，不提供配置编辑表单。

| 配置项 | 默认 | 说明 |
|---|---|---|
| `enabled` | `true` | 总开关。关闭后不做任何修改，AI 使用 DSH 默认 Shell |
| `pwshPath` | `""` | 手动指定 `pwsh.exe` 完整路径；留空自动探测 |
| `autoInstall` | `"off"` | 仅在执行器挂载探测未找到可用版本时自动安装一次：`off`（只提示）/ `winget` / `msi` / `zip` |
| `verify` | `true` | 通过 DSH 执行器做端到端确认 |
| `systemPrompt` | `true` | 向 AI 注入当前 Shell 说明 |
| `tool` | `true` | 注册 AI 工具 `fuckshell` |
| `command` | `true` | 注册斜杠命令 `/fuckshell` |
| `route` | `true` | 注册设置页用的 HTTP 路由 `/api/fuckshell` |

## 目录结构

```
FuckShell5.1/
├─ package.json        插件清单（dsh.bundle / dsh.client / exports）
├─ cordis.patch.yml    宿主条目 dsh-fuckshell51 及其配置
├─ index.js            宿主端胶水：执行器补丁、DSH 注册（工具 / 命令 / 路由 / 系统提示）
├─ pwsh7.js            JS 薄封装：加载 C++ 原生模块并还原原有导出形状
├─ client.js           设置页状态与操作界面（React，无 JSX）
├─ icon.svg            插件图标
├─ locale/en.json      英文标题与描述
├─ locale/zh.json      中文标题与描述
├─ native/
│  ├─ fuckshell51-core.win32-x64-gnu.node   已编译的 Node-API 原生模块（随插件分发）
│  ├─ build.ps1        MinGW-w64 构建脚本：pwsh -File native\build.ps1
│  ├─ include/         Node-API 类型头 + 动态 N-API 符号表
│  └─ src/             C++ 核心源码
│     ├─ addon.cpp     Node-API 绑定（异步任务、线程安全回调、AbortSignal）
│     ├─ engine.cpp    状态机、快照、状态/提示文案、安装流程编排
│     ├─ pwsh7.cpp     探测、候选查找、版本解析、winget/MSI/ZIP 安装
│     ├─ process.cpp   子进程执行（管道、超时、取消、输出解码）
│     ├─ http.cpp      WinHTTP 请求与流式下载
│     ├─ sha256.cpp    SHA-256 文件校验
│     ├─ json.cpp      最小 JSON 解析器（GitHub API）
│     ├─ util.cpp      UTF-8/UTF-16、路径、环境变量、JSON 转义等
│     └─ napi_dyn.cpp  运行时从宿主进程解析 N-API 符号
└─ README.md
```

### C++ 原生核心说明

- 原生模块 `.node` 已随插件提供，**安装插件无需编译环境**；它只依赖系统自带 DLL（WinHTTP / OLE / CRT），不依赖 `node.lib`，Node-API 符号在运行时从宿主进程解析。
- 修改 C++ 源码后，用 MinGW-w64 g++ 重新构建：

  ```powershell
  pwsh -File native\build.ps1
  # 或指定编译器
  pwsh -File native\build.ps1 -Cxx "C:\msys64\mingw64\bin\g++.exe"
  ```

## 卸载

DSH → 插件 → 移除 FuckShell5.1，或

```powershell
dsh plugin --profile desktop remove dsh-fuckshell51
```

卸载插件**不会**删除已安装的 PowerShell 7；Windows PowerShell 5.1 始终保留。

## 常见问题

- **装了 PowerShell 7，AI 还在用 5.1？** 确认插件已启用，在状态页点击「重新探测」，检查 `active`、可执行文件及端到端确认结果。可在目标会话中运行 `$PSVersionTable.PSVersion.ToString()` 核对。
- **状态显示 failed（没有候选能通过执行器验证）**：通常是沙箱/权限导致某个 `pwsh.exe` 无法在 DSH 执行器里启动。换个安装方式（winget 或 MSI）后点「重新探测」。
- **MSI 安装失败**：需要管理员权限；或者改用 `zip`（无需管理员）。
- **winget 提示找不到包**：插件会自动更新源索引重试一次；仍失败请改用 `msi` 或 `zip`。
- **系统太旧**：插件会提示 PowerShell 7 不支持当前系统，并保持 5.1。
