# DeskCode 2.0 桌面客户端（DeskCode Desktop）规划

> 状态：**阶段 A、B、C 已完成**（serve 协议 v2，接口见 [serve-protocol.md](serve-protocol.md)；桌面端见 [desktop/README.md](../desktop/README.md)）。第 8 节按推荐选项确认。
> 版本：1.19 的未提交改动、serve 协议 v2 和 DeskCode Desktop 一起发布为 **2.0.0**（版本号已改）。

## 0. 结论

- **只有一个内核**：所有 Agent 逻辑仍在 C++ 的 `desk serve` 里，GUI 不重写任何 Agent 循环。
- **进程分工**：
  - Electron 主进程拉起 serve、持有令牌，并负责所有 HTTP 和 SSE 请求。
  - 界面进程（React）只能通过 preload 暴露的 IPC 拿数据，接触不到令牌，也不能直接联网。
- **事件格式沿用 ACP**：`desk acp` 已有一套结构化映射，VS Code 扩展和 Python SDK 都在用。它包含：
  - 工具的种类、标题和文件位置；
  - 编辑前后的全文；
  - 计划条目；
  - 带「本会话总是允许」的审批选项。

  把这套映射从 `acp.cpp` 抽成共用模块，serve 的 SSE 直接推送同样的数据结构，不另起 `thinking_chunk`、`tool_end` 这类新名字。旧事件保留，网页控制台、`desk attach` 和 SDK 不受影响。
- **会话落盘**：serve 的会话接入 `history/`。关掉 GUI 再打开可以继续同一段对话，在终端 TUI 里也能接着用。

## 1. 调研发现

| 项 | 现状 | 对规划的影响 |
|---|---|---|
| serve 会话 | 只存在内存里，最多 16 个，ID 为 `sess-N`；没有 `conversation_id`，守护进程一退出就丢失 | 新建会话时分配历史 ID 并写入 meta；支持从历史恢复 |
| 工具事件 | `tool_start` 的参数被截成 240 字的字符串；`tool_end` 只报告成功与否 | 改用 ACP 的 `tool_call` / `tool_call_update`，带 diff、退出码和耗时 |
| 审批 | 只有允许和拒绝 | 增加「本会话总是允许」和拒绝理由，理由随拒绝结果交给模型 |
| 思考流 | 流式解析只转发正文：Anthropic 的 `thinking_delta` 和 OpenAI 兼容接口的 `reasoning_content` 都没有转发 | `api.cpp` 新增思考流回调 |
| 子代理 | 没有进度回调，只在结束时合并用量 | `agents.cpp` 增加开始、状态和结束回调 |
| 上下文占比 | `task_context` 只写入 TUI 的任务管道，在 serve 里不起作用 | 放进会话元数据事件 |
| 附件 | `/prompt` 只接受文本 | 增加图片附件和 `@文件` 引用 |
| 回退与压缩 | `undo_turns` + `history_rewind` 和 `compact_conversation` 都已实现，只是 serve 没有暴露 | 直接复用 |
| 文件补全 | `workspace_complete_files` 已遵守 `.gitignore` 和敏感文件名单 | 直接复用给 `@` 菜单 |
| 令牌 | 用 `--token` 或 `DESK_SERVE_TOKEN` 启动时，监听地址连同 `?token=` 会打印到 stderr | 令牌来自环境变量时不再打印 |
| 本机环境 | Node 26.13、npm 12.2；没有系统 Electron；Wayland + Fcitx5（`GTK_IM_MODULE=fcitx`） | 阶段 B 需要 `npm install` 下载 Electron；第一步先做输入法冒烟测试 |

## 2. 架构

```
┌───────────── DeskCode Desktop (Electron) ─────────────┐
│ 界面进程：React 19 + TS + Tailwind（sandbox，无 Node）    │
│        ▲ IPC（contextBridge，类型化的最小 API）          │
│ 主进程：拉起或连接 serve · HTTP + SSE 客户端 · node-pty  │
└─────────────────────────┬─────────────────────────────┘
                          │ 127.0.0.1，Bearer 令牌
                 ┌────────▼────────┐
                 │   desk serve    │  C++ 内核：多会话、沙箱、MCP、LSP、子代理
                 └────────▲────────┘
     desk attach · 内置网页控制台 · Python SDK（同一会话多端共享）
```

- **拉起 serve**：
  - 主进程按以下顺序查找可执行文件：`DESK_BIN` → 仓库的 `build/desk`（仅开发模式）→ `~/.local/bin/desk` → `PATH`。
  - 然后运行 `desk serve --port 0 --port-file <临时文件>`。
  - 令牌是 256 位随机数，通过环境变量 `DESK_SERVE_TOKEN` 传入，不放在命令行上：本机其他用户能读到 `/proc/<pid>/cmdline`，但读不到 `environ`。
- **连接已有实例**：填写地址，令牌可选。本机无令牌的 serve 按之前的决定保持默认；GUI 只给自己拉起的实例加令牌。
- **请求都从主进程发出**：界面进程拿不到令牌，请求也不带 `Origin` 头，不会被 serve 的来源检查拦下。
- **界面进程加固**：开启 `contextIsolation` 和 `sandbox`，关闭 `nodeIntegration`，使用严格的 CSP，不加载任何远程内容；外部链接只允许 http/https，并交给系统浏览器打开。
- **生命周期**：GUI 退出时停掉自己拉起的 serve。会话已经落盘，下次打开可以恢复。
- **Wayland / HiDPI / Fcitx5**：默认启动参数为 `--ozone-platform-hint=auto --enable-wayland-ime --wayland-text-input-version=3`。如果输入法候选框位置不对，可以在设置里切换到 XWayland（`--ozone-platform=x11`）。

## 3. serve 协议 v2（向后兼容）

### 3.1 原则

1. v1 的端点和事件字段都不改，只增加字段。`/api/health` 增加 `protocol: 2` 和 `capabilities`。
2. **单写者**：会话 `App` 的一切修改都由该会话的工作线程完成。HTTP 线程只读取发布出来的副本，或者往队列里放命令（提示、压缩、回退、切换模型）。这与 1.19 修复数据竞争后的模式一致。
3. **任何响应都不含密钥**：
   - 不返回 `api_key`；
   - MCP 不返回 env、headers 和命令参数；
   - `base_url` 去掉其中的用户名和密码。
4. 回退、压缩和切换模型只在会话空闲时允许，任务执行中返回 `409`。

### 3.2 HTTP 端点

| 端点 | 作用 | 实现要点 |
|---|---|---|
| `POST /api/sessions` | 新增字段：`workspace`（`cwd` 的别名）、`profile`、`mode`、`no_net`、`resume`（历史 ID）、`worktree`（可选分支名）、`title` | 新建时分配历史 ID 并调用 `history_save`；`resume` 用 `history_context` 载入；`worktree` 复用 `delegate_task` 的 worktree 逻辑 |
| `GET /api/sessions` | 每项增加 `conversation_id`、`title`、`workspace`、`branch`、`profile`、`model`、`context_percent`、`updated` | 读取发布副本；分支名在启动时读一次，之后按需刷新 |
| `PATCH /api/sessions/:id` | 重命名 | `history_save` |
| `DELETE /api/sessions/:id` | 关闭活动会话；带 `?forget=1` 时同时删除历史 | 先取消执行中的任务，再停止工作线程 |
| `GET /api/workspaces` | 列出历史和活动会话涉及的工作区 | 扫描历史 meta |
| `GET /api/history?workspace=` | 某个工作区的历史对话 | `history_list` |
| `POST /api/sessions/:id/prompt` | 增加 `attachments`：`image` 附件为 base64 加 MIME，`file` 附件为工作区路径 | 与 TUI 粘贴图片使用同一种消息格式 |
| `POST /api/sessions/:id/approve` | 增加 `option`（`allow` / `allow_always` / `reject`）和 `feedback`；旧的 `allow` 布尔值照常接受 | `allow_always`：命令记入会话规则，文件编辑切换到 edit 模式（与 ACP 相同）；`feedback` 附在拒绝结果里 |
| `POST /api/sessions/:id/rewind` | `{turn_id, files}` | `undo_turns` + `history_rewind`，返回被移除的需求原文，供重新编辑 |
| `POST /api/sessions/:id/compact` | 压缩上下文 | 入队，调用 `compact_conversation` |
| `POST /api/sessions/:id/model` | 为本会话切换模型 | 入队，从对应 profile 载入配置 |
| `GET /api/sessions/:id/files?q=` | `@` 文件补全 | `workspace_complete_files` |
| `GET /api/sessions/:id/changes` | 本会话改动过的文件及 `+/-` 行数；带 `?path=` 时返回该文件的统一 diff | 读取 undo 日志里的修改前备份，不依赖 git |
| `GET /api/sessions/:id/git` | 工作区未提交的改动 | 安全的 git 调用，见 3.5 |
| `GET /api/config/providers` | 模型配置列表：名称、协议、模型、主机、上下文窗口、是否为当前配置 | 不含密钥 |
| `GET /api/mcp/status` | MCP 服务名、传输方式、状态和工具名 | 不含命令、参数、env 和 headers |
| `GET /api/commands` | 技能（标出与内置指令同名的）、自定义指令、GUI 可用的内置指令 | `list_skills`、`list_custom_commands` |

### 3.3 SSE 事件

旧事件全部保留：`chunk`、`assistant_text`、`tool_start`、`tool_end`、`permission_request`、`permission_resolved`、`turn_done`、`user_message` 和 `snapshot`。新增或扩展的事件如下：

| 事件 | 内容 |
|---|---|
| `update`（新增） | 原样使用 ACP 的 `SessionUpdate` 结构，包括 `agent_message_chunk`、`agent_thought_chunk`（新增）、`tool_call`、`tool_call_update`、`plan` 和 `current_mode_update`。`tool_call_update` 的 `content` 中是 `diff{path, oldText, newText}` 或命令输出的末尾；DeskCode 特有的 `exit_code`、`duration_ms`、`truncated` 放在 `_meta` 里 |
| `permission_request`（扩展） | 在原字段上增加 `options[]`、`tool_call_id`、`kind`、`preview`（命令或 diff）和 `risk`（read / edit / execute / network / desktop） |
| `subagent`（新增） | `agent_id`、角色、状态、摘要和用量 |
| `session_meta`（新增） | 标题、模型、用量、上下文占比和分支的变化 |
| `user_message`（扩展） | 增加 `turn_id`，界面靠它显示 Rewind 按钮 |

每个事件都带 SSE `id:`，每个会话保留最近约 2000 条。断线重连时按 `Last-Event-ID` 补发；补不上就重新发送 `snapshot`。

### 3.4 C++ 改动清单

- **新文件 `src/session_events.cpp/.hpp`**：从 `acp.cpp` 抽出以下映射，供 `desk acp` 和 `desk serve` 共用：
  - 工具种类、标题和文件位置；
  - 编辑前后快照；
  - 计划条目；
  - 审批选项。

  ACP 的行为不变，由现有测试守住。
- **`serve.cpp`**：
  - 3.2 中的新端点；
  - 工作线程命令队列；
  - 事件编号与断线补发；
  - 会话接入历史，以及对话占用锁。
- **`api.cpp`**：转发 Anthropic 的 `thinking_delta` 和 OpenAI 兼容接口的 `reasoning_content`，新增回调 `reasoning_observer`。
- **`agents.cpp`**：子代理的开始、状态和结束回调。
- **`common.cpp`**：`denied_result` 带上用户给的拒绝理由。
- **其他**：
  - `desk.hpp`；
  - `i18n.cpp`：所有新文案走 `tr()` 并补上英文；
  - `tests/test.cpp`：沿用现有方式，fork 出 `desk serve --port 0` 并配合假模型；
  - `sdk/python`：serve 客户端补上 v2 字段；
  - 文档。

### 3.5 安全要点

- **git 面板**：
  - 用 `git --no-optional-locks -c core.fsmonitor=false -c core.hooksPath=/dev/null diff --no-ext-diff --no-textconv` 读取改动。`--no-optional-locks` 不写索引，因此不会触发 `post-index-change` 钩子。
  - 如果 `git_config_runs_programs()` 为真（例如仓库配置了 filter），面板只显示原因，不执行 git。
- **对话占用锁**：同一段历史对话不能同时在 serve 和 TUI 里继续，否则两边会各写一份记录。对话被占用时，TUI 提示「该对话正在桌面端使用」。
- **工作区信任**：新工作区沿用 CLI 的规则，项目钩子仍需批准。
- **令牌**：来自环境变量的令牌不打印；GUI 也不把 serve 的 stderr 原样写进日志文件。

## 4. `desktop/` 目录结构

目录放在仓库根下：它是独立应用，不是编辑器插件。

```
desktop/
├─ package.json              # deskcode-desktop 2.0.0；脚本：dev、build、typecheck、test、e2e、package
├─ electron.vite.config.ts   # electron-vite：main / preload / renderer 三个入口
├─ tsconfig.json  tsconfig.node.json  tsconfig.web.json
├─ src/
│  ├─ shared/                # 协议类型（serve v2 + ACP 子集）、IPC 契约，主进程和界面共用
│  ├─ main/
│  │  ├─ index.ts            # 窗口、菜单、Wayland 参数、单实例
│  │  ├─ daemon.ts           # 查找、拉起、监控、停止 serve；端口文件；令牌
│  │  ├─ serve-client.ts     # REST 封装
│  │  ├─ sse.ts              # SSE 客户端，带 Last-Event-ID 重连
│  │  ├─ pty.ts              # node-pty 内置终端
│  │  ├─ ipc.ts              # IPC 注册
│  │  └─ settings.ts         # GUI 自己的设置：工作区列表、主题、语言
│  ├─ preload/index.ts       # contextBridge 暴露的最小 API
│  └─ renderer/
│     ├─ main.tsx  App.tsx
│     ├─ state/              # zustand store；events.ts 是事件归并的纯函数，是单测重点
│     ├─ components/
│     │  ├─ sidebar/         # 工作区与会话树、状态徽标、Ctrl+K 命令面板
│     │  ├─ thread/          # Markdown、工具卡片、探索聚合、思考块、Todo 进度条、Rewind
│     │  ├─ approval/        # 内联审批卡
│     │  ├─ composer/        # 输入框、@ 与 / 菜单、附件、模式胶囊、禁网开关、模型与用量
│     │  └─ drawer/          # Changes / Terminal / Inspector 三个抽屉
│     ├─ i18n/               # zh.ts、en.ts
│     └─ styles/
├─ tests/
│  ├─ unit/                  # vitest：事件归并、聚合规则、diff 统计、快捷键
│  └─ e2e/                   # Playwright 驱动 Electron + desk serve + tools/fake_model.py
├─ resources/                # deskcode-desktop.desktop、图标
└─ scripts/install-local.sh  # 打包到 ~/.local/share/deskcode-desktop，并安装 .desktop 文件
```

GUI 自己的设置存放在 Electron 的 userData 目录（`~/.config/DeskCode Desktop/`），不写入 `~/.config/desk-agent`。

## 5. 界面功能与数据来源

| 功能 | 数据来源 |
|---|---|
| 左栏的工作区与会话树，以及「运行中」「待审批」徽标 | `GET /api/workspaces`、`/api/history`、`/api/sessions` 和 `session_meta` 事件 |
| 工具卡片，如 `Read src/serve.cpp`、`Edited App.tsx (+28 −6)`、`Ran make test (0.9s · exit 0)` | `tool_call` / `tool_call_update`；`+/-` 行数由 diff 计算 |
| 探索聚合，如「已探索 5 个文件、2 次搜索」 | 界面侧规则：连续的 read/search 类调用之间没有 edit 或 execute，就合并成一组 |
| 思考块和 Todo 进度条 | `agent_thought_chunk` 和 `plan` |
| Rewind 按钮 | 用 `user_message.turn_id` 调用 `POST /rewind`，被移除的需求回到输入框 |
| 审批卡：Y 允许、A 总是允许、Esc 拒绝，拒绝时可附理由 | `permission_request.options` → `POST /approve` |
| 输入框的排队与停止 | serve 本来就按队列处理提示；停止走 `POST /cancel` |
| `@` 与 `/` 菜单、图片粘贴 | `/files`、`/api/commands` 和 `attachments` |
| 模式胶囊、禁网开关、模型选择、用量与上下文占比 | `POST /mode`、`/model`、`/api/config/providers` 和 `session_meta` |
| Changes 抽屉 | `/changes`（本会话的改动）和 `/git`（整个工作区） |
| Terminal 抽屉 | 主进程里的 node-pty，工作目录为会话所在的工作区 |
| Inspector 抽屉 | `/api/mcp/status`、`subagent` 事件和上下文占比 |

## 6. 分阶段计划

### 阶段 A：serve 协议 v2（只改 C++）

1. 抽出 `session_events`，让 `acp.cpp` 改用它，ACP 测试保持全部通过。
2. 加入工作线程命令队列，让会话接入历史：新建、恢复、重命名、删除，以及对话占用锁。
3. 实现结构化 SSE：`update` 事件、`permission_request` 的扩展字段、`session_meta`、`turn_id`、事件编号与断线补发。
4. 实现审批选项与拒绝理由、思考流、子代理回调和附件。
5. 实现只读端点：providers、MCP 状态、commands、files、changes 和 git。
6. 为每个新端点补测试，使用隔离的 `XDG_CONFIG_HOME` 和假模型。重点覆盖：
   - 响应中不含任何密钥；
   - 执行中返回 `409` 的场景；
   - 断线补发；
   - 回退后文件与对话一致。

**验收**：以下测试全部通过：
- `make test`、`make sanitize`；
- ThreadSanitizer 全量 0 告警（因为新增了线程间队列）；
- `make test-mcp-http`；
- Python SDK 和 VS Code 扩展测试。

同时，`desk attach` 和网页控制台的行为不变。

**阶段 A 完成情况**：

- 已实现 3.2 和 3.3 的全部端点与事件，另加 `POST /cancel` 的 `clear_queue`、`queue_cleared`、`context_compacted` 和 `session_closed` 事件。
- 与规划的差异：
  - 事件日志每个会话保留 4096 条、最多 16 MB（规划为约 2000 条）。
  - 带理由的拒绝不结束本轮：模型收到理由后继续，同一批里剩下的调用不执行。
  - 新建会话的 `worktree` 参数暂未实现，留到需要时再做。
- 顺带修复：Anthropic 流式响应丢失思考块与签名（见发布说明）。
- 验收：`make test`、`_GLIBCXX_ASSERTIONS`、ASan/UBSan、ThreadSanitizer、`make test-mcp-http`、Python SDK 和 VS Code 扩展测试。

### 阶段 B：Electron 外壳与主界面

1. 初始化工程。这一步需要你同意下载依赖，见第 8 节。
2. 实现主进程：拉起或连接 serve、令牌、SSE 重连和 IPC 契约。
3. 先做输入法冒烟测试：Wayland 下 Fcitx5 候选框的位置，以及 2x 缩放下字体是否清晰。
4. 实现左栏、中间消息流（Markdown、shiki、工具卡片与聚合、思考块）、审批卡和输入框。
5. 写 vitest 单测（以事件归并为主），以及 Playwright 端到端测试：新建会话 → 流式回复 → 工具卡片与 diff → Ask 模式审批 → 切换到 Plan → 停止。

**验收**：`tsc --noEmit` 零报错，构建零报错，单测和端到端测试全部通过，C++ 测试仍然全部通过。

**阶段 B 完成情况**：

- 依赖：Electron 45、electron-vite 6、Vite 8、React 19、Tailwind 4、TypeScript 7、zustand、react-markdown、shiki 4（按需加载语法，用 JavaScript 正则引擎以保持 CSP 严格）、lucide-react、vitest 5、Playwright 1.65。`node_modules` 约 590 MB（其中 Electron 本体解压后约 280 MB），另有下载缓存 `~/.cache/electron`（约 120 MB）。xterm 已装好；`node-pty` 的编译脚本被 npm 12 的 `allowScripts` 默认拦下，留到阶段 C 处理。
- 主进程：拉起或连接 serve（令牌、端口文件、健康检查、协议版本检查、stderr 只留最近 60 行且去掉令牌）、SSE 带 `Last-Event-ID` 重连和空闲超时、事件每 16 ms 分批转发、IPC 单通道按方法白名单分发并校验每个参数、`desk://app` 自定义协议加 CSP、权限请求一律拒绝。
- 界面：工作区与会话树（含终端里用过的工作区和历史对话）、新会话草稿（第一条需求或输入 `@` 时才在 serve 上建会话）、Markdown 与代码高亮、思考块、工具卡片（中文标题、退出码、耗时、增删行数、diff）、探索聚合、子代理卡片、内联审批卡（Y / A / Esc，拒绝可附理由）、计划待批准按钮、任务清单进度条、排队需求、`@` 文件与 `/` 指令菜单、图片粘贴、模式胶囊（Shift+Tab）、禁网开关、模型切换、上下文占比、设置（连接、主题、语言、XWayland）。中英文案与深浅主题已接好，阶段 C 再细化。
- 为桌面端补的 serve 改动：`--no-session`、`DESK_SERVE_WATCH_PARENT`、`tool_call` 的 `_meta.tool`、需求里的 `/名称` 展开（与终端一致），均有 C++ 测试。
- 测试：vitest 38 项；Playwright 端到端 14 项，在私有无头 weston（pixman 渲染）里运行：启动与令牌不进命令行、流式 Markdown、思考块、探索聚合、Ask 模式审批与 diff、带理由拒绝、键盘批准、`@` 与 `/` 菜单、切换模式、任务清单、停止、切换模型、深色主题、重启后从历史恢复。
- 输入法冒烟测试（Wayland 下 Fcitx5 候选框位置、2x 缩放下的字体）已在真实桌面上手动确认正常。

### 阶段 C：审阅抽屉、终端与交付

1. 实现 Changes（统一 diff 和并排 diff）、Terminal（node-pty + xterm）和 Inspector 三个抽屉。
2. 完成 Rewind 流程、Ctrl+K 命令面板、快捷键细节、深浅主题和中英文切换。
3. 编写 `scripts/install-local.sh` 和 `.desktop` 文件；AppImage 交给 CI 构建。
4. 更新 README、`docs/releases/v2.0.0.md` 和 DESKCODE.md。

**验收**：
- 端到端测试跑通完整闭环，包括用 `/rewind` 回滚文件。
- 在你的 KDE Wayland 桌面上实际运行检查。界面截图用 Playwright 只截应用窗口，不截整个桌面。

**阶段 C 完成情况**：

- **三个面板**：
  - 改动：本会话和 Git 工作区两种来源，统一和并排两种 diff，并排时标出行内改动的部分。
  - 终端：每个工作区一个 shell，带输出背压；环境变量去掉 Electron 和桌面端自己的变量。
  - 详情：会话、上下文与用量、子代理、MCP 和 serve 状态。
- **交互**：
  - 回退改成对话框：`/rewind`、会话菜单和需求旁的按钮都能打开，可选是否还原文件。
  - Ctrl+K 命令面板，统一的快捷键表与快捷键列表（Ctrl+/）。删除对话的确认也改成应用内对话框。
  - 隐藏菜单栏的菜单文字随界面语言切换；英文文案补上单复数。
- **交付**：
  - `scripts/install-local.sh`（`make install-desktop`）装到 `~/.local`，带图标和 `.desktop` 文件。
  - 应用 ID 为 `org.milorgs.deskcode-desktop`，与本机其他 `org.milorgs.*` 程序一致，也是 Wayland 的 app_id。
  - CI 新增 `desktop` 任务：类型检查、单测、端到端测试，再用 electron-builder 构建 AppImage 并作为构建产物上传。暂不放进 Release，等这个任务在 CI 上稳定通过后再加。
- **与规划的差异**：
  - node-pty 不用 `@electron/rebuild`：它是 Node-API 模块，`npm run pty` 用本机 Node 头文件编译即可在 Electron 里加载，本机编译不联网。
  - Inspector 在界面上叫「详情」。
  - 打进渲染包的依赖移到 `devDependencies`，安装包和 AppImage 里只带 node-pty。
- **顺带修复**：serve 的 `/git?path=` 在工作区是仓库子目录时找不到文件（路径相对仓库根，却在工作区目录里执行）。现在用 `:(top,literal)` 路径规格，并补了 C++ 测试。
- **测试**：
  - vitest 61 项：新增快捷键、模糊匹配、并排配对、改动与回退、终端管理，其中一项用真实 node-pty 开 shell。
  - Playwright 21 项：新增改动面板（含 Git）、内置终端、详情、`/rewind` 还原文件、命令面板、会话切换与快捷键列表、语言切换、终端跟随主题。
  - 同一套端到端测试也在 `install-local.sh` 装出来的副本上跑通。
- **真机检查**：装到 `~/.local` 的版本在 KDE Wayland 桌面上实际运行正常（2026-12-07 确认）。

**之后的调整：桌面端与命令行版各自独立**（同日）：

- 桌面端自带引擎：安装脚本把去掉调试符号的 `build/desk` 放进 `resources/bin/desk`，AppImage 带 Linux 发行包里的 `desk`。应用优先用自带的引擎，另装的命令行版只作最后的后备。
- 首次使用不再依赖终端：serve 新增 `/api/config/presets`、`/api/config/models`、`POST /api/config/providers`、`DELETE /api/config/providers/名称`、`/api/config/active`。桌面端有首次启动引导页和「设置 → 模型」页。
- 两边仍共用 `~/.config/desk-agent`（模型、历史、MCP），对话可以在两边接着用。这和 Claude 桌面应用与 Claude Code CLI 共用 `~/.claude` 的做法一致。

## 7. 风险

| 风险 | 对策 |
|---|---|
| Electron 在 KDE Wayland 下 Fcitx5 候选框错位 | 阶段 B 第一步就验证；不行就切换到 XWayland，并把启动参数做成设置项 |
| `node-pty` 需要编译原生模块，Node 26 与 Electron 的 ABI 不一致 | 用 `@electron/rebuild` 重新编译；如果编译失败，终端抽屉降级为非交互的命令输出 |
| 同一段对话在 TUI 和 GUI 里同时写入 | 对话占用锁 |
| 大文件编辑的 `oldText/newText` 让 SSE 消息变大 | 单个文件沿用 256 KB 上限；超过时只发送统一 diff |
| Windows 和 macOS 版 GUI 尚未验证 | 2.0.0 的 GUI 先只承诺 Linux，其他平台留到后续版本 |

## 8. 需要你确认

1. **事件格式**：采用 ACP 数据结构（推荐），还是按提示词另起 `thinking_chunk`、`tool_end` 等新事件名？
2. **生命周期**：GUI 退出时停掉自己拉起的 serve（推荐），还是让它在后台继续运行？
3. **依赖下载**：阶段 B 的 `npm install` 预计下载约 200–250 MB，其中 Electron 本体约 110 MB；`node_modules` 约 600 MB。包含 React、Vite、Tailwind、shiki、xterm、node-pty、vitest 和 Playwright 的核心包，不下载浏览器。确认后才执行。
4. **打包**：本机先装到安装目录并加上 `.desktop` 文件（推荐），AppImage 留给 CI？
5. **版本**：1.19 的改动并入 2.0.0，不单独发布 1.19.0。版本号已经改成 2.0.0，可以撤回。
