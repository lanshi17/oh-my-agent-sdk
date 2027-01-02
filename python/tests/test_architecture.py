"""Layer boundaries for domain, interface and orchestration-service code."""

from __future__ import annotations

import ast
from pathlib import Path

import pytest


PACKAGE = Path(__file__).resolve().parents[1] / "src" / "oh_my_agent_sdk"
PACKAGE_NAME = "oh_my_agent_sdk"
LAYERS = ("domain", "interface", "service")
FACADE_TARGETS = {
    "models.py": "domain",
    "errors.py": "domain",
    "client.py": "interface",
    "api.py": "service",
}
ALLOWED_INTERNAL_IMPORTS = {
    "domain": {"domain"},
    "interface": {"domain", "interface"},
    "service": {"domain", "interface", "service"},
}
IO_MODULES = {
    "os", "pathlib", "subprocess", "threading", "queue", "socket", "shutil",
    "http", "urllib", "time", "logging",
}


def _relative_target(relative_path: Path, node: ast.ImportFrom) -> str | None:
    if node.level == 0:
        module = node.module or ""
        if module == PACKAGE_NAME:
            return None
        if module.startswith(PACKAGE_NAME + "."):
            return module[len(PACKAGE_NAME) + 1:].split(".", 1)[0]
        return None
    # The file's containing package is its directory, expressed relative to PACKAGE.
    package_parts = list(relative_path.parent.parts)
    ascend = node.level - 1
    if ascend > len(package_parts):
        raise AssertionError(f"relative import escapes package in {relative_path}")
    base = package_parts[: len(package_parts) - ascend]
    module = node.module or ""
    parts = [*base, *([part for part in module.split(".") if part])]
    return parts[0] if parts else None


def _imports(relative_path: Path) -> tuple[set[str], set[str]]:
    """Return (internal layer targets, external top-level module names)."""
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
                target = _relative_target(relative_path, node)
                if target is not None:
                    internal.add(target)
            elif node.module:
                if node.module == PACKAGE_NAME:
                    continue
                if node.module.startswith(PACKAGE_NAME + "."):
                    internal.add(node.module[len(PACKAGE_NAME) + 1:].split(".", 1)[0])
                else:
                    external.add(node.module.split(".", 1)[0])
    return internal, external


def _referenced_modules(relative_path: Path) -> set[str]:
    """Return dotted internal module paths referenced by a module."""
    tree = ast.parse((PACKAGE / relative_path).read_text(encoding="utf-8"))
    referenced: set[str] = set()
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            for alias in node.names:
                if alias.name.startswith(PACKAGE_NAME + "."):
                    referenced.add(alias.name[len(PACKAGE_NAME) + 1:])
        elif isinstance(node, ast.ImportFrom):
            if node.level > 0:
                package_parts = list(relative_path.parent.parts)
                ascend = node.level - 1
                base = package_parts[: len(package_parts) - ascend]
                module = node.module or ""
                parts = [*base, *([part for part in module.split(".") if part])]
            elif node.module and node.module.startswith(PACKAGE_NAME + "."):
                parts = node.module[len(PACKAGE_NAME) + 1:].split(".")
            else:
                continue
            if not parts:
                continue
            base_module = ".".join(parts)
            referenced.add(base_module)
            for alias in node.names:
                if alias.name != "*":
                    referenced.add(f"{base_module}.{alias.name}")
    return referenced


def test_layers_exist_with_expected_entry_modules() -> None:
    expected = {
        "domain/__init__.py",
        "domain/models.py",
        "domain/errors.py",
        "domain/runs.py",
        "domain/experimental/__init__.py",
        "interface/__init__.py",
        "interface/client.py",
        "service/__init__.py",
        "service/harness.py",
    }
    missing = sorted(path for path in expected if not (PACKAGE / path).is_file())
    assert missing == [], f"missing layered modules: {missing}"
    assert all((PACKAGE / layer).is_dir() for layer in LAYERS)


@pytest.mark.parametrize(
    ("relative_path", "layer"),
    [
        ("domain/models.py", "domain"),
        ("domain/errors.py", "domain"),
        ("domain/runs.py", "domain"),
        ("domain/experimental/__init__.py", "domain"),
        ("interface/client.py", "interface"),
        ("service/harness.py", "service"),
    ],
)
def test_layer_imports_point_inward(relative_path: str, layer: str) -> None:
    internal, _external = _imports(Path(relative_path))
    disallowed = internal - ALLOWED_INTERNAL_IMPORTS[layer]
    assert disallowed == set(), f"{relative_path} imports outer layer(s): {sorted(disallowed)}"


@pytest.mark.parametrize("relative_path", sorted(FACADE_TARGETS))
def test_legacy_facades_are_thin_compatibility_exports(relative_path: str) -> None:
    path = PACKAGE / relative_path
    assert path.is_file(), f"missing compatibility facade {relative_path}"
    internal, _external = _imports(Path(relative_path))
    allowed = {FACADE_TARGETS[relative_path]}
    assert internal <= allowed, f"{relative_path} re-exports unexpected module(s): {sorted(internal - allowed)}"
    tree = ast.parse(path.read_text(encoding="utf-8"))
    definitions = [
        node.name for node in tree.body if isinstance(node, (ast.ClassDef, ast.FunctionDef, ast.AsyncFunctionDef))
    ]
    assert definitions == [], f"{relative_path} must only re-export, found definitions: {definitions}"


def test_domain_layer_stays_pure_and_io_free() -> None:
    domain_modules = sorted((PACKAGE / "domain").rglob("*.py"))
    assert domain_modules, "domain layer is empty"
    violations: list[str] = []
    for path in domain_modules:
        relative = path.relative_to(PACKAGE)
        _internal, external = _imports(relative)
        banned = external & IO_MODULES
        if banned:
            violations.append(f"{relative}: {sorted(banned)}")
    assert violations == [], f"domain layer imports I/O modules: {violations}"


def test_stable_layers_never_import_experimental() -> None:
    violations: list[str] = []
    for layer in LAYERS:
        for path in sorted((PACKAGE / layer).rglob("*.py")):
            relative = path.relative_to(PACKAGE)
            if relative.parts[1] == "experimental":
                continue
            experimental = {
                module for module in _referenced_modules(relative)
                if module == "domain.experimental" or module.startswith("domain.experimental.")
            }
            if experimental:
                violations.append(str(relative))
    assert violations == [], f"stable layers import experimental modules: {violations}"


def test_root_package_exposes_layered_modules_only_through_facade() -> None:
    top_level = sorted(
        path.name for path in PACKAGE.iterdir()
        if path.is_file() and path.suffix == ".py"
    )
    expected = {"__init__.py", "api.py", "client.py", "errors.py", "models.py"}
    assert set(top_level) <= expected, f"unlayered top-level modules: {sorted(set(top_level) - expected)}"
