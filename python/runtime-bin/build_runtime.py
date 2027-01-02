#!/usr/bin/env python3
"""Assemble the platform wheel payload for oh-my-agent-sdk-runtime-bin.

The runtime is a native build: the current host installs the pinned npm
closure, keeps only the packages reachable from the SDK profile and the dsh-pi
host row (plus required target-native optional dependencies), strips build-time
documentation/types, and downloads the pinned official Node binary for the
target. Run this once on each release platform before building the wheel.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile
from dataclasses import dataclass
from pathlib import Path

PROJECT_DIR = Path(__file__).resolve().parent
CLOSURE_SOURCE = PROJECT_DIR / "closure"
BUILD_DIR = PROJECT_DIR / "build"
CACHE_DIR = BUILD_DIR / "node-cache"
OUTPUT_RUNTIME = PROJECT_DIR / "src" / "oh_my_agent_sdk_runtime" / "runtime"
PLATFORMS = json.loads((PROJECT_DIR / "platforms.json").read_text(encoding="utf-8"))
CLOSURE_MANIFEST = json.loads((CLOSURE_SOURCE / "package.json").read_text(encoding="utf-8"))
EXPECTED_VERSIONS = CLOSURE_MANIFEST["dependencies"]

EXTRA_ROOTS = {
    "@deepseek-ai/dsh",
    "@deepseek-ai/dsh-base",
    "@deepseek-ai/dsh-sdk-app",
    "@deepseek-harness-pi/dsh-pi",
    "@deepseek-ai/cordis",
    "@deepseek-ai/cordis-plugin-loader",
    "@deepseek-ai/cordis-plugin-include",
    "@deepseek-ai/cordis-plugin-group",
    "@deepseek-ai/schemastery",
    "@deepseek-ai/cosmokit",
    "commander",
}

KEEP_EXACT = {"@cfworker/json-schema"}
KEEP_OPTIONAL_PREFIXES = (
    "node-addon-require-builtin-",
    "@vscode/ripgrep-",
    "@deepseek-ai/node-addon-system-",
    "@koromix/koffi-",
    "@img/sharp-",
)
STRIP_SUFFIXES = (".map", ".d.ts", ".d.mts", ".d.cts", ".pdb")
STRIP_NAME_PREFIXES = ("readme", "changelog", "history")
STRIP_NAME_SUFFIXES = (".md", ".yaml", ".yml", ".txt")


@dataclass(frozen=True, slots=True)
class Package:
    name: str
    version: str
    path: Path
    dependencies: dict[str, str]
    peer_dependencies: dict[str, str]
    optional_dependencies: dict[str, str]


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


def _read_package(path: Path) -> Package | None:
    manifest = path / "package.json"
    if not manifest.is_file():
        return None
    try:
        raw = json.loads(manifest.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return None
    name = raw.get("name")
    if not isinstance(name, str) or not name:
        return None
    return Package(
        name=name,
        version=str(raw.get("version", "")),
        path=path,
        dependencies=dict(raw.get("dependencies") or {}),
        peer_dependencies=dict(raw.get("peerDependencies") or {}),
        optional_dependencies=dict(raw.get("optionalDependencies") or {}),
    )


def _scan_packages(node_modules: Path) -> list[Package]:
    packages: list[Package] = []

    def scan_entries(directory: Path) -> None:
        if not directory.is_dir():
            return
        for entry in sorted(directory.iterdir(), key=lambda item: item.name):
            if not entry.is_dir() or entry.name.startswith("."):
                continue
            if entry.name.startswith("@"):
                scan_scope(entry)
            else:
                add_package(entry)

    def scan_scope(scope: Path) -> None:
        for entry in sorted(scope.iterdir(), key=lambda item: item.name):
            if entry.is_dir() and not entry.name.startswith("."):
                add_package(entry)

    def add_package(package_dir: Path) -> None:
        package = _read_package(package_dir)
        if package is not None:
            packages.append(package)
        scan_entries(package_dir / "node_modules")

    scan_entries(node_modules)
    return packages


def _package_name(specifier: str) -> str | None:
    if specifier.startswith((".", "node:", "/")):
        return None
    parts = specifier.split("/")
    return "/".join(parts[:2]) if specifier.startswith("@") else parts[0]


def _plugin_names(patch_path: Path) -> set[str]:
    text = patch_path.read_text(encoding="utf-8")
    names: set[str] = set()
    for match in re.finditer(r"\bname:\s*['\"]?((?:@[\w.-]+/)?[\w.-]+)", text):
        normalized = _package_name(match.group(1))
        if normalized is not None:
            names.add(normalized)
    return names


def _cli_imports(package_dir: Path) -> set[str]:
    imports: set[str] = set()
    lib = package_dir / "lib"
    if not lib.is_dir():
        return imports
    for path in lib.rglob("*"):
        if path.is_file() and path.suffix in {".js", ".mjs", ".cjs"}:
            text = path.read_text(encoding="utf-8", errors="ignore")
            for match in re.finditer(r"(?:from\s*|import\s*\(\s*|require\s*\(\s*)['\"]([^'\"]+)['\"]", text):
                normalized = _package_name(match.group(1))
                if normalized is not None:
                    imports.add(normalized)
    return imports


def _runtime_keep_names(packages: list[Package]) -> set[str]:
    by_name: dict[str, list[Package]] = {}
    for package in packages:
        by_name.setdefault(package.name, []).append(package)

    def first(name: str) -> Package | None:
        candidates = by_name.get(name)
        return candidates[0] if candidates else None

    base = first("@deepseek-ai/dsh-base")
    sdk = first("@deepseek-ai/dsh-sdk-app")
    dsh = first("@deepseek-ai/dsh")
    if base is None or sdk is None or dsh is None:
        raise RuntimeError("installed closure is missing @deepseek-ai/dsh, dsh-base or dsh-sdk-app")

    roots = set(EXTRA_ROOTS)
    for package in (base, sdk):
        roots.update(_plugin_names(package.path / "cordis.patch.yml"))
    roots.update(_cli_imports(dsh.path))

    keep: set[str] = set()
    queue = sorted(roots)
    while queue:
        name = queue.pop()
        if name in keep:
            continue
        package = first(name)
        if package is None:
            continue
        keep.add(name)
        if name == "@deepseek-ai/dsh":
            continue
        dependencies = set(package.dependencies) | set(package.peer_dependencies)
        queue.extend(dependencies - keep)
    return keep


def _keep_optional(name: str) -> bool:
    return name in KEEP_EXACT or name.startswith(KEEP_OPTIONAL_PREFIXES)


def _prune_packages(node_modules: Path, packages: list[Package]) -> None:
    keep_names = _runtime_keep_names(packages)
    dsh_pi_root = node_modules / "@deepseek-harness-pi" / "dsh-pi"
    dsh_pi = _read_package(dsh_pi_root)
    dsh_pi_optional = set(dsh_pi.optional_dependencies) if dsh_pi is not None else set()

    drop_paths: list[Path] = []
    for package in packages:
        if package.name.startswith(("@types/", "@oh-my-pi/")):
            keep = False
        elif package.name.startswith("@opentelemetry/") and package.name != "@opentelemetry/api":
            keep = False
        elif package.name == "@deepseek-ai/dsh":
            keep = True
        elif package.name in keep_names:
            keep = True
        elif _keep_optional(package.name):
            keep = True
        else:
            keep = False
        if keep and dsh_pi is not None:
            try:
                relative = package.path.relative_to(dsh_pi_root / "node_modules")
            except ValueError:
                relative = None
            if relative is not None and package.name in dsh_pi_optional:
                keep = _keep_optional(package.name)
        if not keep:
            drop_paths.append(package.path)

    for path in sorted(drop_paths, key=lambda item: len(item.parts), reverse=True):
        if path.exists():
            shutil.rmtree(path)

    for package in packages:
        bin_dir = package.path / "node_modules" / ".bin"
        if bin_dir.exists():
            shutil.rmtree(bin_dir)
    root_bin = node_modules / ".bin"
    if root_bin.exists():
        shutil.rmtree(root_bin)


def _strip_package_files(node_modules: Path, packages: list[Package]) -> None:
    for package in packages:
        if not package.path.exists():
            continue
        if package.name.startswith("@deepseek-ai/dsh"):
            for directory_name in ("src", "docs"):
                directory = package.path / directory_name
                if directory.is_dir():
                    shutil.rmtree(directory)

    for path in sorted(node_modules.rglob("*"), key=lambda item: len(item.parts), reverse=True):
        if not path.exists():
            continue
        if path.is_symlink():
            raise RuntimeError(f"runtime closure contains a symlink: {path}")
        if path.is_file():
            lower = path.name.lower()
            if (
                path.suffix in STRIP_SUFFIXES
                or (lower.startswith(STRIP_NAME_PREFIXES) and lower.endswith(STRIP_NAME_SUFFIXES))
            ):
                path.unlink()
        elif path.is_dir() and path.name == ".bin":
            shutil.rmtree(path)

    for path in sorted(node_modules.rglob("*"), key=lambda item: len(item.parts), reverse=True):
        if path.is_dir() and not any(path.iterdir()):
            path.rmdir()


def _prune_node_pty(node_modules: Path, target: str) -> None:
    platform = PLATFORMS[target]
    windows = target == "win-x64"
    kept = platform["node_pty_prebuild"]
    for package_dir in node_modules.rglob("node-pty"):
        if not package_dir.is_dir() or package_dir.parent.name != "node_modules":
            continue
        prebuilds = package_dir / "prebuilds"
        if prebuilds.is_dir():
            for child in list(prebuilds.iterdir()):
                if child.name != kept:
                    shutil.rmtree(child) if child.is_dir() else child.unlink()
            for pdb in prebuilds.rglob("*.pdb"):
                pdb.unlink()
        if windows:
            third_party = package_dir / "third_party" / "conpty"
            if third_party.is_dir():
                for version_dir in list(third_party.iterdir()):
                    for child in list(version_dir.iterdir()):
                        if child.name != "win10-x64":
                            shutil.rmtree(child) if child.is_dir() else child.unlink()
        else:
            for name in ("third_party", "src", "scripts", "typings", "binding.gyp"):
                path = package_dir / name
                if path.is_dir():
                    shutil.rmtree(path)
                elif path.exists():
                    path.unlink()
        if target == "macos-arm64" or target == "macos-x64":
            helper = prebuilds / kept / "spawn-helper"
            if helper.is_file():
                helper.chmod(0o755)


def _chmod_runtime_files(node_modules: Path, target: str) -> None:
    if target == "win-x64":
        return
    for launcher in node_modules.glob("@deepseek-harness-pi/dsh-pi/bin/dsh-pi"):
        launcher.chmod(0o755)
    for rg in node_modules.glob("@vscode/ripgrep-*/bin/rg"):
        rg.chmod(0o755)


def _stub_dsh_pi_omp_native(node_modules: Path) -> None:
    """Replace dsh-pi's terminal native bridge with an SDK-safe JS stub.

    The dsh-pi host row imports ``#omp-tui`` for the pure-JS image-dimension
    helper, and ``lib/omp-tui.js`` statically imports the terminal-native bridge
    ``lib/omp-native.js``. The native bridge pulls in the multi-hundred-megabyte
    ``@oh-my-pi/pi-natives`` platform binary, which SDK mode never uses. Export
    inert placeholders for the imports so the host row's pure-JS helper loads.
    """
    package = node_modules / "@deepseek-harness-pi" / "dsh-pi"
    tui = package / "lib" / "omp-tui.js"
    native = package / "lib" / "omp-native.js"
    if not tui.is_file() or not native.is_file():
        raise RuntimeError("dsh-pi package is missing lib/omp-tui.js or lib/omp-native.js")
    text = tui.read_text(encoding="utf-8", errors="ignore")
    names: set[str] = set()
    for match in re.finditer(r"import\s*\{([^}]*)\}\s*from\s*[\"']\./omp-native\.js[\"']", text):
        for item in match.group(1).split(","):
            name = item.strip().split(" as ", 1)[0].strip()
            if name:
                names.add(name)
    if not names:
        raise RuntimeError("dsh-pi lib/omp-tui.js no longer imports ./omp-native.js as expected")
    lines = [
        "// SDK runtime stub: the terminal native addon is not shipped in the Python wheel.",
    ]
    for name in sorted(names):
        if name in {"encodeSixelAsync"}:
            lines.append(f"export async function {name}() {{ return '' }}")
        elif name == "fuzzyFind":
            lines.append(f"export async function {name}() {{ return {{ matches: [] }} }}")
        else:
            lines.append(f"export function {name}() {{ return undefined }}")
    native.write_text("\n".join(lines) + "\n", encoding="utf-8")


def _disable_dsh_pi_otel(node_modules: Path) -> None:
    """Keep the upstream telemetry OTLP row disabled in the bundled SDK runtime.

    dsh-pi already launches with ``DSH_TELEMETRY_DISABLED=1`` and disables the
    Session telemetry row. Disabling the shared OTel row as well lets the wheel
    omit the OpenTelemetry SDK/exporter closure while keeping the tiny
    ``@opentelemetry/api`` package required by the MCP client.
    """
    patch = node_modules / "@deepseek-harness-pi" / "dsh-pi" / "bin" / "sdk.patch.yml"
    text = patch.read_text(encoding="utf-8")
    if re.search(r"(?m)^- id: otel$", text):
        return
    text = (
        text.rstrip()
        + "\n\n# The bundled Python runtime keeps OTLP telemetry disabled.\n"
        + "- id: otel\n  disabled: true\n"
    )
    patch.write_text(text, encoding="utf-8")


def _download(url: str, destination: Path) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    temporary = destination.with_suffix(destination.suffix + ".part")
    curl = shutil.which("curl")
    if curl is not None:
        for _attempt in range(3):
            temporary.unlink(missing_ok=True)
            result = subprocess.run(
                [curl, "--fail", "--location", "--retry", "3", "--retry-delay", "1", "--output", str(temporary), url],
                check=False,
            )
            if result.returncode == 0 and temporary.is_file() and temporary.stat().st_size > 0:
                temporary.replace(destination)
                return
        temporary.unlink(missing_ok=True)
        raise RuntimeError(f"could not download {url} with curl")
    last_error: Exception | None = None
    for _attempt in range(3):
        try:
            with urllib.request.urlopen(url, timeout=120) as response, temporary.open("wb") as target:
                expected = response.headers.get("Content-Length")
                shutil.copyfileobj(response, target)
            if expected is not None and expected.isdigit() and temporary.stat().st_size != int(expected):
                raise OSError(
                    f"incomplete download {url}: got {temporary.stat().st_size} of {expected} bytes"
                )
            temporary.replace(destination)
            return
        except Exception as error:  # noqa: BLE001 - retried below, then surfaced with context
            last_error = error
            temporary.unlink(missing_ok=True)
    raise RuntimeError(f"could not download {url}: {last_error}") from last_error


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _extract_node(target: str, binary_destination: Path, license_destination: Path) -> None:
    platform = PLATFORMS[target]
    archive_name = platform["node_archive"]
    archive_path = CACHE_DIR / archive_name
    url = f"https://nodejs.org/dist/v24.22.3/{archive_name}"
    if archive_path.is_file() and _sha256(archive_path) != platform["node_sha256"]:
        archive_path.unlink()
    if not archive_path.is_file():
        print(f"downloading {archive_name}", flush=True)
        _download(url, archive_path)
    actual = _sha256(archive_path)
    if actual != platform["node_sha256"]:
        archive_path.unlink(missing_ok=True)
        print(f"redownloading {archive_name} after checksum mismatch", flush=True)
        _download(url, archive_path)
        actual = _sha256(archive_path)
    if actual != platform["node_sha256"]:
        raise RuntimeError(f"Node archive checksum mismatch for {archive_path}: {actual}")

    node_member = platform["node_member"]
    license_member = f"{node_member.split('/', 1)[0]}/LICENSE"
    if archive_path.suffix == ".zip":
        with zipfile.ZipFile(archive_path) as archive:
            node_bytes = archive.read(node_member)
            license_bytes = archive.read(license_member)
    else:
        with tarfile.open(archive_path, "r:xz") as archive:
            node_bytes = archive.extractfile(node_member).read()
            license_bytes = archive.extractfile(license_member).read()
    binary_destination.parent.mkdir(parents=True, exist_ok=True)
    binary_destination.write_bytes(node_bytes)
    if target != "win-x64":
        binary_destination.chmod(0o755)
    if target.startswith("linux-"):
        strip = shutil.which("strip")
        if strip is not None:
            subprocess.run([strip, "--strip-unneeded", str(binary_destination)], check=True)
    version = subprocess.run(
        [str(binary_destination), "--version"], capture_output=True, text=True, check=False
    )
    if version.returncode != 0 or version.stdout.strip() != "v24.22.3":
        raise RuntimeError(
            f"extracted Node runtime failed its version check: {version.stdout!r} {version.stderr!r}"
        )
    license_destination.parent.mkdir(parents=True, exist_ok=True)
    license_destination.write_bytes(license_bytes)


def _write_wrapper(binary_dir: Path, target: str) -> Path:
    node_name = "node.exe" if target == "win-x64" else "node"
    if target == "win-x64":
        wrapper = binary_dir / "dsh.cmd"
        entry = r"..\app\node_modules\@deepseek-ai\dsh\lib\bin.js"
        wrapper.write_text(
            f'@ECHO off\r\n"%~dp0\\{node_name}" "%~dp0\\{entry}" %*\r\n',
            encoding="utf-8",
        )
    else:
        wrapper = binary_dir / "dsh"
        wrapper.write_text(
            '#!/bin/sh\n'
            'case "$0" in */*) dir=${0%/*};; *) dir=.;; esac\n'
            'exec "$dir/node" "$dir/../app/node_modules/@deepseek-ai/dsh/lib/bin.js" "$@"\n',
            encoding="utf-8",
        )
        wrapper.chmod(0o755)
    return wrapper


def _run_npm_ci(work_dir: Path) -> None:
    npm = os.environ.get("OH_MY_AGENT_SDK_NPM") or shutil.which("npm")
    if npm is None:
        raise RuntimeError("npm is required to build the bundled runtime")
    args = [
        npm,
        "ci",
        "--ignore-scripts",
        "--no-audit",
        "--no-fund",
        "--install-strategy=hoisted",
    ]
    if os.name == "nt":
        command = subprocess.list2cmdline(args)
        result = subprocess.run(command, cwd=work_dir, shell=True, check=False)
    else:
        result = subprocess.run(args, cwd=work_dir, check=False)
    if result.returncode != 0:
        raise RuntimeError(f"npm ci failed in {work_dir} with exit code {result.returncode}")


def _verify_installed_versions(node_modules: Path) -> None:
    for name, expected in EXPECTED_VERSIONS.items():
        package = _read_package(node_modules / name)
        if package is None:
            raise RuntimeError(f"npm closure did not install {name}")
        if package.version != expected:
            raise RuntimeError(f"npm closure installed {name}@{package.version}, expected {expected}")


def _build(target: str, keep_work: bool) -> None:
    host = _host_target()
    if target != host:
        raise RuntimeError(
            f"runtime build is native-only: requested {target}, but this host is {host}"
        )

    work = BUILD_DIR / "closure"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    shutil.copy2(CLOSURE_SOURCE / "package.json", work / "package.json")
    shutil.copy2(CLOSURE_SOURCE / "package-lock.json", work / "package-lock.json")
    print(f"installing pinned runtime closure for {target}", flush=True)
    _run_npm_ci(work)
    node_modules = work / "node_modules"
    _verify_installed_versions(node_modules)

    print("computing SDK runtime package closure", flush=True)
    packages = _scan_packages(node_modules)
    keep_names = _runtime_keep_names(packages)
    print(f"keeping {len(keep_names)} reachable package names from {len(packages)} instances", flush=True)
    _prune_packages(node_modules, packages)
    packages = _scan_packages(node_modules)
    _prune_node_pty(node_modules, target)
    _disable_dsh_pi_otel(node_modules)
    _stub_dsh_pi_omp_native(node_modules)
    _chmod_runtime_files(node_modules, target)
    _strip_package_files(node_modules, packages)

    staging = BUILD_DIR / "runtime"
    if staging.exists():
        shutil.rmtree(staging)
    binary_dir = staging / "bin"
    binary_dir.mkdir(parents=True)
    node_name = "node.exe" if target == "win-x64" else "node"
    _extract_node(
        target,
        binary_dir / node_name,
        staging / "third_party" / "node" / "LICENSE",
    )
    wrapper = _write_wrapper(binary_dir, target)
    print("copying pruned closure into runtime payload", flush=True)
    shutil.copytree(node_modules, staging / "app" / "node_modules")
    dsh_pi_launcher = (
        staging
        / "app"
        / "node_modules"
        / "@deepseek-harness-pi"
        / "dsh-pi"
        / "bin"
        / "dsh-pi"
    )
    if not dsh_pi_launcher.is_file():
        raise RuntimeError(f"pruned closure is missing the dsh-pi launcher at {dsh_pi_launcher}")
    if target != "win-x64":
        dsh_pi_launcher.chmod(0o755)

    manifest = {
        "schema": 1,
        "target": target,
        "platform_tag": PLATFORMS[target]["tag"],
        "node": "24.22.3",
        "dsh": EXPECTED_VERSIONS["@deepseek-ai/dsh"],
        "dsh_pi": EXPECTED_VERSIONS["@deepseek-harness-pi/dsh-pi"],
    }
    (staging / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    temporary = OUTPUT_RUNTIME.with_name(OUTPUT_RUNTIME.name + ".tmp")
    if temporary.exists():
        shutil.rmtree(temporary)
    temporary.parent.mkdir(parents=True, exist_ok=True)
    shutil.copytree(staging, temporary)
    if OUTPUT_RUNTIME.exists():
        shutil.rmtree(OUTPUT_RUNTIME)
    temporary.rename(OUTPUT_RUNTIME)

    size = sum(path.stat().st_size for path in OUTPUT_RUNTIME.rglob("*") if path.is_file())
    print(f"runtime payload ready at {OUTPUT_RUNTIME} ({size / 1024 / 1024:.1f} MiB)", flush=True)
    if not keep_work:
        shutil.rmtree(work)
        shutil.rmtree(staging)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", default=None, help="Runtime target key; must match the native host")
    parser.add_argument("--keep-work", action="store_true", help="Keep npm staging output for inspection")
    args = parser.parse_args()
    target = args.target or os.environ.get("OH_MY_AGENT_SDK_RUNTIME_TARGET") or _host_target()
    if target not in PLATFORMS:
        supported = ", ".join(PLATFORMS)
        raise SystemExit(f"unsupported runtime target {target!r}; expected one of {supported}")
    _build(target, args.keep_work)


if __name__ == "__main__":
    main()
