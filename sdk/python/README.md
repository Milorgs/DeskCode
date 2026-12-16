# DeskCode Python SDK (`deskcode`)

[中文](#中文) · [English](#english)

---

## 中文

`deskcode` 是 DeskCode（`desk`）的零外部依赖 Python SDK（仅使用 Python 标准库，支持 Python 3.9+），提供两种调用方式：

1. **单次运行（`run` / `arun`）**：封装 `desk --json -p -`，返回结构化的 `RunResult`（状态、回复、词元拆分、费用、工具轨迹），并对异常输出中的 API Key 自动脱敏。
2. **流式会话（`DeskAgent` / `AsyncDeskAgent`）**：通过 **Agent Client Protocol（`desk acp`）** 维护常驻会话，实时接收流式文本分片、工具调用、文件 Diff、任务清单（`plan`）事件，并通过 Python 回调控制每次工具权限审批或中途取消。
3. **共享会话（`DeskServeClient`）**：连接正在运行的 `desk serve`，与桌面端、网页控制台和 `desk attach` 共用会话。

### 安装

```sh
pip install ./sdk/python
# 或可编辑安装：
pip install -e ./sdk/python
```

（需已安装 `desk` 并位于 `PATH`，或通过 `desk_path="/path/to/desk"` 指定。）

### 1. 单次无头调用（`run` / `arun`）

```python
import deskcode

res = deskcode.run(
    "运行测试并修复失败项",
    cwd="/path/to/project",
    approval="edit",          # "ask" | "edit" | "full"
    max_steps=30,
    # 可选：覆盖当前配置的模型参数
    # model="deepseek-chat",
    # base_url="https://api.deepseek.com",
    # api_key="sk-...",
)

if res.ok:
    print(res.reply)
    print(f"tokens={res.tokens} (in={res.usage.input}, out={res.usage.output}, cache={res.usage.cache_read})")
else:
    print("未完成:", res.status, res.error)
```

异步版本参数完全一致：

```python
res = await deskcode.arun("梳理项目架构", cwd=".", plan=True)
```

### 2. ACP 流式多轮会话（`DeskAgent` / `AsyncDeskAgent`）

```python
from deskcode import DeskAgent, TextChunk, ToolCall, ToolCallUpdate, PlanUpdate, allow_reads_only

def approve(req):
    # 自定义审批策略：允许只读与文件编辑，拦截危险命令
    if req.tool_call.kind in ("read", "search", "think", "edit"):
        return req.option("allow_once", "allow_always")
    return req.option("reject_once")

with DeskAgent(on_permission=approve) as agent:
    session = agent.new_session(cwd=".", mode="ask")  # "ask" | "edit" | "full" | "plan"

    for event in session.prompt("检查 src/ 下的潜在空指针问题并修复", resources=["README.md"]):
        if isinstance(event, TextChunk):
            print(event.text, end="", flush=True)
        elif isinstance(event, ToolCall):
            print(f"\n[工具] {event.title} ({event.kind})")
        elif isinstance(event, ToolCallUpdate) and event.diffs:
            for d in event.diffs:
                print(f"\n[修改文件] {d.path}")
        elif isinstance(event, PlanUpdate):
            for item in event.entries:
                print(f"  - [{item.status}] {item.content}")

    # 同一会话继续追问（保留上下文）
    turn = session.send("再补一个对应的回归测试")
    print("\n完成原因:", turn.stop_reason)
```

内置权限策略：`allow_all`、`reject_all`（默认）、`allow_reads_only`。同样提供 `AsyncDeskAgent`（`async with AsyncDeskAgent(...) as agent:`）。

推理内容以 `ThoughtChunk` 事件推送；`ToolCallUpdate.meta` 里有 `exit_code`、`duration_ms`、`added`、`removed` 等细节。

### 3. 连接 `desk serve`（`DeskServeClient`）

```python
from deskcode import DeskServeClient

client = DeskServeClient("http://127.0.0.1:7890", token="...")
session = client.create_session(cwd=".", mode="ask")
sid = session["id"]
turn = None

def ask():
    global turn
    turn = client.send_prompt(sid, "修复测试失败", attachments=[client.file_attachment("tests/test_app.py")])["turn_id"]

for frame in client.stream_frames(sid, on_ready=ask):
    if frame.name == "permission_request":
        client.approve(sid, request_id=frame.data["request_id"], option="reject", feedback="先别改测试文件")
    elif frame.update.get("sessionUpdate") == "agent_message_chunk":
        print(frame.update["content"]["text"], end="", flush=True)
    elif frame.name == "turn_done":
        break

print(client.changes(sid))                  # 本会话改过的文件
client.rewind(sid, turn)                    # 撤回这一轮（同时还原文件）
```

几个 AI 一起讨论，再请其中一位审核改动：

```python
critic = client.add_member(sid, "评审", profile="另一个模型配置", review=True, autofix=True)
client.discuss(sid, "登录接口要不要加限流？", ["main", critic["id"]], rounds=2)   # 进展在 discussion 事件里
client.send_prompt(sid, "@评审 看看这些改动", review="session")                  # 结论在 member_turn 的 verdict 里
client.search("限流")                                                          # 在保存的对话内容里找
```

断线后用 `stream_frames(sid, last_event_id=上次的 frame.id)` 接着收。会话会存入对话历史：`list_history()`、`resume_session(对话 ID)`、`rename_session()`、`close_session(forget=True)`。模型配置可以不经终端管理：`provider_presets()`、`list_models()`、`save_provider()`、`delete_provider()`、`set_active_provider()`；响应里不带密钥。接口说明见仓库的 `docs/serve-protocol.md`。

### 本地测试

```sh
make -j"$(nproc)" build/desk
PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=sdk/python/src python3 -m unittest discover -s sdk/python/tests -v
```

---

## English

`deskcode` is the zero-dependency Python SDK (Python 3.9+ standard library only) for DeskCode (`desk`), offering both:

1. **One-shot headless runs (`run` / `arun`)** wrapping `desk --json -p -` into a typed `RunResult` (`status`, `reply`, split `usage`, `tools` trace) with automatic API-key redaction on errors.
2. **Interactive streaming sessions (`DeskAgent` / `AsyncDeskAgent`)** over the **Agent Client Protocol (`desk acp`)**, streaming `TextChunk`, `ToolCall`, `ToolCallUpdate` (including `DiffContent` and LSP diagnostics summaries), `PlanUpdate`, custom `on_permission` callbacks, and `session.cancel()`.

### Install

```sh
pip install ./sdk/python
```

### One-shot run

```python
import deskcode

result = deskcode.run("Run the test suite and fix failures", cwd=".", approval="edit")
if result.ok:
    print(result.reply)
```

### Streaming ACP session

```python
from deskcode import DeskAgent, TextChunk, allow_all

with DeskAgent(on_permission=allow_all) as agent:
    session = agent.new_session(cwd=".", mode="edit")
    for event in session.prompt("Summarize this repository", resources=["README_EN.md"]):
        if isinstance(event, TextChunk):
            print(event.text, end="", flush=True)
```

Reasoning arrives as `ThoughtChunk` events, and `ToolCallUpdate.meta` holds `exit_code`, `duration_ms`, `added`, `removed` and similar details.

### `desk serve` client

```python
from deskcode import DeskServeClient

client = DeskServeClient("http://127.0.0.1:7890", token="...")
sid = client.create_session(cwd=".", mode="edit")["id"]
for frame in client.stream_frames(sid, on_ready=lambda: client.send_prompt(sid, "Fix the failing test")):
    if frame.update.get("sessionUpdate") == "agent_message_chunk":
        print(frame.update["content"]["text"], end="", flush=True)
    elif frame.name == "turn_done":
        break
```

Reconnect with `stream_frames(sid, last_event_id=frame.id)`. Sessions are saved: `list_history()`, `resume_session(conversation_id)`, `rewind()`, `compact()`, `set_model()`, `changes()`, `git_status()` and `close_session(forget=True)` cover the rest. Model configurations can be managed without a terminal: `provider_presets()`, `list_models()`, `save_provider()`, `delete_provider()` and `set_active_provider()`; responses never carry keys. See `docs/serve-protocol.md` in the repository.

### Tests

```sh
make -j"$(nproc)" build/desk
PYTHONDONTWRITEBYTECODE=1 PYTHONPATH=sdk/python/src python3 -m unittest discover -s sdk/python/tests -v
```
