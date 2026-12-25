"""The plugins' translations (docs/notes/i18n.md): collects the msgids of the sources and writes the C++ catalog.

  msgids    EDF_TR(L"...") and N_(L"...") in src/, autoturret/, common/ (C++; adjacent literals joined, escapes decoded), and
            the Chinese side of tr('中文', 'English') in tools/ and pylib/ (Python: its English stays inline)
  packs     i18n/<code>.json for each language of i18n/languages.json but the source one: {"<zh-CN text>": "<text>"}
  writes    src/i18n_languages.inc  the languages (src/i18n_lang.h includes it)
            src/i18n_catalog.inc    each language's translations of the C++ msgids, sorted by the msgid's hash
                                    (src/i18n.h includes it), and a static_assert that the C++ hash is this one
            i18n/*.json             rewritten sorted (the one canonical form, so merges stay clean)

  python tools/gen_i18n.py                  write them
  python tools/gen_i18n.py --check          exit 1 when a written file is stale, a C++ msgid has no English, a translation's
                                            printf conversions differ from its msgid's, or two msgids share a hash; reports
                                            (not fails) stale pack entries and the other languages' coverage (CI)
  python tools/gen_i18n.py --missing en     list missing C++ translations (installer English stays inline)
  python tools/gen_i18n.py --missing ja     list missing C++ and installer translations (file:line and text)
  python tools/gen_i18n.py --add en F.json  merge F.json's {"msgid": "text"} into i18n/en.json (sorted), then regenerate
"""
from __future__ import annotations

import ast
import json
import os
import re
import sys
from dataclasses import dataclass

if hasattr(sys.stdout, 'reconfigure'):   # the msgids are Chinese: CI's console is cp1252
    sys.stdout.reconfigure(encoding='utf-8')

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401,E402  直接运行时补上 PYTHONPATH 的目录

ROOT = os.path.normpath(os.path.join(HERE, '..'))
I18N = os.path.join(ROOT, 'i18n')
LANGUAGES = os.path.join(I18N, 'languages.json')
OUT_LANGUAGES = os.path.join(ROOT, 'src', 'i18n_languages.inc')
OUT_CATALOG = os.path.join(ROOT, 'src', 'i18n_catalog.inc')
CPP_DIRS = ('src', 'autoturret', 'common')
CPP_EXT = ('.cpp', '.h', '.inc', '.hpp')
# Not scanned: the runtime itself (its comments and #define name EDF_TR( / N_( without a msgid) and the generated outputs.
CPP_SKIP = {os.path.normpath(os.path.join(ROOT, p)) for p in ('src/i18n.h', 'src/i18n_lang.h')} | {OUT_LANGUAGES, OUT_CATALOG}
PY_DIRS = ('tools', 'pylib')
# The four-column tables' columns (src/i18n_lang.h kColumns): every one of these codes must be a language.
COLUMNS = ('en', 'zh-CN', 'zh-TW', 'ja')
MAX_FALLBACKS = 4   # src/i18n_lang.h kMaxFallbacks
# The text the static_assert hashes in C++ and here: CJK, Latin-1 and a character outside the BMP (a surrogate pair).
PROBE = '支援 é \U0001F600'
PROBE_CPP = r'L"\u652F\u63F4 \u00E9 \U0001F600"'

FNV_BASIS = 0xCBF29CE484222325
FNV_PRIME = 0x100000001B3
MASK = (1 << 64) - 1


def text_hash(text: str) -> int:
    """FNV-1a 64 over the text's UTF-16LE bytes (src/i18n.h HashOf)."""
    h = FNV_BASIS
    for b in text.encode('utf-16-le', 'surrogatepass'):
        h = ((h ^ b) * FNV_PRIME) & MASK
    return h


# ---- the languages ----

@dataclass(frozen=True)
class Language:
    code: str
    name: str
    game: int | None
    fallback: tuple[str, ...]
    aliases: tuple[str, ...]


@dataclass(frozen=True)
class Languages:
    source: str
    game_default: str
    languages: tuple[Language, ...]

    def index(self, code: str) -> int:
        return [x.code for x in self.languages].index(code)

    def by_code(self, code: str) -> Language:
        return self.languages[self.index(code)]

    def packs(self) -> list[str]:
        """The languages that have a pack (all but the source)."""
        return [x.code for x in self.languages if x.code != self.source]

    def column(self, code: str) -> int:
        """The four-column tables' column `code` reads: its own, else its fallback chain's first, else the game default's."""
        for c in (code, *self.by_code(code).fallback, self.game_default):
            if c in COLUMNS:
                return COLUMNS.index(c)
        raise ValueError(f'{code}: no column')


def load_languages(path: str = LANGUAGES) -> Languages:
    with open(path, encoding='utf-8') as f:
        raw = json.load(f)
    langs = tuple(Language(x['code'], x['name'], x.get('game'), tuple(x.get('fallback', ())), tuple(x.get('aliases', ())))
                  for x in raw['languages'])
    out = Languages(raw['source'], raw['game_default'], langs)
    codes = [x.code for x in langs]
    problems = []
    if len(set(c.lower() for c in codes)) != len(codes):
        problems.append('a language code twice')
    if out.source not in codes or out.game_default not in codes:
        problems.append('source / game_default is not a language')
    problems += [f'column language {c} missing' for c in COLUMNS if c not in codes]
    games = [x.game for x in langs if x.game is not None]
    if len(set(games)) != len(games):
        problems.append('a game index twice')
    spellings = [c.lower() for c in codes] + [a.lower() for x in langs for a in x.aliases]
    if len(set(spellings)) != len(spellings) or 'auto' in spellings:
        problems.append('a code / alias twice (or "auto")')
    for x in langs:
        if len(x.fallback) > MAX_FALLBACKS or any(f not in codes or f == x.code for f in x.fallback):
            problems.append(f'{x.code}: bad fallback {x.fallback}')
        if not all(c.isascii() for c in x.code + ''.join(x.aliases)):
            problems.append(f'{x.code}: a code / alias is not ASCII')
    if problems:
        raise SystemExit(f'{os.path.relpath(path, ROOT)}: ' + '; '.join(problems))
    return out


def pack_path(code: str) -> str:
    return os.path.join(I18N, f'{code}.json')


def load_pack(code: str) -> dict[str, str]:
    with open(pack_path(code), encoding='utf-8') as f:
        data = json.load(f)
    if not isinstance(data, dict) or not all(isinstance(k, str) and isinstance(v, str) for k, v in data.items()):
        raise SystemExit(f'i18n/{code}.json: not a flat {{"msgid": "text"}} object')
    return data


def pack_text(data: dict[str, str]) -> str:
    """The one canonical form of a pack."""
    return json.dumps(data, ensure_ascii=False, indent=1, sort_keys=True) + '\n'


# ---- the C++ msgids ----

@dataclass(frozen=True)
class Msgid:
    text: str
    path: str    # repository-relative, '/'
    line: int


class SourceError(Exception):
    pass


_SIMPLE = {'n': '\n', 't': '\t', 'r': '\r', 'a': '\a', 'b': '\b', 'f': '\f', 'v': '\v', '\\': '\\', "'": "'", '"': '"',
           '?': '?', '0': '\0'}
_HEX = '0123456789abcdefABCDEF'
_PREFIXES = {'L', 'u8', 'u', 'U', 'R', 'LR', 'u8R', 'uR', 'UR'}


def decode_literal(body: str) -> str:
    """A (non-raw) C++ string literal's body (between the quotes) as text: escapes decoded as C++ does (\\x takes every
    hex digit that follows), UTF-16 surrogate pairs joined."""
    units: list[int] = []
    i = 0
    while i < len(body):
        c = body[i]
        if c != '\\':
            units.append(ord(c))
            i += 1
            continue
        e = body[i + 1]
        if e == 'x':
            j = i + 2
            while j < len(body) and body[j] in _HEX:
                j += 1
            units.append(int(body[i + 2:j], 16))
            i = j
        elif e in 'uU':
            n = 4 if e == 'u' else 8
            units.append(int(body[i + 2:i + 2 + n], 16))
            i += 2 + n
        elif e in '01234567':
            j = i + 1
            while j < len(body) and j < i + 4 and body[j] in '01234567':
                j += 1
            units.append(int(body[i + 1:j], 8))
            i = j
        elif e in _SIMPLE:
            units.append(ord(_SIMPLE[e]))
            i += 2
        else:
            raise SourceError(f'unknown escape \\{e}')
    raw = ''.join(map(chr, units))
    return raw.encode('utf-16-le', 'surrogatepass').decode('utf-16-le', 'surrogatepass')


def tokens(text: str):
    """C++ tokens enough to find the msgid macros: ('id', name, line), ('str', prefix, body-or-text, line, raw),
    ('p', char, line); comments and char / number literals skipped."""
    i, n, line = 0, len(text), 1
    while i < n:
        c = text[i]
        if c == '\n':
            line += 1
            i += 1
        elif c in ' \t\r\f\v\\':
            i += 1
        elif text.startswith('//', i):
            j = text.find('\n', i)
            i = n if j < 0 else j
        elif text.startswith('/*', i):
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            line += text.count('\n', i, j)
            i = j
        elif c.isalpha() or c == '_':
            j = i + 1
            while j < n and (text[j].isalnum() or text[j] == '_'):
                j += 1
            word = text[i:j]
            if j < n and text[j] == '"' and word in _PREFIXES:
                start = line
                j, body, raw, line = _string(text, j, line, word.endswith('R'))
                yield ('str', word, body, start, raw)
            elif j < n and text[j] == "'" and word in ('L', 'u8', 'u', 'U'):
                i = _char(text, j)
                continue
            else:
                yield ('id', word, line)
            i = j
        elif c.isdigit() or (c == '.' and i + 1 < n and text[i + 1].isdigit()):
            j = i + 1
            while j < n and (text[j].isalnum() or text[j] in "._'" or (text[j] in '+-' and text[j - 1] in 'eEpP')):
                j += 1
            i = j
        elif c == '"':
            start = line
            i, body, raw, line = _string(text, i, line, False)
            yield ('str', '', body, start, raw)
        elif c == "'":
            i = _char(text, i)
        else:
            yield ('p', c, line)
            i += 1


def _string(text: str, i: int, line: int, raw: bool) -> tuple[int, str, bool, int]:
    """The literal opening at text[i] == '"': (the index past it, its body, whether raw, the line it ends on)."""
    if raw:
        k = text.index('(', i)
        delim = text[i + 1:k]
        end = text.index(')' + delim + '"', k)
        body = text[k + 1:end]
        return end + len(delim) + 2, body, True, line + text.count('\n', i, end)
    j = i + 1
    while text[j] != '"':
        if text[j] == '\\':
            j += 1
        elif text[j] == '\n':
            raise SourceError(f'line {line}: a string literal runs past the end of its line')
        j += 1
    return j + 1, text[i + 1:j], False, line


def _char(text: str, i: int) -> int:
    j = i + 1
    while j < len(text) and text[j] != "'":
        j += 2 if text[j] == '\\' else 1
    return j + 1


def cpp_msgids(text: str, path: str) -> list[Msgid]:
    """The EDF_TR( / N_( msgids of one C++ source. Raises SourceError on a EDF_TR / N_ whose argument is not wide literals alone."""
    toks = list(tokens(text))
    out = []
    for k, tok in enumerate(toks):
        if tok[0] != 'id' or tok[1] not in ('EDF_TR', 'N_'):
            continue
        if k + 1 >= len(toks) or toks[k + 1][:2] != ('p', '('):
            continue
        before = ''.join(t[1] for t in toks[max(0, k - 2):k] if t[0] == 'p')
        if before.endswith(('.', '::', '->')):   # a member / qualified name, not the macro
            continue
        j, parts = k + 2, []
        while j < len(toks) and toks[j][0] == 'str':
            parts.append(toks[j])
            j += 1
        where = f'{path}:{tok[2]}'
        if not parts or j >= len(toks) or toks[j][:2] != ('p', ')'):
            raise SourceError(f'{where}: {tok[1]}( needs wide string literals alone (L"..."); a pointer goes through i18n::Tr')
        if any(p[1] not in ('L', 'LR') for p in parts):
            raise SourceError(f'{where}: {tok[1]}( needs L"..." literals (wide), not {parts[0][1] or "narrow"} ones')
        try:
            msg = ''.join(p[2] if p[4] else decode_literal(p[2]) for p in parts)
        except SourceError as e:
            raise SourceError(f'{where}: {e}') from None
        if not msg:
            raise SourceError(f'{where}: an empty msgid')
        out.append(Msgid(msg, path, tok[2]))
    return out


def _walk(dirs: tuple[str, ...], ext: tuple[str, ...]):
    for d in dirs:
        for base, subdirs, files in os.walk(os.path.join(ROOT, d)):
            subdirs[:] = sorted(s for s in subdirs if not s.startswith('.') and s not in ('third_party', '__pycache__'))
            for name in sorted(files):
                if name.endswith(ext):
                    yield os.path.join(base, name)


def _rel(path: str) -> str:
    return os.path.relpath(path, ROOT).replace(os.sep, '/')


def collect_cpp() -> list[Msgid]:
    out = []
    for path in _walk(CPP_DIRS, CPP_EXT):
        if os.path.normpath(path) in CPP_SKIP:
            continue
        with open(path, encoding='utf-8', errors='surrogateescape') as f:
            text = f.read()
        if 'EDF_TR(' not in text and 'N_(' not in text:
            continue
        out += cpp_msgids(text, _rel(path))
    return out


# ---- the Python msgids ----

def py_msgids(text: str, path: str) -> tuple[list[tuple[Msgid, str]], int]:
    """The tr('zh', 'en') calls of one Python source: ((msgid, its inline English), ...) and how many had a computed
    (f-string / expression) Chinese side (those cannot be looked up)."""
    tree = ast.parse(text, path)
    out, dynamic = [], 0
    for node in ast.walk(tree):
        if not isinstance(node, ast.Call) or len(node.args) < 2:
            continue
        f = node.func
        if not ((isinstance(f, ast.Name) and f.id == 'tr') or (isinstance(f, ast.Attribute) and f.attr == 'tr'
                                                                 and isinstance(f.value, ast.Name) and f.value.id == 'i18n')):
            continue
        zh, en = node.args[0], node.args[1]
        if isinstance(zh, ast.Constant) and isinstance(zh.value, str):
            out.append((Msgid(zh.value, path, node.lineno), en.value if isinstance(en, ast.Constant) and isinstance(en.value, str) else ''))
        else:
            dynamic += 1
    return out, dynamic


def collect_py() -> tuple[list[tuple[Msgid, str]], int]:
    out, dynamic = [], 0
    for path in _walk(PY_DIRS, ('.py', '.pyw')):
        with open(path, encoding='utf-8') as f:
            text = f.read()
        if 'tr(' not in text:
            continue
        got, d = py_msgids(text, _rel(path))
        out += got
        dynamic += d
    return out, dynamic


# ---- printf / format checks ----

_CONV = re.compile(r'%(?:%|[-+ #0]*(?:\d+|\*)?(?:\.(?:\d+|\*))?(?:hh|h|ll|l|L|z|j|t|I64|I32|I)?([diouxXeEfFgGaAcCsSpn]))')


def conversions(text: str) -> list[str]:
    """A printf format's conversions in order, each its length modifier and type ('d', 'ls', 'hs'; flags, width and
    precision ignored; '%%' none)."""
    out = []
    for m in _CONV.finditer(text):
        if m.group(0) == '%%':
            continue
        spec = m.group(0)
        mod = re.search(r'(hh|h|ll|l|L|z|j|t|I64|I32|I)?[diouxXeEfFgGaAcCsSpn]$', spec)
        out.append(mod.group(0) if mod else spec)
    return out


_FIELD = re.compile(r'(?<!\{)\{[^{}]*\}(?!\})')


def fields(text: str) -> list[str]:
    """A Python str.format text's replacement fields, sorted."""
    return sorted(_FIELD.findall(text))


# ---- writing ----

def _wide(text: str) -> str:
    """`text` as a C++ wide literal (UTF-8 source, /utf-8): control characters as escapes, each closing its piece so no
    hex digit that follows joins the escape."""
    out, piece = [], []
    for ch in text:
        if ch == '\\':
            piece.append('\\\\')
        elif ch == '"':
            piece.append('\\"')
        elif ch == '\n':
            piece.append('\\n')
        elif ch == '\t':
            piece.append('\\t')
        elif ord(ch) < 0x20 or ord(ch) == 0x7F or 0xD800 <= ord(ch) <= 0xDFFF:
            piece.append(f'\\x{ord(ch):04X}')
            out.append('L"' + ''.join(piece) + '"')
            piece = []
        else:
            piece.append(ch)
    if piece or not out:
        out.append('L"' + ''.join(piece) + '"')
    return ' '.join(out)


def _comment(text: str) -> str:
    """`text` safe in a // comment (no line break, no trailing backslash continuing it)."""
    t = text.replace('\\', '\\\\').replace('\r', '\\r').replace('\n', '\\n')
    return t[:60] + ('...' if len(t) > 60 else '')


HEADER = '// Generated by tools/gen_i18n.py from {what}: do not edit (python tools/gen_i18n.py; CI runs --check).'


def render_languages(langs: Languages) -> str:
    out = [HEADER.format(what='i18n/languages.json'),
           '// The languages (src/i18n_lang.h includes it inside namespace i18n): code, native name, the game\'s',
           '// Option_Language index (-1 none), the fallback chain (indexes, -1 padded), the four-column tables\' column.',
           'inline constexpr Language kLanguages[]={']
    for x in langs.languages:
        chain = [langs.index(f) for f in x.fallback] + [-1] * (MAX_FALLBACKS - len(x.fallback))
        game = -1 if x.game is None else x.game
        out.append(f'    {{"{x.code}",{_wide(x.code)},{_wide(x.name)},{game},{{{",".join(map(str, chain))}}},'
                   f'{langs.column(x.code)}}},')
    out += ['};',
            f'inline constexpr int kLanguageCount={len(langs.languages)};',
            f'inline constexpr int kSource={langs.index(langs.source)};        // {langs.source}: the msgids\' language',
            f'inline constexpr int kGameDefault={langs.index(langs.game_default)};   // {langs.game_default}: the game\'s language not read or without a pack',
            '// The language whose own column each of the four columns (en, zh-CN, zh-TW, ja) is.',
            'inline constexpr int kColumnLanguage[kColumns]={' + ','.join(str(langs.index(c)) for c in COLUMNS) + '};',
            'inline constexpr Alias kAliases[]={']
    aliases = [(a, langs.index(x.code)) for x in langs.languages for a in x.aliases]
    out += [f'    {{{_wide(a)},{i}}},' for a, i in aliases] or ['    {nullptr,-1},']
    out.append('};')
    return '\n'.join(out) + '\n'


def render_catalog(langs: Languages, msgids: dict[str, Msgid], packs: dict[str, dict[str, str]]) -> str:
    out = [HEADER.format(what='i18n/<code>.json and the sources\' EDF_TR( / N_( msgids'),
           '// Each language\'s translations of the C++ msgids, sorted by the msgid\'s hash (src/i18n.h includes it inside',
           '// namespace i18n; the source language has none: its text is the msgid).',
           f'static_assert(HashLiteral({PROBE_CPP})==0x{text_hash(PROBE):016X}ull,',
           '              "src/i18n.h HashOf is not tools/gen_i18n.py text_hash");']
    tables = []
    for x in langs.languages:
        rows = sorted((text_hash(k), k, v) for k, v in packs.get(x.code, {}).items() if k in msgids)
        if not rows:
            tables.append('{nullptr,0}')
            continue
        name = 'kPack_' + re.sub(r'\W', '_', x.code)
        out.append(f'inline constexpr Entry {name}[]={{   // {x.code}: {len(rows)}')
        out += [f'    {{0x{h:016X}ull,{_wide(v)}}},   // {_comment(k)}' for h, k, v in rows]
        out.append('};')
        tables.append(f'{{{name},{len(rows)}}}')
    out.append('inline constexpr Table kTables[kLanguageCount]={' + ','.join(tables) + '};')
    return '\n'.join(out) + '\n'


# ---- the run ----

def _read(path: str) -> str | None:
    try:
        with open(path, encoding='utf-8', newline='') as f:
            return f.read().replace('\r\n', '\n')
    except FileNotFoundError:
        return None


def _write(path: str, text: str) -> None:
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)


def gather() -> tuple[Languages, list[Msgid], dict[str, Msgid], dict[str, dict[str, str]]]:
    langs = load_languages()
    try:
        found = collect_cpp()
    except SourceError as e:
        raise SystemExit(f'gen_i18n: {e}') from None
    first: dict[str, Msgid] = {}
    for m in found:
        first.setdefault(m.text, m)
    packs = {c: load_pack(c) for c in langs.packs()}
    return langs, found, first, packs


def outputs(langs: Languages, msgids: dict[str, Msgid], packs: dict[str, dict[str, str]]) -> dict[str, str]:
    files = {OUT_LANGUAGES: render_languages(langs), OUT_CATALOG: render_catalog(langs, msgids, packs)}
    files.update({pack_path(c): pack_text(p) for c, p in packs.items()})
    return files


def check() -> int:
    langs, _found, msgids, packs = gather()
    failed = []
    for path, text in outputs(langs, msgids, packs).items():
        if _read(path) != text:
            failed.append(f'{_rel(path)} is stale: run python tools/gen_i18n.py and commit it')
    hashes: dict[int, str] = {}
    for text in msgids:
        h = text_hash(text)
        if h in hashes:
            failed.append(f'hash collision: {hashes[h]!r} and {text!r} (reword one)')
        hashes[h] = text
    en = packs.get('en', {})
    missing = [m for t, m in msgids.items() if t not in en or not en[t]]
    failed += [f'{m.path}:{m.line}: no English in i18n/en.json for {m.text!r}' for m in missing]
    py, dynamic = collect_py()
    py_ids = {m.text for m, _ in py}
    for code, pack in packs.items():
        for k, v in pack.items():
            if not v:
                failed.append(f'i18n/{code}.json: {k!r} has an empty translation (leave it out instead)')
            elif k in msgids and conversions(k) != conversions(v):
                failed.append(f'i18n/{code}.json: {k!r}: printf conversions {conversions(v)} differ from the msgid\'s {conversions(k)}')
            elif k in py_ids and k not in msgids and fields(k) != fields(v):
                failed.append(f'i18n/{code}.json: {k!r}: format fields {fields(v)} differ from the msgid\'s {fields(k)}')
            elif k in py_ids and k not in msgids and conversions(k) != conversions(v):
                failed.append(f'i18n/{code}.json: {k!r}: printf conversions {conversions(v)} differ from the msgid\'s {conversions(k)}')
    for f in failed:
        print('FAIL', f)
    for code, pack in packs.items():
        stale = sorted(k for k in pack if k not in msgids and k not in py_ids)
        cpp = sum(1 for t in msgids if t in pack)
        pyc = sum(1 for t in py_ids if t in pack)
        print(f'{code}: C++ {cpp}/{len(msgids)}, Python {pyc}/{len(py_ids)}, {len(stale)} stale'
              + (f' (first: {stale[0]!r})' if stale else ''))
    print(f'msgids: C++ {len(msgids)}, Python {len(py_ids)} ({dynamic} tr() with a computed Chinese side not counted)')
    return 1 if failed else 0


def missing_entries(code: str, pack: dict[str, str], cpp: list[Msgid], py: list[tuple[Msgid, str]]) -> list[Msgid]:
    # English installer text comes from tr() itself. A shared C++ key still needs its catalog entry.
    candidates = cpp if code == 'en' else cpp + [m for m, _ in py]
    absent: dict[str, Msgid] = {}
    for m in candidates:
        if not pack.get(m.text):
            absent.setdefault(m.text, m)
    return list(absent.values())


def missing(code: str) -> int:
    langs, found, _msgids, packs = gather()
    if code not in langs.packs():
        raise SystemExit(f'--missing {code}: one of {", ".join(langs.packs())}')
    py = collect_py()[0] if code != 'en' else []
    for m in missing_entries(code, packs[code], found, py):
        print(f'{m.path}:{m.line}\t{json.dumps(m.text, ensure_ascii=False)}')
    return 0


def add(code: str, fragment: str) -> int:
    langs = load_languages()
    if code not in langs.packs():
        raise SystemExit(f'--add {code}: one of {", ".join(langs.packs())}')
    with open(fragment, encoding='utf-8') as f:
        new = json.load(f)
    pack = load_pack(code)
    changed = [k for k, v in new.items() if pack.get(k) not in (None, v)]
    for k in changed:
        print(f'replaced {k!r}: {pack[k]!r} -> {new[k]!r}')
    pack.update(new)
    _write(pack_path(code), pack_text(pack))
    return write()


def write() -> int:
    langs, _found, msgids, packs = gather()
    for path, text in outputs(langs, msgids, packs).items():
        if _read(path) != text:
            _write(path, text)
            print('wrote', _rel(path))
    return 0


def main(argv: list[str]) -> int:
    if '--check' in argv:
        return check()
    if '--missing' in argv:
        return missing(argv[argv.index('--missing') + 1])
    if '--add' in argv:
        i = argv.index('--add')
        return add(argv[i + 1], argv[i + 2])
    return write()


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
