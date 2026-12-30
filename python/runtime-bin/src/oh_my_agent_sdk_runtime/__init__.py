"""Locate and launch the bundled dsh-pi SDK runtime.

``oh-my-agent-sdk-runtime-bin`` ships a platform-specific Node executable and a
pruned package closure containing ``@deepseek-ai/dsh`` and
``@deepseek-harness-pi/dsh-pi``. The Python client launches the real dsh-pi
launcher under the bundled Node executable, so dsh-pi's private data directory,
saved provider catalog, SQLite sessions and credentials keep their normal
semantics without a system Node or Bun installation.
"""

from __future__ import annotations

import json
import os
import platform
import sys
from dataclasses import dataclass
from pathlib import Path

MANIFEST_FILENAME = "manifest.json"

_PLATFORM_TAGS = {"linux": "linux", "darwin": "macos", "win32": "win"}
_ARCH_TAGS = {"x86_64": "x64", "amd64": "x64", "arm64": "arm64", "aarch64": "arm64"}
_SUPPORTED = "Linux x64/arm64, macOS x64/arm64, and Windows x64"


@dataclass(frozen=True, slots=True)
class BundledRuntime:
    """Validated paths and command prefix for one installed platform runtime."""

    target: str
    launch_args: tuple[str, ...]
    host_command: str
    node: Path
    dsh_pi: Path


def bundled_runtime_dir() -> Path:
    """Return the installed runtime data directory after checking its manifest."""
    root = Path(__file__).resolve().parent / "runtime"
    manifest = root / MANIFEST_FILENAME
    if not manifest.is_file():
        raise FileNotFoundError(
            f"oh-my-agent-sdk-runtime-bin is missing its bundled runtime under {root}; "
            "install the platform wheel matching this interpreter"
        )
    return root


def _current_platform_target() -> str:
    plat = _PLATFORM_TAGS.get(sys.platform)
    arch = _ARCH_TAGS.get(platform.machine().lower())
    if plat is None or arch is None or (plat == "win" and arch != "x64"):
        raise FileNotFoundError(
            f"no bundled oh-my-agent-sdk runtime exists for this platform "
            f"(sys.platform={sys.platform!r}, machine={platform.machine()!r}); "
            f"supported: {_SUPPORTED}"
        )
    return f"{plat}-{arch}"


def resolve_bundled_runtime() -> BundledRuntime:
    """Resolve the bundled Node executable, dsh-pi launcher and host command.

    Raises ``FileNotFoundError`` when the current platform is unsupported or the
    installed wheel payload is incomplete. ``ValueError`` reports a malformed
    manifest.
    """
    target = _current_platform_target()
    root = bundled_runtime_dir()
    manifest_path = root / MANIFEST_FILENAME
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise ValueError(f"invalid bundled runtime manifest {manifest_path}: {error}") from error
    if not isinstance(manifest, dict) or manifest.get("target") != target:
        raise ValueError(
            f"bundled runtime manifest {manifest_path} targets "
            f"{manifest.get('target') if isinstance(manifest, dict) else None!r}, expected {target!r}"
        )

    windows = sys.platform == "win32"
    node = root / "bin" / ("node.exe" if windows else "node")
    host = root / "bin" / ("dsh.cmd" if windows else "dsh")
    dsh_pi = (
        root
        / "app"
        / "node_modules"
        / "@deepseek-harness-pi"
        / "dsh-pi"
        / "bin"
        / "dsh-pi"
    )
    for path in (node, host, dsh_pi):
        if not path.is_file():
            raise FileNotFoundError(
                f"oh-my-agent-sdk-runtime-bin is missing {path}; reinstall the matching platform wheel"
            )
    if not windows:
        for path in (node, host):
            if not os.access(path, os.X_OK):
                raise FileNotFoundError(
                    f"bundled runtime file is not executable: {path}; reinstall the matching platform wheel"
                )
    return BundledRuntime(
        target=target,
        launch_args=(str(node), str(dsh_pi)),
        host_command=str(host),
        node=node,
        dsh_pi=dsh_pi,
    )


__all__ = [
    "BundledRuntime",
    "MANIFEST_FILENAME",
    "bundled_runtime_dir",
    "resolve_bundled_runtime",
]
