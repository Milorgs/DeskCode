# DeskCode Desktop

DeskCode 的桌面客户端（Electron），支持 Linux、Windows 和 macOS。下载与首次打开的方法见仓库根目录的 [README](../README.md)。Agent 逻辑都在 C++ 的 `desk serve` 里，这里只负责界面。设计见 [docs/desktop-plan.md](../docs/desktop-plan.md)，与 serve 之间的接口见 [docs/serve-protocol.md](../docs/serve-protocol.md)。

## 与命令行版的关系

桌面端和命令行版 `desk` 各自独立可用，就像 Claude 桌面应用和 Claude Code CLI：

- **各装各的**：桌面端自带一份 `desk` 引擎（`resources/bin/desk`），不需要另装命令行版。两边可以分别安装、升级和卸载，版本不必一致。
- **配置共用**：两边读写同一个 `~/.config/desk-agent`（Windows 是 `%LOCALAPPDATA%\desk-agent`），模型配置、对话历史和 MCP 服务通用。在一边添加的模型，另一边马上能用；在桌面端开的对话，终端里可以接着聊，反过来也一样。同一段对话同一时间只能在一处继续。
- **首次使用**：没有模型配置时，桌面端直接显示添加模型的页面，不需要先去终端里配置。

## 功能

- **开始界面**：新会话打开时，问候语和输入框在页面中间。句子里的工作区可以点开，换到别的工作区或添加新文件夹；输入框下面有几条常用需求（介绍项目、找问题、补测试、审查改动），点一下只填进输入框，改好再发。发出第一条需求后输入框回到底部。
- **讨论**（Ctrl+Shift+D，或输入框旁的「讨论」）：选 2–8 位成员，把一个问题交给大家。
  - 第一轮同时独立发言，看不到别人的内容；之后各轮互相回应，默认两轮，最多三轮。
  - 最后 DeskCode 给出结论、共识、分歧和下一步，可以复制，或点「按结论开始做」。
  - 讨论只看不改：成员最多读代码，不会改文件或运行命令。
- **审核**：改过文件的那一轮下面有「请人审核」，选任意模型或成员。结果是「通过」或「需要修改」，后者可以「按意见修改」。评审开启「自动返工」后，会自己让 DeskCode 再改，最多两次。
- **首次指引**：第一次进入时用指针依次指出五处位置，随时可以跳过；之后在左下角菜单里「重看指引」。
- **查找**：Ctrl+F 在当前对话里找；Ctrl+K 还会搜索已保存对话的内容。
- **拖入**：把工作区里的文件拖进窗口变成 `@` 引用，图片变成附件。
- **草稿**：没发出的文字按对话保存，切换工作区或重开应用都还在。
- **窄窗口**：窗口变窄时左栏自动收起（Ctrl+B 开合），右侧面板改为盖在对话上。
- **左栏**：按工作区列出会话和历史对话（终端里用过的也在其中），显示执行中和等待批准的状态。新会话在发出第一条需求或输入 `@` 时才在 serve 上创建。
- **左下角**：头像、用户名和 desk serve 的连接状态（头像上的圆点：绿色已连接、黄色启动中、红色出错）。点开是用户菜单：设置、模型、快捷键，直接切换主题和语言，重看指引、检查更新（只在点击时访问 GitHub）、退出 DeskCode，以及桌面端和引擎的版本与构建时间。
- **消息流**：Markdown 与代码高亮、思考过程、工具卡片（退出码、耗时、增删行数、diff）、探索聚合、子代理卡片、任务清单进度条和内联审批卡（Y 允许 / A 总是允许 / Esc 拒绝，可附理由）。
  - 每条回复下可以 **复制** 原文，或 **引用** 到输入框接着问；最新一条回复的按钮常驻，其余在鼠标移上去时出现。
  - 失败或被停止的最后一轮可以 **重试**，用同一条需求重新发送；带图片的需求放回输入框，需要重新添加图片。
- **输入框**：`@` 成员和文件、`/` 指令与技能（`/rewind`、`/model`、`/compact`、`/plan`、`/clear` 由桌面端处理）、图片粘贴、模式胶囊（Shift+Tab）、禁网开关、模型切换（换模型后对话接着进行）、上下文占比、排队与停止。
- **右侧面板**（会话标题栏右侧的按钮，或快捷键）：
  - 成员（Ctrl+Shift+M）：邀请其他 AI 加入对话，见下文。
  - 改动（Ctrl+Shift+G）：本会话改过的文件，或 Git 工作区里未提交的改动；diff 可在统一和并排两种视图间切换。
  - 终端（Ctrl+`）：每个工作区一个内置 shell。抽屉关上后 shell 继续运行，画面保留。
  - 详情（Ctrl+Shift+I）：会话信息、上下文占比、词元用量、子代理、MCP 服务和 serve 状态。
- **成员**：对话里可以加入其他 AI。每位成员有名称、所用模型、身份说明和权限：
  - 权限分三档：只讨论；可查看代码（只读工具）；可修改代码（读写与命令，需要批准的操作照会话的批准模式询问）。
  - 发言时机三选一：每轮都发言；有文件改动时审核；只在被 `@名称` 点名时发言。
  - 常用的成员可以「留着以后用」，并设为新对话自动加入。
  - 写了 `@名称` 的需求只请被点名的成员回答；同时写 `@DeskCode`，DeskCode 也一起回答。
  - 加入之后也能随时调整：在成员卡片上直接点权限或模型就能更换；DeskCode 那一行同样可以换模型、改批准模式。
  - 成员的发言带头像和名字，DeskCode 下一轮能看到，可以直接说「按评审的意见改」。
  - 成员面板显示谁在发言、谁在排队，可以跳过；每位成员的用量按它自己的模型计价。成员随对话保存。
- **系统通知**：窗口不在前台时，任务完成、未完成、计划待批准或等待批准都会发通知，点通知回到对应会话；自己停止的任务不通知。在「设置 → 通用」里可以关闭。
- **常驻后台**：点窗口的关闭按钮只是把窗口藏起来，程序留在系统托盘，对话照常进行、通知照常发。点托盘图标或再次打开 DeskCode 回到窗口；托盘菜单里的「退出 DeskCode」或 Ctrl+Q 才真正退出，有会话在运行时 Ctrl+Q 会先确认。在「设置 → 通用 → 后台运行」里可以关掉，关掉后关闭窗口就是退出。
- **导出**：会话菜单或命令面板里「导出为 Markdown…」，按发言者整理成一份文档（含工具调用摘要和每轮结果，不含思考过程）。
- **回退**：`/rewind`、会话菜单或需求旁的按钮打开回退对话框。选一条需求，回退到它之前，并可同时还原这些轮次改过的文件；被移除的需求放回输入框。
- **命令面板**（Ctrl+K）：搜索会话、历史对话、工作区和命令，例如切换模式、模型、主题和语言。Ctrl+/ 列出全部快捷键。
- **设置**（Ctrl+,，或左下角菜单）：
  - 「模型」页：添加、编辑、删除模型配置，或设为默认。可以选服务商预设、拉取服务商的模型列表；密钥只进不出，编辑时留空就沿用已保存的密钥，但地址换到别的服务器时必须重新填写。
  - 「通用」页：连接方式（自动启动或连接已有 serve）、主题、语言、窗口系统（Wayland / XWayland）。

## 安装

```bash
cd desktop && npm install       # 依赖（node_modules 约 600 MB）
scripts/install-local.sh        # 或在仓库根目录运行 make install-desktop
```

`install-local.sh` 依次完成：
1. 构建界面，编译 node-pty（见下文）。
2. 用 `make build/desk` 构建引擎，去掉调试符号后放进应用（约 2 MB）。
3. 把 Electron 运行时和构建结果复制到 `~/.local/share/deskcode-desktop/`，创建启动器 `~/.local/bin/deskcode-desktop`。
4. 安装 `.desktop` 文件和图标。之后可以在应用菜单里找到「DeskCode Desktop」。

- `--prefix DIR` 换安装位置；`--engine 路径` 打包指定的 `desk`，不再构建；`--uninstall` 卸载（保留 `~/.config/DeskCode Desktop/` 里的设置）。
- 构建引擎需要 C++ 编译依赖，和命令行版相同，见仓库根目录的 README。
- 过程不联网。唯一的例外是 Electron 运行时还没下载过（约 110 MB）：Electron 的 npm 包会在第一次使用时下载它。
- 应用按以下顺序查找引擎：
  1. 环境变量 `DESK_BIN`（测试和调试用）；
  2. 开发模式下仓库的 `build/desk`；
  3. 安装后自带的 `resources/bin/desk`；
  4. 都没有时，才用另装的 `~/.local/bin/desk` 或 `PATH` 里的 `desk`。

  「详情」面板的「引擎」一行会标出实际用的是哪一个。

三个系统的安装包由 CI 构建（`.github/workflows/test.yml` 的 `desktop`、`desktop-macos`、`desktop-windows` 任务，配置见 `electron-builder.yml`），带着与命令行发行包相同的 `desk`。打包之后 CI 会启动安装包里的应用走一遍 `tests/smoke`。

### 内置终端与 node-pty

终端靠 node-pty 这个原生模块。npm 12 默认不运行依赖的安装脚本，`package.json` 也明确拒绝了 node-pty 自带的脚本（它会下载 Node 头文件）。改由 `npm run pty` 用本机的 Node 头文件编译：

- Arch 等发行版的头文件在 `/usr/include/node`，编译过程不联网。
- node-pty 使用 Node-API，所以用系统 Node 的头文件编出来的模块也能在 Electron 里加载，不需要 `@electron/rebuild`。
- 编完会在 Electron 里实际开一个伪终端来自检。
- 找不到头文件时，脚本会说明并退出；加 `--allow-download` 才会让 node-gyp 从 nodejs.org 下载头文件（约 10 MB）。

没编译时应用照常运行，终端面板会提示运行 `npm run pty`。

## 开发

```bash
make -j"$(nproc)"          # 先在仓库根目录构建 build/desk
cd desktop
npm install
npm run pty                # 编译内置终端用的 node-pty
npm run dev                # 开发模式：界面热更新，使用仓库的 build/desk
```

`npm run dev` 是正常使用：它启动的 `desk serve` 读写你的正式配置 `~/.config/desk-agent`（模型、历史、MCP）。**测试不要用它**，测试一律走下面的 `npm run e2e`，那里配置目录、HOME 和模型服务都是隔离的。

其他脚本：

| 命令 | 作用 |
|---|---|
| `npm run build` | 构建到 `out/`（main、preload、renderer）；终端面板按需加载 |
| `npm start` | 运行构建好的版本 |
| `npm run typecheck` | `tsc --noEmit`，主进程和界面各一份配置 |
| `npm test` | vitest 单测：事件归并、探索聚合、diff 与并排配对、改动与回退、快捷键、模糊匹配、SSE、终端管理（含真实 node-pty）、常驻后台与托盘、问候语、中英文案 |
| `npm run e2e` | 构建后运行 Playwright 端到端测试 |
| `npm run pty` | 编译并自检 node-pty |

仓库根目录的 `make test-desktop` 依次运行类型检查、单测和端到端测试。

## 端到端测试的隔离

`scripts/e2e.mjs` 先启动一个私有的无头 weston（`--backend=headless --renderer=pixman`），Electron 窗口只出现在这个合成器里，不会弹到桌面上，也碰不到桌面的剪贴板、输入法和会话总线。测试进程使用临时目录作为 `HOME` 和全部 `XDG_*` 目录，模型是 `tools/fake_model.py`（不联网，密钥是假的）。工作区是一个临时 Git 仓库，git 不读全局和系统配置；内置终端用 `/bin/sh`。

- `DESK_E2E_KEEP=1` 保留临时目录，`DESK_E2E_SHOTS=<目录>` 把截图存到指定目录。
- `DESK_E2E_APP=<安装目录>/deskcode-desktop` 用同一套测试检查安装好的副本，例如先 `scripts/install-local.sh --prefix /tmp/dd`，再 `DESK_E2E_APP=/tmp/dd/share/deskcode-desktop/deskcode-desktop npm run e2e`。这时不设 `DESK_BIN`，测试会确认用的是副本自带的引擎。
- 测试从没有任何模型配置开始，第一项就是在引导页里添加模型。
- 需要安装 weston。

## 结构

```
src/shared/      协议类型（serve v2 + ACP 子集）和 IPC 契约
src/main/        主进程：daemon.ts 拉起或连接 serve，serve-client.ts / sse.ts 发请求、收事件，
                 pty.ts 管理内置终端，ipc.ts 校验界面进程的每个调用，settings.ts 保存桌面端自己的设置，
                 background.ts 让关闭的窗口留在托盘里
src/preload/     contextBridge 暴露的 window.desk
src/renderer/    React 界面
  state/         events.ts 事件归并（纯函数）、timeline.ts 探索聚合、changes.ts 改动与回退、
                 store.ts 会话数据、ui.ts 面板与对话框
  components/    start（开始界面）、sidebar（含左下角用户菜单）、thread、composer、approval、
                 drawer（成员 / 改动 / 终端 / 详情）、members、palette、dialogs
  lib/           diff、快捷键表、模糊匹配、终端画面（xterm）、成员名规则与配色、问候语
resources/       图标（含托盘图标 tray.png）与 .desktop 文件
scripts/         e2e.mjs、build-pty.mjs、install-local.sh
tests/unit/      vitest
tests/e2e/       Playwright（Electron + desk serve + 假模型，Linux）
tests/smoke/     同一段短流程，在三个系统上检查打包好的应用
```

## 快捷键

| 按键 | 作用 |
|---|---|
| Ctrl+K | 命令面板 |
| Ctrl+N | 新建会话 |
| Ctrl+L | 回到输入框 |
| Ctrl+Shift+D | 一起讨论 |
| Ctrl+F | 在对话里查找 |
| Ctrl+B | 显示或隐藏左栏 |
| Alt+↑ / Alt+↓ | 上一个 / 下一个会话 |
| Ctrl+J | 显示或隐藏右侧面板 |
| Ctrl+Shift+M / Ctrl+Shift+G / Ctrl+` / Ctrl+Shift+I | 成员 / 改动 / 终端 / 详情 |
| Ctrl+, | 设置 |
| Ctrl+/ | 快捷键列表 |
| Ctrl+Q | 退出 DeskCode（有会话在运行时先确认） |

macOS 上把 Ctrl 换成 ⌘。终端获得焦点时，Ctrl+K、Ctrl+L 这类按键交给 shell；只有 Ctrl+`、Ctrl+Shift+M、Ctrl+Shift+G、Ctrl+Shift+I 和 Ctrl+, 仍由应用处理。终端里用 Ctrl+Shift+C / Ctrl+Shift+V 复制粘贴，有选中内容时 Ctrl+C 也是复制。开发版本的开发者工具在 F12。

## 安全要点

- **模型密钥**：界面里填的 API Key 经主进程交给 serve，写进 `~/.config/desk-agent/settings.json`（权限 600）。serve 的任何响应都不带密钥；拉取模型列表时，已保存的密钥只发往它所属的那台服务器。
- **serve**：
  - 主进程用 `--port 0 --no-session` 拉起 serve。令牌是 256 位随机数，通过 `DESK_SERVE_TOKEN` 环境变量传入，不出现在命令行里。
  - `DESK_SERVE_WATCH_PARENT=1` 让 serve 在应用异常退出时也跟着退出。应用正常退出时停掉 serve；会话已经保存，下次可以从历史继续。
- **界面进程**：
  - 开启 `sandbox` 和 `contextIsolation`，拿不到令牌，也不能联网。
  - 页面从自定义协议 `desk://app` 加载，带严格的 CSP，不加载任何远程内容。
  - 外部链接只允许 http/https，交给系统浏览器打开。
- **内置终端**：
  - 由主进程运行，工作目录必须是已存在的文件夹，最多 8 个。
  - 环境变量去掉 Electron、AppImage 和桌面端自己加的变量，`XDG_CURRENT_DESKTOP` 恢复成原值。
  - 窗口来不及显示时暂停 shell 的输出（背压），刷屏命令不会拖垮界面。
- **设置与令牌**：桌面端自己的设置在 `~/.config/DeskCode Desktop/`。连接已有 serve 时，令牌用系统密钥环加密保存；没有密钥环时只在本次运行中保留。
- **Wayland**：默认使用原生 Wayland 和 text-input-v3（Fcitx5 候选框）；候选框位置不对时，可以在设置里改用 XWayland。
