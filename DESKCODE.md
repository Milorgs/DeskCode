# DeskCode

C++20 终端与桌面 AI 编程助手，产品名 `DeskCode`（命令行 `desk`）。原生支持 OpenAI Chat Completions 与 Anthropic Messages 双协议、MCP（stdio + Streamable HTTP）、Linux Landlock 内核命令沙箱与跨平台桌面无障碍自动化。

## 构建与测试

```sh
make -j"$(nproc)"          # 增量构建 build/desk
make test                  # 构建 + 跑 tests/test.cpp（已内置 DESK_NO_ARROW=1）
make test-mcp-http         # MCP HTTP 集成测试（python3 tests/mcp_http.py）
make test-desktop          # 桌面端：类型检查 + vitest + 无头 weston 里的 Playwright 端到端测试（需先在 desktop/ 运行 npm install）
make sanitize              # ASan + UBSan（跑完后执行 make clean 再做普通发布构建）
make install               # 跑 ./install.sh，装到 ~/.local/bin/desk
make install-desktop       # 桌面端（自带去掉调试符号的 build/desk）装到 ~/.local/share/deskcode-desktop 并加入应用菜单（desktop/scripts/install-local.sh）
```

- **深度检查（发布前建议）**：在源码副本（如 `/tmp` 下的拷贝）中运行，避免覆盖 `build/`：
  - 越界断言：`make test CXXFLAGS='-O1 -g -D_GLIBCXX_ASSERTIONS -D_FORTIFY_SOURCE=3'`（捕获 `string_view`/`vector` 下标越界，ASan 发现不了读到相邻有效内存的情况）。
  - 数据竞争：`make build/desk build/test CXXFLAGS='-O1 -g -fsanitize=thread' LDFLAGS='-fsanitize=thread'`，再运行 `DESK_NO_ARROW=1 TSAN_OPTIONS='exitcode=0' setarch -R ./build/test < /dev/null`（`exitcode=0` 防止 fork 出的测试服务继承告警后以 66 退出）。
- **翻译格式串**：`tr()` 带 `format_arg` 属性，`printf(tr("…%s"),x)` 的参数类型由编译器按中文原文检查；英文译文必须保持相同的格式占位符。

- **测试必须带 `DESK_NO_ARROW=1`**（Makefile 的 `test` 目标已内置，对应 `.github/workflows/test.yml`），用于验证编号菜单输出。
- **只跑部分测试**：`DESK_TEST_ONLY=test_serve_v2 DESK_NO_ARROW=1 ./build/test < /dev/null` 只运行调用名包含该字符串的步骤（如 `test_session_events`、`test_serve_v2`）。
- **当前回归断言基线**：约 **7400–7550** 项（部分 `CHECK` 位于轮询循环中，执行次数随时序浮动；计数器为原子变量，判断回归以是否存在 `FAIL` 为准；`tests/test.cpp` 默认设置 `DESK_NO_LSP=1` 与 `DESK_NO_USER_SKILLS=1` 以保证宿主机环境无关的确定性工具计数）。
- **Agent 跑分**：`bench/`（`python3 bench/run_local.py --self-test` 与 `python3 bench/smoke_test.py` 校验任务集与跑分器，`python3 bench/render_leaderboard.py` 生成榜单表；真实跑分需 `DESK_*` 环境变量，结果写入 `bench/results/`，不要提交）。
- **GitHub Action、Python SDK、VS Code 扩展与打包测试**：`python3 -B action/tests/test_action.py`、`PYTHONPATH=sdk/python/src:sdk/python/tests python3 -B -m unittest discover -s sdk/python/tests`、`DESK_VSCODE_TEST_REAL=1 node editors/vscode/tests/test_vscode.js` 与 `python3 -B packaging/tests/test_packaging.py`。
- **1.15–1.18 架构要点**：计划模式（`App::plan_mode`）只开放 `plan_safe_tool()` 与只读命令；`/rewind` 依赖内部字段 `_turn` 与 undo 日志轮次 ID；`src/lsp.cpp` 在文件写入后同步并附带诊断（`DESK_NO_LSP=1` 可关闭）；`src/plugins.cpp` 实现按需 `skill` 工具、`desk plugin` 管理及 Claude 插件兼容；`src/agents.cpp` 实现 `delegate_task` / `subagent_output` 可写并发子代理、自定义 `.deskcode/agents/*.md` 角色与 `git worktree` 分支隔离；`src/process.cpp` 与 `src/windows/process.cpp` 实现三平台内核沙箱（Landlock+Seccomp / Seatbelt / Job+RestrictedToken）及 `--no-net` 子进程禁网；`src/serve.cpp` 实现 `desk serve` 多端共享会话 HTTP+SSE 守护服务、`desk attach` 与三端系统通知（测试通过 `DESK_NOTIFY_CAPTURE` 捕获，勿弹真实桌面通知）；`src/mcp.cpp` 完整实现 MCP `tools` / `resources` / `prompts` 与 `desk mcp auth` OAuth 2.0 + S256 PKCE 自动刷新。
- **2.0 架构要点（serve 协议 v2）**：`src/session_events.cpp` 是 `desk acp` 与 `desk serve` 共用的 ACP 映射（工具种类与标题、编辑前后快照、计划、审批选项）以及统一 diff；`src/serve.cpp` 中会话的 `App` 只由其工作线程修改，HTTP 线程只读发布出来的副本，回退、压缩、切换模型通过工作线程命令队列执行，会话忙时返回 409；事件带 SSE `id` 并保留最近 4096 条供 `Last-Event-ID` 补发；serve 会话接入 `history/`，同一段对话由 `ConversationLock`（`history/<id>.lock`，终端工作进程与 serve 共用）保证只在一处继续。接口见 `docs/serve-protocol.md`，改动接口须同步更新该文档与 `sdk/python` 的 `DeskServeClient`。换模型不清空上下文：终端（`select_model`、对话进程的 `apply_conversation_settings`）、`save_config` 与 serve 的切换模型都调用 `carry_context`（`src/agent.cpp`，去掉 `_anthropic_content` 并规范工具调用 ID），`history_context` 遇到不同模型时也返回 `context_for_model` 转换后的上下文；只有 `/clear`、新建对话等显式操作才 `reset_session`。
- **2.0 成员（多 AI 协作）**：`src/members.cpp` 定义成员（`MemberDef`，权限 `chat` / `read` / `write`）、`@名称` 解析（`parse_mentions`）、写明作者的对话转写（`member_transcript`）和一位成员的一次发言（`run_member_turn`：独立的 `App`，沿用 `subagent` / `subagent_writable` 的工具限制，`turn_id` 与会话相同，因此成员的改动随该轮回退；系统提示放在 `context()` 之外，每次请求重新加在最前面）。`src/serve.cpp` 的 `run_member_round` 在主 AI 之后或被点名时依次运行成员，发言期间 `SharedSession::speaker` 使所有 `update` 带 `_meta.author`。成员的发言以带 `_member` / `_author` / `_text` 的 user 消息进入主 AI 上下文，`transcript_entries` 把它还原为带 `author` 的 assistant 条目；发给 OpenAI 兼容接口时与相邻的 user 消息合并（`merge_user_content`）。成员列表由 `history_save_members` 写进对话记录。设计与取舍见 `docs/team-plan.md`。
- **DeskCode Desktop（`desktop/`）**：Electron + React 19 + Tailwind 4，构建用 electron-vite。桌面端与命令行版各自独立：安装后的应用自带引擎 `resources/bin/desk`（`src/main/daemon.ts` 的 `findDesk` 顺序为 `DESK_BIN` → 开发模式的 `build/desk` → 自带 → `~/.local/bin` → `PATH`），首次使用在界面里添加模型；两边共用 `~/.config/desk-agent`。模型配置的增删改走 serve 的 `/api/config/*`，规则在 `src/config.cpp` 的 `store_save_profile` 等函数里，与终端的「添加模型」一致（预设表 `provider_presets()` 两边共用）。主进程拉起 `desk serve --port 0 --no-session`（令牌走 `DESK_SERVE_TOKEN`，`DESK_SERVE_WATCH_PARENT=1`），界面进程只经 `window.desk`（preload）调用，事件由主进程分批转发；事件归并在 `src/renderer/state/events.ts`（纯函数，单测重点）。内置终端由主进程的 `src/main/pty.ts` 经 node-pty 运行（每个工作区一个 shell，输出带背压），node-pty 用 `npm run pty` 按本机 Node 头文件编译（Node-API，Electron 可直接加载）；`package.json` 的 `allowScripts` 拒绝了它自带的安装脚本。改动、终端、详情三个面板在 `src/renderer/components/drawer/`，快捷键表在 `src/renderer/lib/shortcuts.ts`（全局处理、快捷键列表和命令面板共用）。说明见 `desktop/README.md`。改动 serve 接口时同步更新 `desktop/src/shared/protocol.ts`。
- **项目指令与扩展约定**：`DeskCode` 启动任务时自动加载工作区根目录的 `DESKCODE.md` / `deskcode.md`（并兼容 `AGENTS.md`；可通过 `DESK_NO_PROJECT_GUIDE=1` 关闭），支持 `.deskcode/commands/*.md` 与 `.desk-agent/commands/*.md` 自定义斜杠指令以及 `hooks.json`（`pre_shell` / `post_edit`）。

## 真实运行环境与桌面常驻窗口

| 项 | 值 |
|---|---|
| 系统 | Arch Linux，内核 7.3+（支持 Landlock ABI） |
| 桌面 | KDE Plasma / Wayland（`XDG_SESSION_TYPE=wayland`，`WAYLAND_DISPLAY=wayland-1`，`DISPLAY=:0`） |
| 屏幕 | 3072×1920，eDP-1 笔记本内置屏，缩放 2x |
| Locale | `LANG=zh_CN.UTF-8` |
| 桌面常驻挂件 | `~/.local/bin/desk`（由 `desk-agent-window.service` 托管，Konsole profile `DeskAgentClear.profile` `45×19`） |
| 配色约束 | 半透明深色背景下**禁止使用 `\033[2m`（SGR 2 暗淡）**做次要文字区分；统一使用 `src/ui.hpp` 的 `Tone` 语义色（`Tone::Dim` 为 `38;5;247`，`Tone::Rule` 为 `38;5;240`） |
| 字形宽度 | `⏺ ⎿ ❯ ╭ ╮ ╰ ╯ ┃ ⠋ …` 在 `zh_CN.UTF-8` + Noto Sans CJK 回退下实测均为 1 列，汉字 2 列 |

本机桌面小窗通过 `~/.local/libexec/deskcode-desktop-session` 运行同一个 `~/.local/bin/desk`。安装新版后，小窗在主菜单检测到可执行文件已替换，且无运行任务、排队消息和输入草稿时，自动在原窗口重新启动。

## 测试隔离（必须遵守）

- **严禁触碰正式用户配置**：`~/.config/desk-agent` 存放正式历史记录、MCP 配置与真实 API 密钥。手动或沙箱测试一律使用独立 `XDG_CONFIG_HOME`（如 `/tmp/desk-sandbox/config`）与本地模拟服务 `tools/fake_model.py`。
- **严禁污染系统剪贴板**：桌面自动化测试或窗口输入使用 PTY 脚本或逐键输入，不要通过系统剪贴板注入测试文本；剪贴板贴图与桌面截图单测分别通过 `DESK_CLIPBOARD_IMAGE_FILE` 与 `DESK_DESKTOP_SCREENSHOT_FILE` 注入沙箱文件。
- **密钥零泄漏**：真实 API 密钥不得出现在仓库、提交、日志、截图或 `/tmp` 残留文件中。
- **桌面端测试**：一律用 `npm run e2e`（或 `make test-desktop`），它在私有无头 weston 里运行，`HOME` 与 `XDG_*` 都是临时目录，模型是 `tools/fake_model.py`，工作区是不读全局 git 配置的临时仓库。不要用 `npm run dev` 做测试：它连的是正式配置。界面截图用 Playwright 只截应用窗口。检查安装脚本时用 `--prefix` 装到临时目录，再用 `DESK_E2E_APP` 让同一套端到端测试跑在安装好的副本上。

## 真机视觉验证

PTY 测试全绿不代表真实终端渲染无误，涉及 UI/排版改动后必须在真实 Konsole 窗口截图核查：
- 使用 `spectacle -b -n -a -o <path>` 后台截取活动窗口（勿加 `--fullscreen`，勿用桌面挂件专用透明 profile 打开测试窗口）。
- `-a` 截的是**当前活动窗口**：测试窗口没拿到焦点（用户正在用别的窗口）时会截到用户自己的窗口。截图前确认测试窗口已在前台；用户正在使用电脑时，改用伪终端运行 `desk` 并用终端模拟器重建画面核对排版，不要弹窗抢焦点。

## 版本与发布

版本号同步维护在六处：`src/desk.hpp`（`VERSION`）、`CMakeLists.txt`、`vcpkg.json`、`README.md`、`README_EN.md`、`desktop/package.json`，并同步新增中英双语发布说明 `docs/releases/v<版本>.md`。

## 代码约定

- 所有界面可见文案必须经过 `tr(...)` 并在 `src/i18n.cpp` 补齐英文翻译（缺失数为 `0`）。
- 修改既有界面文案前先在 `tests/test.cpp` 中检索固定断言子串。
- 编译开启 `-std=c++20 -Wall -Wextra -Wpedantic -Werror`，且保持 `make sanitize`（ASan + UBSan）零报错。
