"""多语言目录（docs/notes/i18n.md、tools/gen_i18n.py）：C++ msgid 的收集（EDF_TR( / N_( 的宽字面量、相邻拼接、转义、注释与成员调用
不算、非字面量报错），哈希与生成的 static_assert 一致，printf 转换序列的比较，以及仓库现在的 --check 通过（生成文件最新、
每个 C++ msgid 有英文、译文转换一致、无哈希碰撞）。纯文本，不需要游戏文件。"""
from __future__ import annotations

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
import gen_i18n as g  # noqa: E402

checks = 0


def check(ok: bool, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


def texts(source: str) -> list[str]:
    return [m.text for m in g.cpp_msgids(source, 'x.cpp')]


def refused(source: str) -> bool:
    try:
        g.cpp_msgids(source, 'x.cpp')
    except g.SourceError:
        return True
    return False


# Collection.
check(texts('a=EDF_TR(L"支援");') == ['支援'], 'a plain EDF_TR')
check(texts('a=EDF_TR( L"甲"\n   L"乙" );') == ['甲乙'], 'adjacent literals join across lines')
check(texts(r'a=EDF_TR(L"\x4E2D\x6587\n");') == ['中文\n'], 'hex and simple escapes decode')
check(g.decode_literal(r'\x41g\x4E2D\101') == 'Ag中A', 'hex runs to the first non-hex digit; octal')
check(texts(r'a=EDF_TR(L"\xD83D\xDE00");') == ['\U0001F600'], 'a surrogate pair joins')
check(texts('a=EDF_TR(LR"(原样\\n)");') == ['原样\\n'], 'a raw literal is kept as written')
check(texts('a=N_(L"火箭齐射"),b=x?EDF_TR(L"甲"):EDF_TR(L"乙");') == ['火箭齐射', '甲', '乙'], 'N_ and both arms of a ternary')
check(texts('// EDF_TR(L"注释")\n/* N_(L"块注释") */ s=L"EDF_TR(L\\"字符串里\\")";') == [], 'comments and strings are not msgids')
check(texts('template<class T> void f(const T (&ticks)[3]);') == [], 'template names stay available')
check(texts('m.EDF_TR(a);p->EDF_TR(b);x::EDF_TR(c);') == [], 'members and qualified names are not the macro')
check(texts("c='\"';n=1'000;a=EDF_TR(L\"后\");") == ['后'], 'char literals and digit separators do not open strings')
check(refused('a=EDF_TR(name);'), 'EDF_TR of a pointer is refused')
check(refused('a=EDF_TR("narrow");'), 'a narrow literal is refused')
check(refused('a=EDF_TR(L"a" MACRO);'), 'a literal with something else is refused')
lines = g.cpp_msgids('\n\na=EDF_TR(L"三");', 'x.cpp')
check(lines[0].line == 3, 'the msgid line')

# The hash: the C++ static_assert's value is the generator's.
check(g.text_hash('') == g.FNV_BASIS, 'the empty text hashes to the basis')
with open(g.OUT_CATALOG, encoding='utf-8') as f:
    catalog = f.read()
m = re.search(r'static_assert\(HashLiteral\((L"[^)]*")\)==0x([0-9A-F]{16})ull', catalog)
check(bool(m) and m.group(1) == g.PROBE_CPP and int(m.group(2), 16) == g.text_hash(g.PROBE), 'the catalog asserts the probe')
check(texts(f'a=EDF_TR({g.PROBE_CPP});') == [g.PROBE], 'the probe literal decodes to the probe text')

# printf conversions.
check(g.conversions('已呼叫 %ls（%d pt）%%') == ['ls', 'd'], 'conversions')
check(g.conversions('%-5.1f %03d %hs %llu') == ['f', 'd', 'hs', 'llu'], 'flags, width and precision ignored')
check(g.conversions('%ls %d') != g.conversions('%d %ls'), 'order matters')
check(g.fields('写入 {path}（{n} 个）{{x}}') == ['{n}', '{path}'], 'Python format fields')

# --missing uses the installer catalog except for inline English. Shared keys are reported once.
cpp_key = g.Msgid('支援', 'x.cpp', 1)
py_key = g.Msgid('安装', 'x.py', 2)
py_calls = [(py_key, 'Install'), (g.Msgid('支援', 'x.py', 3), 'Support')]
check(g.missing_entries('en', {}, [cpp_key], py_calls) == [cpp_key], 'inline English excludes only Python-only keys')
check(g.missing_entries('ja', {}, [cpp_key], py_calls) == [cpp_key, py_key], 'missing installer and plugin keys')
check(g.missing_entries('ja', {'安装': 'インストール'}, [], py_calls) == [py_calls[1][0]], 'translated keys omitted')

# The languages.
langs = g.load_languages()
check(langs.languages[langs.index(langs.source)].code == 'zh-CN', 'the source language')
check([langs.column(c) for c in g.COLUMNS] == [0, 1, 2, 3], 'each column language reads its own column')
check(set(langs.packs()) == {x.code for x in langs.languages} - {'zh-CN'}, 'a pack per language but the source')
for code in langs.packs():
    check(os.path.isfile(g.pack_path(code)), f'i18n/{code}.json exists')

# The repository as committed.
check(g.check() == 0, 'python tools/gen_i18n.py --check')
print(f'i18n catalog: {checks} checks ok')
