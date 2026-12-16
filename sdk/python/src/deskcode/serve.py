"""Zero-dependency HTTP + SSE client for ``desk serve`` shared sessions (protocol 2)."""
from __future__ import annotations

import base64
import json
import os
import urllib.error
import urllib.parse
import urllib.request
from dataclasses import dataclass, field
from typing import Any, Callable, Dict, Iterator, List, Optional, Sequence, Tuple

from ._errors import DeskError


@dataclass
class ServeEvent:
    """One server-sent event: its id (for reconnecting), name and JSON payload."""
    id: Optional[int]
    name: str
    data: Dict[str, Any] = field(default_factory=dict)

    @property
    def update(self) -> Dict[str, Any]:
        """The ACP ``SessionUpdate`` of an ``update`` event, else an empty dict."""
        value = self.data.get("update") if self.name == "update" else None
        return dict(value) if isinstance(value, dict) else {}


class DeskServeClient:
    """Connects to a running ``desk serve`` daemon over HTTP + SSE."""

    def __init__(self, base_url: str = "http://127.0.0.1:7890", token: str = "", timeout: float = 30.0) -> None:
        self.base_url = base_url.rstrip("/")
        self.token = token
        self.timeout = timeout

    def _headers(self, accept: str = "application/json") -> Dict[str, str]:
        hdrs = {"Accept": accept, "Content-Type": "application/json"}
        if self.token:
            hdrs["Authorization"] = f"Bearer {self.token}"
        return hdrs

    def _request(self, method: str, path: str, body: Optional[Dict[str, Any]] = None,
                 timeout: Optional[float] = None) -> Dict[str, Any]:
        data = None if body is None else json.dumps(body).encode("utf-8")
        req = urllib.request.Request(
            f"{self.base_url}{path}",
            data=data,
            headers=self._headers(),
            method=method,
        )
        try:
            with urllib.request.urlopen(req, timeout=self.timeout if timeout is None else timeout) as resp:
                raw = resp.read().decode("utf-8")
                return json.loads(raw) if raw else {}
        except urllib.error.HTTPError as exc:
            try:
                detail = exc.read().decode("utf-8", errors="replace")
            finally:
                exc.close()
            raise DeskError(f"desk serve HTTP {exc.code}: {detail}") from exc
        except urllib.error.URLError as exc:
            raise DeskError(f"desk serve connection error: {exc.reason}") from exc

    @staticmethod
    def _query(**params: Any) -> str:
        pairs = {key: value for key, value in params.items() if value is not None and value != ""}
        return "?" + urllib.parse.urlencode(pairs) if pairs else ""

    @staticmethod
    def _sid(session_id: str) -> str:
        return urllib.parse.quote(session_id, safe="")

    # Daemon and saved conversations.
    def health(self) -> Dict[str, Any]:
        return self._request("GET", "/api/health")

    def list_workspaces(self) -> List[Dict[str, Any]]:
        """Workspaces with saved conversations or open sessions."""
        return list(self._request("GET", "/api/workspaces").get("workspaces", []))

    def list_history(self, workspace: Optional[str] = None) -> List[Dict[str, Any]]:
        """Saved conversations of a workspace (the daemon's own by default), newest first."""
        return list(self._request("GET", "/api/history" + self._query(workspace=workspace)).get("conversations", []))

    def providers(self) -> Dict[str, Any]:
        """Saved model configurations (never their keys) and the active one."""
        return self._request("GET", "/api/config/providers")

    def provider_presets(self) -> List[Dict[str, Any]]:
        """Ready-made provider entries (id, label, protocol, base_url, model, needs_key)."""
        return list(self._request("GET", "/api/config/presets").get("presets", []))

    def list_models(self, protocol: str, base_url: str, api_key: Optional[str] = None, *,
                    profile: Optional[str] = None, preset: Optional[str] = None) -> List[Dict[str, Any]]:
        """The provider's model list. Without ``api_key`` the key saved in ``profile``
        is used, and only when ``base_url`` reaches the same server."""
        payload: Dict[str, Any] = {"protocol": protocol, "base_url": base_url}
        for key, value in (("api_key", api_key), ("profile", profile), ("preset", preset)):
            if value:
                payload[key] = value
        return list(self._request("POST", "/api/config/models", payload, timeout=max(self.timeout, 60.0)).get("models", []))

    def save_provider(self, profile: str, protocol: str, base_url: str, model: str, api_key: Optional[str] = None, *,
                      original: Optional[str] = None, preset: Optional[str] = None,
                      reasoning_effort: Optional[str] = None, context_window: Optional[int] = None,
                      make_active: bool = False) -> Dict[str, Any]:
        """Add a model configuration, or change ``original`` (renaming it to ``profile``).
        Leaving ``api_key`` out keeps the saved key unless the server changes."""
        payload: Dict[str, Any] = {"profile": profile, "protocol": protocol, "base_url": base_url,
                                   "model": model, "make_active": make_active}
        if api_key:
            payload["api_key"] = api_key
        if original:
            payload["original"] = original
        if preset:
            payload["preset"] = preset
        if reasoning_effort is not None:
            payload["reasoning_effort"] = reasoning_effort
        if context_window is not None:
            payload["context_window"] = context_window
        return self._request("POST", "/api/config/providers", payload)

    def delete_provider(self, profile: str) -> Dict[str, Any]:
        """Delete a model configuration; answers the default that remains."""
        return self._request("DELETE", "/api/config/providers/" + urllib.parse.quote(profile, safe=""))

    def set_active_provider(self, profile: str) -> Dict[str, Any]:
        """Make ``profile`` the default for new sessions."""
        return self._request("POST", "/api/config/active", {"profile": profile})

    def mcp_status(self, session_id: Optional[str] = None) -> List[Dict[str, Any]]:
        return list(self._request("GET", "/api/mcp/status" + self._query(session=session_id)).get("servers", []))

    def commands(self, session_id: Optional[str] = None) -> Dict[str, Any]:
        """Skills, custom commands and the built-in commands a client may offer."""
        return self._request("GET", "/api/commands" + self._query(session=session_id))

    # Sessions.
    def list_sessions(self) -> List[Dict[str, Any]]:
        return list(self._request("GET", "/api/sessions").get("sessions", []))

    def create_session(self, cwd: Optional[str] = None, mode: str = "ask", no_net: bool = False, *,
                       profile: Optional[str] = None, title: Optional[str] = None,
                       resume: Optional[str] = None) -> Dict[str, Any]:
        """Open a session in ``cwd``, or continue the saved conversation ``resume``."""
        payload: Dict[str, Any] = {"mode": mode, "no_net": no_net}
        if cwd:
            payload["cwd"] = cwd
        if profile:
            payload["profile"] = profile
        if title:
            payload["title"] = title
        if resume:
            payload["resume"] = resume
        return dict(self._request("POST", "/api/sessions", payload).get("session", {}))

    def resume_session(self, conversation_id: str, mode: Optional[str] = None,
                       profile: Optional[str] = None) -> Dict[str, Any]:
        payload: Dict[str, Any] = {"resume": conversation_id}
        if mode:
            payload["mode"] = mode
        if profile:
            payload["profile"] = profile
        return dict(self._request("POST", "/api/sessions", payload).get("session", {}))

    def get_session(self, session_id: str) -> Dict[str, Any]:
        return self._request("GET", f"/api/sessions/{self._sid(session_id)}")

    def rename_session(self, session_id: str, title: str) -> Dict[str, Any]:
        return self._request("PATCH", f"/api/sessions/{self._sid(session_id)}", {"title": title})

    def close_session(self, session_id: str, forget: bool = False) -> Dict[str, Any]:
        """Close a session; ``forget`` also deletes its saved conversation."""
        return self._request("DELETE", f"/api/sessions/{self._sid(session_id)}" + self._query(forget="1" if forget else None))

    def set_mode(self, session_id: str, mode: str, no_net: Optional[bool] = None) -> Dict[str, Any]:
        payload: Dict[str, Any] = {"mode": mode}
        if no_net is not None:
            payload["no_net"] = no_net
        return self._request("POST", f"/api/sessions/{self._sid(session_id)}/mode", payload)

    @staticmethod
    def image_attachment(data: bytes, name: str = "") -> Dict[str, Any]:
        """An image (PNG, JPEG, WebP or GIF, at most 5 MB) for :meth:`send_prompt`."""
        item: Dict[str, Any] = {"type": "image", "data": base64.b64encode(data).decode("ascii")}
        if name:
            item["name"] = name
        return item

    @staticmethod
    def file_attachment(path: "str | os.PathLike[str]") -> Dict[str, Any]:
        """A workspace file (relative path) whose content goes with the request."""
        return {"type": "file", "path": os.fspath(path)}

    def send_prompt(self, session_id: str, prompt: str, mode: Optional[str] = None,
                    attachments: Optional[List[Dict[str, Any]]] = None, *,
                    review: Optional[str] = None) -> Dict[str, Any]:
        """Queue a request; the reply has its ``turn_id`` (used by :meth:`rewind`).

        With ``review`` the member named in the prompt (``@name``) reviews changes: those of a
        turn (its ``turn_id``), of the whole ``"session"``, or the uncommitted ones in ``"git"``.
        Its ``member_turn`` event carries the ``verdict``, ``pass`` or ``changes``."""
        payload: Dict[str, Any] = {"prompt": prompt}
        if mode:
            payload["mode"] = mode
        if attachments:
            payload["attachments"] = list(attachments)
        if review:
            payload["review"] = review
        return self._request("POST", f"/api/sessions/{self._sid(session_id)}/prompt", payload)

    def discuss(self, session_id: str, question: str, members: Sequence[str], rounds: int = 2) -> Dict[str, Any]:
        """Let two to eight ``members`` discuss a question: ids of members, and ``"main"`` for
        DeskCode itself. Each round (1 to 3) all speak at the same time, then DeskCode concludes.
        Progress arrives as ``discussion`` events."""
        return self._request("POST", f"/api/sessions/{self._sid(session_id)}/prompt",
                             {"prompt": question, "discuss": {"rounds": rounds, "members": list(members)}})

    def search(self, query: str) -> List[Dict[str, Any]]:
        """Find saved conversations by what was said in them."""
        return list(self._request("GET", "/api/search" + self._query(q=query)).get("results", []))

    def approve(self, session_id: str, allow: bool = True, request_id: str = "", *,
                option: Optional[str] = None, feedback: Optional[str] = None) -> Dict[str, Any]:
        """Answer a pending approval. ``option`` is ``allow``, ``allow_always`` or ``reject``;
        a ``feedback`` with a rejection goes to the model, which then continues the turn."""
        payload: Dict[str, Any] = {"allow": allow if option is None else option != "reject", "request_id": request_id}
        if option:
            payload["option"] = option
        if feedback:
            payload["feedback"] = feedback
        return self._request("POST", f"/api/sessions/{self._sid(session_id)}/approve", payload)

    def cancel(self, session_id: str, clear_queue: bool = False) -> Dict[str, Any]:
        payload: Dict[str, Any] = {"clear_queue": True} if clear_queue else {}
        return self._request("POST", f"/api/sessions/{self._sid(session_id)}/cancel", payload)

    def rewind(self, session_id: str, turn_id: str, files: bool = True) -> Dict[str, Any]:
        """Drop the request ``turn_id`` and everything after it (and, with ``files``, their file
        changes); the reply's ``prompt`` is the removed request, ready to edit and resend."""
        return self._request("POST", f"/api/sessions/{self._sid(session_id)}/rewind",
                             {"turn_id": turn_id, "files": files}, timeout=max(self.timeout, 90.0))

    def compact(self, session_id: str) -> Dict[str, Any]:
        return self._request("POST", f"/api/sessions/{self._sid(session_id)}/compact", {},
                             timeout=max(self.timeout, 660.0))

    def set_model(self, session_id: str, profile: str) -> Dict[str, Any]:
        """Switch the session to another model configuration; the conversation goes on with it."""
        return self._request("POST", f"/api/sessions/{self._sid(session_id)}/model", {"profile": profile})

    # Members: other AIs invited into a session.
    def add_member(self, session_id: str, name: str, profile: str = "", *, persona: str = "",
                   permission: str = "read", join: bool = True, review: bool = False,
                   autofix: bool = False) -> Dict[str, Any]:
        """Invite another AI that speaks with the model configuration ``profile`` (the session's
        when empty). ``permission`` is ``chat`` (talks only), ``read`` (reads the workspace) or
        ``write`` (edits files and runs commands, asking as the session's mode does). With
        ``join`` it speaks after every request; otherwise only when named with ``@name``. With ``review`` as well, it speaks only about
        requests that changed files and gives a verdict; ``autofix`` then sends DeskCode back to
        work, at most twice, until it passes."""
        payload: Dict[str, Any] = {"name": name, "persona": persona, "permission": permission, "join": join,
                                   "review": review, "autofix": autofix}
        if profile:
            payload["profile"] = profile
        return dict(self._request("POST", f"/api/sessions/{self._sid(session_id)}/members", payload)["member"])

    def update_member(self, session_id: str, member_id: str, **fields: Any) -> Dict[str, Any]:
        """Change ``name``, ``profile``, ``persona``, ``permission``, ``join``, ``review`` or ``autofix`` of a member."""
        unknown = set(fields) - {"name", "profile", "persona", "permission", "join", "review", "autofix"}
        if unknown:
            raise ValueError(f"unknown member fields: {', '.join(sorted(unknown))}")
        path = f"/api/sessions/{self._sid(session_id)}/members/{self._sid(member_id)}"
        return dict(self._request("PATCH", path, fields)["member"])

    def remove_member(self, session_id: str, member_id: str) -> Dict[str, Any]:
        return self._request("DELETE", f"/api/sessions/{self._sid(session_id)}/members/{self._sid(member_id)}")

    def skip_member(self, session_id: str, member_id: str) -> Dict[str, Any]:
        """Skip a member's turn in the current round: stop it if it is speaking, or take it out
        of the queue."""
        return self._request("POST", f"/api/sessions/{self._sid(session_id)}/members/{self._sid(member_id)}/skip", {})

    def complete_files(self, session_id: str, query: str = "", limit: int = 20) -> List[str]:
        """Workspace paths for ``@`` completion (``.gitignore`` and sensitive files excluded)."""
        path = f"/api/sessions/{self._sid(session_id)}/files" + self._query(q=query, limit=limit)
        return list(self._request("GET", path).get("files", []))

    def changes(self, session_id: str, path: Optional[str] = None) -> List[Dict[str, Any]]:
        """Files this session changed with line counts; with ``path``, that file's diff too."""
        return list(self._request("GET", f"/api/sessions/{self._sid(session_id)}/changes" + self._query(path=path)).get("files", []))

    def git_status(self, session_id: str, path: Optional[str] = None) -> Dict[str, Any]:
        """Uncommitted changes of the session's repository, or one file's diff."""
        return self._request("GET", f"/api/sessions/{self._sid(session_id)}/git" + self._query(path=path))

    # Events.
    def stream_frames(
        self,
        session_id: str,
        on_ready: Optional[Callable[[], None]] = None,
        last_event_id: Optional[int] = None,
    ) -> Iterator[ServeEvent]:
        """Yield :class:`ServeEvent` frames. With ``last_event_id`` the daemon replays what
        came after it when it still can, and otherwise starts with a ``snapshot``."""
        headers = self._headers(accept="text/event-stream")
        if last_event_id is not None:
            headers["Last-Event-ID"] = str(last_event_id)
        req = urllib.request.Request(
            f"{self.base_url}/api/sessions/{self._sid(session_id)}/events",
            headers=headers,
            method="GET",
        )
        with urllib.request.urlopen(req, timeout=self.timeout) as resp:
            if on_ready is not None:
                on_ready()
            event_id: Optional[int] = None
            event_name = ""
            data_lines: List[str] = []
            for raw_line in resp:
                line = raw_line.decode("utf-8", errors="replace").rstrip("\r\n")
                if not line:
                    if event_name and data_lines:
                        yield ServeEvent(event_id, event_name, json.loads("\n".join(data_lines)))
                    event_name = ""
                    data_lines = []
                elif line.startswith("id:"):
                    value = line[3:].strip()
                    event_id = int(value) if value.isdigit() else None
                elif line.startswith("event:"):
                    event_name = line[6:].strip()
                elif line.startswith("data:"):
                    val = line[5:]
                    if val.startswith(" "):
                        val = val[1:]
                    data_lines.append(val)

    def stream_events(
        self,
        session_id: str,
        on_ready: Optional[Callable[[], None]] = None,
        last_event_id: Optional[int] = None,
    ) -> Iterator[Tuple[str, Dict[str, Any]]]:
        """Yield ``(event_name, payload_dict)`` frames from the session SSE stream."""
        for frame in self.stream_frames(session_id, on_ready=on_ready, last_event_id=last_event_id):
            yield frame.name, frame.data
