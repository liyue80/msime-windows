#!/usr/bin/env python3
"""把构建好的词库（MetasequoiaImeDict/out/ 下的 msime.db、others.db）导出成
安装时由 MetasequoiaImeDictionaryBuild.exe 还原的文本源。导出时会从不含已删除功能的视图中生成数据库，
并写出一份与导出内容一致的 dictionary-manifest.json。

SQLite 的页结构和索引压缩率很差，同样的内容按行写成文本，安装包里能小一大截。这里只做机械导出，
不重新解释数据：拼音去调、权重默认值、纠错这些规则仍然只在 build-dictionary.py 里。

数据库导出格式（UTF-8，只用 \\n 换行），每库一个 <库名>.dump：

    MSIME-DB-DUMP 1
    P<TAB>PRAGMA ...                     建表前执行（user_version 等）
    S<TAB>CREATE TABLE ...               执行一条 SQL（转义见下）
    T<TAB>表名<TAB>列编码<TAB>行数         其后紧跟「行数」行数据，字段以 TAB 分隔
    S<TAB>CREATE INDEX ...               数据之后再建索引、触发器、视图，最后原样写回 sqlite_stat1

列编码每列一个字母：i 整数、t 文本、x 逐值带类型（首字母 n 空、i 整数、r 浮点、t 文本、b 十六进制 BLOB）。
文本把 \\、TAB、\\n、\\r、NUL 转义成 \\\\、\\t、\\n、\\r、\\0。行按 rowid 顺序写出，还原后同权重的先后不变。

用法：
    python scripts/pack-dictionary-source.py --out MetasequoiaImeDict/out --target installer/dictionary_source
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import sqlite3
import sys
import tempfile
from contextlib import closing
from pathlib import Path

DATABASES = ("msime.db", "others.db")
REMOVED_TABLES = ("wubi86", "wubi98", "wubixsj", "quick_parases", "japanese_lexicon")
REMOVED_OTHERS_TABLES = ("emoji_pinyin", "kaomoji_pinyin", "kaomoji", "symbol_code")
# 建表前要恢复的库级设置；page_size 与发布的库一致。
PRAGMAS = ("page_size", "user_version", "application_id")

_ESCAPES = str.maketrans({"\\": "\\\\", "\t": "\\t", "\n": "\\n", "\r": "\\r", "\0": "\\0"})


def escape(text: str) -> str:
    return text.translate(_ESCAPES)


def _tagged(value) -> str:
    if value is None:
        return "n"
    if isinstance(value, int):
        return f"i{value}"
    if isinstance(value, float):
        return f"r{value!r}"
    if isinstance(value, bytes):
        return f"b{value.hex()}"
    return f"t{escape(value)}"


def _codecs(connection: sqlite3.Connection, table: str, columns: int) -> str:
    """每列的值都是整数就用 i，都是文本就用 t，否则逐值带类型。"""
    codecs = []
    for index in range(columns):
        kinds = {row[0] for row in connection.execute(f'SELECT DISTINCT typeof("{_column(connection, table, index)}") FROM "{table}"')}
        codecs.append("i" if kinds <= {"integer"} else "t" if kinds <= {"text"} else "x")
    return "".join(codecs)


def _column(connection: sqlite3.Connection, table: str, index: int) -> str:
    return [row[1] for row in connection.execute(f'PRAGMA table_xinfo("{table}")') if row[6] == 0][index]


def _has_rowid(connection: sqlite3.Connection, table: str) -> bool:
    try:
        connection.execute(f'SELECT rowid FROM "{table}" LIMIT 0')
        return True
    except sqlite3.OperationalError:
        return False


def dump_database(path: Path, target: Path) -> int:
    rows_written = 0
    with closing(sqlite3.connect(f"file:{path}?mode=ro", uri=True)) as connection, \
            target.open("w", encoding="utf-8", newline="\n") as out:
        out.write("MSIME-DB-DUMP 1\n")
        for pragma in PRAGMAS:
            out.write(f"P\tPRAGMA {pragma}={connection.execute(f'PRAGMA {pragma}').fetchone()[0]}\n")
        schema = connection.execute(
            "SELECT type, name, sql FROM sqlite_master WHERE sql IS NOT NULL AND name NOT LIKE 'sqlite\\_%' ESCAPE '\\' "
            "ORDER BY rowid").fetchall()
        tables = [(name, sql) for kind, name, sql in schema if kind == "table"]
        for name, sql in tables:
            out.write(f"S\t{escape(sql)}\n")
        for name, _ in tables:
            columns = len([row for row in connection.execute(f'PRAGMA table_xinfo("{name}")') if row[6] == 0])
            count = connection.execute(f'SELECT count(*) FROM "{name}"').fetchone()[0]
            codecs = _codecs(connection, name, columns)
            out.write(f"T\t{escape(name)}\t{codecs}\t{count}\n")
            order = " ORDER BY rowid" if _has_rowid(connection, name) else ""
            for row in connection.execute(f'SELECT * FROM "{name}"{order}'):
                fields = []
                for codec, value in zip(codecs, row):
                    fields.append(str(value) if codec == "i" else escape(value) if codec == "t" else _tagged(value))
                out.write("\t".join(fields))
                out.write("\n")
            rows_written += count
        for kind, name, sql in schema:
            if kind != "table":
                out.write(f"S\t{escape(sql)}\n")
        # 统计信息原样搬过去，不在安装时重跑 ANALYZE：省时间，查询计划也与构建出的库一致。
        if connection.execute("SELECT 1 FROM sqlite_master WHERE name = 'sqlite_stat1'").fetchone():
            # sqlite_stat1 不许直接 CREATE；ANALYZE sqlite_schema 只建出这张表，不扫用户表。
            out.write("S\tANALYZE sqlite_schema\nS\tDELETE FROM sqlite_stat1\n")
            for literals in connection.execute("SELECT quote(tbl), quote(idx), quote(stat) FROM sqlite_stat1 ORDER BY rowid"):
                out.write(f"S\t{escape(f'INSERT INTO sqlite_stat1 VALUES ({literals[0]}, {literals[1]}, {literals[2]})')}\n")
    return rows_written


def main() -> None:
    # CI 的 Windows runner 上 stdout 是 cp1252 管道，打印中文会抛 UnicodeEncodeError，让整个打包失败。
    # 进度提示只是日志，编码不了的字符写成 \uXXXX 即可。
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="backslashreplace")
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--out", type=Path, required=True, help="构建好的词库目录（MetasequoiaImeDict/out）")
    parser.add_argument("--target", type=Path, required=True, help="导出目录，已有内容会被清空")
    args = parser.parse_args()

    if args.target.exists():
        shutil.rmtree(args.target)
    args.target.mkdir(parents=True)
    # 先复制一份不含已删除表的 msime.db，再机械导出；安装后不会带这些表。
    with tempfile.TemporaryDirectory() as temporary:
        cleaned = Path(temporary) / "msime.db"
        source = sqlite3.connect(f"file:{args.out / 'msime.db'}?mode=ro", uri=True)
        target = sqlite3.connect(cleaned)
        try:
            source.backup(target)
            for table in REMOVED_TABLES:
                target.execute(f'DROP TABLE IF EXISTS "{table}"')
            target.commit()
            target.execute("VACUUM")
        finally:
            target.close()
            source.close()
        rows = dump_database(cleaned, args.target / "msime.dump")
        print(f"msime.db: {rows} 行")
        cleaned_others = Path(temporary) / "others.db"
        source = sqlite3.connect(f"file:{args.out / 'others.db'}?mode=ro", uri=True)
        target = sqlite3.connect(cleaned_others)
        try:
            source.backup(target)
            for table in REMOVED_OTHERS_TABLES:
                target.execute(f'DROP TABLE IF EXISTS "{table}"')
            target.commit()
            target.execute("VACUUM")
        finally:
            target.close()
            source.close()
        rows = dump_database(cleaned_others, args.target / "others.dump")
        print(f"others.db: {rows} 行")

    manifest_path = args.out / "dictionary-manifest.json"
    source_manifest = json.loads(manifest_path.read_text(encoding="utf-8")) if manifest_path.is_file() else {}
    files = {}
    # 计算清理后的 msime.db 摘要和原样导出的 others.db 摘要。
    with tempfile.TemporaryDirectory() as temporary:
        cleaned = Path(temporary) / "msime.db"
        source = sqlite3.connect(f"file:{args.out / 'msime.db'}?mode=ro", uri=True)
        target = sqlite3.connect(cleaned)
        try:
            source.backup(target)
            for table in REMOVED_TABLES:
                target.execute(f'DROP TABLE IF EXISTS "{table}"')
            target.commit()
            target.execute("VACUUM")
        finally:
            target.close()
            source.close()
        cleaned_bytes = cleaned.read_bytes()
        files["msime.db"] = {"sha256": hashlib.sha256(cleaned_bytes).hexdigest(), "size": len(cleaned_bytes)}
    with tempfile.TemporaryDirectory() as temporary:
        cleaned = Path(temporary) / "others.db"
        source = sqlite3.connect(f"file:{args.out / 'others.db'}?mode=ro", uri=True)
        target = sqlite3.connect(cleaned)
        try:
            source.backup(target)
            for table in REMOVED_OTHERS_TABLES:
                target.execute(f'DROP TABLE IF EXISTS "{table}"')
            target.commit()
            target.execute("VACUUM")
        finally:
            target.close()
            source.close()
        others_bytes = cleaned.read_bytes()
        files["others.db"] = {"sha256": hashlib.sha256(others_bytes).hexdigest(), "size": len(others_bytes)}
    manifest = {
        "manifest_version": 1,
        "profile": "desktop",
        "format_version": 1,
        "engine_compatibility": {"dictionary_format": 1},
        "source": source_manifest.get("source", {}),
        "sqlite_journal_mode": source_manifest.get("sqlite_journal_mode", "delete"),
        "format_contract_commit": source_manifest.get("format_contract_commit", ""),
        "custom_dictionary_commit": source_manifest.get("custom_dictionary_commit", ""),
        "custom_dictionary_repository": source_manifest.get("custom_dictionary_repository", ""),
        "custom_dictionary_path": source_manifest.get("custom_dictionary_path", ""),
        "references": {},
        "features": ["pinyin", "emoji", "kaomoji", "symbols"],
        "files": files,
    }
    (args.target / "dictionary-manifest.json").write_text(
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, sqlite3.Error) as error:
        raise SystemExit(f"导出词库源失败：{error}") from error
