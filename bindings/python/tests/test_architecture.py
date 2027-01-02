"""Architecture gates for the Python binding.

The Python package is an adapter over the stable C ABI in ``interfaces/c``.
Domain, protocol, routing, lifecycle and projection logic lives in the C++
core/runtime layers; this binding only marshals JSON, maps exceptions and
exposes language ergonomics.
"""

from __future__ import annotations

import ast
from pathlib import Path

import pytest


PACKAGE = Path(__file__).resolve().parents[1] / "src" / "oh_my_agent_sdk"
PACKAGE_NAME = "oh_my_agent_sdk"
BINDING_MODULES = ("__init__.py", "client.py", "models.py", "exceptions.py")
FORBIDDEN_ADAPTER_IMPORTS = {
    "subprocess", "threading", "queue", "socket", "selectors", "shutil",
    "multiprocessing", "asyncio", "http", "urllib", "ctypes", "cffi",
}
FORBIDDEN_ADAPTER_TOKENS = (
    "Popen", "os.fork", "os.exec", "socket.", "Thread(",
    "select.", "poll(", "subprocess.",
)


def _imports(relative_path: Path) -> tuple[set[str], set[str]]:
    tree = ast.parse((PACKAGE / relative_path).read_text(encoding="utf-8"))
    internal: set[str] = set()
    external: set[str] = set()
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            for alias in node.names:
                name = alias.name
                if name == PACKAGE_NAME:
                    continue
                if name.startswith(PACKAGE_NAME + "."):
                    internal.add(name[len(PACKAGE_NAME) + 1:].split(".", 1)[0])
                else:
                    external.add(name.split(".", 1)[0])
        elif isinstance(node, ast.ImportFrom):
            if node.level > 0:
                continue
            if node.module:
                if node.module == PACKAGE_NAME:
                    continue
                if node.module.startswith(PACKAGE_NAME + "."):
                    internal.add(node.module[len(PACKAGE_NAME) + 1:].split(".", 1)[0])
                else:
                    external.add(node.module.split(".", 1)[0])
    return internal, external


def test_python_binding_layout_exists() -> None:
    expected = {
        "__init__.py",
        "client.py",
        "models.py",
        "exceptions.py",
        "errors.py",
        "_native/__init__.py",
        "_native/_core.cpp",
        "domain/__init__.py",
        "domain/experimental/__init__.py",
    }
    missing = sorted(path for path in expected if not (PACKAGE / path).is_file())
    assert missing == [], f"missing Python binding modules: {missing}"
    for removed in ("interface", "service", "domain/models.py", "domain/errors.py", "domain/runs.py"):
        assert not (PACKAGE / removed).exists(), f"native core logic duplicated in binding: {removed}"


@pytest.mark.parametrize("relative_path", BINDING_MODULES)
def test_binding_modules_are_thin_adapters(relative_path: str) -> None:
    _internal, external = _imports(Path(relative_path))
    banned = external & FORBIDDEN_ADAPTER_IMPORTS
    assert banned == set(), f"{relative_path} imports transport primitives: {sorted(banned)}"
    source = (PACKAGE / relative_path).read_text(encoding="utf-8")
    found = [token for token in FORBIDDEN_ADAPTER_TOKENS if token in source]
    assert found == [], f"{relative_path} contains transport/runtime logic: {found}"


def test_errors_facade_only_reexports() -> None:
    path = PACKAGE / "errors.py"
    tree = ast.parse(path.read_text(encoding="utf-8"))
    definitions = [
        node.name for node in tree.body
        if isinstance(node, (ast.ClassDef, ast.FunctionDef, ast.AsyncFunctionDef))
    ]
    assert definitions == [], f"errors.py must only re-export, found: {definitions}"


def test_experimental_namespace_is_reserved_and_not_imported() -> None:
    experimental = PACKAGE / "domain" / "experimental" / "__init__.py"
    assert experimental.is_file()
    for relative in BINDING_MODULES:
        source = (PACKAGE / relative).read_text(encoding="utf-8")
        assert "domain.experimental" not in source
        assert ".experimental" not in source


def test_python_never_defines_c_abi_entry_points() -> None:
    for path in sorted(PACKAGE.rglob("*.py")):
        source = path.read_text(encoding="utf-8")
        assert "oms_client_" not in source
        assert "oms_harness_" not in source
        assert "oms_session_" not in source
