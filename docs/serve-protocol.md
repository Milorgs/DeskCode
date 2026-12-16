# `desk serve` 协议 v2

`desk serve` 是本机的 HTTP + SSE 守护进程：多个前端（DeskCode Desktop、内置网页控制台、`desk attach`、Python SDK）共享同一批会话。本文说明 2.0.0 的接口。v1 的端点和字段全部保留，v2 只增加内容。

## 启动与鉴权

```bash
desk serve [--host 127.0.0.1] [--port 7890] [--port-file 文件] [--token 密钥] [--no-net] [--notify] [--no-session]
```

- `--port 0` 随机选端口，配合 `--port-file` 读出实际端口。
- 默认在启动目录打开一个会话；`--no-session` 不打开，由客户端自己新建（桌面端这样启动）。
- 环境变量 `DESK_SERVE_WATCH_PARENT=1`：启动 serve 的进程退出后，serve 随之退出（仅 Linux 和 macOS）。
- 令牌：`--token` 或环境变量 `DESK_SERVE_TOKEN`。请求带 `Authorization: Bearer <令牌>`（`EventSource` 等无法设置请求头的客户端可用 `?token=`）。来自环境变量的令牌不会打印到日志。
- 不设令牌时只监听本机，且只接受 `Host` 为 `127.0.0.1`、`localhost` 或 `[::1]` 的请求；非 GET 请求若带 `Origin`，必须是本服务自己的地址。
- 监听非本机地址且没有令牌时，会自动生成令牌并打印。

## 通用约定

- 请求和响应都是 JSON。请求体最大 24 MB（为图片附件留出空间）。
- 出错时响应 `{"error":"说明"}`：`400` 参数错误，`401` 令牌不对，`404` 不存在，`409` 冲突（会话忙、对话被占用），`422` 操作失败（例如压缩失败）。
- 任何响应都不含 API 密钥、MCP 的环境变量、请求头和命令参数；地址只给出 `scheme://host:port`。
- 回退、压缩和切换模型只在会话空闲时执行；会话正在执行任务或还有排队的需求时返回 `409`。

## 端点

### 守护进程

| 端点 | 说明 |
|---|---|
| `GET /api/health` | `ok`、`version`、`protocol`（2）、`capabilities`（功能名列表）、`workspace`、`sandbox_backend`、`sandbox_net_support`、`pid` |
| `GET /api/workspaces` | `workspaces[]`：`workspace`、`conversations`（已保存对话数）、`updated`、`exists`、`default` |
| `GET /api/history?workspace=路径` | `conversations[]`：`id`、`title`、`workspace`、`profile`、`model`、`approval_mode`、`updated`；已在本服务打开的带 `session_id`，被别处占用的带 `in_use`（`serve` / `terminal` / `unknown`） |
| `GET /api/config/providers` | `active` 和 `providers[]`：`name`、`protocol`、`model`、`host`、`base_url`（不含凭据和查询参数）、`has_key`、`context_window`（生效的预算）、`context_window_setting`（手动设置时才有）、`reasoning_effort`、`active`。每次请求都重新读取配置，终端里新加的模型无需重启即可看到 |
| `GET /api/config/presets` | `presets[]`：`id`（如 `deepseek`；两个通用接口为 `openai` / `anthropic`）、`label`、`protocol`、`base_url`、`model`（建议的模型，可能为空）、`needs_key`。与终端「添加模型」的服务商列表相同 |
| `POST /api/config/models` | `{protocol, base_url, api_key?, profile?, preset?}`，返回服务商的 `models[]`（`id`，已知时带 `reported_context_window`）。不带 `api_key` 时使用 `profile` 已保存的密钥，但只在地址指向同一服务器（协议、主机、端口相同）时才用；拿不到列表返回 502 |
| `POST /api/config/providers` | `{profile, protocol, base_url, model, api_key?, original?, preset?, reasoning_effort?, context_window?, reported_context_window?, make_active?}`：新增模型配置，带 `original` 时修改并可改名。规则与终端相同：地址按接口类型规范化；不带 `api_key` 时沿用已保存的密钥，但地址换到别的服务器时必须重新填写（400）；换了模型或地址时清除旧的上下文窗口；`context_window` 为 0 恢复自动。`make_active` 或尚无默认模型时设为默认。返回 `provider`（同上，不含密钥）和 `active`；名称已存在返回 409 |
| `DELETE /api/config/providers/名称` | 删除模型配置；删的是默认模型时，剩下的第一个成为默认。返回 `active` |
| `POST /api/config/active` | `{profile}`：设为新会话的默认模型，返回 `active` |
| `GET /api/mcp/status[?session=ID]` | `servers[]`：`name`、`source`（`config` / `plugin`）、`transport`（`stdio` / `http`）、`host`、`disabled`、`oauth`、`status`（`disabled` / `not_started` / `connected` / `not_connected`）；会话启动过 MCP 后带 `tools`、`resources`、`prompts` 数量 |
| `GET /api/commands[?session=ID]` | `skills[]`（`shadowed` 表示与内置指令同名）、`commands[]`（自定义指令）、`builtin[]` |

### 会话

| 端点 | 说明 |
|---|---|
| `GET /api/sessions` | `sessions[]`，每项是会话摘要（见下文） |
| `POST /api/sessions` | 新建：`cwd` 或 `workspace`、`mode`、`no_net`、`profile`、`title`。不带 `profile` 时用当前设为默认的模型（`/api/config/active`），只有在它就是 serve 启动时的配置、且被 `DESK_BASE_URL` 等环境变量覆盖时，才沿用启动时的配置。恢复：`resume`（对话 ID），可另带 `mode`、`profile`。返回 `201 {"session": 快照}`。该对话已在本服务打开时返回 `409`，附 `session_id`；被终端或另一个 serve 占用时返回 `409`。最多 16 个会话 |
| `GET /api/sessions/:id` | 快照 |
| `PATCH /api/sessions/:id` | `{"title"}` 重命名，同时写入历史 |
| `DELETE /api/sessions/:id[?forget=1]` | 取消执行中的任务并关闭会话；`forget=1` 同时删除已保存的对话。返回 `closed`、`forgotten` |
| `POST /api/sessions/:id/mode` | `mode`（`ask` / `edit` / `plan` / `full`）、`no_net`；执行中的任务从下一次工具调用起生效 |
| `POST /api/sessions/:id/prompt` | `prompt`、可选 `mode` 和 `attachments`（见下文）。带 `discuss` 时交给几位成员讨论，带 `review` 时请被点名的成员审核改动（见「讨论与审核」）。返回 `202`，带 `turn_id`。需求按顺序排队执行。以 `/名称 参数` 开头的需求和终端里一样展开为自定义指令、技能或 MCP 提示词 |
| `POST /api/sessions/:id/approve` | `request_id`、`option`（`allow` / `allow_always` / `reject`）、可选 `feedback`（拒绝理由，最多 4096 字节）。旧客户端的 `allow` 布尔值照常接受。没有待批准的操作时返回 `409` |
| `POST /api/sessions/:id/cancel` | 停止当前任务；`{"clear_queue":true}` 同时撤回排队的需求 |
| `POST /api/sessions/:id/rewind` | `turn_id`、`files`（默认 `true`，同时还原该轮及之后的文件改动）。返回 `prompt`（被移除的需求原文，可放回输入框）、`removed_turns`、`files_summary`；随后推送新的 `snapshot` |
| `POST /api/sessions/:id/compact` | 把上下文压缩为续接摘要，返回 `summary` |
| `POST /api/sessions/:id/model` | `profile`：本会话改用该模型配置，对话接着进行，新模型能看到之前的上下文。只去掉旧模型的签名思考块，并把工具调用 ID 规范为各家都接受的字符。返回的 `context_reset` 恒为 `false`，只为兼容旧客户端而保留 |
| `GET /api/sessions/:id/files?q=&limit=` | `@` 补全：`files[]`（遵守 `.gitignore`，排除敏感文件） |
| `GET /api/sessions/:id/changes[?path=]` | 本会话改过的文件：`path`、`status`（`added` / `modified` / `deleted`）、`added`、`removed`、`binary`；带 `path` 时附该文件的统一 diff（`diff`）。依据检查点记录比对，不依赖 git |
| `GET /api/sessions/:id/git[?path=]` | 工作区未提交的改动：`available`、`branch`、`files[]`（`path`、`index`、`worktree`、`from`、`added`、`removed`）；带 `path` 时返回 `diff` 和 `staged_diff`。git 运行时关闭钩子与 fsmonitor、不写索引；仓库配置会运行外部程序时返回 `available:false` 和原因 |
| `POST /api/sessions/:id/members` | 邀请成员：`name`、`profile`（不填用会话的模型）、`persona`、`permission`、`join`（默认 `true`）、`review`（只在有文件改动的那一轮之后发言，并给出结论）、`autofix`（结论为需要修改时让 DeskCode 接着改，最多两次）。返回 `201 {"member"}`；名称不合规或权限无效返回 400，同名（不区分大小写）返回 409，每段对话最多 8 位 |
| `PATCH /api/sessions/:id/members/:mid` | 修改成员的上述字段，返回 `member` |
| `DELETE /api/sessions/:id/members/:mid` | 移除成员；它正在发言时一并停下。它说过的话留在对话里 |
| `POST /api/sessions/:id/members/:mid/skip` | 跳过它这一轮：正在发言就停下，在队列里就移出；都不是时返回 409 |
| `GET /api/sessions/:id/events` | SSE 事件流，见下文 |

**会话摘要**：`id`、`cwd`、`workspace`、`mode`、`no_net`、`running`、`awaiting_approval`、`state`、`tokens`、`conversation_id`、`saved`、`title`、`branch`、`profile`、`model`、`reasoning_effort`、`context_percent`（-1 表示还没有请求）、`queued`、`usage`（`turn` 和 `session`，各含 `input`、`output`、`cache_read`、`total`，设置了价格时有 `cost`；另有 `cost_label`）、`updated`、`members[]`（见下文，另带 `usage` 和按它自己的模型计价的 `cost_label`）、`round`（`speaker`：正在发言的成员 ID，`queue[]`：还在等待的成员 ID）。

**快照**：摘要加上 `transcript[]`、`todos`、`pending_approval`（与 `permission_request` 事件内容相同）、`subagents[]`、`event_id`。`transcript` 的条目：

- `{"role":"user","text","turn_id","attachments"}`
- `{"role":"assistant","text"}`；成员说的话另带 `author`（成员 ID）和 `author_name`
- `{"role":"tool","tool_call_id","name","title","kind","status","text"}`；成员的调用带 `author`
- `{"role":"system","kind":"compaction","text"}`

**附件**：`{"type":"image","data":"base64","name":"可选"}`（PNG、JPEG、WebP、GIF，最大 5 MB），或 `{"type":"file","path":"工作区相对路径"}`。每条需求最多 8 个。

**成员**：受邀加入对话的其他 AI，`{"id","name","persona","profile","permission","join"}`。

- `permission`：`chat` 只参与讨论，没有工具；`read` 只能用只读工具（读取、搜索、列目录、大纲）；`write` 可以读写文件、运行命令，需要批准的操作按会话的批准模式询问，计划模式下降为 `read`。
- 名称最多 24 个字，ASCII 部分只能是字母、数字、`-`、`_`，不能叫 `DeskCode`。
- 何时发言：需求里写了 `@名称` 时只请被点名的成员回答，DeskCode 不回答，除非也写了 `@DeskCode`；没有点名时，DeskCode 先完成这一轮，然后 `join` 为 `true` 的成员按顺序发言；`join` 以轮到成员发言时为准，DeskCode 回答期间关掉的成员这一轮不再发言。成员的回答里点名其他成员时，被点名者补充一次，每轮最多一次。
- 每位成员用自己的模型配置，读到的是写明作者的对话记录（过长时保留开头的需求和最近的内容），以及 DeskCode 本轮改动的 diff。成员的发言以用户消息的形式进入 DeskCode 的上下文，下一轮 DeskCode 能看到；发给 OpenAI 兼容接口时，与相邻的用户消息合并为一条。
- 成员修改的文件记在这一轮里，回退这一轮会一起还原。
- 成员随对话保存，恢复对话时一并恢复。

**会话与历史**：新会话在第一条需求时保存，标题取自需求。保存的对话在终端 TUI 里同样可见。同一段对话同一时间只能在一处继续：serve 打开它期间，终端打开会提示正在使用，反之 serve 恢复时返回 `409`。

### 讨论与审核

**讨论**：`POST /prompt` 带 `"discuss": {"rounds": 2, "members": ["main", "<成员 ID>", …]}`。`main` 是 DeskCode，共 2–8 位，`rounds` 为 1–3。每一轮里所有人同时发言；第二轮起能看到之前的发言。讨论期间没有人能改文件或运行命令。最后 DeskCode 收尾。

`discussion` 事件都带 `turn_id` 和 `type`：

| `type` | 其余字段 |
|---|---|
| `start` | `rounds`、`members[]`（`id`、`name`、`model`） |
| `round` | `round` |
| `text` / `activity` | `round`、`member_id`，以及新增的 `text` 或正在做的事 `activity` |
| `done` | `round`、`member_id`、`status`、完整的 `text` 或 `error` |
| `concluding`、`conclusion` | `conclusion` 带新增的 `text` |
| `end` | `status`（`done` / `failed` / `cancelled`）、完整的 `conclusion` |

会话快照的 `transcript` 里，一场讨论是一条 `role: "discussion"` 的记录，含 `members`、`statements[]` 和 `conclusion`。

**审核**：`POST /prompt` 带 `"review"`，值为某一轮的 `turn_id`、`"session"`（整段对话的改动）或 `"git"`（Git 未提交的改动）；`prompt` 里必须 `@` 一位成员。结论在 `member_turn` 的 `verdict` 里。由 `autofix` 触发的返工会发出带 `fix_round` 的 `user_message`。

**搜索**：`GET /api/search?q=` 在已保存的对话内容里查找。

## SSE 事件

每个事件都有 `id:`，按会话递增。每个会话保留最近 4096 条（最多 16 MB）。重连时带 `Last-Event-ID` 请求头（或 `?last_event_id=`）：能补上时只补发之后的事件，否则先发 `snapshot`。积压超过 32 MB 的客户端会被断开，重连后补发或收到快照，不会悄悄丢事件。

| 事件 | 内容 |
|---|---|
| `snapshot` | 完整快照（连接时、回退后） |
| `user_message` | `text`、`turn_id`、`attachments` |
| `update` | `{"session_id","update"}`，`update` 是 ACP 的 `SessionUpdate`：`agent_message_chunk`、`agent_thought_chunk`、`tool_call`、`tool_call_update`、`plan`、`current_mode_update`。成员发言期间，`update._meta.author` 是该成员的 ID |
| `permission_request` | `request_id`、`title`、`description`、`preview`、`tool_call_id`、`tool`、`kind`、`risk`（`read` / `edit` / `execute` / `network` / `desktop` / `other`）、`options[]`（ACP `PermissionOption`）；成员请求批准时带 `author` 和 `author_name` |
| `permission_resolved` | `request_id`、`allow`、`option` |
| `session_meta` | 会话摘要（有变化时推送） |
| `subagent` | `agent_id`、`agent`、`status`（`started` / `running` / `completed` / `failed` / `cancelled`）；开始时有 `prompt`、`background`、`readonly`、`branch`，进行中有 `step`、`tool`、`title`，结束时有 `summary`、`steps`、`tokens`、`usage` |
| `member_turn` | 一位成员说完：`turn_id`、`member_id`、`name`、`status`（`done` / `failed` / `skipped`），失败时有 `error`，审核时有 `verdict`（`pass` / `changes`） |
| `discussion` | 一场讨论的进展，见「讨论与审核」 |
| `context_compacted` | `summary` |
| `turn_done` | `turn_id`、`status`（`completed` / `plan_ready` / `cancelled` / `failed`）、`state`、`tokens`、`error`。有成员发言时，在最后一位成员说完后才推送；成员发言中停止，状态为 `cancelled` |
| `queue_cleared` | `dropped` |
| `session_closed` | 会话被关闭 |
| `chunk`、`assistant_text`、`tool_start`、`tool_end` | v1 事件，与 `update` 内容重复，供旧客户端使用 |

`tool_call` 的 `_meta.tool` 是工具名（如 `read_file`、`run_shell`），客户端可以据此用自己的语言写标题；`title` 是英文。

`tool_call_update` 的 `content`：编辑类工具是 `{"type":"diff","path","oldText","newText"}`（新文件的 `oldText` 为 `null`；单侧超过 256 KB 时改为统一 diff 文本），命令类是输出末尾的文本，失败时是错误说明。`_meta` 里有 `duration_ms`，以及按情况出现的 `exit_code`、`running`、`added`、`removed`、`truncated`、`denied`。
