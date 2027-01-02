#!/usr/bin/env python3
"""Install the built SDK + runtime wheels in a clean venv and run a real turn.

The child process gets an empty PATH and a temporary HOME, so a passing run
proves that the bundled Node/dsh-pi/DSH runtime starts without system Node,
Bun, dsh-pi or DSH. A local Messages API mock answers the turn; the parent also
checks that the dsh-pi host row contributed its persona and model tools.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import venv
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

RESPONSE_TEXT = "runtime smoke ok"
REQUESTS: list[dict[str, object]] = []


class MockModelHandler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:
        if self.path != "/v1/messages":
            self.send_error(404)
            return
        body = json.loads(self.rfile.read(int(self.headers.get("content-length", "0"))))
        REQUESTS.append(body)
        self.send_response(200)
        self.send_header("content-type", "text/event-stream")
        self.end_headers()
        chunks = [
            {
                "type": "message_start",
                "message": {
                    "id": "msg_smoke",
                    "model": "smoke-model",
                    "usage": {"input_tokens": 3, "output_tokens": 0},
                },
            },
            {"type": "content_block_start", "index": 0, "content_block": {"type": "text", "text": ""}},
            {
                "type": "content_block_delta",
                "index": 0,
                "delta": {"type": "text_delta", "text": RESPONSE_TEXT},
            },
            {"type": "content_block_stop", "index": 0},
            {"type": "message_delta", "delta": {"stop_reason": "end_turn"}, "usage": {"output_tokens": 3}},
            {"type": "message_stop"},
        ]
        for chunk in chunks:
            self.wfile.write(f"event: {chunk['type']}\ndata: {json.dumps(chunk)}\n\n".encode())
        self.wfile.flush()

    def log_message(self, _format: str, *_args: object) -> None:
        return


CHILD_CODE = """\
import json
import os
import shutil
from oh_my_agent_sdk import AgentHarness
from oh_my_agent_sdk_runtime import resolve_bundled_runtime

runtime = resolve_bundled_runtime()
with AgentHarness(
    cwd=os.environ["SMOKE_WORKSPACE"],
    request_timeout_seconds=90.0,
) as harness:
    result = harness.run("Say hi.", session_id="installed-smoke")
print(json.dumps({
    "final_response": result.final_response,
    "finish_reason": result.finish_reason,
    "node": str(runtime.node),
    "dsh_pi": str(runtime.dsh_pi),
    "runtime_target": runtime.target,
    "which_dsh_pi": shutil.which("dsh-pi"),
    "which_node": shutil.which("node"),
}))
"""


def _child_env(home: Path, empty_bin: Path, workspace: Path, port: int) -> dict[str, str]:
    env = {
        "HOME": str(home),
        "USERPROFILE": str(home),
        "PATH": str(empty_bin),
        "DEEPSEEK_API_KEY": "sk-smoke",
        "DEEPSEEK_BASE_URL": f"http://127.0.0.1:{port}",
        "SMOKE_WORKSPACE": str(workspace),
        "PYTHONIOENCODING": "utf-8",
        "LANG": "C.UTF-8",
    }
    if os.name == "nt":
        for key in (
            "SYSTEMROOT",
            "WINDIR",
            "COMSPEC",
            "PATHEXT",
            "NUMBER_OF_PROCESSORS",
            "PROCESSOR_ARCHITECTURE",
            "TEMP",
            "TMP",
            "OS",
        ):
            value = os.environ.get(key)
            if value is not None:
                env[key] = value
    return env


def _request_has_dsh_pi(body: dict[str, object]) -> bool:
    system = body.get("system")
    if isinstance(system, str) and "You are dsh-pi" in system:
        return True
    tools = body.get("tools")
    names = {
        tool.get("name")
        for tool in tools
        if isinstance(tool, dict) and isinstance(tool.get("name"), str)
    } if isinstance(tools, list) else set()
    return {"dsh_rule", "dsh_memory"} <= names


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk-wheel", type=Path, required=True)
    parser.add_argument("--runtime-wheel", type=Path, required=True)
    parser.add_argument("--keep", action="store_true", help="Keep the temporary venv and home")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="oh-my-agent-sdk-smoke-"))
    server: ThreadingHTTPServer | None = None
    try:
        venv_dir = root / "venv"
        venv.EnvBuilder(with_pip=True, clear=True).create(venv_dir)
        python = venv_dir / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
        install = subprocess.run(
            [
                str(python),
                "-m",
                "pip",
                "install",
                "--disable-pip-version-check",
                "--no-input",
                str(args.sdk_wheel.resolve()),
                str(args.runtime_wheel.resolve()),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        if install.returncode != 0:
            raise RuntimeError(
                "pip install of the built wheels failed:\n"
                + install.stdout
                + install.stderr
            )

        REQUESTS.clear()
        server = ThreadingHTTPServer(("127.0.0.1", 0), MockModelHandler)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        port = server.server_address[1]

        home = root / "home"
        home.mkdir()
        empty_bin = root / "empty-bin"
        empty_bin.mkdir()
        workspace = root / "workspace"
        workspace.mkdir()
        env = _child_env(home, empty_bin, workspace, port)
        result = subprocess.run(
            [str(python), "-I", "-c", CHILD_CODE],
            cwd=workspace,
            env=env,
            capture_output=True,
            text=True,
            timeout=180,
            check=False,
        )
        if result.returncode != 0:
            raise RuntimeError(
                "installed SDK turn failed with exit code "
                f"{result.returncode}:\nstdout:\n{result.stdout}\nstderr:\n{result.stderr}"
            )
        lines = [line for line in result.stdout.splitlines() if line.strip()]
        if not lines:
            raise RuntimeError("installed SDK smoke produced no JSON result")
        info = json.loads(lines[-1])
        if info.get("final_response") != RESPONSE_TEXT or info.get("finish_reason") != "completed":
            raise RuntimeError(f"unexpected installed SDK run result: {info}")
        if info.get("which_dsh_pi") is not None or info.get("which_node") is not None:
            raise RuntimeError(f"clean PATH still exposed external runtime tools: {info}")
        node = Path(info["node"])
        if "site-packages" not in node.parts:
            raise RuntimeError(f"Node was not resolved from the installed wheel: {node}")
        if not REQUESTS or not any(_request_has_dsh_pi(body) for body in REQUESTS):
            raise RuntimeError("dsh-pi host row did not contribute its persona/tools to the model request")
        sqlite = home / ".dsh-pi" / "data" / "dsh" / "dsh-pi.sqlite"
        if not sqlite.is_file():
            raise RuntimeError(f"bundled runtime did not create its SQLite state at {sqlite}")
        print(
            json.dumps(
                {
                    "ok": True,
                    "target": info["runtime_target"],
                    "final_response": info["final_response"],
                    "node": str(node),
                    "sqlite": str(sqlite),
                },
                indent=2,
            )
        )
    finally:
        if server is not None:
            server.shutdown()
            server.server_close()
        if args.keep:
            print(f"kept smoke directory: {root}", file=sys.stderr)
        else:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    main()
