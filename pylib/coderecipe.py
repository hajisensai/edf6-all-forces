"""A generator's code version (its recipe) and the environment its build runs in, without importing any generator.

A recipe is the digest of the generator module's local import closure (also function-local imports): pylib/buildcache.py
keys installed assets by it, pylib/mapcache.py and pylib/derivedcache.py their memos. A onefile executable has no
Python source, so the release ships every recipe in buildcache.RECIPES (tools/build_release.py) and the frozen installer
reads them from there.

Kept apart from buildcache (which names every generator, so importing it reaches the whole repository) so that a
module needing one recipe depends only on this: tools/test_domains.py follows imports, and mapcache importing
buildcache gave hundreds of map tests every plugin domain.
"""
from __future__ import annotations

import ast
import json
import os
import sys
from pathlib import Path
from typing import Any

from modfiles import sha256

RECIPES = 'asset_recipes.json'
MODULE_FOLDERS = ('tools', 'pylib', 'testrange', 'autoturret/tools')
ROOT = str(Path(__file__).resolve().parent.parent)
# Pure installer I/O, caching, concurrency, UI, logging and network orchestration modules that never determine
# generated output bytes. Excluding them from code-recipe closures prevents unrelated installer plumbing edits
# from invalidating every cached asset group, map memo and prebuilt key.
INFRA_MODULES = frozenset({
    '_paths', '_paths_testrange', '_paths_autopilot', '_paths_autoturret',
    'buildcache', 'coderecipe', 'derivedcache', 'gamelease', 'gamedir',
    'i18n', 'install_files', 'ledger', 'mapcache', 'model_workers',
    'modfiles', 'prebuilt', 'procpriority', 'testhub',
})


def source_modules(root: str) -> dict[str, Path]:
    """Unique local modules from the runtime/frozen search set; reject Windows stem aliases.

    Choosing either duplicate silently would fingerprint or freeze a different implementation from the one
    normal source imports execute. CLI wrappers must have their own module names.
    """
    base = Path(root).resolve()
    modules: dict[str, Path] = {}
    names: dict[str, Path] = {}
    for folder in MODULE_FOLDERS:
        for path in sorted((base / folder).glob('*.py')):
            if not path.is_file():
                continue
            identity = path.stem.casefold()
            if identity in names:
                raise ValueError(f'duplicate local module {identity!r}: {names[identity]} and {path}')
            names[identity] = path
            modules[path.stem] = path
    return modules


def _walk_stmt_imports(stmts: list[ast.stmt], imports: set[str]) -> None:
    """Fast statement-only walk collecting Import / ImportFrom (skips all expression nodes)."""
    stack = list(stmts)
    while stack:
        node = stack.pop()
        t = type(node)
        if t is ast.Import:
            for a in node.names:
                imports.add(a.name.split('.')[0])
        elif t is ast.ImportFrom:
            if node.module:
                imports.add(node.module.split('.')[0])
        else:
            body = getattr(node, 'body', None)
            if isinstance(body, list):
                stack.extend(body)
            orelse = getattr(node, 'orelse', None)
            if isinstance(orelse, list):
                stack.extend(orelse)
            finalbody = getattr(node, 'finalbody', None)
            if isinstance(finalbody, list):
                stack.extend(finalbody)
            handlers = getattr(node, 'handlers', None)
            if isinstance(handlers, list):
                for h in handlers:
                    stack.extend(h.body)
            cases = getattr(node, 'cases', None)
            if isinstance(cases, list):
                for c in cases:
                    stack.extend(c.body)


def _imports(raw: bytes) -> set[str]:
    """The top-level names a module imports (also function-local imports and importlib.import_module of a constant or
    of a module-level table's values)."""
    imports: set[str] = set()
    tree = ast.parse(raw)
    if b'import_module' not in raw:
        _walk_stmt_imports(tree.body, imports)
        return imports
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            imports.update(a.name.split('.')[0] for a in node.names)
        elif isinstance(node, ast.ImportFrom) and node.module:
            imports.add(node.module.split('.')[0])
        elif isinstance(node, ast.Call) and isinstance(node.func, ast.Attribute) and node.func.attr == 'import_module' and node.args:
            arg = node.args[0]
            if isinstance(arg, ast.Constant) and isinstance(arg.value, str):
                imports.add(arg.value)
            elif isinstance(arg, ast.Subscript) and isinstance(arg.value, ast.Name):
                for assignment in tree.body:
                    targets = assignment.targets if isinstance(assignment, ast.Assign) else [assignment.target] if isinstance(assignment, ast.AnnAssign) else []
                    if any(isinstance(t, ast.Name) and t.id == arg.value.id for t in targets):
                        imports.update(ast.literal_eval(assignment.value).values())
    return imports


_PARSED: dict[tuple, tuple[str, set[str]]] = {}   # (path, size, mtime) -> (digest, every top-level name it imports)
_SEEDED: dict[str, str] = {}                      # worker-seeded {key: recipe} from the parent process
_ENV_MEMO: tuple[tuple[str, int, int] | None, dict[str, Any]] | None = None


def seed_recipes(mapping: dict[str, str] | None) -> None:
    """Install (or clear, when None) parent-computed recipes inside a spawned worker process."""
    _SEEDED.clear()
    if mapping:
        _SEEDED.update(mapping)


def digests(root: str, generators: dict[str, str]) -> dict[str, str]:
    """{key: module} -> {key: the digest of the module's local dependency closure}. Only the modules some closure
    reaches are read and parsed, each once per call (a module outside every closure cannot change a recipe) and once per
    process while its file is unchanged (path, size and mtime: the tests ask for one group after another, 2026-11-30:
    parsing the closure again for each of 12 calls was 32 s of one spawn-catalog shard's 83)."""
    modules = source_modules(root)
    hashes: dict[str, str] = {}
    dependencies: dict[str, set[str]] = {}

    def read(name: str) -> set[str]:
        if name not in dependencies:
            path = modules[name]
            st = path.stat()
            key = (os.path.normcase(str(path)), st.st_size, st.st_mtime_ns)
            if key not in _PARSED:
                raw = path.read_bytes()
                _PARSED[key] = (sha256(raw), _imports(raw))
            hashes[name] = _PARSED[key][0]
            dependencies[name] = (_PARSED[key][1] & modules.keys()) - INFRA_MODULES
        return dependencies[name]

    out = {}
    for key, module in generators.items():
        seen: set[str] = set()
        pending = [module]
        while pending:
            name = pending.pop()
            if name not in seen:
                seen.add(name)
                pending.extend(read(name) - seen)
        out[key] = sha256(json.dumps({n: hashes[n] for n in sorted(seen)}, sort_keys=True).encode())
    return out


def recipe(key: str, module: str) -> str:
    """The recipe the installer runs for `key` (its generator `module`): from the release's RECIPES when frozen."""
    if getattr(sys, 'frozen', False):
        with (Path(sys._MEIPASS) / 'plugin' / RECIPES).open(encoding='utf-8') as f:
            return json.load(f)[key]
    if key in _SEEDED:
        return _SEEDED[key]
    return digests(ROOT, {key: module})[key]


def environment() -> dict[str, Any]:
    """What a build's result also depends on beyond its code and inputs: the interpreter, numpy (the fitting's
    numerics) and the native helpers (pylib/edf6native.py) the build calls."""
    global _ENV_MEMO
    import edf6native
    dll = edf6native.path()
    try:
        st = os.stat(dll)
        stamp: tuple[str, int, int] | None = (os.path.normcase(dll), st.st_size, st.st_mtime_ns)
    except OSError:
        stamp = None
    if _ENV_MEMO is not None and _ENV_MEMO[0] == stamp:
        return dict(_ENV_MEMO[1])
    try:
        import numpy
    except ModuleNotFoundError as error:
        if error.name != 'numpy':
            raise
        numpy = None  # standalone AutoTurret builds its SGOs and five text tables with the standard library
    from modfiles import sha256_file
    env = {'python': sys.version, 'numpy': None if numpy is None else numpy.__version__,
           'native': sha256_file(dll) if stamp is not None else None}
    _ENV_MEMO = (stamp, env)
    return dict(env)
