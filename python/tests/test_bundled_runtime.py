from __future__ import annotations

import json
import sys
from pathlib import Path

import pytest

import oh_my_agent_sdk_runtime as runtime
from oh_my_agent_sdk import AgentHarness, HarnessClient, HarnessConfig


def _write_fake_bundle(root: Path, target: str) -> None:
    windows = sys.platform == "win32"
    (root / "bin").mkdir(parents=True)
    node = root / "bin" / ("node.exe" if windows else "node")
    host = root / "bin" / ("dsh.cmd" if windows else "dsh")
    dsh_pi = (
        root / "app" / "node_modules" / "@deepseek-harness-pi" / "dsh-pi" / "bin" / "dsh-pi"
    )
    dsh_pi.parent.mkdir(parents=True)
    for path in (node, host, dsh_pi):
        path.write_text("placeholder\n")
    if not windows:
        node.chmod(0o755)
        host.chmod(0o755)
    (root / "manifest.json").write_text(
        json.dumps({"schema": 1, "target": target}),
        encoding="utf-8",
    )


def test_runtime_module_resolves_installed_payload(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    target = runtime._current_platform_target()
    bundle = tmp_path / "package" / "runtime"
    _write_fake_bundle(bundle, target)
    monkeypatch.setattr(runtime, "__file__", str(tmp_path / "package" / "__init__.py"))

    resolved = runtime.resolve_bundled_runtime()

    windows = sys.platform == "win32"
    assert resolved.target == target
    assert resolved.launch_args == (
        str(bundle / "bin" / ("node.exe" if windows else "node")),
        str(
            bundle
            / "app"
            / "node_modules"
            / "@deepseek-harness-pi"
            / "dsh-pi"
            / "bin"
            / "dsh-pi"
        ),
    )
    assert resolved.host_command == str(bundle / "bin" / ("dsh.cmd" if windows else "dsh"))


def test_runtime_module_rejects_missing_and_mismatched_payload(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    target = runtime._current_platform_target()
    package = tmp_path / "package"
    monkeypatch.setattr(runtime, "__file__", str(package / "__init__.py"))
    with pytest.raises(FileNotFoundError, match="missing its bundled runtime"):
        runtime.resolve_bundled_runtime()

    bundle = package / "runtime"
    _write_fake_bundle(bundle, "wrong-target")
    with pytest.raises(ValueError, match="expected"):
        runtime.resolve_bundled_runtime()


def test_client_prefers_bundled_runtime_and_sets_host_command(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    script = tmp_path / "fake_bundled_launcher.py"
    dump = tmp_path / "env.json"
    script.write_text(
        """
import json
import os
import sys

json.dump({"argv": sys.argv[1:], "DSH_PI_DSH": os.environ.get("DSH_PI_DSH")}, open(os.environ["ARGV_DUMP"], "w"))
for line in sys.stdin:
    msg = json.loads(line)
    if msg.get("method") == "initialize":
        print(json.dumps({"jsonrpc": "2.0", "id": msg["id"], "result": {"serverInfo": {"name": "bundled-runtime"}}}), flush=True)
    elif msg.get("method") == "shutdown":
        print(json.dumps({"jsonrpc": "2.0", "id": msg["id"], "result": {}}), flush=True)
        break
""".strip()
    )
    fake_runtime = runtime.BundledRuntime(
        target="linux-x64",
        launch_args=(sys.executable, str(script)),
        host_command=str(tmp_path / "bundled-dsh"),
        node=tmp_path / "node",
        dsh_pi=script,
    )
    monkeypatch.setattr(runtime, "resolve_bundled_runtime", lambda: fake_runtime)
    path_bin = tmp_path / "path-bin"
    path_bin.mkdir()
    path_dsh_pi = path_bin / "dsh-pi"
    path_dsh_pi.write_text("#!/bin/sh\nexit 99\n")
    path_dsh_pi.chmod(0o755)
    monkeypatch.setenv("PATH", str(path_bin))
    monkeypatch.delenv("DSH_PI_DSH", raising=False)

    with HarnessClient(
        HarnessConfig(env={"ARGV_DUMP": str(dump)})
    ) as client:
        init = client.initialize(provider="deepseek-official", cwd="/workspace", model="deepseek-flash")

    assert init.serverInfo.name == "bundled-runtime"
    assert json.loads(dump.read_text()) == {
        "argv": ["--profile", "sdk"],
        "DSH_PI_DSH": str(tmp_path / "bundled-dsh"),
    }


def test_saved_route_probe_uses_bundled_launcher(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    script = tmp_path / "fake_bundled_launcher.py"
    dump = tmp_path / "env.json"
    init_dump = tmp_path / "init.json"
    script.write_text(
        """
import json
import os
import sys

if sys.argv[1:] == ["data", "models"]:
    print(json.dumps([{"id": "saved-model", "provider": "saved-provider", "default": True}]))
    sys.exit(0)
json.dump({"argv": sys.argv[1:]}, open(os.environ["ARGV_DUMP"], "w"))
for line in sys.stdin:
    msg = json.loads(line)
    if msg.get("method") == "initialize":
        json.dump(msg.get("params"), open(os.environ["INIT_DUMP"], "w"))
        print(json.dumps({"jsonrpc": "2.0", "id": msg["id"], "result": {"serverInfo": {"name": "bundled-runtime"}}}), flush=True)
    elif msg.get("method") == "shutdown":
        print(json.dumps({"jsonrpc": "2.0", "id": msg["id"], "result": {}}), flush=True)
        break
""".strip()
    )
    fake_runtime = runtime.BundledRuntime(
        target="linux-x64",
        launch_args=(sys.executable, str(script)),
        host_command=str(tmp_path / "bundled-dsh"),
        node=tmp_path / "node",
        dsh_pi=script,
    )
    monkeypatch.setattr(runtime, "resolve_bundled_runtime", lambda: fake_runtime)

    with AgentHarness(
        cwd=str(tmp_path),
        env={"ARGV_DUMP": str(dump), "INIT_DUMP": str(init_dump)},
    ):
        pass

    assert json.loads(init_dump.read_text()) == {
        "cwd": str(tmp_path),
        "provider": "saved-provider",
        "model": "saved-model",
    }
