# -*- coding: utf-8 -*-
"""
OG月之民 存档互换工具 / OGMD Save Converter  v1.2

PS3 (RPCS3) <-> PS4 (SRWOGMDRecomp) 系统槽 / 剧情槽存档双向互换。

Copyright (C) 2026  zukawei  (community contributor)
Copyright (C) 2026  Lorentz114514 and SRWOGMDRecomp contributors

本程序是自由软件：你可以依据自由软件基金会发布的 GNU 通用公共许可证
（GNU General Public License）第 2 版（或你选择的任何更新版本）的条款
重新分发和/或修改它。

本程序分发时希望它有用，但不提供任何担保，甚至不提供适销性或特定用途
适用性的默示担保。详见 GNU 通用公共许可证。

你应该已经随本程序收到一份 GNU 通用公共许可证的副本；如果没有，请写信给
自由软件基金会：51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

限制与适用范围（重要）
----------------------
1. 社区贡献辅助工具，仅适用「超级机器人大战 OG 月之民」本作；
   目前仅在 BLJS10335（PS3 / RPCS3）<-> CUSA04712（SRWOGMDRecomp）之间验证。
2. 目前为 Windows 专用：依赖系统命令 tasklist 检测游戏 / 模拟器是否在运行。
3. PS3 -> recomp 方向已验证；recomp -> PS3 方向尚未在 RPCS3 中实机加载验证。

设计要点
--------
1. 只搬运已解密的明文 SAV 数据文件，不做任何加密、签名、重签。
2. 两侧数据文件结构完全一致（实测 MD5 相同可互认），因此“互换”= 复制 + 元数据同步。
3. 元数据两侧格式不同：
   PS3  : PARAM.SFO 的 DETAIL 字段（文本，定长池 1024 B）
   PS4  : param.bin 固定偏移（detail 0x100 起 1024 B；mtime 0x508 起 int64_t 8 B）
4. 每次写入目标前自动备份到用户临时目录下的 ogmd_save_converter_backups\\
   （不写程序目录，避免 RecompLauncher 只读安装目录写入失败；也不写进 saves\\，
   避免拖慢启动器的云备份）。
5. 游戏 / 模拟器运行中（srwogmd_runtime.exe / rpcs3.exe）拒绝操作，避免被回写覆盖。
"""

import os
import re
import sys
import shutil
import struct
import subprocess
from datetime import datetime

import tkinter as tk
from tkinter import ttk, filedialog, messagebox

APP_NAME = "OG月之民 存档互换工具"
APP_VER = "v1.2"

# 默认路径留空：启动时按常见安装位置自动探测，玩家也可手动浏览选择
DEFAULT_PS3 = ""
DEFAULT_PS4 = ""

# 运行中保护所用的进程名
RECOMP_EXE = "srwogmd_runtime.exe"
RPCS3_EXE = "rpcs3.exe"

# 备份根目录名（位于用户临时目录下）
BACKUP_DIR_NAME = "ogmd_save_converter_backups"

SYS_FILES = ("PARMDAT.SAV", "SYSDATA.SAV", "SYSFLAG.SAV", "MAPDATA.SAV")
SCN_FILES = ("PARMDAT.SAV", "SYSDATA.SAV", "SYSFLAG.SAV")
SAV_FILES = SYS_FILES
KIND_SYS = "sys"
KIND_SCN = "scn"
PS3_SYS_SLOT = "BLJS10335_OMI-SYS"
PS3_SCN_PREFIX = "BLJS10335_OMI-SCN"
RECOMP_SYS_SLOT = "SAVEDATA-OMI-SYS"
RECOMP_SCN_PREFIX = "SAVEDATA-OMI-SCN"

# param.bin 固定偏移，对应 src/runtime_savedata.c 中的 struct Param（sizeof = 1328）
P_TITLE = (0x000, 128)     # char    title[128]
P_SUB = (0x080, 128)       # char    subtitle[128]
P_DETAIL = (0x100, 1024)   # char    detail[1024]  -> 0x100..0x4FF
P_TS = (0x508, 8)          # int64_t mtime          -> 8 字节小端
P_TS_FMT = "<q"
PARAM_SIZE = 1328          # 0x530


def utf8_truncate(text, max_bytes, keep_null=True):
    """按 UTF-8 字符边界截断，避免把多字节汉字切成半个。

    keep_null=True 表示需要预留末尾 1 字节给 C 字符串的 '\\0'，
    即实际可用字节数为 max_bytes - 1。
    """
    if text is None:
        return b""
    limit = max_bytes - 1 if keep_null else max_bytes
    if limit <= 0:
        return b""
    enc = (text if isinstance(text, str) else str(text)).encode("utf-8")
    if len(enc) <= limit:
        return enc
    enc = enc[:limit]
    while enc:
        try:
            enc.decode("utf-8")
            break
        except UnicodeDecodeError:
            enc = enc[:-1]
    return enc


def _candidate_roots():
    """常见 RPCS3 / recomp 安装位置的候选根目录（仅用于自动探测）。"""
    home = os.path.expanduser("~")
    roots = [
        os.path.join(home, "RPCS3"),
        os.path.join(home, "Desktop", "RPCS3"),
        os.path.join(home, "Downloads", "RPCS3"),
        os.path.join(home, "Documents", "RPCS3"),
    ]
    for drive in ("C:", "D:", "E:", "F:"):
        sep = os.sep
        roots.append(drive + sep + "RPCS3")
        roots.append(os.path.join(drive + sep, "Games", "SRWOGMDRecomp"))
        roots.append(drive + sep + "SRWOGMDRecomp")
    return roots


def auto_detect_ps3_slot():
    """探测 RPCS3 下的 BLJS10335_OMI-SYS 系统槽，找不到返回空串。"""
    for root in _candidate_roots():
        home_dir = os.path.join(root, "dev_hdd0", "home")
        if not os.path.isdir(home_dir):
            continue
        try:
            users = os.listdir(home_dir)
        except OSError:
            continue
        for user in users:
            slot = os.path.join(home_dir, user, "savedata", PS3_SYS_SLOT)
            if os.path.isdir(slot):
                return slot
    return ""


def auto_detect_recomp_slot():
    """探测 recomp 下的 SAVEDATA-OMI-SYS 槽，找不到返回空串。"""
    want = RECOMP_SYS_SLOT.upper()
    for root in _candidate_roots():
        base = os.path.join(root, "recompdata", "saves")
        if not os.path.isdir(base):
            continue
        for cur, dirs, _files in os.walk(base):
            for d in dirs:
                if d.upper() == want:
                    return os.path.join(cur, d)
    return ""

# ---------------- PARAM.SFO 读写 ----------------

def read_sfo(path):
    """解析 PS3 PARAM.SFO（\0PSF 容器）。"""
    with open(path, "rb") as f:
        raw = f.read()
    if raw[:4] != b"\x00PSF":
        raise ValueError("不是合法的 PARAM.SFO 文件")
    key_start = struct.unpack("<I", raw[8:12])[0]
    data_start = struct.unpack("<I", raw[12:16])[0]
    count = struct.unpack("<I", raw[16:20])[0]
    entries = {}
    for i in range(count):
        base = 20 + i * 16
        koff, fmt, ln, maxlen, doff = struct.unpack("<HHIII", raw[base:base + 16])
        end = raw.find(b"\x00", key_start + koff)
        if end < 0:
            end = len(raw)
        key = raw[key_start + koff:end].decode("utf-8", "replace")
        val = raw[data_start + doff:data_start + doff + ln]
        if fmt == 0x0204:
            val = val.rstrip(b"\x00").decode("utf-8", "replace")
        elif fmt == 0x0404 and ln == 4:
            val = struct.unpack("<I", val)[0]
        entries[key] = {
            "idx": i, "fmt": fmt, "len": ln,
            "max_len": maxlen, "off": doff, "val": val,
        }
    return {
        "raw": raw, "key_start": key_start,
        "data_start": data_start, "count": count, "entries": entries,
    }


def sfo_set_text(path, key, text):
    """改写 SFO 中的文本字段，保持定长池长度不变。

    fmt = 0x0204 的文本字段，len 语义按“包含末尾 '\\0' 的字节数”写入，
    因此可用字节上限为 max_len - 1，并做 UTF-8 安全截断。
    """
    info = read_sfo(path)
    if key not in info["entries"]:
        raise KeyError("PARAM.SFO 中不存在字段 %s" % key)
    e = info["entries"][key]
    max_len = int(e["max_len"] or 0)
    enc = utf8_truncate(text or "", max_len, keep_null=True)
    buf = bytearray(info["raw"])
    start = info["data_start"] + e["off"]
    if max_len > 0:
        buf[start:start + max_len] = b"\x00" * max_len
    if enc:
        buf[start:start + len(enc)] = enc
    # 索引项布局：key_off(u16) fmt(u16) len(u32) max_len(u32) data_off(u32)
    stored_len = min(len(enc) + 1, max_len) if max_len else len(enc)
    struct.pack_into("<I", buf, 20 + e["idx"] * 16 + 4, stored_len)
    with open(path, "wb") as f:
        f.write(bytes(buf))


# ---------------- param.bin 读写 ----------------

def _fixed_read(buf, off, ln):
    return buf[off:off + ln].split(b"\x00")[0].decode("utf-8", "replace")


def read_param_bin(path):
    with open(path, "rb") as f:
        buf = f.read()
    if len(buf) < PARAM_SIZE:
        buf = buf + b"\x00" * (PARAM_SIZE - len(buf))
    mtime = struct.unpack(P_TS_FMT, buf[P_TS[0]:P_TS[0] + P_TS[1]])[0]
    # runtime 的 read_param() 会用文件系统 stat().st_mtime 覆盖结构体中的 mtime，
    # 因此展示时间以文件系统时间为准，结构体字段仅作参考。
    try:
        fs_mtime = int(os.stat(path).st_mtime)
    except OSError:
        fs_mtime = 0
    return {
        "title": _fixed_read(buf, *P_TITLE),
        "subtitle": _fixed_read(buf, *P_SUB),
        "detail": _fixed_read(buf, *P_DETAIL),
        "ts": fs_mtime or mtime,
        "mtime": mtime,
        "fs_mtime": fs_mtime,
    }


def write_param_bin(path, detail=None, title=None, subtitle=None, ts=None):
    """写入 param.bin。

    detail 位于 0x100 起 1024 字节，mtime 位于 0x508 起 8 字节小端（int64_t）。
    由于 runtime 的 read_param() 会用 stat().st_mtime 覆盖结构体中的 mtime，
    这里写完再调用 os.utime() 同步文件系统时间，游戏内存档界面才会显示目标时间。
    """
    if os.path.exists(path):
        with open(path, "rb") as f:
            buf = bytearray(f.read())
    else:
        buf = bytearray(PARAM_SIZE)
    if len(buf) < PARAM_SIZE:
        buf.extend(b"\x00" * (PARAM_SIZE - len(buf)))
    elif len(buf) > PARAM_SIZE:
        del buf[PARAM_SIZE:]

    def put(off, ln, text):
        enc = utf8_truncate(text, ln, keep_null=True)
        buf[off:off + ln] = b"\x00" * ln
        if enc:
            buf[off:off + len(enc)] = enc

    if title is not None:
        put(P_TITLE[0], P_TITLE[1], title)
    if subtitle is not None:
        put(P_SUB[0], P_SUB[1], subtitle)
    if detail is not None:
        put(P_DETAIL[0], P_DETAIL[1], detail)
    if ts is not None:
        struct.pack_into(P_TS_FMT, buf, P_TS[0], int(ts))
    with open(path, "wb") as f:
        f.write(bytes(buf))
    if ts is not None:
        try:
            os.utime(path, (int(ts), int(ts)))
        except OSError:
            pass


# ---------------- DETAIL 文本解析与重组 ----------------

RE_STAGE = re.compile(r"(?:游戏剧本|遊戲劇本|剧本|劇本|關卡|关卡)[:：]\s*(\d+)")
RE_STAGE_NAME = re.compile(r"(?:游戏剧本|遊戲劇本|剧本|劇本|關卡|关卡)[:：]\s*\d+\s*([^/●\n]+)")
RE_ROUTE = re.compile(r"(?:路线|路線)[:：]\s*([^/●\n]+)")
RE_MONEY = re.compile(r"(?:资金|資金)[:：]\s*(\d+)")
RE_TURN = re.compile(r"(?:总回合数|總回合數|回合数|回合數)[:：]\s*(\d+)")


def parse_detail(text):
    """从任意一侧的 DETAIL 文本里抽出 5 个字段。"""
    text = text or ""
    d = {"stage": "", "name": "", "route": "", "money": "", "turn": ""}
    m = RE_STAGE.search(text)
    if m:
        d["stage"] = m.group(1)
    m = RE_STAGE_NAME.search(text)
    if m:
        d["name"] = m.group(1).strip(" 　/")
    m = RE_ROUTE.search(text)
    if m:
        d["route"] = m.group(1).strip(" 　/")
    m = RE_MONEY.search(text)
    if m:
        d["money"] = m.group(1)
    m = RE_TURN.search(text)
    if m:
        d["turn"] = m.group(1)
    return d


LABEL_RE = re.compile(
    r"^(?:●)?\s*(游戏剧本|遊戲劇本|剧本|劇本|关卡|關卡|路线|路線|资金|資金|"
    r"总回合数|總回合數|回合数|回合數)\s*[:：]\s*(.*)$")

PS4_LABELS = {"剧本": "关卡", "路线": "路线", "资金": "资金", "回合数": "回合数"}
PS3_LABELS = {"剧本": "游戏剧本", "路线": "路线", "资金": "资金", "回合数": "总回合数"}


def _norm_label(tag):
    if tag in ("游戏剧本", "遊戲劇本", "剧本", "劇本", "关卡", "關卡"):
        return "剧本"
    if tag in ("路线", "路線"):
        return "路线"
    if tag in ("资金", "資金"):
        return "资金"
    return "回合数"


def convert_detail_text(src_text, target, dst_text=""):
    """
    按目标侧格式改写 DETAIL，逐行搬运字段值。
    target: "ps4" -> 关卡/路线/资金/回合数，字段行加 ● 前缀
            "ps3" -> 剧本/路线/资金/总回合数，无前缀
    说明行（非字段行）优先沿用目标侧原有文本，避免把对侧说明语搬过去。
    """
    src_text = (src_text or "").replace("\r\n", "\n")
    dst_text = (dst_text or "").replace("\r\n", "\n")
    labels = PS4_LABELS if target == "ps4" else PS3_LABELS
    prefix = "●" if target == "ps4" else ""

    field_lines = []
    src_head = ""
    for ln in src_text.split("\n"):
        t = ln.strip()
        if not t:
            continue
        mo = LABEL_RE.match(t)
        if mo:
            label = _norm_label(mo.group(1))
            val = mo.group(2).strip()
            if val:
                field_lines.append("%s%s：%s" % (prefix, labels[label], val))
        elif not src_head:
            src_head = t.lstrip("●").strip()

    head = ""
    for ln in dst_text.split("\n"):
        t = ln.strip()
        if t and not LABEL_RE.match(t.lstrip("●").strip()):
            head = t
            break
    if not head:
        head = src_head

    parts = [p for p in (head, "\n".join(field_lines)) if p]
    return "\n\n".join(parts).strip()


# ---------------- 存档槽（系统槽 / 剧情槽） ----------------

def slot_files(kind):
    return SYS_FILES if kind == KIND_SYS else SCN_FILES


def scn_recomp_name(idx):
    """recomp 剧情槽目录名。eboot.bin 中格式串为 SAVEDATA-OMI-SCN%，此处取两位序号。"""
    return "%s%02d" % (RECOMP_SCN_PREFIX, idx)


def savedata_root(path):
    """由任意 PS3 槽目录反推 savedata 根目录。"""
    if not path or not str(path).strip():
        return ""
    path = os.path.normpath(path)
    if not path or path == ".":
        return ""
    if os.path.basename(path).upper().startswith("BLJS10335_"):
        return os.path.dirname(path)
    if os.path.isdir(path):
        for name in os.listdir(path):
            if name.upper().startswith("BLJS10335_"):
                return path
    return path


def recomp_root(path):
    """由任意 recomp 槽目录反推 CUSA04712 目录。"""
    if not path or not str(path).strip():
        return ""
    path = os.path.normpath(path)
    if not path or path == ".":
        return ""
    base = os.path.basename(path)
    upper = base.upper()
    if upper.endswith(".SCE_SYS") or upper.startswith("SAVEDATA-OMI"):
        return os.path.dirname(path)
    return path


def list_ps3_slots(root):
    """列出 PS3 savedata 根目录下的 OMI 存档槽（系统槽 + 剧情槽）。"""
    out = []
    if not os.path.isdir(root):
        return out
    for name in sorted(os.listdir(root)):
        p = os.path.join(root, name)
        if not os.path.isdir(p) or not name.upper().startswith("BLJS10335_OMI"):
            continue
        kind = KIND_SCN if name.upper().startswith(PS3_SCN_PREFIX) else KIND_SYS
        sub, det = "", ""
        sfo = os.path.join(p, "PARAM.SFO")
        if os.path.isfile(sfo):
            try:
                e = read_sfo(sfo)["entries"]
                sub = str(e.get("SUB_TITLE", {}).get("val", ""))
                det = str(e.get("DETAIL", {}).get("val", ""))
            except Exception:
                pass
        out.append({"name": name, "path": p, "kind": kind, "sub": sub, "detail": det})
    return out


def create_recomp_slot(dst_dir, template_sce, log=None):
    """按 recomp 布局创建槽目录（数据目录 + 兄弟 .sce_sys），元数据取系统槽模板。

    模板缺失时直接生成 1328 字节（0x530）的空 param.bin；
    recomp v1.2.5 的存档界面已兼容缺失 icon0.png，因此不视为错误。
    """
    if os.path.isdir(dst_dir):
        return False
    os.makedirs(dst_dir, exist_ok=True)
    sce = dst_dir + ".sce_sys"
    os.makedirs(sce, exist_ok=True)
    copied = 0
    if template_sce and os.path.isdir(template_sce):
        for name in ("icon0.png", "param.bin"):
            s = os.path.join(template_sce, name)
            if os.path.isfile(s):
                shutil.copy2(s, os.path.join(sce, name))
                copied += 1
    pbin = os.path.join(sce, "param.bin")
    if not os.path.isfile(pbin):
        write_param_bin(pbin, ts=int(datetime.now().timestamp()))
        copied += 1
    if log:
        log("[创建] 目录 %s" % dst_dir)
        log("[创建] 元数据目录 %s（模板文件 %d 个）" % (sce, copied))
        if not os.path.isfile(os.path.join(sce, "icon0.png")):
            log("[创建] 提示：未找到 icon0.png 模板，recomp v1.2.5 已兼容缺失图标")
    return True


# ---------------- 剧情槽 DETAIL 字段映射 ----------------

STAGE_LABELS = (
    ("route", ("路线", "路線")),
    ("money", ("资金", "資金")),
    ("tmoney", ("总获得资金", "總獲得資金")),
    ("turn", ("总回合经过", "總回合經過", "回合经过", "回合經過")),
    ("sr", ("ＳＲ点数获得", "ＳＲ點數獲得", "ＳＲ点数", "ＳＲ點數")),
    ("diff", ("难易度", "難易度")),
    ("ace", ("ＡＣＥ驾驶员", "ＡＣＥ駕駛員")),
    ("mode", ("游戏模式（Ｌａｐｓ）", "遊戲模式（Ｌａｐｓ）", "游戏模式", "遊戲模式")),
)

STAGE_LABEL_S2T = {names[0]: names[1] for _k, names in STAGE_LABELS}
STAGE_LABEL_T2S = {names[1]: names[0] for _k, names in STAGE_LABELS}
STAGE_LABEL_CANON = {}
for _k, _names in STAGE_LABELS:
    for _n in _names:
        STAGE_LABEL_CANON[_n] = _k

STAGE_VALUE_S2T = {
    "困难": "困難", "简单": "簡單", "普通": "普通", "地上": "地上", "宇宙": "宇宙",
    "共通": "共通", "共同": "共同", "特殊模式": "特殊模式", "伊鲁姆": "伊魯姆",
    "卡维娜": "卡維娜", "光珠": "光珠", "通关数据": "通關數據",
}
STAGE_VALUE_T2S = {v: k for k, v in STAGE_VALUE_S2T.items()}

STAGE_WORDS = (
    ("游戏剧本", "遊戲劇本"), ("剧本", "劇本"), ("关卡", "關卡"),
    ("通关数据", "通關數據"), ("路线", "路線"), ("资金", "資金"),
    ("总获得资金", "總獲得資金"), ("总回合", "總回合"), ("难易度", "難易度"),
    ("驾驶员", "駕駛員"), ("游戏模式", "遊戲模式"),
)


def to_trad(text):
    text = text or ""
    for a, b in STAGE_WORDS:
        text = text.replace(a, b)
    return text


def to_simp(text):
    text = text or ""
    for a, b in STAGE_WORDS:
        text = text.replace(b, a)
    return text


def parse_stage_detail(text):
    """把剧情槽 DETAIL 拆成 [(canon, 原标签, 值)]。"""
    text = (text or "").replace("\r\n", "\n")
    items = []
    for seg in text.split("●"):
        seg = seg.strip()
        if not seg:
            continue
        mo = re.match(r"^([^：:]{1,16})[：:]\s*(.*)$", seg, re.S)
        if not mo:
            continue
        tag = mo.group(1).strip()
        val = mo.group(2).strip().replace("\n", " ")
        val = re.sub(r"[　\s]*／[　\s]*$", "", val).strip()
        canon = STAGE_LABEL_CANON.get(tag)
        if canon:
            items.append((canon, tag, val))
    return items


def convert_stage_detail(src_text, target, dst_text=""):
    """
    剧情槽 DETAIL 转换：字段名简繁互换、常见用字互换，数值原样搬运。
    target: "ps4" 输出繁体字段名并用换行分隔；"ps3" 输出简体并用 　／　 分隔。
    dst_text 非空时沿用目标侧字段顺序。
    """
    src_items = parse_stage_detail(src_text)
    if not src_items:
        return (src_text or "").strip()
    label_map = STAGE_LABEL_S2T if target == "ps4" else STAGE_LABEL_T2S
    value_map = STAGE_VALUE_S2T if target == "ps4" else STAGE_VALUE_T2S
    canon_label = {k: (names[1] if target == "ps4" else names[0]) for k, names in STAGE_LABELS}
    values = {c: v for c, _t, v in src_items}

    def tr(val):
        for a, b in value_map.items():
            val = val.replace(a, b)
        return val

    parts = []
    used = set()
    if dst_text:
        for canon, tag, _val in parse_stage_detail(dst_text):
            if canon in values:
                parts.append("%s：%s" % (tag, tr(values[canon])))
                used.add(canon)
    for canon, _tag, val in src_items:
        if canon in used:
            continue
        label = canon_label.get(canon)
        if not label:
            continue
        parts.append("%s：%s" % (label, tr(val)))
        used.add(canon)
    sep = "\n●" if target == "ps4" else "　／　●"
    return ("●" + sep.join(parts)).strip()

# ---------------- 环境检测与备份 ----------------

def process_running(exe_name):
    """用 Windows 内置 tasklist 判断指定进程是否在运行（本工具仅支持 Windows）。"""
    if not exe_name:
        return False
    target = os.path.basename(str(exe_name)).strip().lower()
    if not target:
        return False
    try:
        out = subprocess.run(
            ["tasklist", "/NH", "/FO", "CSV", "/FI", "IMAGENAME eq %s" % target],
            capture_output=True, text=True, encoding="mbcs", errors="replace",
            creationflags=0x08000000,
        ).stdout
    except Exception:
        return False
    # CSV 首列即映像名；逐行精确比较，避免前缀匹配误判（如 foo.exe 命中 foo2.exe）
    for line in (out or "").splitlines():
        line = line.strip()
        if not line.startswith('"'):
            continue
        name = line.split('","')[0].strip('"').strip().lower()
        if name == target:
            return True
    return False


def game_running():
    """recomp 侧运行时是否在运行。"""
    return process_running(RECOMP_EXE)


def emulator_running():
    """RPCS3 是否在运行。"""
    return process_running(RPCS3_EXE)


def sce_sys_dir(data_dir):
    """recomp 布局中元数据目录为数据目录的兄弟目录：<数据目录>.sce_sys。"""
    data_dir = os.path.normpath(data_dir)
    sib = data_dir + ".sce_sys"
    if os.path.isdir(sib):
        return sib
    inner = os.path.join(data_dir, ".sce_sys")
    if os.path.isdir(inner):
        return inner
    return sib



def backup_base_dir():
    """备份根目录：优先本地应用数据目录，其次用户临时目录。

    刻意不放在程序目录（RecompLauncher 的 {install} 可能只读），
    也不放在 saves\\ 内部（避免拖慢启动器的云备份）。
    """
    cands = []
    local = os.environ.get("LOCALAPPDATA")
    if local:
        cands.append(os.path.join(local, BACKUP_DIR_NAME))
    tmp = os.environ.get("TEMP") or os.environ.get("TMP")
    if tmp:
        cands.append(os.path.join(tmp, BACKUP_DIR_NAME))
    cands.append(os.path.join(os.path.expanduser("~"), BACKUP_DIR_NAME))
    for c in cands:
        try:
            os.makedirs(c, exist_ok=True)
            return c
        except OSError:
            continue
    return ""


def backup_target(dst_dir, log):
    if not os.path.isdir(dst_dir):
        log("[备份] 目标目录不存在，跳过备份")
        return None
    base = backup_base_dir()
    if not base:
        log("[备份] 无法创建备份目录，已中止写入")
        raise RuntimeError("无法创建备份目录，已中止写入")
    # 同一秒内重复执行时追加序号，避免目录名冲突
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    root = os.path.join(base, stamp)
    seq = 1
    while os.path.exists(root):
        root = os.path.join(base, "%s_%d" % (stamp, seq))
        seq += 1
    os.makedirs(root, exist_ok=True)
    targets = [dst_dir]
    sce = sce_sys_dir(dst_dir)
    if os.path.isdir(sce):
        targets.append(sce)
    for t in targets:
        dest = os.path.join(root, os.path.basename(t))
        n = 1
        while os.path.exists(dest):
            dest = os.path.join(root, "%s_%d" % (os.path.basename(t), n))
            n += 1
        shutil.copytree(t, dest)
        log("[备份] %s" % dest)
    return root


def snapshot_dir(path, files=None):
    """读取一侧存档的关键信息用于界面展示。"""
    files = tuple(files or SAV_FILES)
    info = {
        "exists": os.path.isdir(path),
        "files": 0, "sav_ok": 0,
        "detail": "", "title": "", "subtitle": "", "ts": 0, "kind": "",
    }
    if not info["exists"]:
        return info
    for name in os.listdir(path):
        if os.path.isfile(os.path.join(path, name)):
            info["files"] += 1
    info["sav_ok"] = sum(1 for n in files if os.path.isfile(os.path.join(path, n)))
    info["sav_total"] = len(files)

    sfo = os.path.join(path, "PARAM.SFO")
    pbin = os.path.join(sce_sys_dir(path), "param.bin")
    if os.path.isfile(sfo):
        info["kind"] = "PARAM.SFO"
        try:
            e = read_sfo(sfo)["entries"]
            info["detail"] = str(e.get("DETAIL", {}).get("val", ""))
            info["title"] = str(e.get("TITLE", {}).get("val", ""))
            info["subtitle"] = str(e.get("SUB_TITLE", {}).get("val", ""))
        except Exception:
            info["detail"] = "(解析失败)"
    elif os.path.isfile(pbin):
        info["kind"] = "param.bin"
        try:
            p = read_param_bin(pbin)
            info["detail"] = p["detail"]
            info["title"] = p["title"]
            info["subtitle"] = p["subtitle"]
            info["ts"] = p["ts"]
        except Exception:
            info["detail"] = "(解析失败)"
    return info


def fmt_ts(ts):
    if not ts:
        return "-"
    try:
        return datetime.fromtimestamp(ts).strftime("%Y-%m-%d %H:%M:%S")
    except Exception:
        return str(ts)


# ---------------- 主界面 ----------------

class App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("%s %s" % (APP_NAME, APP_VER))
        self.geometry("1000x840")
        self.minsize(940, 780)
        self.configure(bg="#f4f5f7")
        det_ps3 = auto_detect_ps3_slot()
        det_ps4 = auto_detect_recomp_slot()
        self.var_ps3 = tk.StringVar(value=det_ps3 or DEFAULT_PS3)
        self.var_ps4 = tk.StringVar(value=det_ps4 or DEFAULT_PS4)
        self.var_meta = tk.BooleanVar(value=True)
        self.var_backup = tk.BooleanVar(value=True)
        self._build()
        self._slots = []
        self._reload_slots()
        self.refresh()

    # -- 构建界面 --
    def _build(self):
        style = ttk.Style(self)
        try:
            style.theme_use("vista")
        except Exception:
            pass
        base_font = ("Microsoft YaHei UI", 10)
        self.option_add("*Font", base_font)

        head = tk.Frame(self, bg="#1f2937", height=64)
        head.pack(fill="x")
        tk.Label(head, text="OG月之民  存档互换工具", bg="#1f2937", fg="#ffffff",
                 font=("Microsoft YaHei UI", 15, "bold")).pack(side="left", padx=18, pady=14)
        tk.Label(head, text="PS3 (RPCS3)  ⇄  PS4 (Recomp)", bg="#1f2937", fg="#9ca3af",
                 font=("Microsoft YaHei UI", 10)).pack(side="left", pady=14)

        slot_box = tk.LabelFrame(self, text=" 存档槽 ", bg="#f4f5f7", padx=10, pady=8)
        slot_box.pack(fill="x", padx=12, pady=(12, 0))
        tk.Label(slot_box, text="类型", bg="#f4f5f7").grid(row=0, column=0, sticky="w")
        self.cmb_kind = ttk.Combobox(slot_box, values=("系统槽", "剧情槽"),
                                     state="readonly", width=9)
        self.cmb_kind.current(0)
        self.cmb_kind.grid(row=0, column=1, sticky="w", padx=(6, 14))
        self.cmb_kind.bind("<<ComboboxSelected>>", lambda e: self._on_kind_change())
        tk.Label(slot_box, text="PS3 槽", bg="#f4f5f7").grid(row=0, column=2, sticky="w")
        self.cmb_slot = ttk.Combobox(slot_box, state="readonly", width=52)
        self.cmb_slot.grid(row=0, column=3, sticky="ew", padx=6)
        self.cmb_slot.bind("<<ComboboxSelected>>", lambda e: self._on_slot_change())
        tk.Label(slot_box, text="recomp 槽目录", bg="#f4f5f7").grid(row=1, column=0, sticky="w", pady=(6, 0))
        self.var_recomp_slot = tk.StringVar(value=RECOMP_SYS_SLOT)
        self.ent_recomp_slot = ttk.Entry(slot_box, textvariable=self.var_recomp_slot)
        self.ent_recomp_slot.grid(
            row=1, column=1, columnspan=3, sticky="ew", padx=6, pady=(6, 0))
        self.ent_recomp_slot.bind("<Return>", self._on_recomp_slot_edit)
        self.ent_recomp_slot.bind("<FocusOut>", self._on_recomp_slot_edit)
        slot_box.columnconfigure(3, weight=1)

        path_box = tk.LabelFrame(self, text=" 目录 ", bg="#f4f5f7", padx=10, pady=8)
        path_box.pack(fill="x", padx=12, pady=(12, 6))
        for row, (label, var) in enumerate((("PS3 侧", self.var_ps3), ("PS4 侧", self.var_ps4))):
            tk.Label(path_box, text=label, bg="#f4f5f7").grid(row=row, column=0, sticky="w", pady=3)
            ttk.Entry(path_box, textvariable=var).grid(row=row, column=1, sticky="ew", padx=6, pady=3)
            ttk.Button(path_box, text="浏览…", width=8,
                       command=lambda v=var: self._browse(v)).grid(row=row, column=2, pady=3)
        path_box.columnconfigure(1, weight=1)

        info_wrap = tk.Frame(self, bg="#f4f5f7")
        info_wrap.pack(fill="both", expand=False, padx=12, pady=6)
        self.panel_ps3 = self._make_panel(info_wrap, "PS3 侧信息（PARAM.SFO）")
        self.panel_ps3["frame"].grid(row=0, column=0, sticky="nsew", padx=(0, 6))
        self.panel_ps4 = self._make_panel(info_wrap, "PS4 侧信息（param.bin）")
        self.panel_ps4["frame"].grid(row=0, column=1, sticky="nsew", padx=(6, 0))
        info_wrap.columnconfigure(0, weight=1)
        info_wrap.columnconfigure(1, weight=1)

        opt = tk.Frame(self, bg="#f4f5f7")
        opt.pack(fill="x", padx=12, pady=4)
        ttk.Checkbutton(opt, text="同步存档显示信息（关卡 / 资金 / 回合）",
                        variable=self.var_meta).pack(side="left")
        ttk.Checkbutton(opt, text="写入前自动备份目标存档",
                        variable=self.var_backup).pack(side="left", padx=18)

        act = tk.Frame(self, bg="#f4f5f7")
        act.pack(fill="x", padx=12, pady=8)
        ttk.Button(act, text="刷新信息", width=12,
                   command=self.refresh).pack(side="left")
        ttk.Button(act, text="PS3  →  PS4", width=18,
                   command=lambda: self.convert("ps3tps4")).pack(side="left", padx=10)
        ttk.Button(act, text="PS4  →  PS3", width=18,
                   command=lambda: self.convert("ps4tops3")).pack(side="left")

        log_box = tk.LabelFrame(self, text=" 日志 ", bg="#f4f5f7", padx=8, pady=6)
        log_box.pack(fill="both", expand=True, padx=12, pady=(4, 12))
        self.txt = tk.Text(log_box, height=12, bg="#111827", fg="#d1d5db",
                           insertbackground="#d1d5db", relief="flat",
                           font=("Consolas", 9), wrap="word")
        sb = ttk.Scrollbar(log_box, orient="vertical", command=self.txt.yview)
        self.txt.configure(yscrollcommand=sb.set)
        self.txt.pack(side="left", fill="both", expand=True)
        sb.pack(side="right", fill="y")
        self.log("就绪。选择方向后点击互换按钮。")

    def _make_panel(self, parent, title):
        frame = tk.LabelFrame(parent, text=" " + title + " ", bg="#ffffff", padx=10, pady=8)
        rows = {}
        labels = ("目录状态", "文件数", "数据文件", "元数据", "关卡 / 资金 / 回合", "时间戳")
        for i, name in enumerate(labels):
            tk.Label(frame, text=name, bg="#ffffff", fg="#6b7280").grid(row=i, column=0, sticky="nw", pady=2)
            val = tk.Label(frame, text="-", bg="#ffffff", fg="#111827", justify="left",
                           anchor="w", wraplength=330)
            val.grid(row=i, column=1, sticky="w", padx=8, pady=2)
            rows[name] = val
        frame.columnconfigure(1, weight=1)
        return {"frame": frame, "rows": rows}

    # -- 交互 --
    def _browse(self, var):
        cur = var.get().strip()
        init = os.path.dirname(cur) if cur and os.path.isdir(os.path.dirname(cur)) else os.path.expanduser("~")
        chosen = filedialog.askdirectory(title="选择存档目录", initialdir=init)
        if not chosen:
            return
        chosen = os.path.normpath(chosen)
        # 选中 .sce_sys 元数据目录时先剥离后缀，避免把 PS4 侧指向 .sce_sys 内部
        if var is self.var_ps4 and chosen.upper().endswith(".SCE_SYS"):
            chosen = chosen[:-len(".sce_sys")]
        var.set(chosen)
        # 选择目录后立即刷新：PS3 侧重新枚举槽位，PS4 侧按槽目录名回填 recomp 槽名
        if var is self.var_ps3:
            self._reload_slots()
        elif var is self.var_ps4:
            name = os.path.basename(chosen.rstrip("\\/"))
            if name.upper().endswith(".SCE_SYS"):
                name = name[:-len(".sce_sys")]
            if name:
                self.var_recomp_slot.set(name)
        self.refresh()

    def log(self, msg):
        stamp = datetime.now().strftime("%H:%M:%S")
        self.txt.configure(state="normal")
        self.txt.insert("end", "[%s] %s\n" % (stamp, msg))
        self.txt.see("end")
        self.txt.configure(state="disabled")
        self.update_idletasks()

    def _fill_panel(self, panel, path, files):
        info = snapshot_dir(path, files)
        r = panel["rows"]
        if not info["exists"]:
            r["目录状态"].configure(text="目录不存在", fg="#b91c1c")
            for k in ("文件数", "数据文件", "元数据", "关卡 / 资金 / 回合", "时间戳"):
                r[k].configure(text="-", fg="#111827")
            return
        r["目录状态"].configure(text=path, fg="#111827")
        r["文件数"].configure(text=str(info["files"]))
        ok = info["sav_ok"] == info["sav_total"]
        r["数据文件"].configure(
            text="%d / %d %s" % (info["sav_ok"], info["sav_total"], "✓" if ok else "✗"),
            fg="#15803d" if ok else "#b91c1c")
        r["元数据"].configure(text=info["kind"] or "未找到")
        r["关卡 / 资金 / 回合"].configure(text=info["detail"] or "-")
        r["时间戳"].configure(text=fmt_ts(info["ts"]))

    # -- 槽位联动 --
    def _current_kind(self):
        try:
            return KIND_SYS if self.cmb_kind.get() == "系统槽" else KIND_SCN
        except Exception:
            return KIND_SYS

    def _reload_slots(self):
        cur = self.var_ps3.get().strip() or auto_detect_ps3_slot() or DEFAULT_PS3
        root = savedata_root(cur)
        kind = self._current_kind()
        self._slots = [s for s in list_ps3_slots(root) if s["kind"] == kind]
        items = []
        n = 0
        for s in self._slots:
            if s["kind"] == KIND_SCN:
                n += 1
                tag = "SCN%02d" % n
            else:
                tag = "SYS"
            items.append("%s │ %s │ %s" % (tag, s["name"], s["sub"] or "-"))
        self.cmb_slot.configure(values=items)
        if items:
            self.cmb_slot.current(0)
            self._on_slot_change()
        else:
            self.cmb_slot.set("")
            self.log("[槽位] 未在 %s 找到%s" % (root, "系统槽" if kind == KIND_SYS else "剧情槽"))

    def _on_kind_change(self):
        self._reload_slots()

    def _on_slot_change(self):
        idx = self.cmb_slot.current()
        if not (0 <= idx < len(self._slots)):
            return
        s = self._slots[idx]
        self.var_ps3.set(s["path"])
        base = recomp_root(self.var_ps4.get().strip() or DEFAULT_PS4)
        if not base:
            base = recomp_root(auto_detect_recomp_slot())
        if s["kind"] == KIND_SYS:
            self.var_recomp_slot.set(RECOMP_SYS_SLOT)
        else:
            name = scn_recomp_name(idx + 1)
            self.var_recomp_slot.set(name)
            self.log("[槽位] 剧情槽 %s → %s（序号按 eboot 格式串推断，可手动修改）"
                     % (s["name"], name))
        slot_name = self.var_recomp_slot.get().strip()
        if base and slot_name:
            self.var_ps4.set(os.path.normpath(os.path.join(base, slot_name)))
        self.refresh()

    def _on_recomp_slot_edit(self, event=None):
        """手动修改 recomp 槽名时联动刷新 PS4 侧完整路径。"""
        name = self.var_recomp_slot.get().strip()
        if not name:
            return
        base = recomp_root(self.var_ps4.get().strip()) or recomp_root(auto_detect_recomp_slot())
        if base:
            self.var_ps4.set(os.path.normpath(os.path.join(base, name)))
        if hasattr(self, "panel_ps4"):
            self.refresh()

    def refresh(self):
        kind = self._current_kind()
        files = slot_files(kind)
        self._fill_panel(self.panel_ps3, self.var_ps3.get().strip(), files)
        self._fill_panel(self.panel_ps4, self.var_ps4.get().strip(), files)

    # -- 转换主流程 --
    def convert(self, direction):
        kind = self._current_kind()
        files = slot_files(kind)
        ps3 = os.path.normpath(self.var_ps3.get().strip()) if self.var_ps3.get().strip() else ""
        ps4 = os.path.normpath(self.var_ps4.get().strip()) if self.var_ps4.get().strip() else ""

        if not os.path.isdir(ps3):
            messagebox.showerror(APP_NAME, "PS3 侧目录不存在：\n%s" % ps3)
            return
        if not ps4:
            messagebox.showerror(APP_NAME, "recomp 侧槽目录名为空")
            return
        if not os.path.isdir(ps4) and not (kind == KIND_SCN and direction == "ps3tps4"):
            messagebox.showerror(APP_NAME, "PS4 侧目录不存在：\n%s" % ps4)
            return

        if game_running():
            messagebox.showwarning(
                APP_NAME,
                "检测到游戏正在运行（srwogmd_runtime.exe）。\n请先完全退出游戏再操作，避免进度被回写覆盖。")
            return

        if direction == "ps4tops3" and emulator_running():
            messagebox.showwarning(
                APP_NAME,
                "检测到 RPCS3（rpcs3.exe）正在运行。\n"
                "请先完全退出 RPCS3 再写回 PS3 侧，避免存档被模拟器回写覆盖。")
            self.log("[取消] RPCS3 运行中，已阻止写回 PS3")
            return

        src, dst = (ps3, ps4) if direction == "ps3tps4" else (ps4, ps3)
        label = "PS3 → PS4" if direction == "ps3tps4" else "PS4 → PS3"
        if kind == KIND_SCN:
            label += "（剧情槽）"

        missing = [n for n in files if not os.path.isfile(os.path.join(src, n))]
        if missing:
            messagebox.showerror(APP_NAME, "源目录缺少数据文件：\n" + "\n".join(missing))
            return

        create = False
        if not os.path.isdir(dst):
            if not messagebox.askyesno(
                    APP_NAME,
                    "recomp 侧槽目录不存在：\n%s\n\n是否按 EBoot 格式串推断创建（%s + 两位序号）？\n"
                    "该命名未经实机验证，若游戏不识别请手动改名后重试。" % (dst, RECOMP_SCN_PREFIX)):
                self.log("[取消] 未创建目录")
                return
            create = True

        if not messagebox.askyesno(
                APP_NAME,
                "将覆盖目标的 %d 个 .SAV 数据文件" % len(files) +
                ("，并同步存档显示信息" if self.var_meta.get() else "") +
                ("；写入前会自动备份。" if self.var_backup.get() else "；未开启备份。")):
            self.log("[取消] 用户取消 %s" % label)
            return

        self.log("=" * 60)
        self.log("[开始] %s" % label)
        try:
            if create:
                tmpl = os.path.join(recomp_root(ps4), RECOMP_SYS_SLOT + ".sce_sys")
                create_recomp_slot(dst, tmpl, self.log)
            if self.var_backup.get() and not create:
                backup_target(dst, self.log)

            for name in files:
                s = os.path.join(src, name)
                d = os.path.join(dst, name)
                shutil.copy2(s, d)
                self.log("[复制] %s  (%d 字节)" % (name, os.path.getsize(d)))

            if self.var_meta.get():
                self._sync_meta(direction, src, dst, kind)

            self.log("[完成] %s 执行成功" % label)
            if direction == "ps4tops3":
                self.log("[提示] 若 RPCS3 提示存档损坏，请在 RPCS3 主界面刷新存档列表。")
            self.refresh()
            messagebox.showinfo(APP_NAME, "%s 完成。" % label)
        except Exception as exc:
            self.log("[失败] %s" % exc)
            messagebox.showerror(APP_NAME, "执行失败：\n%s" % exc)

    def _sync_meta(self, direction, src, dst, kind):
        if direction == "ps3tps4":
            sfo = os.path.join(src, "PARAM.SFO")
            pbin = os.path.join(sce_sys_dir(dst), "param.bin")
            if not os.path.isfile(sfo):
                self.log("[元数据] 源缺少 PARAM.SFO，跳过同步")
                return
            if not os.path.isfile(pbin):
                self.log("[元数据] 目标缺少 param.bin，跳过同步")
                return
            e = read_sfo(sfo)["entries"]
            detail_src = str(e.get("DETAIL", {}).get("val", ""))
            sub_src = str(e.get("SUB_TITLE", {}).get("val", ""))
            cur = read_param_bin(pbin)
            now = int(datetime.now().timestamp())
            if kind == KIND_SCN:
                write_param_bin(pbin, detail=convert_stage_detail(detail_src, "ps4", cur["detail"]),
                                subtitle=to_trad(sub_src), ts=now)
                self.log("[元数据] 剧情槽 DETAIL / SUB_TITLE → param.bin")
            else:
                write_param_bin(pbin, detail=convert_detail_text(detail_src, "ps4", cur["detail"]),
                                ts=now)
                self.log("[元数据] PARAM.SFO.DETAIL → param.bin")
        else:
            sfo = os.path.join(dst, "PARAM.SFO")
            pbin = os.path.join(sce_sys_dir(src), "param.bin")
            if not os.path.isfile(pbin):
                self.log("[元数据] 源缺少 param.bin，跳过同步")
                return
            if not os.path.isfile(sfo):
                self.log("[元数据] 目标缺少 PARAM.SFO，跳过同步")
                return
            e = read_sfo(sfo)["entries"]
            old_detail = str(e.get("DETAIL", {}).get("val", ""))
            cur = read_param_bin(pbin)
            if kind == KIND_SCN:
                sfo_set_text(sfo, "DETAIL", convert_stage_detail(cur["detail"], "ps3", old_detail))
                if cur["subtitle"]:
                    sfo_set_text(sfo, "SUB_TITLE", to_simp(cur["subtitle"]))
                self.log("[元数据] param.bin DETAIL / SUB_TITLE → PARAM.SFO")
            else:
                sfo_set_text(sfo, "DETAIL", convert_detail_text(cur["detail"], "ps3", old_detail))
                self.log("[元数据] param.bin.DETAIL → PARAM.SFO")


def main():
    app = App()
    app.mainloop()


if __name__ == "__main__":
    main()
