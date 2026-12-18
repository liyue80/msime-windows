"""others.db 的符号部分：表情面板读取的 symbol_catalog。

源数据在 msime-dictionary 的 sources/symbols/：
    wanxiang_symbols.yaml  rime-wanxiang 的符号表，取 symbols: 下 `'/编码': [符号, ...]` 分组
    codex_sym.txt          rime-wanxiang 从 typst/codex 生成的 `名称<TAB>符号`
    wanxiang-unrenderable.txt  Windows 自带字体显示不了的符号（scripts/check-symbol-rendering.py 生成），一律不入库

万象表里不是符号的分组不收：Emoji 分类（表情面板已有 emoji）、元素周期表（元素信息文本）、
XCompose 合成（编码含标点）。
"""

from __future__ import annotations

import re
import sqlite3
from dataclasses import dataclass

from . import textutil
from .others_db import Pinyin

WANXIANG = "sources/symbols/wanxiang_symbols.yaml"
CODEX = "sources/symbols/codex_sym.txt"
UNRENDERABLE = "sources/symbols/wanxiang-unrenderable.txt"

_GROUP_LINE = re.compile(r"""^ {4}(['"])/(.*?)\1:\s*\[(.*)\]\s*(?:#.*)?$""")
_COMMENT_LINE = re.compile(r"^ {4}#\s*(.*?)\s*$")
_CODE = re.compile(r"[A-Za-z]+\Z")
_CODEPOINT = re.compile(r"U\+([0-9A-F]{4,6})\Z")

# 万象用数字作编码的「同一个数的各种写法」，在面板搜索关键词里改用读音作编码。
DIGIT_CODES = {"0": "ling", "1": "yi", "2": "er", "3": "san", "4": "si", "5": "wu", "6": "liu", "7": "qi", "8": "ba",
               "9": "jiu", "10": "shi"}

# 万象的 /a…/z 里也收了数学字母（𝐚 𝑎 𝒂…），面板的「拉丁扩展」不重复列出，它们在「数学字母」标签页。
_MATH_ALPHANUMERIC = (0x1D400, 0x1D7FF)
_LATIN = tuple(code for letter in "abcdefghijklmnopqrstuvwxyz" for code in (letter, letter.upper()))
_MATH_STYLES = (("粗体", "sxc"), ("斜体", "sxx"), ("粗斜体", "sxz"), ("花体", "sxh"), ("花体粗体", "sxhc"),
                ("哥特体", "sxg"), ("哥特粗体", "sxgc"), ("双线体", "sxs"), ("无衬线体", "sxw"), ("无衬线粗体", "sxwc"),
                ("无衬线斜体", "sxwx"), ("无衬线粗斜体", "sxwz"), ("等宽体", "sxd"), ("希腊粗体", "xlc"),
                ("希腊斜体", "xlx"), ("希腊粗斜体", "xlz"), ("希腊无衬线粗体", "xlwc"), ("希腊无衬线粗斜体", "xlwz"))

# 表情面板符号页：父标签（面板上显示为图标，取第一个符号）→ 小标题 → 万象分组编码。
PANEL_TABS = (
    ("数学", (("数学符号", ("sx",)), ("大于小于", ("dy", "xy")), ("因为所以", ("yw", "sy")), ("上标", ("sb",)),
              ("下标", ("xb",)))),
    ("序号", (("带圈数字", ("szq",)), ("带括号数字", ("szh",)), ("带点数字", ("szd",)), ("罗马数字", ("lmd", "lm")),
              ("带圈字母", ("zmq",)), ("带括号字母", ("zmh",)), ("带圈汉字", ("hzq",)), ("带括号汉字", ("hzh",)),
              ("苏州码", ("szm",)), ("编号", ("num",)))),
    ("字母", (("希腊字母", ("xl", "xld")), ("俄文字母", ("ey", "eyd")), ("拼音", ("py", "pyd")), ("声调", ("sd",)),
              ("注音符号", ("zy",)), ("英文音标", ("yb",)), ("拉丁扩展", _LATIN))),
    ("数学字母", tuple((name, (code,)) for name, code in _MATH_STYLES)),
    ("单位", (("单位", ("dw",)), ("货币", ("hb",)), ("月份", ("yf",)), ("日期", ("rf",)), ("时间", ("sj",)))),
    ("箭头与图形", (("箭头", ("jt",)), ("几何图形", ("jh",)), ("方块", ("fk",)), ("五角星", ("wjx",)), ("星号", ("xh",)),
                    ("圆点", ("yd",)), ("叉号", ("ih",)))),
    ("标点", (("点号", ("dd",)), ("非夹注符号", ("fj",)), ("夹注符号", ("jz",)), ("行间符号", ("hj",)),
              ("常用标点", ("bd",)), ("竖排标点", ("bdz",)), ("中英标点", ("bdzy",)))),
    ("杂项", (("常用符号", ("fh", "tsfh")), ("电脑按键", ("dn", "aj")), ("象棋", ("xq",)), ("麻将", ("mj",)),
              ("骰子", ("sz",)), ("扑克", ("pk",)), ("音乐", ("yy",)), ("性别", ("lx",)), ("天体", ("tt",)),
              ("星座", ("xz",)), ("六十四卦", ("lssg",)), ("太玄经", ("txj",)))),
    ("汉字部件", (("汉字结构", ("jg",)), ("偏旁", ("pp",)), ("康熙部首", ("kx",)), ("笔画", ("bh",)))),
    ("假名与韩文", (("平假名", ("jm",)), ("片假名", ("pjm",)), ("带圈假名", ("jmq",)), ("半角假名", ("jmbj",)),
                    ("韩文字母", ("hw",)), ("带圈韩文", ("hwq",)), ("带括号韩文", ("hwh",)))),
)


@dataclass
class Group:
    code: str
    items: list[str]


def _flow_items(text: str, where: str) -> list[str]:
    """YAML 行内序列 `a, 'b', "c"`：单引号里 '' 表示一个单引号，双引号里认 \\" 与 \\\\。"""
    items: list[str] = []
    index, length = 0, len(text)
    while index < length:
        while index < length and text[index] == " ":
            index += 1
        if index >= length:
            break
        quote = text[index]
        if quote in "'\"":
            index += 1
            value = []
            while True:
                if index >= length:
                    raise ValueError(f"{where}: unterminated quote")
                char = text[index]
                if quote == "'" and char == "'":
                    if index + 1 < length and text[index + 1] == "'":
                        value.append("'")
                        index += 2
                        continue
                    index += 1
                    break
                if quote == '"' and char == "\\" and index + 1 < length:
                    value.append(text[index + 1])
                    index += 2
                    continue
                if quote == '"' and char == '"':
                    index += 1
                    break
                value.append(char)
                index += 1
            items.append("".join(value))
            while index < length and text[index] == " ":
                index += 1
            if index < length and text[index] != ",":
                raise ValueError(f"{where}: expected ',' after quoted item")
            index += 1
        else:
            end = text.find(",", index)
            end = length if end < 0 else end
            value = text[index:end].strip()
            if value:
                items.append(value)
            index = end + 1
    return items


def parse_wanxiang(text: str) -> list[Group]:
    """symbols: 下的符号分组，按文件顺序。分段注释（Emoji 分类、元素周期表、XCompose）决定哪些分组不收。"""
    lines = textutil.universal_lines(textutil.without_bom(text))
    try:
        start = lines.index("symbols:") + 1
    except ValueError as error:
        raise ValueError(f"{WANXIANG}: no top-level symbols: section") from error
    groups: list[Group] = []
    section = ""
    for number, line in enumerate(lines[start:], start=start + 1):
        match = _COMMENT_LINE.match(line)
        if match:
            for marker, name in (("Emoji 分类", "emoji"), ("元素周期表", "elements"), ("XCompose", "xcompose")):
                if match.group(1).startswith(marker):
                    section = name
            continue
        match = _GROUP_LINE.match(line)
        if not match:
            continue
        code = match.group(2)
        items = [item for item in _flow_items(match.group(3), f"{WANXIANG}:{number}") if not _visual_duplicate(item)]
        if not items or section in ("elements", "xcompose") or (section == "emoji" and code.startswith("e")):
            continue
        groups.append(Group(code, items))
    return groups


def _visual_duplicate(symbol: str) -> bool:
    return any(low <= ord(char) <= high for char in symbol for low, high in _VISUAL_DUPLICATES)


def parse_codex(text: str) -> list[tuple[str, str]]:
    """`名称<TAB>符号`；名称是 typst 的点分路径，如 arrow.r.double。"""
    entries = []
    for number, line in enumerate(textutil.universal_lines(textutil.without_bom(text)), start=1):
        if not line or line.startswith("#"):
            continue
        name, separator, symbol = line.partition("\t")
        if not separator or not name or not symbol:
            raise ValueError(f"{CODEX}:{number}: expected name<TAB>symbol")
        if not _visual_duplicate(symbol):
            entries.append((name, symbol))
    return entries


def parse_unrenderable(text: str) -> set[str]:
    """首列是空格分隔的码位（U+1F1E8 U+1F1F3），因为不可见字符没法直接写在行里。"""
    symbols = set()
    for number, line in enumerate(textutil.universal_lines(textutil.without_bom(text)), start=1):
        if not line or line.startswith("#"):
            continue
        codepoints = line.split("\t", 1)[0].split(" ")
        try:
            symbols.add("".join(chr(int(_CODEPOINT.match(cp).group(1), 16)) for cp in codepoints))
        except AttributeError as error:
            raise ValueError(f"{UNRENDERABLE}:{number}: expected U+XXXX code points") from error
    return symbols


def catalog_rows(pinyin: Pinyin, groups: list[Group], codex: list[tuple[str, str]], excluded: set[str]) -> list[tuple]:
    """symbol_catalog 的行：(符号, 小标题, 父标签, sort_order, 关键词)，同一父标签、同一小标题的行连续。

    关键词给面板搜索用：小标题、父标签和它们的全拼与首字母，加上这个符号所在的全部万象编码与 codex 名称。
    """
    by_code = {group.code: group for group in groups}
    search: dict[str, list[str]] = {}
    for group in groups:
        code = input_code(group.code)
        for symbol in group.items:
            if code:
                search.setdefault(symbol, []).append(code)
    for name, symbol in codex:
        search.setdefault(symbol, []).append(name)

    def spelled(text: str) -> list[str]:
        full, initials = pinyin.full_and_initials(text)
        return [full, initials] if initials != full else [full]

    rows = []
    for parent, headings in PANEL_TABS:
        for heading, codes in headings:
            missing = [code for code in codes if code not in by_code]
            if missing:
                raise ValueError(f"{WANXIANG}: panel heading {heading!r} names missing groups {missing}")
            base = [heading, *spelled(heading), parent, *spelled(parent)]
            seen = set()
            for code in codes:
                for symbol in by_code[code].items:
                    if symbol in excluded or symbol in seen:
                        continue
                    if heading == "拉丁扩展" and any(_MATH_ALPHANUMERIC[0] <= ord(c) <= _MATH_ALPHANUMERIC[1] for c in symbol):
                        continue
                    seen.add(symbol)
                    keywords = " ".join(dict.fromkeys([*base, *search.get(symbol, [])]))
                    rows.append((symbol, heading, parent, len(rows), keywords))
    return rows


def build(connection: sqlite3.Connection, catalog: list[tuple]) -> None:
    with connection:
        connection.execute("DROP TABLE IF EXISTS symbol_code")
        connection.execute("DROP TABLE IF EXISTS symbol_catalog")
        connection.execute("\n            CREATE TABLE symbol_catalog (\n                symbol TEXT NOT NULL,\n"
                           "                category TEXT NOT NULL,\n                parent_category TEXT NOT NULL,\n"
                           "                sort_order INTEGER NOT NULL,\n                keywords TEXT NOT NULL,\n"
                           "                PRIMARY KEY (symbol, category)\n            ) WITHOUT ROWID\n            ")
        connection.execute("CREATE INDEX idx_symbol_catalog_parent_order ON symbol_catalog(parent_category, sort_order)")
        connection.executemany("INSERT INTO symbol_catalog (symbol, category, parent_category, sort_order, keywords) "
                               "VALUES (?, ?, ?, ?, ?)", catalog)
        textutil.analyze(connection, optimize=False)
