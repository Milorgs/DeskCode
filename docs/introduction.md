<p align="center"><img src="../desktop/resources/icon.svg" width="88" alt="" /></p>

# DeskCode 作品介绍

能叫几个 AI 一起讨论、能几件事同时做的 AI 编程助手。

| 项目 | 内容 |
|---|---|
| 参赛形式 | AI 创新应用挑战赛 · 个人 |
| 当前版本 | 2.0.1（2026 年 12 月 15 日发布） |
| 支持系统 | Windows、macOS、Linux，分桌面端和命令行两种用法 |
| 项目源码 | [https://github.com/Milorgs/DeskCode](https://github.com/Milorgs/DeskCode) |
| 安装包下载 | [https://github.com/Milorgs/DeskCode/releases/tag/v2.0.1](https://github.com/Milorgs/DeskCode/releases/tag/v2.0.1) |
| 演示视频 | [观看或下载（约 5 分半，含 AI 协同过程复现）](https://github.com/Milorgs/DeskCode/releases/download/v2.0.1/DeskCode-2.0.1-demo.mp4) |

## 一、项目详情与使用方式

### 它是什么

DeskCode 是一个 AI 编程助手。用户用日常语言说明要做什么，它就去读项目代码、修改文件、运行命令和测试，再把结果交给用户检查。它接的是用户自己的大模型 API，DeepSeek、Kimi、通义千问、智谱 GLM、OpenAI、Anthropic 和本地 Ollama 都可以用。

### 要解决的问题

- **只听一个模型的意见不放心。** 遇到「要不要这样设计」的问题，单个模型往往只给一种说法。要听别的模型怎么看，得开好几个网页来回复制。
- **任务只能排队做。** 补测试、写文档、加类型声明本来互不相干，在一个对话里却要一件件等。

DeskCode 的两个创新点分别对应这两个问题：桌面端的多 AI 讨论，和命令行的并行任务。

### 安装

| 系统 | 桌面端安装包 | 首次打开 |
|---|---|---|
| Windows 10/11 | `DeskCode-Desktop-2.0.1-win-x64-setup.exe` | 出现系统提示时，点「更多信息 → 仍要运行」 |
| macOS 12+（Apple 芯片） | `DeskCode-Desktop-2.0.1-mac-arm64.dmg` | 到「系统设置 → 隐私与安全性」点「仍要打开」 |
| macOS 12+（Intel） | `DeskCode-Desktop-2.0.1-mac-x64.dmg` | 同上 |
| Linux x64 | `DeskCode-Desktop-2.0.1-linux-x86_64.AppImage` | `chmod +x` 后运行 |

安装包没有购买商业签名证书，所以 Windows 和 macOS 第一次打开会有提示。每个文件的 SHA256 校验值都在下载页的 `SHA256SUMS.txt` 里。

命令行版用一行命令安装，装好后输入 `desk` 启动：

```text
# Linux（macOS 把 install-linux.sh 换成 install-macos.sh）
curl -fsSL https://raw.githubusercontent.com/Milorgs/DeskCode/main/install-linux.sh | sh
# Windows PowerShell
irm https://raw.githubusercontent.com/Milorgs/DeskCode/main/install-windows.ps1 | iex
```

### 桌面端怎么用

1. 第一次打开，选一个模型服务商，填入 API Key，从列表里选模型并保存。
2. 跟着指针看一遍五处位置，也可以直接跳过。
3. 添加项目文件夹，在输入框里写需求，按回车发送。
4. 要改文件或运行命令时，对话里会出现批准卡片，先看清改动再点「允许」。
5. 拿不准的问题，点输入框旁的「讨论」，勾选要参加的 AI 再发送。看完结论，点「按结论开始做」。

### 命令行怎么用

1. 在项目目录里运行 `desk`，首次使用会引导添加模型，并指出几个关键按键。
2. 直接输入需求；或者用 `/parallel` 把几件事一起交代，用竖线隔开，`@` 后面写用哪个模型配置：

```text
/parallel 补充登录测试 @deepseek | 写 README 说明 @kimi | 加上类型声明
```

并行任务的结果不满意，输入 `/undo` 一起撤回。两端共用模型配置和对话历史，在一边开的对话，另一边可以接着聊。

## 二、项目亮点

### 亮点一：桌面端叫几个 AI 一起讨论

<p align="center"><img src="assets/desktop-discussion.png" width="820" alt="三位成员用不同的模型，同时讨论一个问题" /><br /><sub>图 1　三位成员用不同的模型，同时讨论一个问题</sub></p>

- **先独立，再互相回应。** 参加的人由你勾选，2 到 8 位，每位可以用不同厂商的模型、有自己的身份，例如架构师、产品、测试。第一轮同时发言，彼此看不到内容，避免跟着别人说；之后读过大家的发言，再互相回应。最多讨论三轮。
- **有结论，能落地。** 讨论结束后，DeskCode 整理出结论、共识、分歧和下一步。点「按结论开始做」，它就按结论修改代码、运行测试。
- **讨论期间不动代码。** 成员最多只能读代码，不会改文件，也不会运行命令。
- **成员会留下来。** 讨论过的成员留在对话里，之后 `@` 到谁，谁就回答。常用的成员可以保存，下次直接叫。

### 亮点二：命令行几件事同时做

<p align="center"><img src="assets/terminal-parallel.png" width="820" alt="三个任务并行完成，各自的改动已合并回工作区" /><br /><sub>图 2　三个任务并行完成，各自的改动已合并回工作区</sub></p>

- **真正同时进行。** 一行命令交代 2 到 6 个任务，每个任务可以指定不同的模型。
- **互不干扰。** 每个任务在自己的 Git worktree（同一仓库的独立工作副本）里修改文件。
- **做完自动合并。** 改动合并回工作区，但不自动提交。有冲突的任务保留在单独的分支上，不会覆盖别人的改动。

### 其他特点

- **改动看得见、退得回。** 默认在修改前显示差异对比并等待批准；`/undo` 撤回上一轮的文件改动，`/rewind` 可以连对话一起回退。
- **上手快。** 桌面端 5 步、命令行 4 步的指针指引，随时可以跳过或重看。
- **轻量。** 核心引擎是一个原生 C++ 程序，命令行版的下载包在 Linux 上不到 1 MB，不需要另装 Node.js 或 Python。

## 三、AI 与测试技术落地情况

### AI 在产品里做什么

| 场景 | 落地方式 |
|---|---|
| 写代码和改代码 | 模型通过工具读取、搜索、修改文件，运行命令和测试，再根据结果继续修正 |
| 多模型讨论 | 多个模型并发发言、互相回应，由 DeskCode 汇总成结论 |
| 并行执行 | 多个 AI 任务在隔离的工作副本里同时进行，完成后合并 |
| 扩展能力 | 通过 MCP 协议接入外部工具，支持技能文件和插件 |

### AI 在开发中做什么

本项目由作者提出需求、确定方向和取舍，并使用 AI 编程助手（OpenAI Codex、Claude Code）协助编写代码、测试和文档。从 2026 年 11 月 4 日的第一次提交到 2.0.1，公开的 Git 记录有 149 次提交，可以看到逐步迭代的过程。三条核心功能的完整对话见作品包中的《核心功能迭代 · Prompt 链》，开发方法和可复现性论证见《技术文档》。

### 怎样测试一个 AI 应用

模型的回答每次都可能不同，直接拿来做自动测试会时好时坏。DeskCode 的做法是自己写一个模拟模型服务，按照真实接口的格式返回固定内容，这样每次都能稳定地检查程序行为，也不需要联网和真实密钥。

| 测试层次 | 内容与结果（2.0.1 全部通过） |
|---|---|
| 引擎回归测试 | Linux x64 上 7,942 项断言，覆盖文件编辑、沙箱、两种模型协议、并行任务等 |
| 内存与线程检查 | 用 AddressSanitizer、UBSan 重跑整套引擎测试；开发时另在本机用 ThreadSanitizer 检查讨论和并行相关的代码 |
| 桌面端单元测试 | 112 项，在 Windows、macOS、Linux 上都运行 |
| 桌面端端到端测试 | 35 项，模拟真人操作窗口；源码版本和打包后的 Linux 应用各跑一遍 |
| 安装包检查 | 在 Windows、macOS（Apple 芯片和 Intel）上启动打包好的应用，走完 6 段流程：添加模型、看指引、改文件、多 AI 讨论、用终端、看快捷键 |

除 ThreadSanitizer 外，以上测试由 GitHub Actions 在每次推送后自动运行，发布版本前必须全部通过。模拟模型检验的是程序行为，不代表某个真实模型的回答质量；后者取决于用户选用的模型。

仓库里还有一套 10 道题的编程任务集，每题都有模型看不到的校验脚本，可以用来比较不同模型在 DeskCode 里的实际表现。

### 应对模型出错

- 模型修改文件前必须提供文件的 SHA256 校验值，文件已经变化时拒绝写入，避免覆盖用户的改动。
- 讨论中的成员如果调用了无权使用的工具，程序会说明原因并让它重答，不会让整场讨论失败。
- 在 Linux 和 macOS 上，命令默认在系统沙箱里运行，不能随意写入项目以外的位置，也可以禁止联网；Windows 上以受限权限运行。

## 四、关键技术

| 技术 | 在项目中的作用 |
|---|---|
| C++20 原生引擎 | 负责模型请求、工具调用、上下文管理和任务调度，桌面端与命令行共用同一个引擎 |
| 多模型并发与编排 | 讨论时并发请求多个模型；第一轮隔离上下文，之后各轮共享发言，最后汇总 |
| Git worktree 隔离 | 每个并行任务有独立的工作副本和分支，完成后合并，冲突时保留分支 |
| 双协议模型接入 | 原生支持 OpenAI Chat Completions 和 Anthropic Messages 两种接口，流式输出 |
| 本地服务 desk serve | 用 HTTP 和 SSE（服务器推送事件）连接引擎与界面，断线后可以补发漏掉的事件 |
| 桌面界面 | Electron、React 19、TypeScript、Tailwind CSS，内置终端用 xterm.js |
| 系统沙箱 | Linux 用 Landlock 和 Seccomp，macOS 用 Seatbelt，Windows 用 Job Object 和受限令牌 |
| 开放协议 | MCP 接入外部工具，LSP 获取代码诊断，ACP 接入 Zed 和 JetBrains 编辑器 |

### 一次讨论是怎样进行的

1. 用户提出问题，选好成员和轮数。
2. 第一轮：引擎同时向各成员的模型发出请求，每位只看到问题和项目，看不到别人的发言。
3. 第二轮起：把上一轮的全部发言交给每位成员，请它们补充、反对或修正。
4. DeskCode 读完整场讨论，写出结论、共识、分歧和下一步。
5. 用户点「按结论开始做」后，才进入修改代码的流程，并按当前的批准模式执行。

## 五、项目图片

图 1 和图 2 见第二部分。所有图片都是程序的真实界面。为了便于复现，图中的模型回复由演示用的模拟模型给出。

<p align="center"><img src="assets/desktop-choose.png" width="820" alt="谁来参加讨论，由用户勾选" /><br /><sub>图 3　谁来参加讨论，由用户勾选</sub></p>

<p align="center"><img src="assets/desktop-conclusion.png" width="820" alt="讨论结束后给出结论，可以一键按结论开始做" /><br /><sub>图 4　讨论结束后给出结论，可以一键按结论开始做</sub></p>

<p align="center"><img src="assets/desktop-changes.png" width="820" alt="按结论完成的改动，右侧逐行显示差异" /><br /><sub>图 5　按结论完成的改动，右侧逐行显示差异</sub></p>

<p align="center"><img src="assets/desktop-members.png" width="820" alt="成员页：调整每位成员的模型、权限和发言时机" /><br /><sub>图 6　成员页：调整每位成员的模型、权限和发言时机</sub></p>

<p align="center"><img src="assets/desktop-tour.png" width="820" alt="第一次打开时的指针指引" /><br /><sub>图 7　第一次打开时的指针指引</sub></p>

## 六、发表与获奖情况

项目源码和安装包在 GitHub 公开，首次提交是 2026 年 11 月 4 日，2.0.0 版发布于 2026 年 12 月 15 日，当前版本是 2.0.1。

除此之外，没有在其他平台发表，没有参加过其他比赛，也没有获奖。

## 七、与其他项目的关系

DeskCode 是独立开发的项目，不是在其他开源项目的代码上修改而来。与其他项目有关的地方说明如下：

- **多 AI 协作的想法**来自作者本人更早的项目 Nexus AI，那是一个多个 AI 员工依次发言的桌面程序。DeskCode 用 C++ 和 TypeScript 重新设计并实现，新增了同时独立发言、互相回应、形成结论和按结论修改代码。
- **交互方式**参考了 Claude Code 等同类编程助手，并兼容 Claude Code 的插件和技能格式，方便用户沿用已有的配置。
- **第三方组件**包括 libcurl、json-c、OpenSSL、Electron、React、xterm.js、node-pty 等，都作为依赖库使用。
