"""构建流程：生成 msime.db 和 others.db 两个产物，写清单与校验和，整套检查通过后再替换 MetasequoiaImeDict/out/。"""

from __future__ import annotations

import hashlib
import importlib.util
import json
import shutil
import sqlite3
import time
from contextlib import closing
from datetime import datetime, timezone
from pathlib import Path

from . import inputs, others_db, pinyin_db, symbols_db, textutil

ROOT = Path(__file__).resolve().parents[2]
DICT_ROOT = ROOT / "MetasequoiaImeDict"
OUT = DICT_ROOT / "out"
BACKUP = DICT_ROOT / "out.bak"
CACHE = DICT_ROOT / "cache" / "inputs"
MARKER = "local-dictionary.json"
REPOSITORY = "metasequoiaime/msime-dictionary"

NOTICE_FILES = ()

_spec = importlib.util.spec_from_file_location("dictionary_product", ROOT / "scripts" / "dictionary_product.py")
_product = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_product)


class Stages:
    """逐阶段打印耗时与结果，和 Rust 构建器的 [build]/[done] 输出对应。"""

    def __call__(self, name: str, action):
        print(f"[build] {name}", flush=True)
        started = time.perf_counter()
        summary = action()
        print(f"[done] {name} in {time.perf_counter() - started:.1f}s: {summary}", flush=True)
        return summary


def build_msime(source: inputs.Inputs, path: Path, stage: Stages) -> None:
    connection = sqlite3.connect(path)
    try:
        stage("quanpin", lambda: pinyin_db.build_quanpin(
            connection, pinyin_db.pinyin_next_files(source.dictionary / pinyin_db.pinyin_next_base(source.dictionary))))
        stage("latin-words", lambda: pinyin_db.build_latin_words(
            connection, source.source(pinyin_db.latin_words_path(source.dictionary))))

        def words(relative: str):
            entries = pinyin_db.parse_word_list(textutil.read(source.source(relative)), relative)
            inserted, promoted, unchanged = pinyin_db.apply_words(connection, entries)
            return f"{len(entries)} entries: {inserted} inserted, {promoted} promoted, {unchanged} already at or above their weight"

        stage("custom-words", lambda: words("custom/words.txt"))

        def corrections():
            name = "pinyin-reading-corrections.txt"
            entries = pinyin_db.parse_reading_corrections(textutil.read(source.resource(name)), name)
            removed, stale, kept = pinyin_db.apply_reading_corrections(connection, entries)
            return (f"{len(entries)} entries: {removed} rows removed, {stale} with no wrong row, "
                    f"{kept} kept for lack of a row at the correct reading")

        stage("reading-corrections", corrections)

        textutil.integrity_check(connection)
        with connection:
            textutil.analyze(connection, optimize=True)
    finally:
        connection.close()
    textutil.freeze(path)


def build_others(source: inputs.Inputs, path: Path, stage: Stages) -> None:
    pinyin = others_db.Pinyin(textutil.read(source.resource("pinyin-overrides.txt")), "pinyin-overrides.txt")
    connection = sqlite3.connect(path)
    try:
        def emoji():
            catalog = others_db.read_emoji_catalog(textutil.read(source.resource("emoji/emoji_catalog.txt")), "emoji_catalog.txt")
            zh = others_db.load_keyword_map(textutil.read(source.resource("emoji/emoji.txt")), "emoji.txt")
            en = others_db.load_keyword_map(textutil.read(source.resource("emoji/emoji_en.txt")), "emoji_en.txt")
            rows = others_db.emoji_rows(pinyin, catalog, zh, en)
            return f"{len(rows)} emoji, {others_db.build_emoji(connection, rows)} rows"

        stage("emoji", emoji)

        def kaomoji():
            mapping = others_db.load_keyword_map(textutil.read(source.resource("kaomoji/kaomoji.txt")), "kaomoji.txt")
            return f"{others_db.build_kaomoji(connection, mapping)} kaomoji"

        stage("kaomoji", kaomoji)

        def symbols():
            groups = symbols_db.parse_wanxiang(textutil.read(source.source(symbols_db.WANXIANG)))
            codex = symbols_db.parse_codex(textutil.read(source.source(symbols_db.CODEX)))
            excluded = symbols_db.parse_unrenderable(textutil.read(source.source(symbols_db.UNRENDERABLE)))
            catalog = symbols_db.catalog_rows(pinyin, groups, codex, excluded)
            symbols_db.build(connection, catalog)
            return f"{len(catalog)} panel symbols from {len(groups)} groups and {len(codex)} codex names, {len(excluded)} unrenderable left out"

        stage("symbols", symbols)
    finally:
        connection.close()
    textutil.freeze(path)


def build_all(source: inputs.Inputs, staging: Path) -> None:
    stage = Stages()
    build_msime(source, staging / "msime.db", stage)
    build_others(source, staging / "others.db", stage)


def check_outputs(directory: Path) -> None:
    """与 Prepare-PackageFiles.ps1 和引擎读取方式对应的最低检查。"""
    with closing(sqlite3.connect(f"file:{directory / 'msime.db'}?mode=ro", uri=True)) as msime:
        tables = {row[0] for row in msime.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        for table in ("tbl_1_a", "tbl_2_n", "tbl_others_s"):
            if table not in tables or not msime.execute(f'SELECT 1 FROM "{table}" LIMIT 1').fetchone():
                raise ValueError(f"msime.db 缺少表或表为空：{table}")
        for removed in ("wubi86", "wubi98", "wubixsj", "quick_parases", "japanese_lexicon"):
            if removed in tables:
                raise ValueError(f"msime.db 不应包含已删除的表：{removed}")
    with closing(sqlite3.connect(f"file:{directory / 'others.db'}?mode=ro", uri=True)) as others:
        tables = {row[0] for row in others.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        for table in ("emoji", "kaomoji_catalog", "symbol_catalog"):
            if table not in tables or not others.execute(f'SELECT 1 FROM "{table}" LIMIT 1').fetchone():
                raise ValueError(f"others.db 缺少表或表为空：{table}")
        for removed in ("emoji_pinyin", "kaomoji_pinyin", "kaomoji", "symbol_code"):
            if removed in tables:
                raise ValueError(f"others.db 不应包含已删除的表：{removed}")


def write_manifests(directory: Path, commit: str, dirty: bool, msime_commit: str) -> None:
    files = {name: {"sha256": inputs.sha256(directory / name), "size": (directory / name).stat().st_size}
             for name in sorted(_product.DESKTOP_FILES)}
    lock = json.loads(inputs.LOCK.read_text(encoding="utf-8"))
    # 与产品锁里旧词库的 dictionary-manifest.json 同一格式，dictionary_product.verify_product 能校验。
    manifest = {
        "manifest_version": 1,
        "profile": "desktop",
        "format_version": 1,
        "engine_compatibility": {"dictionary_format": 1},
        "source": {"repository": REPOSITORY, "path": ".", "commit": commit, "dirty": dirty},
        "sqlite_journal_mode": "delete",
        "format_contract_commit": msime_commit,
        "custom_dictionary_commit": commit,
        "custom_dictionary_repository": REPOSITORY,
        "custom_dictionary_path": "custom",
        "references": {
            "msime": {"repository": f"https://github.com/{lock['msime']['repository']}.git", "commit": msime_commit},
        },
        "features": ["pinyin", "emoji", "kaomoji", "symbols"],
        "files": files,
    }
    (directory / _product.MANIFEST_NAME).write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n",
                                                    encoding="utf-8")
    _product.verify_product(directory, "desktop")

    outputs = sorted(set(_product.DESKTOP_FILES) | set(NOTICE_FILES) | {_product.MANIFEST_NAME})
    (directory / "SHA256SUMS.txt").write_text(
        "".join(f"{inputs.sha256(directory / name)}  {name}\n" for name in outputs), encoding="utf-8")
    marker = {
        "built_from": "source",
        "repository": REPOSITORY,
        "custom_dictionary_commit": commit,
        "dirty": dirty,
        "msime_commit": msime_commit,
        "builder": builder_digest(),
        "built_at": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "files": {name: inputs.sha256(directory / name) for name in outputs + ["SHA256SUMS.txt"]},
    }
    (directory / MARKER).write_text(json.dumps(marker, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def builder_digest() -> str:
    """构建器自身（本目录的 .py 与 inputs.lock.json，加上入口脚本）的摘要：构建规则变了，同一份源数据也要重建。"""
    digest = hashlib.sha256()
    here = Path(__file__).resolve().parent
    for path in sorted([*here.glob("*.py"), here / "inputs.lock.json", ROOT / "scripts" / "build-dictionary.py"]):
        digest.update(path.name.encode("utf-8") + b"\0" + path.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    return digest.hexdigest()


def stale_reason(commit: str, dirty: bool) -> str | None:
    """out/ 不是由这份 msime-dictionary 提交和当前构建器构建的就返回原因；工作区有未提交改动时总是重建。"""
    try:
        marker = verify_out()
    except ValueError as error:
        return str(error)
    if dirty or not commit:
        return "msime-dictionary 有未提交的改动"
    if marker.get("dirty"):
        return "上次构建时 msime-dictionary 有未提交的改动"
    if marker.get("custom_dictionary_commit") != commit:
        return f"msime-dictionary 已从 {marker.get('custom_dictionary_commit', '')[:12]} 变为 {commit[:12]}"
    if marker.get("builder") != builder_digest():
        return "构建脚本有改动"
    return None


def verify_out() -> dict:
    marker_path = OUT / MARKER
    if not marker_path.is_file():
        raise ValueError(f"{OUT} 不是 build-dictionary.py 构建的词库（没有 {MARKER}）")
    marker = json.loads(marker_path.read_text(encoding="utf-8"))
    for name, digest in marker["files"].items():
        path = OUT / name
        if not path.is_file() or inputs.sha256(path) != digest:
            raise ValueError(f"{name} 与 {MARKER} 记录的摘要不符，重新运行 build-dictionary.py")
    return marker


def install(staging: Path) -> None:
    if OUT.exists():
        if not (OUT / MARKER).is_file() and not BACKUP.exists():
            # 产品锁的旧词库只备份一次，之后再构建不会把备份覆盖掉。
            print(f"备份旧词库到 {BACKUP}")
            shutil.copytree(OUT, BACKUP)
        shutil.rmtree(OUT)
    shutil.copytree(staging, OUT)
