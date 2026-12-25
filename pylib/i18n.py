"""The installer's and the tools' language, for everything they show the player (prompts, questions, progress, errors).

The maintainer, 2026-11-10: 「同时支持一下英文版本」; 2026-12-11: more languages to come (docs/notes/i18n.md). The languages
are i18n/languages.json's (the plugins' too); the language follows Windows' display language (Simplified Chinese,
Traditional Chinese, Japanese, ...: the matching language when it has one, else English); `installer.py --lang CODE`
(or EDF6_LANG=CODE) overrides it. The choice is put in the environment (ENV) so the processes the installer starts
(the model workers, pylib/model_workers.py; the loadout generator) speak the same language.

Each message is written where it is said, Chinese (the msgid) and English side by side: tr('写入', 'Writing'). Another
language reads i18n/<code>.json by the Chinese text, then its fallback chain, then the English. Fixed keywords a
developer greps a log for (EDF6VC_PACKAGE_OK, the generator's status words, file names) are not translated.
"""
from __future__ import annotations

import json
import os
import sys
from functools import lru_cache

ENV = 'EDF6_LANG'
SOURCE = 'zh-CN'   # the msgids' language (tr's first argument)
ENGLISH = 'en'     # tr's second argument

# A Windows LANGID's PRIMARYLANGID -> the language code (Chinese is split by its sublanguage, _CHINESE_TRADITIONAL).
_PRIMARY = {0x04: 'zh-CN', 0x09: 'en', 0x11: 'ja', 0x12: 'ko', 0x07: 'de', 0x0A: 'es', 0x0C: 'fr', 0x10: 'it', 0x15: 'pl',
            0x16: 'pt', 0x19: 'ru', 0x1F: 'tr', 0x2A: 'vi', 0x1E: 'th', 0x21: 'id'}
_CHINESE_TRADITIONAL = {0x01, 0x03, 0x05}   # SUBLANG_CHINESE_TRADITIONAL (zh-TW), _HONGKONG, _MACAU

_lang: str | None = None


def data_dir() -> str:
    """i18n/: bundled into the frozen exes (tools/build_release.py i18n_data), else the checkout's."""
    if getattr(sys, 'frozen', False):
        return os.path.join(sys._MEIPASS, 'i18n')  # type: ignore[attr-defined]
    return os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'i18n')


@lru_cache(maxsize=None)
def _languages() -> dict:
    with open(os.path.join(data_dir(), 'languages.json'), encoding='utf-8') as f:
        return json.load(f)


def codes() -> tuple[str, ...]:
    """The languages' codes, in languages.json's order."""
    return tuple(x['code'] for x in _languages()['languages'])


def languages() -> list[dict[str, str]]:
    """The languages to pick from, in languages.json's order: [{code, name (the language's own)}]."""
    return [{'code': x['code'], 'name': x['name']} for x in _languages()['languages']]


def parse(text: str) -> str | None:
    """A language's code from its code or alias (any case), None for anything else."""
    t = text.strip().lower()
    for x in _languages()['languages']:
        if t == x['code'].lower() or t in (a.lower() for a in x.get('aliases', ())):
            return x['code']
    return None


def fallback(code: str) -> tuple[str, ...]:
    """The languages tried after `code`'s own pack, in order."""
    for x in _languages()['languages']:
        if x['code'] == code:
            return tuple(x.get('fallback', ()))
    return ()


@lru_cache(maxsize=None)
def pack(code: str) -> dict[str, str]:
    """i18n/<code>.json: {Chinese text: translation}."""
    with open(os.path.join(data_dir(), f'{code}.json'), encoding='utf-8') as f:
        return json.load(f)


def lang_of(langid: int) -> str:
    """The language for a Windows LANGID: the one of languages.json its language is, else English."""
    primary, sub = langid & 0x3FF, langid >> 10
    code = _PRIMARY.get(primary)
    if code == 'zh-CN' and sub in _CHINESE_TRADITIONAL:
        code = 'zh-TW'
    return code if code in codes() else ENGLISH


def system_lang() -> str:
    """Windows' display language (GetUserDefaultUILanguage) as a language (lang_of); English off Windows."""
    if os.name != 'nt':
        return ENGLISH
    import ctypes
    return lang_of(ctypes.windll.kernel32.GetUserDefaultUILanguage())


def lang() -> str:
    """The language in use: set_lang's, else EDF6_LANG's, else the system's."""
    global _lang
    if _lang is None:
        _lang = parse(os.environ.get(ENV, '')) or system_lang()
        os.environ[ENV] = _lang   # the processes this one starts (model workers) say the same
    return _lang


def set_lang(code: str) -> None:
    """Use `code` (a code or alias of languages.json) from now on, in this process and the ones it starts."""
    global _lang
    got = parse(code)
    if got is None:
        raise ValueError(f'language {code!r}: one of {", ".join(codes())}')
    _lang = got
    os.environ[ENV] = got


def take_lang_arg(argv: list[str]) -> list[str]:
    """`argv` without its --lang CODE / --lang=CODE, which is applied (set_lang). An unknown language is refused."""
    out: list[str] = []
    i = 0
    while i < len(argv):
        arg = argv[i]
        if arg == '--lang' or arg.startswith('--lang='):
            value = arg.partition('=')[2] if '=' in arg else (argv[i + 1] if i + 1 < len(argv) else '')
            i += 1 if '=' in arg else 2
            if parse(value) is None:
                raise SystemExit(f'--lang {value!r}: one of {", ".join(codes())}')
            set_lang(value)
            continue
        out.append(arg)
        i += 1
    return out


def tr(zh: str, en: str) -> str:
    """The message in the language in use: the Chinese (zh-CN), the English, or another language's translation of the
    Chinese (its pack, then its fallback chain; the English when none has it)."""
    for code in (lang(), *fallback(lang())):
        if code == SOURCE:
            return zh
        if code == ENGLISH:
            return en
        text = pack(code).get(zh)
        if text:
            return text
    return en


def is_zh() -> bool:
    """Whether the language in use reads Chinese tables before English ones (zh-CN, and zh-TW through its fallback)."""
    for code in (lang(), *fallback(lang())):
        if code in (SOURCE, ENGLISH):
            return code == SOURCE
    return False


if __name__ == '__main__':   # python pylib/i18n.py: what this machine would pick
    print(lang(), file=sys.stdout)
