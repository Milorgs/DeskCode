"""本地假模型服务器，供界面测试使用；不联网、不需要真实密钥。

兼容 OpenAI Chat Completions 的流式（SSE）与非流式请求：
- 用户消息里带 "echo" 且本轮还没有工具结果时，返回一次 run_shell 调用，用来测试审批面板；
- 带 "edit" 时返回一次 write_file 调用（新建 demo.py），用来测试 diff 预览；
- 带 "explore" 时一次返回三个只读调用（读文件、搜索、列目录），用来测试探索聚合；
- 带 "todo" 时返回一次 todo_write 调用，用来测试任务清单；
- 带 "think" 时先流式返回思考内容（reasoning_content）再回答；
- 带 "slow" 时缓慢流式返回约 30 秒，用来测试停止；
- 带 "linger" 时流式返回约 5 秒，用来测试窗口隐藏后对话继续进行；
- 带 "recall" 时复述它看到的第一条需求和需求条数，用来确认换模型后上下文还在；
- 成员（系统提示里写着受邀加入对话的 AI 成员）以「名称：……」作答；对话里最后一条
  需求带 "member-read" 时先读一次 README.md，用来测试成员的只读工具；
- 审核改动的成员给出结论：需求带 "review-fix" 时第一次「需要修改」，主 AI 按意见新建
  notes.md 之后「通过」；其他情况直接「通过」；
- 最后一条需求带 "fail-once" 时，同一条需求第一次返回 HTTP 403，之后正常回答，用来测试重试；
- 其他情况流式返回一段固定文字，用来测试流式显示、用时与词元统计。

用法：python3 -I tools/fake_model.py <端口文件>
启动后把实际监听的端口写进端口文件。
"""
import json
import re
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from socketserver import TCPServer


def call(call_id, name, arguments):
    return {"id": call_id, "type": "function",
            "function": {"name": name, "arguments": json.dumps(arguments, ensure_ascii=False)}}


# 带 "fail-once" 的需求里已经失败过一次的（按需求原文记）。
FAILED_ONCE = set()


def last_user_text(messages):
    last_user = next((m for m in reversed(messages) if m.get("role") == "user"), {})
    text = last_user.get("content") or ""
    if isinstance(text, list):
        text = " ".join(part.get("text", "") for part in text if isinstance(part, dict))
    return text


MEMBER_MARKERS = ("受邀加入这段对话的 AI 成员", "an AI member invited into this conversation")


def member_reply(messages):
    """成员发言：名称取自系统提示，需求取自它读到的对话记录里最后一条用户需求。"""
    system = next((m.get("content") or "" for m in messages if m.get("role") == "system"), "")
    if not isinstance(system, str) or not any(marker in system for marker in MEMBER_MARKERS):
        return None
    found = re.search(r"「([^」]+)」|'([^']+)'", system)
    name = (found.group(1) or found.group(2)) if found else "成员"
    task = next((m.get("content") or "" for m in messages if m.get("role") == "user"), "")
    if isinstance(task, list):
        task = " ".join(part.get("text", "") for part in task if isinstance(part, dict))
    current = task[max(task.rfind("[用户] "), task.rfind("[User] "), 0):]
    answered = bool(messages) and messages[-1].get("role") == "tool"
    if "「结论：通过」" in system or "“Verdict: pass”" in system:
        if "review-fix" in task and "审核意见修改" not in task:
            return "结论：需要修改\n\n1. `demo.py` 没有说明怎么用，补一份 notes.md。", None, None, 0.03
        return "结论：通过\n\n看过了，没有问题。", None, None, 0.03
    if "member-read" in current:
        if not answered:
            return None, [call("call_m1", "read_file", {"path": "README.md"})], None, 0.03
        return f"{name}：读过 README.md，没有问题。", None, None, 0.03
    return f"{name}：我看过了，这个方案可行。", None, None, 0.03


def reply_for(messages):
    """返回 (文字, 工具调用列表, 思考内容, 每块间隔秒数)。"""
    member = member_reply(messages)
    if member:
        return member
    text, calls = legacy_reply(messages)
    last_user = next((m for m in reversed(messages) if m.get("role") == "user"), {})
    prompt = last_user.get("content") or ""
    if isinstance(prompt, list):
        prompt = " ".join(part.get("text", "") for part in prompt if isinstance(part, dict))
    answered = bool(messages) and messages[-1].get("role") == "tool"
    if "explore" in prompt:
        if not answered:
            return None, [call("call_r1", "read_file", {"path": "README.md"}),
                          call("call_s1", "search_text", {"query": "greet", "path": "."}),
                          call("call_l1", "list_files", {"path": "."})], None, 0.05
        return "探索完成：README 说明了项目用途。", None, None, 0.05
    if "todo" in prompt:
        if not answered:
            return None, [call("call_t1", "todo_write", {"todos": [
                {"content": "阅读代码", "status": "completed"},
                {"content": "实现功能", "status": "in_progress"},
                {"content": "运行测试", "status": "pending"}]})], None, 0.05
        return "清单已更新。", None, None, 0.05
    if "think" in prompt:
        return "思考完毕，答案是 42。", None, "先想一想：题目要的是一个数字。再核对一遍。", 0.05
    if "slow" in prompt:
        return "慢慢写" * 300, None, None, 0.1
    if "linger" in prompt:
        return "后台照常写完。" * 21, None, None, 0.1
    if "recall" in prompt:
        users = [m for m in messages if m.get("role") == "user"]

        def text_of(message):
            content = message.get("content") or ""
            if isinstance(content, list):
                return " ".join(part.get("text", "") for part in content if isinstance(part, dict))
            return content

        first = text_of(users[0]) if users else ""
        return f"第一条需求是「{first}」，一共看到 {len(users)} 条需求。", None, None, 0.05
    return text, calls, None, 0.05


def legacy_reply(messages):
    last_user = next((m for m in reversed(messages) if m.get("role") == "user"), {})
    text = last_user.get("content") or ""
    if isinstance(text, list):
        text = " ".join(part.get("text", "") for part in text if isinstance(part, dict))
    answered = messages and messages[-1].get("role") == "tool"
    if "echo" in text and not answered:
        return None, {"id": "call_1", "type": "function",
                      "function": {"name": "run_shell", "arguments": json.dumps({"command": "echo hi"})}}
    if "edit" in text and not answered:
        # Ask to create a file so the approval panel shows its diff preview.
        content = "# 示例\n\ndef greet(name):\n    return f\"你好，{name}\"\n"
        return None, {"id": "call_2", "type": "function",
                      "function": {"name": "write_file", "arguments": json.dumps(
                          {"path": "demo.py", "content": content, "expected_sha256": None}, ensure_ascii=False)}}
    if "审核意见修改" in text and not answered:
        return None, {"id": "call_3", "type": "function",
                      "function": {"name": "write_file", "arguments": json.dumps(
                          {"path": "notes.md", "content": "# 用法\n\ngreet(name)\n", "expected_sha256": None}, ensure_ascii=False)}}
    if answered:
        return "命令已执行，输出是 hi。", None
    if "markdown" in text:
        return ("## 项目结构\n\n"
                "这个项目是一个 **C++20** 终端助手，入口在 `src/main.cpp`。\n\n"
                "- `src/agent.cpp`：模型与工具循环\n"
                "- `src/files.cpp`：文件读写、搜索与编辑\n"
                "- `src/ui.cpp`：终端排版\n\n"
                "```sh\nmake -j8 && make test\n```\n\n"
                "> 修改界面后请在真实终端里截图确认。\n"), None
    return "这是本地假模型的回复：收到「" + text[:40] + "」。用于测试流式显示。", None


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        body = json.dumps({"data": [{"id": "fake-model"}]}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        length = int(self.headers.get("Content-Length") or 0)
        request = json.loads(self.rfile.read(length) or b"{}")
        latest = last_user_text(request.get("messages") or [])
        if "fail-once" in latest and latest not in FAILED_ONCE:
            # 403 is not retried by desk (400 gets one retry without optional fields).
            FAILED_ONCE.add(latest)
            body = json.dumps({"error": {"message": "fake model: forbidden once"}}).encode()
            self.send_response(403)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        text, calls, reasoning, delay = reply_for(request.get("messages") or [])
        if calls and not isinstance(calls, list):
            calls = [calls]
        usage = {"prompt_tokens": 1200, "completion_tokens": 80, "total_tokens": 1280}
        if not request.get("stream"):
            message = {"role": "assistant", "content": text}
            if reasoning:
                message["reasoning_content"] = reasoning
            if calls:
                message["tool_calls"] = calls
            body = json.dumps({"choices": [{"message": message, "finish_reason": "tool_calls" if calls else "stop"}],
                               "usage": usage}).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.end_headers()

        def send(obj):
            self.wfile.write(b"data: " + json.dumps(obj, ensure_ascii=False).encode() + b"\n\n")
            self.wfile.flush()

        try:
            time.sleep(0.8)
            if reasoning:
                for i in range(0, len(reasoning), 4):
                    send({"choices": [{"index": 0, "delta": {"reasoning_content": reasoning[i:i + 4]}}]})
                    time.sleep(delay)
            if calls:
                send({"choices": [{"index": 0, "delta": {"tool_calls": [dict(c, index=i) for i, c in enumerate(calls)]}}]})
                send({"choices": [{"index": 0, "delta": {}, "finish_reason": "tool_calls"}], "usage": usage})
            else:
                for i in range(0, len(text), 3):
                    send({"choices": [{"index": 0, "delta": {"content": text[i:i + 3]}}]})
                    time.sleep(delay)
                send({"choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}], "usage": usage})
            self.wfile.write(b"data: [DONE]\n\n")
        except (BrokenPipeError, ConnectionResetError):
            # The client stopped the request (the user pressed stop).
            pass


class Server(ThreadingHTTPServer):
    def server_bind(self):
        # HTTPServer 会反查主机名，在 macOS 上可能等上几十秒；这里用不到它。
        TCPServer.server_bind(self)
        self.server_name, self.server_port = self.server_address[:2]


def main():
    server = Server(("127.0.0.1", 0), Handler)
    with open(sys.argv[1], "w") as handle:
        handle.write(str(server.server_address[1]))
    server.serve_forever()


if __name__ == "__main__":
    main()
