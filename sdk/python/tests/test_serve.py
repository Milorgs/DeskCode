"""Integration test for DeskServeClient against real ``./build/desk serve``."""
from __future__ import annotations

import json
import os
import subprocess
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from deskcode import DeskError, DeskServeClient

REPO_ROOT = Path(__file__).resolve().parents[3]
DESK_BIN = REPO_ROOT / "build" / "desk"


class _FakeModelHandler(BaseHTTPRequestHandler):
    def log_message(self, *args: object) -> None:
        pass

    def do_POST(self) -> None:
        length = int(self.headers.get("Content-Length") or 0)
        _ = self.rfile.read(length)
        payload = json.dumps({
            "choices": [{
                "index": 0,
                "message": {"role": "assistant", "content": "SDK_SERVE_HELLO"},
                "finish_reason": "stop",
            }],
            "usage": {"prompt_tokens": 12, "completion_tokens": 4, "total_tokens": 16},
        }).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)


@unittest.skipUnless(DESK_BIN.is_file() and os.access(DESK_BIN, os.X_OK), "build/desk not built")
class TestDeskServeClient(unittest.TestCase):
    def test_shared_session_over_http_and_sse(self) -> None:
        model_srv = ThreadingHTTPServer(("127.0.0.1", 0), _FakeModelHandler)
        model_thr = threading.Thread(target=model_srv.serve_forever, daemon=True)
        model_thr.start()
        try:
            with tempfile.TemporaryDirectory(prefix="desk-sdk-serve-") as tmp:
                tmp_path = Path(tmp)
                port_file = tmp_path / "serve.port"
                env = {k: v for k, v in os.environ.items() if not k.startswith("DESK_")}
                env.update(
                    XDG_CONFIG_HOME=str(tmp_path / "cfg"),
                    XDG_STATE_HOME=str(tmp_path / "state"),
                    DESK_NO_LSP="1",
                    DESK_NO_USER_SKILLS="1",
                    DESK_API_TYPE="openai",
                    DESK_BASE_URL=f"http://127.0.0.1:{model_srv.server_port}/v1",
                    DESK_MODEL="fake-model",
                    DESK_API_KEY="fake-sdk-key",
                )
                proc = subprocess.Popen(
                    [
                        str(DESK_BIN),
                        "--workspace", str(tmp_path),
                        "serve", "--port", "0", "--token", "sdk-tok",
                        "--port-file", str(port_file),
                    ],
                    env=env,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
                try:
                    deadline = time.monotonic() + 8.0
                    port = 0
                    while time.monotonic() < deadline and port <= 0:
                        if port_file.is_file():
                            txt = port_file.read_text(encoding="utf-8").strip()
                            if txt.isdigit():
                                port = int(txt)
                        if port <= 0:
                            time.sleep(0.03)
                    self.assertGreater(port, 0)

                    unauth = DeskServeClient(f"http://127.0.0.1:{port}")
                    with self.assertRaises(DeskError):
                        unauth.list_sessions()

                    client = DeskServeClient(f"http://127.0.0.1:{port}", token="sdk-tok")
                    health = client.health()
                    self.assertTrue(health.get("ok"))

                    created = client.create_session(mode="full", no_net=True)
                    sid = created["id"]
                    self.assertTrue(created.get("no_net"))

                    events = []
                    for ev_name, data in client.stream_events(
                        sid,
                        on_ready=lambda: client.send_prompt(sid, "Say hello from SDK"),
                    ):
                        events.append((ev_name, data))
                        if ev_name == "turn_done":
                            break

                    names = [e[0] for e in events]
                    self.assertIn("snapshot", names)
                    self.assertIn("turn_done", names)
                    snap = client.get_session(sid)
                    texts = [m["text"] for m in snap.get("transcript", [])]
                    self.assertIn("SDK_SERVE_HELLO", texts)
                finally:
                    proc.terminate()
                    proc.wait(timeout=5)
        finally:
            model_srv.shutdown()
            model_srv.server_close()


class _ScriptedModelHandler(BaseHTTPRequestHandler):
    """Writes ``sdk.txt`` when asked to, then answers in text."""

    def log_message(self, *args: object) -> None:
        pass

    def do_POST(self) -> None:
        length = int(self.headers.get("Content-Length") or 0)
        body = json.loads(self.rfile.read(length) or b"{}")
        messages = body.get("messages") or []
        latest = next((json.dumps(m) for m in reversed(messages) if m.get("role") == "user"), "")
        after_tool = bool(messages) and messages[-1].get("role") == "tool"
        message: dict = {"role": "assistant", "content": "SDK_V2_DONE"}
        finish = "stop"
        if "WRITE_IT" in latest and not after_tool:
            message = {"role": "assistant", "content": None, "tool_calls": [{
                "id": "call-sdk", "type": "function",
                "function": {"name": "write_file",
                             "arguments": json.dumps({"path": "sdk.txt", "content": "sdk\n", "expected_sha256": None})},
            }]}
            finish = "tool_calls"
        payload = json.dumps({
            "choices": [{"index": 0, "message": message, "finish_reason": finish}],
            "usage": {"prompt_tokens": 12, "completion_tokens": 4, "total_tokens": 16},
        }).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)


@unittest.skipUnless(DESK_BIN.is_file() and os.access(DESK_BIN, os.X_OK), "build/desk not built")
class TestServeProtocolV2(unittest.TestCase):
    def test_history_events_and_rewind(self) -> None:
        model_srv = ThreadingHTTPServer(("127.0.0.1", 0), _ScriptedModelHandler)
        threading.Thread(target=model_srv.serve_forever, daemon=True).start()
        try:
            with tempfile.TemporaryDirectory(prefix="desk-sdk-v2-") as tmp:
                tmp_path = Path(tmp).resolve()
                work = tmp_path / "work"
                work.mkdir()
                port_file = tmp_path / "serve.port"
                env = {k: v for k, v in os.environ.items() if not k.startswith("DESK_")}
                env.update(
                    XDG_CONFIG_HOME=str(tmp_path / "cfg"),
                    XDG_STATE_HOME=str(tmp_path / "state"),
                    DESK_NO_LSP="1",
                    DESK_NO_USER_SKILLS="1",
                    DESK_API_TYPE="openai",
                    DESK_BASE_URL=f"http://127.0.0.1:{model_srv.server_port}/v1",
                    DESK_MODEL="fake-model",
                    DESK_API_KEY="fake-sdk-key",
                    DESK_SERVE_TOKEN="sdk-v2-token",
                )
                proc = subprocess.Popen(
                    [str(DESK_BIN), "--no-sandbox", "--workspace", str(work),
                     "serve", "--port", "0", "--port-file", str(port_file)],
                    env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                )
                try:
                    deadline = time.monotonic() + 8.0
                    port = 0
                    while time.monotonic() < deadline and port <= 0:
                        if port_file.is_file() and port_file.read_text(encoding="utf-8").strip().isdigit():
                            port = int(port_file.read_text(encoding="utf-8").strip())
                        else:
                            time.sleep(0.03)
                    self.assertGreater(port, 0)
                    client = DeskServeClient(f"http://127.0.0.1:{port}", token="sdk-v2-token")
                    self.assertEqual(client.health().get("protocol"), 2)

                    created = client.create_session(cwd=str(work), mode="ask", title="SDK v2")
                    sid, cid = created["id"], created["conversation_id"]
                    turns: list = []
                    frames: list = []

                    def ask() -> None:
                        turns.append(client.send_prompt(sid, "WRITE_IT now")["turn_id"])

                    for frame in client.stream_frames(sid, on_ready=ask):
                        frames.append(frame)
                        if frame.name == "permission_request":
                            self.assertIn("allow_always", [o["optionId"] for o in frame.data["options"]])
                            client.approve(sid, request_id=frame.data["request_id"], option="allow_always")
                        if frame.name == "turn_done":
                            self.assertEqual(frame.data.get("turn_id"), turns[0])
                            break
                    ids = [f.id for f in frames]
                    self.assertEqual(ids, sorted(ids))
                    kinds = [f.update.get("sessionUpdate") for f in frames if f.name == "update"]
                    for kind in ("tool_call", "tool_call_update", "current_mode_update", "agent_message_chunk"):
                        self.assertIn(kind, kinds)
                    diffs = [c for f in frames if f.update.get("sessionUpdate") == "tool_call_update"
                             for c in f.update.get("content", []) if c.get("type") == "diff"]
                    self.assertEqual(diffs[0]["newText"], "sdk\n")
                    self.assertEqual((work / "sdk.txt").read_text(encoding="utf-8"), "sdk\n")

                    changes = client.changes(sid)
                    self.assertEqual((changes[0]["path"], changes[0]["status"], changes[0]["added"]), ("sdk.txt", "added", 1))
                    self.assertIn("+sdk", client.changes(sid, "sdk.txt")[0]["diff"])
                    self.assertIn("sdk.txt", client.complete_files(sid, "sdk"))
                    self.assertIn(cid, [c["id"] for c in client.list_history(str(work))])
                    self.assertEqual(client.rename_session(sid, "Renamed")["title"], "Renamed")
                    member = client.add_member(sid, "Critic", permission="chat", join=False)
                    self.assertEqual((member["name"], member["profile"], member["join"]), ("Critic", created["profile"], False))
                    self.assertTrue(client.update_member(sid, member["id"], join=True)["join"])
                    self.assertIn(member["id"], [m["id"] for m in client.get_session(sid)["members"]])
                    with self.assertRaises(DeskError):
                        client.add_member(sid, "critic")
                    with self.assertRaises(DeskError):
                        client.skip_member(sid, member["id"])  # not waiting to speak
                    with self.assertRaises(ValueError):
                        client.update_member(sid, member["id"], role="x")
                    reviewer = client.update_member(sid, member["id"], review=True, autofix=True)
                    self.assertTrue(reviewer["review"] and reviewer["autofix"])
                    with self.assertRaises(DeskError):
                        client.discuss(sid, "alone?", ["main"])  # takes two
                    with self.assertRaises(DeskError):
                        client.send_prompt(sid, "look", review="session")  # names nobody
                    for frame in client.stream_frames(
                            sid, on_ready=lambda: client.discuss(sid, "which way?", ["main", member["id"]], rounds=1)):
                        if frame.name == "discussion" and frame.data.get("type") == "end":
                            break
                    self.assertEqual([e["role"] for e in client.get_session(sid)["transcript"]][-1], "discussion")
                    self.assertIn(cid, [hit["id"] for hit in client.search("which way?")])
                    self.assertTrue(client.remove_member(sid, member["id"])["removed"])
                    self.assertEqual(client.get_session(sid)["members"], [])
                    self.assertNotIn("fake-sdk-key", json.dumps(client.providers()))
                    presets = {p["id"]: p for p in client.provider_presets()}
                    self.assertFalse(presets["ollama"]["needs_key"])
                    saved = client.save_provider("sdk-extra", "openai", "http://127.0.0.1:11434/v1", "llama3", preset="ollama")
                    self.assertEqual((saved["provider"]["name"], saved["provider"]["has_key"]), ("sdk-extra", True))
                    self.assertNotIn('"ollama"', json.dumps(saved["provider"]))  # the key is never echoed
                    self.assertEqual(client.set_active_provider("sdk-extra")["active"], "sdk-extra")
                    remaining = client.delete_provider("sdk-extra")["active"]
                    self.assertNotEqual(remaining, "sdk-extra")
                    with self.assertRaises(DeskError):
                        client.delete_provider("sdk-extra")

                    replayed = []
                    for frame in client.stream_frames(sid, last_event_id=frames[1].id):
                        replayed.append(frame)
                        if frame.name == "turn_done":
                            break
                    self.assertEqual(replayed[0].id, frames[1].id + 1)

                    rewound = client.rewind(sid, turns[0])
                    self.assertEqual(rewound["prompt"], "WRITE_IT now")
                    self.assertFalse((work / "sdk.txt").exists())
                    with self.assertRaises(DeskError):
                        client.rewind(sid, "0" * 32)

                    self.assertTrue(client.close_session(sid, forget=True)["forgotten"])
                    self.assertNotIn(cid, [c["id"] for c in client.list_history(str(work))])
                finally:
                    proc.terminate()
                    _, err = proc.communicate(timeout=5)
                    self.assertNotIn(b"sdk-v2-token", err)
        finally:
            model_srv.shutdown()
            model_srv.server_close()


if __name__ == "__main__":
    unittest.main()
