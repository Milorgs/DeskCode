"""演示用的脚本模型：录制介绍视频和检查界面时使用，不联网、不需要密钥。

它按预先写好的剧本回答，所以画面里的程序是真实的，模型的话不是：
- 三个模型名 demo-a、demo-b、demo-c，同一个问题各有各的看法；
- 讨论：第一轮各自发言，第二轮互相回应，最后由主 AI 给出结论；
- 动手：读文件、改 src/login.py 和它的测试、运行测试；
- 审核：第一次指出一个真实存在的漏洞，改完之后通过；
- /parallel 的每一条任务各写各的文件。

用法：python3 -I tools/demo_model.py <端口文件> [每个字的秒数] [开口前等待的倍数]
"""
import hashlib
import json
import re
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from socketserver import TCPServer

PACE = 0.018
WAIT = 1.0

LOGIN_OLD = '''"""登录：检查密码，发会话令牌。"""
import hashlib
import secrets

USERS = {"ada": hashlib.sha256(b"lovelace").hexdigest()}


def login(name, password):
    digest = hashlib.sha256(password.encode()).hexdigest()
    if USERS.get(name) != digest:
        return None
    return secrets.token_hex(16)
'''

LOGIN_V1 = '''"""登录：检查密码，发会话令牌；连续失败会暂时锁住。"""
import hashlib
import secrets
import time

USERS = {"ada": hashlib.sha256(b"lovelace").hexdigest()}
LIMIT = 5
WINDOW = 300

_failures = {}


def locked(name, now=None):
    now = time.time() if now is None else now
    recent = [at for at in _failures.get(name, []) if now - at < WINDOW]
    return len(recent) >= LIMIT


def login(name, password, now=None):
    now = time.time() if now is None else now
    if locked(name, now):
        return None
    digest = hashlib.sha256(password.encode()).hexdigest()
    if USERS.get(name) != digest:
        _failures.setdefault(name, []).append(now)
        return None
    _failures.pop(name, None)
    return secrets.token_hex(16)
'''

LOGIN_V2 = LOGIN_V1.replace('''_failures = {}
''', '''_failures = {}


def _recent(name, now):
    """五分钟内的失败时间；顺便丢掉更早的，字典不会越积越大。"""
    recent = [at for at in _failures.get(name, []) if now - at < WINDOW]
    if recent:
        _failures[name] = recent
    else:
        _failures.pop(name, None)
    return recent
''').replace('''    recent = [at for at in _failures.get(name, []) if now - at < WINDOW]
    return len(recent) >= LIMIT
''', '''    return len(_recent(name, now)) >= LIMIT
''').replace('''    if USERS.get(name) != digest:
        _failures''', '''    if not secrets.compare_digest(USERS.get(name, ""), digest):
        _failures''')

TEST_LOGIN = '''import unittest

from login import LIMIT, WINDOW, login


class LoginTest(unittest.TestCase):
    def test_locks_after_repeated_failures(self):
        for second in range(LIMIT):
            self.assertIsNone(login("ada", "wrong", now=second))
        self.assertIsNone(login("ada", "lovelace", now=LIMIT))
        self.assertIsNotNone(login("ada", "lovelace", now=LIMIT + WINDOW))
'''
RUN_TESTS = "PYTHONPATH=src python3 -m unittest discover -s tests"

OPENING = {
    "demo-a": "**支持加限流，但别只按 IP。**\n\n同一个办公室常常共用一个出口 IP，按 IP 会误伤一大片。我主张按「账号」计数：五分钟内失败 5 次就锁住。\n\n最担心的：有人故意输错，把别人的账号锁死。",
    "demo-b": "**先做最小的一版。**\n\n- 一个函数、一个字典就够，不引入 Redis\n- 阈值和时间窗口写成常量，方便以后改\n- 必须有测试：第 5 次之后正确密码也进不去，窗口过了能恢复\n\n风险在内存：失败记录要能自己清掉。",
    "demo-c": "**从用户角度看，提示语最重要。**\n\n锁住时如果只说「密码错误」，真正的用户会一直试下去。\n\n建议先不区分「账号不存在」和「密码错」，避免被人拿来试探账号。",
}
SECOND = {
    "demo-a": "同意先做字典版。关于锁死别人的账号：五分钟自动解锁，代价可以接受。\n\n补一条：比较密码摘要要用**固定时间比较**，现在的 `!=` 会泄露信息。",
    "demo-b": "同意按账号计数，字典的键就用账号名。\n\n赞成加固定时间比较，只多一行 `secrets.compare_digest`。提示语放到下一步，这次不碰界面。",
    "demo-c": "没有反对意见。提示语可以下一步再做，但接口要留出口：`locked(name)` 单独成一个函数，界面才问得到。",
}
CONCLUSION = (
    "### 结论\n按账号限流：五分钟内失败 5 次，锁住到窗口过去为止，用内存字典实现。\n\n"
    "### 共识\n- 不按 IP，避免误伤\n- `locked()` 单独成函数，留给界面用\n- 摘要比较改成固定时间\n\n"
    "### 分歧\n没有。提示语留到下一步。\n\n"
    "### 下一步\n1. 修改 `src/login.py`\n2. 给锁定和恢复补测试\n3. 跑一遍测试\n"
)
REVIEW_CHANGES = (
    "结论：需要修改\n\n"
    "1. `src/login.py` 的 `_failures` 只增不减：过期的失败记录一直留着，长期运行会越积越多。查询时顺手丢掉窗口之外的记录。\n"
    "2. 讨论里说好的固定时间比较没有做，`USERS.get(name) != digest` 还在。改用 `secrets.compare_digest`。"
)
REVIEW_PASS = "结论：通过\n\n过期记录会在查询时清掉，摘要比较也改成了固定时间。测试覆盖了锁定和恢复两种情况。"

PARALLEL = {
    "README": ("README.md", "# 登录示例\n\n## 运行\n\n```sh\nPYTHONPATH=src python3 -m unittest discover -s tests\n```\n\n连续输错 5 次密码会锁定五分钟。\n", "补上了运行方式和锁定规则。"),
    "测试": ("tests/test_tokens.py", "import unittest\n\nfrom login import login\n\n\nclass TokenTest(unittest.TestCase):\n    def test_tokens_differ(self):\n        self.assertNotEqual(login(\"ada\", \"lovelace\"), login(\"ada\", \"lovelace\"))\n", "新增一条测试：每次登录的令牌都不同。"),
    "类型": ("src/types.py", "from typing import Optional, Protocol\n\n\nclass Login(Protocol):\n    def __call__(self, name: str, password: str) -> Optional[str]: ...\n", "加了登录函数的类型声明。"),
}


def digest(text):
    return hashlib.sha256(text.encode()).hexdigest()


def text_of(message):
    content = message.get("content") or ""
    if isinstance(content, list):
        return " ".join(part.get("text", "") for part in content if isinstance(part, dict))
    return content


def tool(name, **arguments):
    return {"name": name, "arguments": json.dumps(arguments, ensure_ascii=False)}


class Story:
    """剧本走到哪里了：审核过几次。"""
    lock = threading.Lock()
    reviews = 0


def steps_done(messages):
    """这一轮已经有几个工具结果。"""
    count = 0
    for message in reversed(messages):
        if message.get("role") == "user":
            break
        count += message.get("role") == "tool"
    return count


def work(messages, plan, closing):
    done = steps_done(messages)
    return (None, plan[done]) if done < len(plan) else (closing, None)


def answer(request):
    model = request.get("model") or "demo-a"
    messages = request.get("messages") or []
    system = "\n".join(text_of(m) for m in messages if m.get("role") == "system")
    latest = next((text_of(m) for m in reversed(messages) if m.get("role") == "user"), "")
    everything = "\n".join(text_of(m) for m in messages)
    if "请你收尾这次讨论" in latest or "Close this discussion" in latest:
        return CONCLUSION, None
    if "讨论开始" in latest or "The discussion starts" in latest:
        return OPENING.get(model, OPENING["demo-a"]), None
    if "讨论进入第" in latest or "of the discussion" in latest:
        return SECOND.get(model, SECOND["demo-a"]), None
    if "「结论：通过」" in system or "“Verdict: pass”" in system:
        if steps_done(messages) == 0 and request.get("tools"):
            return None, tool("read_file", path="src/login.py")
        with Story.lock:
            Story.reviews += 1
            first = Story.reviews == 1
        return (REVIEW_CHANGES if first else REVIEW_PASS), None
    if "coding subagent" in latest or "coding subagent" in everything:
        task = latest if "Task:" in latest else everything
        for word, (path, content, closing) in PARALLEL.items():
            if word in task.split("Task:")[-1]:
                return work(messages, [tool("list_files", path="."), tool("write_file", path=path, content=content, expected_sha256=None)], closing)
    if "审核意见修改" in latest:
        return work(messages, [
            tool("read_file", path="src/login.py"),
            tool("write_file", path="src/login.py", content=LOGIN_V2, expected_sha256=digest(LOGIN_V1)),
            tool("run_shell", command=RUN_TESTS),
        ], "两处都改好了：\n\n- 查询失败次数时会丢掉窗口之外的记录，字典不会再越积越大\n- 摘要比较换成了 `secrets.compare_digest`\n\n测试通过。")
    if "按讨论的结论" in latest:
        return work(messages, [
            tool("read_file", path="src/login.py"),
            tool("write_file", path="src/login.py", content=LOGIN_V1, expected_sha256=digest(LOGIN_OLD)),
            tool("write_file", path="tests/test_login.py", content=TEST_LOGIN, expected_sha256=None),
            tool("run_shell", command=RUN_TESTS),
        ], "按结论做好了：\n\n- `login()` 按账号计数，五分钟内失败 5 次就锁住\n- `locked()` 单独成函数，界面可以直接问\n- 新增一条测试，覆盖锁定和自动恢复\n\n测试通过。")
    return "好的，我看过了。这个项目有一个登录模块 `src/login.py`，你可以直接说要改什么。", None


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, kind, body):
        self.send_response(200)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.reply("application/json", json.dumps({"data": [{"id": name} for name in OPENING]}).encode())

    def do_POST(self):
        request = json.loads(self.rfile.read(int(self.headers.get("Content-Length") or 0)) or b"{}")
        text, call = answer(request)
        usage = {"prompt_tokens": 900, "completion_tokens": 140, "total_tokens": 1040}
        calls = [{"id": "call_" + hashlib.sha1(str(time.time()).encode()).hexdigest()[:10], "type": "function", "function": call}] if call else None
        if not request.get("stream"):
            message = {"role": "assistant", "content": text, **({"tool_calls": calls} if calls else {})}
            self.reply("application/json", json.dumps({"choices": [{"message": message, "finish_reason": "tool_calls" if calls else "stop"}], "usage": usage}).encode())
            return
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.end_headers()

        def send(delta, finish=None):
            event = {"choices": [{"index": 0, "delta": delta, **({"finish_reason": finish} if finish else {})}]}
            if finish:
                event["usage"] = usage
            self.wfile.write(b"data: " + json.dumps(event, ensure_ascii=False).encode() + b"\n\n")
            self.wfile.flush()

        try:
            time.sleep(WAIT * (0.5 + 0.35 * (sum(map(ord, request.get("model") or "")) % 3)))
            if calls:
                send({"tool_calls": [dict(calls[0], index=0)]})
                send({}, "tool_calls")
            else:
                for piece in re.findall(r"[A-Za-z0-9_.]+|\s+|.", text, re.S):
                    send({"content": piece})
                    time.sleep(PACE)
                send({}, "stop")
            self.wfile.write(b"data: [DONE]\n\n")
        except (BrokenPipeError, ConnectionResetError):
            pass


class Server(ThreadingHTTPServer):
    def server_bind(self):
        # HTTPServer 会反查主机名，在 macOS 上可能等上几十秒；这里用不到它。
        TCPServer.server_bind(self)
        self.server_name, self.server_port = self.server_address[:2]


def main():
    global PACE, WAIT
    if len(sys.argv) > 2:
        PACE = float(sys.argv[2])
    if len(sys.argv) > 3:
        WAIT = float(sys.argv[3])
    server = Server(("127.0.0.1", 0), Handler)
    with open(sys.argv[1], "w") as handle:
        handle.write(str(server.server_address[1]))
    server.serve_forever()


if __name__ == "__main__":
    main()
