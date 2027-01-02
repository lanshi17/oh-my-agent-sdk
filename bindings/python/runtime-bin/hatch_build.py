from __future__ import annotations

import json
import os
import platform
import stat
from pathlib import Path
from typing import Any

from hatchling.builders.hooks.plugin.interface import BuildHookInterface


def _load_platforms() -> dict[str, tuple[str, str]]:
    """Load and validate the platform manifest inside an isolated wheel build."""
    path = Path(__file__).with_name("platforms.json")
    try:
        payload = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise RuntimeError(f"could not read runtime platform manifest from {path}") from error
    if not isinstance(payload, dict) or not payload:
        raise RuntimeError(f"{path} must contain a non-empty platform object")
    platforms: dict[str, tuple[str, str]] = {}
    required = {"tag", "node_archive", "node_sha256", "node_member", "node_executable", "node_pty_prebuild"}
    for name, raw in payload.items():
        if (
            not isinstance(name, str)
            or not isinstance(raw, dict)
            or set(raw) != required
            or not all(isinstance(raw[key], str) and raw[key] for key in required)
        ):
            raise RuntimeError(f"{path} platform entries must contain non-empty string {sorted(required)} fields")
        platforms[name] = (raw["tag"], raw["node_executable"])
    return platforms


_PLATFORMS = _load_platforms()


def _host_target() -> str:
    machine = platform.machine().lower()
    arch = "arm64" if machine in {"arm64", "aarch64"} else "x64" if machine in {"x86_64", "amd64"} else machine
    system = platform.system().lower()
    return (
        f"macos-{arch}"
        if system == "darwin"
        else f"linux-{arch}"
        if system == "linux"
        else f"win-{arch}"
        if system == "windows"
        else f"{system}-{arch}"
    )


class RuntimeBuildHook(BuildHookInterface):
    """Assign the native wheel tag and reject incomplete or mismatched payloads."""

    def _target(self) -> str:
        requested = os.environ.get("OH_MY_AGENT_SDK_RUNTIME_TARGET") or _host_target()
        if requested not in _PLATFORMS:
            supported = ", ".join(_PLATFORMS)
            raise RuntimeError(f"unsupported OH_MY_AGENT_SDK_RUNTIME_TARGET {requested!r}; expected one of {supported}")
        return requested

    def initialize(self, version: str, build_data: dict[str, Any]) -> None:
        if version == "editable":
            return
        if self.target_name == "sdist":
            raise RuntimeError(
                "oh-my-agent-sdk-runtime-bin is wheel-only; build and publish platform wheels only."
            )

        target = self._target()
        platform_tag, node_executable = _PLATFORMS[target]
        root = Path(self.root) / "src" / "oh_my_agent_sdk_runtime" / "runtime"
        manifest_path = root / "manifest.json"
        try:
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as error:
            raise RuntimeError(
                f"runtime payload is missing manifest {manifest_path}; run build_runtime.py first"
            ) from error
        if not isinstance(manifest, dict) or manifest.get("target") != target or manifest.get("platform_tag") != platform_tag:
            raise RuntimeError(
                f"runtime manifest {manifest_path} must describe target {target!r} / wheel tag {platform_tag!r}"
            )

        windows = target == "win-x64"
        wrapper = "dsh.cmd" if windows else "dsh"
        expected = (
            root / "bin" / node_executable,
            root / "bin" / wrapper,
            root / "third_party" / "node" / "LICENSE",
            root / "app" / "node_modules" / "@deepseek-ai" / "dsh" / "lib" / "bin.js",
            root / "app" / "node_modules" / "@deepseek-harness-pi" / "dsh-pi" / "bin" / "dsh-pi",
        )
        missing = [str(path.relative_to(root)) for path in expected if not path.is_file()]
        if missing:
            raise RuntimeError(f"runtime payload for {target} is missing files: {missing}")
        if not windows:
            for path in expected[:2]:
                if path.stat().st_mode & stat.S_IXUSR == 0:
                    raise RuntimeError(f"runtime file is not executable: {path}")

        build_data["pure_python"] = False
        build_data["infer_tag"] = False
        build_data["tag"] = f"py3-none-{platform_tag}"
