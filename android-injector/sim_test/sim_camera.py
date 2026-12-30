#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Independent Python model of Sony A7R3A USB/Senser/Terminal + Linux shell for APK E2E testing.

Uses pmca's original key tables and sha1_faulty implementation to verify Java auth hashes,
and Python's original keystone RAM-tool builders to cross-check Java's uploaded ELF/stub bytes.
"""
import argparse
import hashlib
import os
import random
import re
import shlex
import socket
import struct
import sys
import threading
import time
from collections import deque
from pathlib import Path

HERE = Path(__file__).resolve().parent
APP_DIR = HERE.parent
REPO_OR_WS = APP_DIR.parent
EM = next(
    (q for q in (REPO_OR_WS / "expanded-menu", REPO_OR_WS / "repos/A7R3A-customized-main/expanded-menu")
     if (q / "host/vendor").exists()),
    None,
)
if EM is None:
    raise SystemExit("找不到 expanded-menu/host/vendor，请完整克隆本仓库后再运行仿真。")
sys.path.append(str(EM / ".toolchain"))
sys.path.insert(0, str(EM / "host"))
sys.path.insert(0, str(EM / "host/vendor"))

from pmca.usb.crypto import sha1_faulty
from pmca.usb import constants as senser_const
from ram_loader.build_ram_tools import (
    build_remote_svc_elf, build_dlopen_stub_bytes, build_remote_dlopen_elf,
)
from ram_loader.build_show_hex import build_show_hex_elf
from ram_loader.build_mem_writer import build_mem_writer_elf

A7R3A_SVC_OFF = 0x24F78
A7R3A_DLOPEN_OFF = 0xBB1
A7R3A_DLERROR_OFF = 0xDED
REQUIRED_LIBS = [
    (0x4015B000, 0x120000, "/libc-2.11.2.so"),
    (0x4054A000, 0x04000, "/libdl-2.11.2.so"),
    (0x40600000, 0x180000, "/libObj.so"),
    (0x40800000, 0x300000, "/viewUnified2.so"),
    (0x40C00000, 0x400000, "/libBizFw.so"),
    (0x41200000, 0x200000, "/libInfraFsys.so"),
]


class CameraSim:
    def __init__(self, so_path: Path):
        self.lock = threading.RLock()
        self.cv = threading.Condition(self.lock)
        self.so_bytes = so_path.read_bytes()
        self.so_md5 = hashlib.md5(self.so_bytes).hexdigest()
        self.running = True
        self.dev_node_counter = 5
        self.handles = {}
        self.next_handle = 1
        self.pid = 0x0D99
        self.gen = 1
        self.usb_present = True
        self.stats = {}
        self._init_scenario("cold_msc")

    # ---------------- scenario config ----------------

    def _init_scenario(self, name: str):
        with self.lock:
            self.scenario = name
            self.dev_node_counter += 1
            self.gen += 1
            self.handles.clear()
            self.usb_present = True
            self.pid = 0x0D99
            self.terminal_enabled = False
            self.tmpfs_mounted = False
            self.kmod_loaded = False
            self.module_live = False
            self.vfs = {}
            self.addon_log = ["camera boot: im.elf started"]
            self.dmesg = ["[    0.000000] Linux version 2.6.35"]
            self.loaded_slots = []
            self.proc_mem = {}
            self.mmap_base = 0
            self.mmap_active = False
            self.stub_base = 0
            self.fail_first_insmod = False
            self.insmod_attempts = 0
            self.senser_rx = bytearray()
            self.senser_in = deque()
            self.switch_timer_started = False
            self.auth_pending_switch = False
            self.sim_failed = False
            self._cur_senser_msg = None
            self.auth_expected = None
            self.auth_round_idx = 0
            self.auth_pairs_done = 0
            self.auth_ok_count = 0
            self.senser_auth_completions = 0
            self.file_writes = []
            self.tty_in = bytearray()
            self.tty_echo_q = deque()
            self.tty_exec_q = []
            self.tty_usb_buf = bytearray()
            self.prompt_emitted = False
            self.stats = {
                "ctrl_out": 0, "senser_pkts": 0, "elf_checks": 0,
                "tty_bytes_in": 0, "tty_bytes_out": 0, "bulk_in_calls": 0,
                "bulk_in_timeouts": 0, "clear_halt": 0,
            }

            if name == "cold_msc":
                # Fresh power-on MSC mode, /tmp_bt dir exists on rootfs but tmpfs not mounted yet.
                pass
            elif name == "live_old_module":
                self.pid = 0x0336
                self.terminal_enabled = True
                self.tmpfs_mounted = True
                self.kmod_loaded = True
                self.module_live = True
                self.loaded_slots = ["/tmp_bt/addon_ram.so"]
                self.vfs["/tmp_bt/addon_live"] = b"1"
                self.vfs["/tmp_bt/addon_ram.so"] = b"OLD_SA1_MODULE_BYTES"
                # Pre-existing helper in tmpfs built for same pid -> Java MD5 match should skip re-upload
                self.vfs["/tmp_bt/sdk_show_hex"] = build_show_hex_elf(
                    source_path=f"/proc/{self.im_pid}/mem", max_bytes=256
                )
                self.addon_log += [
                    "SDK_TAB7_INSTALLED=0x1", "SA_READY_BASIC=0x1", "SDK_LUT_ABI=0x3",
                    "old SA1 module running",
                ]
                self.dmesg.append("[   40.123456] a7r3_fl4: FL4 LUT engine ABI=3 loaded")
            elif name == "mtp_mode":
                self.pid = 0x0D98
            elif name == "insmod_retry":
                # Service mode, tmpfs mounted, no kmod, first insmod fails -> tests Java 3x retry
                self.pid = 0x0336
                self.terminal_enabled = True
                self.tmpfs_mounted = True
                self.fail_first_insmod = True
            elif name == "permission_slow":
                self.pid = 0x0336
                self.terminal_enabled = True
                self.tmpfs_mounted = True
                self.module_live = True
                self.loaded_slots = ["/tmp_bt/addon_ram.so"]
                self.vfs["/tmp_bt/addon_live"] = b"1"
        self.cv.notify_all() if False else None

    @property
    def im_pid(self):
        return 213  # non-158 PID on purpose to prove Java discovers it dynamically

    @property
    def dev_name(self):
        return f"/dev/bus/usb/001/{self.dev_node_counter:03d}"

    # ---------------- descriptors ----------------

    def enum_payload(self):
        with self.lock:
            if not self.usb_present or not self.running:
                return []
            pid = self.pid
            if pid == 0x0D99:
                ifs = [(0, 8, [(0x02, 2, 0), (0x81, 2, 0x80)])]
            elif pid == 0x0D98:
                ifs = [(0, 6, [(0x02, 2, 0), (0x81, 2, 0x80), (0x83, 3, 0x80)])]
            else:
                # 0x0336 / 0x02A9: Senser ep0 (0x02/0x81), terminal ep1 (0x04/0x83),
                # with an interrupt endpoint interleaved to test AndroidUsbLink bulk filtering.
                ifs = [(0, 255, [
                    (0x02, 2, 0), (0x85, 3, 0x80), (0x81, 2, 0x80),
                    (0x04, 2, 0), (0x83, 2, 0x80),
                ])]
            return [(self.dev_name, 0x054C, pid, ifs)]

    # ---------------- USB operations ----------------

    def handle_open(self, name):
        with self.lock:
            if self.usb_present and name == self.dev_name:
                h = self.next_handle
                self.next_handle += 1
                self.handles[h] = (self.gen, True, set())
                return h
            return -1

    def handle_close(self, h):
        with self.lock:
            if h in self.handles:
                self.handles[h] = (self.handles[h][0], False, set())
            # Closing MSC after auth is what allows the switch to complete
            if self.auth_pending_switch and not self.switch_timer_started:
                self._schedule_switch_locked()

    auth_pending_switch = False
    switch_timer_started = False

    def handle_claim(self, h, if_id):
        with self.lock:
            info = self.handles.get(h)
            if not info or not info[1] or info[0] != self.gen or not self.usb_present:
                return False
            info[2].add(if_id)
            return True

    def handle_release(self, h, if_id):
        with self.lock:
            info = self.handles.get(h)
            if info and info[1]:
                info[2].discard(if_id)

    def ctrl_out(self, h, rt, req, val, idx, data):
        with self.lock:
            info = self.handles.get(h)
            if not info or not info[1] or info[0] != self.gen:
                return -1
            self.stats["ctrl_out"] += 1
            if req == 0 and (rt & 0xFF) == 0x02:
                self.stats["clear_halt"] += 1
                return 0
            if rt == 0x43 and req == 1 and val == 0x37FF and idx == 0xD7AA:
                # Sony StartSenser vendor request: camera prepares auth, may STALL on MSC -> Java tolerates.
                self.auth_expected = None
                self.auth_pairs_done = 0
                self.auth_round_idx = 0
                return 0  # return 0 (success, 0 payload) or -1 both accepted by Java
            return 0

    def bulk_out(self, h, ep_addr, data):
        with self.lock:
            info = self.handles.get(h)
            if not info or not info[1] or info[0] != self.gen or not self.usb_present:
                return -1
            if ep_addr == 0x02:
                self.senser_rx.extend(data)
                self._pump_senser_locked()
            elif ep_addr == 0x04:
                if self.terminal_enabled:
                    self.stats["tty_bytes_in"] += len(data)
                    self.tty_in.extend(data)
                    self.cv.notify_all()
                # when terminal disabled, bytes are dropped like tty ldisc disabled
            else:
                return -1  # e.g. writing terminal to wrong endpoint or interrupt ep fails
            return len(data)

    def bulk_in(self, h, ep_addr, max_len, timeout_ms):
        with self.lock:
            self.stats["bulk_in_calls"] += 1
            info = self.handles.get(h)
            if not info or not info[1] or info[0] != self.gen or not self.usb_present:
                return b"", -1
            if ep_addr == 0x81:
                deadline = time.monotonic() + min(timeout_ms / 1000.0, 2.0)
                while not getattr(self, "senser_in", deque()):
                    rem = deadline - time.monotonic()
                    if rem <= 0:
                        self.stats["bulk_in_timeouts"] += 1
                        return b"", -1
                    self.cv.wait(min(rem, 0.05))
                # 12-byte header blocks are returned standalone; payload may be aggregated
                q = getattr(self, "senser_in", deque())
                first = q[0]
                if len(first) == 12 and max_len <= 12:
                    block = q.popleft()
                    return bytes(block), len(block)
                out = bytearray()
                while q and len(out) < max_len:
                    head = q[0]
                    take = min(max_len - len(out), len(head))
                    out.extend(head[:take])
                    if take == len(head):
                        q.popleft()
                    else:
                        q[0] = head[take:]
                    if take < len(head):
                        break
                return bytes(out), len(out)
            elif ep_addr == 0x83:
                if ep_addr not in self._claimed_ep_in(info):
                    return b"", -1
                deadline = time.monotonic() + min(timeout_ms / 1000.0, 0.04)
                while not self.tty_usb_buf:
                    rem = deadline - time.monotonic()
                    if rem <= 0:
                        self.stats["bulk_in_timeouts"] += 1
                        return b"", -1
                    self.cv.wait(min(rem, 0.005))
                # simulate variable-length TTY reads up to 0x40
                cap = random.choice([max_len, max(1, len(self.tty_usb_buf) // 2), max_len])
                take = min(max_len, cap, len(self.tty_usb_buf))
                out = bytes(self.tty_usb_buf[:take])
                del self.tty_usb_buf[:take]
                self.stats["tty_bytes_out"] += take
                return out, take
            return b"", -1

    def _claimed_ep_in(self, info):
        # Java claims interface 0 (id 0) on all simulated Senser interfaces
        return range(0, 256)

    # ---------------- Senser framing & auth ----------------

    def _senser_in_q(self):
        if not hasattr(self, "senser_in"):
            self.senser_in = deque()
        return self.senser_in

    def _enqueue_senser_resp(self, seq, ret, data):
        q = self._senser_in_q()
        hdr = struct.pack("<IHHBBBB", len(data), 0, seq, 0, 0, 0, ret)
        q.append(hdr)  # discrete 12-byte header block, matching camera wire behavior
        # enqueue payload in ~512B USB packets (usbfs aggregates them)
        for off in range(0, len(data), 512):
            q.append(data[off:off + 512])

    def _pump_senser_locked(self):
        while True:
            b = self.senser_rx
            # Auth packets start with big-endian ~cmd in {1,3,5} followed by salt=0x0000
            if len(b) >= 4:
                sig4 = bytes(b[:4])
                if sig4 in (b"\xff\xfe\x00\x00", b"\xff\xfc\x00\x00", b"\xff\xfa\x00\x00"):
                    if len(b) < 516:
                        return
                    pkt = bytes(b[:516])
                    del b[:516]
                    self._handle_auth_packet_locked(pkt)
                    continue
            if len(b) < 12:
                return
            size_total, pfunc, seq = struct.unpack("<IHH", b[:8])
            if size_total <= 0 or size_total > 0x1000000:
                raise RuntimeError(f"[SIM] bogus senser size={size_total} stream head={b[:16].hex()}")
            # accumulate fragments of this message
            msg = getattr(self, "_cur_senser_msg", None)
            if msg is None:
                msg = {"size": size_total, "pfunc": pfunc, "seq": seq, "buf": bytearray()}
                self._cur_senser_msg = msg
            # header 12 bytes already checked
            if len(b) < 12:
                return
            chunk_need = min(msg["size"] - len(msg["buf"]), 0x100000)
            if len(b) < 12 + chunk_need:
                return
            msg["buf"].extend(b[12:12 + chunk_need])
            del b[:12 + chunk_need]
            if len(msg["buf"]) < msg["size"]:
                # next fragment arrives with its own 12-byte header on same sequence
                # simulate fragment header check
                continue
            self._cur_senser_msg = None
            body = bytes(msg["buf"])
            self.stats["senser_pkts"] += 1
            ret, rdata = self._dispatch_senser_locked(pfunc, body)
            self._enqueue_senser_resp(seq, ret, rdata)
            self.cv.notify_all()

    def _handle_auth_packet_locked(self, pkt):
        cmd_f, salt = struct.unpack(">HH", pkt[:4])
        cmd = (~cmd_f) & 0xFFFF
        data = pkt[4:]

        def reply(ret, d=b""):
            padded = (d + b"\0" * 512)[:512]
            resp = struct.pack(">HH512s", (~ret) & 0xFFFF, 0, padded)
            self._senser_in_q().append(resp)
            self.cv.notify_all()

        if cmd == 1:
            # alternate SHA-256 (ret 8) and SHA-1-faulty (ret 2) across rounds to test both Java branches
            ret = 8 if (self.auth_round_idx % 2 == 0) else 2
            chal = os.urandom(512)
            self.auth_expected = (ret, chal)
            reply(ret, chal)
        elif cmd == 3:
            if self.auth_expected is None:
                reply(9, b"\x00")
                return
            ret, chal = self.auth_expected
            keys = senser_const.senserKeysSha1 if ret == 2 else senser_const.senserKeysSha256
            if self.pid == 0x0336:
                msg = chal + keys[self.auth_round_idx]
            else:
                msg = chal[:4]
            exp_hash = sha1_faulty(msg) if ret == 2 else hashlib.sha256(msg).digest()
            got_hash = data[1:1 + len(exp_hash)]
            if data[0] != 1 or got_hash != exp_hash:
                print(f"[SIM-ERR] AUTH HASH MISMATCH pid={self.pid:#x} ret={ret} round={self.auth_round_idx}", flush=True)
                self.sim_failed = True
                reply(9, b"\x00")
                return
            self.auth_expected = None
            self.auth_round_idx += 1
            self.auth_pairs_done += 1
            reply(4, b"")
        elif cmd == 5:
            if self.auth_pairs_done >= 3:
                self.auth_pairs_done = 0
                self.auth_round_idx = 0
                self.auth_ok_count += 1
                reply(6, b"\x01")
                if self.pid == 0x0D99:
                    self.auth_pending_switch = True
                    # schedule re-enumeration shortly after host closes MSC connection
                    self._schedule_switch_locked()
            else:
                reply(6, b"\x00")
        else:
            reply(9, b"\x00")

    def _schedule_switch_locked(self):
        if self.switch_timer_started:
            return
        self.switch_timer_started = True

        def do_switch():
            with self.lock:
                # brief bus drop then re-enumerate as 0x0336 with new device node
                self.usb_present = False
                self.cv.notify_all()
                time.sleep(0.12)
                self.pid = 0x0336
                self.dev_node_counter += 1
                self.gen += 1
                self.senser_rx.clear()
                self.auth_expected = None
                self.usb_present = True
                self.auth_pending_switch = False
                self.switch_timer_started = False
                print(f"[SIM] Camera re-enumerated USB PID 0x0d99 -> 0x{self.pid:04x} ({self.dev_name})", flush=True)
                self.cv.notify_all()

        threading.Timer(0.35, do_switch).start()

    # ---------------- Senser pFunc dispatch ----------------

    def _dispatch_senser_locked(self, pfunc, body):
        if pfunc == 0x10:  # ProductInfo
            cat, cmd = struct.unpack("<HH", body[:4])
            if cat == 0 and cmd == 0x00F1:
                en = body[4] == 1
                if en and not self.terminal_enabled:
                    self.terminal_enabled = True
                    self.tty_in.clear()
                    self.tty_echo_q.clear()
                    self.tty_usb_buf.clear()
                    self._push_tty_out(b"Service Terminal ready\r\nsh-4.2# ")
                elif not en:
                    self.terminal_enabled = False
                return 1, b""
            return 1, b""
        if pfunc == 0x40:  # AdjustControl
            return 0, b""
        if pfunc == 0xFF01:  # FileControl
            fcmd, fsize = struct.unpack("<HH", body[:4])
            if fcmd == 1:
                name = body[4:4 + fsize].rstrip(b"\0").decode("latin1")
                content = body[4 + fsize:]
                if not name.startswith("/tmp_bt/") or ".." in name:
                    raise RuntimeError(f"[SIM] refused non-tmp_bt file write: {name}")
                self.vfs[name] = content
                self.file_writes.append((name, len(content)))
                self.cv.notify_all()
                return 1, b""
        return 9, b""

    # ---------------- Background TTY & module worker ----------------

    def _push_tty_out(self, data: bytes):
        # fragment into random small USB chunks for realistic terminal reads
        pos = 0
        while pos < len(data):
            n = min(len(data) - pos, random.randint(5, 42))
            self.tty_echo_q.append(data[pos:pos + n])
            pos += n

    def tty_worker(self):
        while self.running:
            time.sleep(0.002)
            with self.lock:
                if not self.terminal_enabled:
                    self.tty_in.clear()
                    continue
                # drain input line buffer
                lines = []
                while True:
                    idx = self.tty_in.find(b"\n")
                    if idx < 0:
                        break
                    raw_line = bytes(self.tty_in[:idx])
                    del self.tty_in[:idx + 1]
                    # tty echo of typed line (CRLF for LF)
                    self._push_tty_out(raw_line + b"\r\n")
                    lines.append(raw_line.decode("utf-8", errors="replace"))
                if lines:
                    for ln in lines:
                        try:
                            out = self.exec_line(ln)
                        except Exception as e:
                            import traceback; traceback.print_exc()
                            out = f"sh: syntax error: {e}\n"
                        if out:
                            out_crlf = out.replace("\n", "\r\n").encode("utf-8")
                            self._push_tty_out(out_crlf)
                        self._push_tty_out(b"sh-4.2# ")

                # move a few random-sized chunks from echo queue into USB-visible buffer
                moves = random.randint(1, 3)
                for _ in range(moves):
                    if not self.tty_echo_q:
                        break
                    self.tty_usb_buf.extend(self.tty_echo_q.popleft())

                # async module quit watcher
                if "/tmp_bt/addon_quit" in self.vfs and self.module_live:
                    self.module_live = False
                    self.vfs.pop("/tmp_bt/addon_live", None)
                    self.addon_log.append("QUIT: module addon_quit received, removing hooks")
                    self.addon_log.append("RESTORED: im.elf hooks and menus restored")

    # ---------------- BusyBox mini shell ----------------

    def exec_line(self, line: str) -> str:
        line = line.strip()
        if not line:
            return ""
        # Strip trailing semicolons and redirections to /dev/null
        s = line.rstrip(";").strip()
        s = s.replace("2>/dev/null", "").replace("2>&1", "")
        s = re.sub(r">\s*/(?:sys|dev|proc)/\S+", "", s)


        # split on top-level ';' outside quotes and outside if...fi blocks
        parts, cur, q, depth, word = [], [], None, 0, []

        def flush_word():
            nonlocal depth, word
            w = "".join(word)
            word = []
            if w == "if":
                depth += 1
            elif w == "fi":
                depth = max(0, depth - 1)

        for ch in s:
            if q:
                cur.append(ch)
                if ch == q:
                    q = None
            else:
                if ch in "'\"":
                    flush_word()
                    q = ch
                    cur.append(ch)
                elif ch.isspace():
                    flush_word()
                    cur.append(ch)
                elif ch == ";":
                    flush_word()
                    if depth == 0:
                        parts.append("".join(cur).strip())
                        cur = []
                    else:
                        cur.append(ch)
                else:
                    word.append(ch)
                    cur.append(ch)
        flush_word()
        if "".join(cur).strip():
            parts.append("".join(cur).strip())

        result = ""
        last_rc = 0
        for part in parts:
            part = part.replace("$?", str(last_rc))
            out, rc = self.run_simple(part)
            result += out
            last_rc = rc
        return result

    def run_simple(self, part: str):
        part = part.strip()
        if not part or part == "true":
            return "", 0
        fb = None
        m_fb = re.search(r"\|\|\s*(echo\s+.*|true)\s*$", part)
        if m_fb:
            fb = m_fb.group(1)
            part = part[:m_fb.start()].strip()
        if "|" in part:
            segs = [x.strip() for x in part.split("|")]
            out, rc = self.run_simple(segs[0])
            for seg in segs[1:]:
                if not seg:
                    continue
                toks = shlex.split(seg)
                if not toks:
                    continue
                if "grep" in toks[0] or (len(toks) > 1 and toks[1] == "grep"):
                    pat = toks[-1]
                    out = "\n".join(l for l in out.splitlines() if pat in l)
                    out = (out + "\n") if out else ""
                    rc = 0 if out else 1
                elif "tail" in seg:
                    m = re.search(r"-n\s*(\d+)", seg) or re.search(r"-(\d+)", seg)
                    n = int(m.group(1)) if m else 10
                    ls = out.splitlines(True)
                    out = "".join(ls[-n:])
            if rc != 0 and fb and fb.startswith("echo"):
                return self.run_simple_inner(fb)
            return out, rc
        if fb and part:
            out, rc = self.run_simple_inner(part)
            if rc != 0 and fb.startswith("echo"):
                return self.run_simple_inner(fb)
            return out, rc
        return self.run_simple_inner(part)

    def run_simple_inner(self, part):
        if not part:
            return "", 0
        if part.startswith("if ") and part.endswith("fi"):
            m = re.match(r"if\s+(.*?);\s*then\s+(.*);\s*fi$", part, re.S)
            if m:
                cond, body = m.group(1).strip(), m.group(2)
                cm = re.match(r"\[\s*-([fd])\s+(\S+)\s*\]", cond)
                ok = False
                if cm:
                    pp = cm.group(2)
                    ok = (pp in self.vfs) if cm.group(1) == "f" else (pp == "/tmp_bt")
                return (self.exec_line(body), 0) if ok else ("", 0)
            return "", 0
        toks0 = shlex.split(part)
        if toks0 and os.path.basename(toks0[0]) == "busybox" and len(toks0) >= 2:
            sub = toks0[1:]
            part = part[len(toks0[0]):].strip()

        # : > file or command > file
        if part.startswith(": > ") or part.startswith(":> "):
            p = part.split(None, 2)[2].strip()
            if p.startswith("/tmp_bt/"):
                self.vfs[p] = b""
            return "", 0

        toks = shlex.split(part)
        cmd = toks[0]
        base = os.path.basename(cmd)

        if cmd == "echo":
            args = toks[1:]
            newline = True
            if args and args[0] == "-n":
                newline = False
                args = args[1:]
            txt = " ".join(args)
            return txt + ("\n" if newline else ""), 0

        if base == "grep" and "/proc/mounts" in part:
            return ("none /tmp_bt tmpfs rw,relatime,size=16384k 0 0\n" if self.tmpfs_mounted else ""), 0

        if cmd.startswith("mount"):
            if "tmpfs" in part and "/tmp_bt" in part and "-o" in part and "remount" not in part:
                self.tmpfs_mounted = True
            return "", 0

        if base == "df":
            used_kb = sum(len(v) for k, v in self.vfs.items() if k.startswith("/tmp_bt/")) // 1024
            avail = max(1024, 16384 - used_kb)
            return (f"Filesystem 1K-blocks Used Available Use% Mounted on\n"
                    f"none 16384 {used_kb} {avail} 15% /tmp_bt\n"), 0

        if base == "rm":
            for t in toks[1:]:
                if t.startswith("/tmp_bt/"):
                    self.vfs.pop(t, None)
            return "", 0

        if base == "md5sum":
            p = toks[-1]
            if p in self.vfs:
                return hashlib.md5(self.vfs[p]).hexdigest() + "  " + p + "\n", 0
            return f"md5sum: can't open '{p}'\n", 1

        if base == "chmod":
            p = toks[-1]
            return ("", 0) if p in self.vfs else ("chmod: No such file\n", 1)

        if base == "cat" and "/version.txt" in toks:
            return "37161_01.2021032401\n", 0

        if cmd == "cat" and toks[-1] == "/proc/modules":
            return ("a7r3_fl4 24576 0 - Live 0x7f000000\n" if self.kmod_loaded else ""), 0

        if base == "rmmod":
            self.kmod_loaded = False
            return "", 0

        if base == "insmod":
            self.insmod_attempts += 1
            ko_path = toks[1]
            if self.fail_first_insmod and self.insmod_attempts == 1:
                self.fail_first_insmod = False  # only fail once; Java retries up to 3x
                return ("insmod: ERROR: could not insert module: Resource temporarily unavailable\n"), 1
            if ko_path not in self.vfs or self.vfs[ko_path][:4] != b"\x7fELF":
                return ("insmod: invalid ELF\n"), 1
            self.kmod_loaded = True
            self.dmesg.append(f"[   50.{self.insmod_attempts:06d}] a7r3_fl4: FL4 LUT engine ABI=3 loaded")
            return "", 0

        if base == "dmesg":
            return "".join(l + "\n" for l in self.dmesg), 0

        if base == "pidof":
            return f"{self.im_pid}\n", 0

        if base == "cat" and toks[-1].endswith("/comm"):
            pid = toks[-1].split("/")[2]
            return ("im.elf\n", 0) if int(pid) == self.im_pid else ("init\n", 0)

        if cmd == "cat" and toks[-1].endswith("/maps"):
            pid = toks[-1].split("/")[2]
            if int(pid) != self.im_pid:
                return "", 1
            lines = []
            for b0, sz, name in REQUIRED_LIBS:
                lines.append(f"{b0:08x}-{b0+sz:08x} r-xp 00000000 08:01 1234 {name}")
            for idx, p in enumerate(self.loaded_slots):
                b0 = 0x50000000 + idx * 0x400000
                lines.append(f"{b0:08x}-{b0+0x210000:08x} r-xp 00000000 00:01 {2345+idx} {p}")
            return "".join(l + "\n" for l in lines), 0

        if base == "tail":
            p = [t for t in toks[1:] if t.startswith("/tmp_bt/")][0]
            n = int(toks[toks.index("-n") + 1]) if "-n" in toks else 10
            if "/tmp_bt/addon.log" in p:
                if not self.addon_log:
                    return "", 1
                return "".join(l + "\n" for l in self.addon_log[-n:]), 0
            return "", 1

        if base == "ls":
            rows = []
            for k in sorted(self.vfs):
                if k.startswith("/tmp_bt/"):
                    rows.append(f"-rwx------ 1 root root {len(self.vfs[k])} Jan 01 00:00 {k}\n")
            return "".join(rows), 0

        # ---------------- uploaded RAM helper executables ----------------
        libc_base = REQUIRED_LIBS[0][0]
        libdl_base = REQUIRED_LIBS[1][0]
        svc_addr = libc_base + A7R3A_SVC_OFF

        if base == "sdk_show_hex":
            addr = int(toks[1], 16)
            ln = int(toks[2], 0)
            if addr == svc_addr and ln == 4:
                return "000000ef\n", 0
            if self.mmap_active and self.mmap_base <= addr and addr + ln <= self.mmap_base + 0x10000:
                raw = self.proc_mem.get(addr, b"\x00" * ln)
                raw = (raw + b"\x00" * ln)[:ln]
                return "".join(f"{b:02x}" for b in raw) + "\n", 0
            return "", 1

        if base == "sdk_mem_writer":
            addr = int(toks[1], 16)
            p = toks[2]
            if p not in self.vfs or not self.mmap_active or addr != self.mmap_base:
                return "", 1
            blob = self.vfs[p]
            self.proc_mem[addr] = blob
            self.stub_base = addr
            return "", 0

        if base == "sdk_mmap":
            self._check_elf_live(self.vfs.get("/tmp_bt/sdk_mmap", b""),
                                 build_remote_svc_elf(self.im_pid, svc_addr, 192, (0, 0x10000, 7, 0x22, 0xFFFFFFFF, 0)),
                                 "sdk_mmap")
            self.mmap_base = 0x9A000000 + len(self.loaded_slots) * 0x100000
            self.mmap_active = True
            self.proc_mem.clear()
            return f"{self.mmap_base:08x}\n", 0

        if base == "sdk_cflush":
            exp = build_remote_svc_elf(self.im_pid, svc_addr, 0xF0002, (self.mmap_base, self.mmap_base + 0x1000, 0))
            self._check_elf_live(self.vfs.get("/tmp_bt/sdk_cflush", b""), exp, "sdk_cflush")
            return "00000000\n", 0

        if base == "sdk_munmap":
            exp = build_remote_svc_elf(self.im_pid, svc_addr, 91, (self.mmap_base, 0x10000))
            self._check_elf_live(self.vfs.get("/tmp_bt/sdk_munmap", b""), exp, "sdk_munmap")
            self.mmap_active = False
            return "00000000\n", 0

        if base == "sdk_dlopen":
            # verify stub ELF + stub blob match Python keystone builders byte-for-byte
            stub_blob = self.vfs.get("/tmp_bt/sdk_stub.bin", b"")
            exp_stub, _, res_off, trap_addr = build_dlopen_stub_bytes(
                self.mmap_base, libdl_base + A7R3A_DLOPEN_OFF, libdl_base + A7R3A_DLERROR_OFF, self._current_target_so
            )
            if stub_blob != exp_stub:
                print(f"[SIM-ERR] sdk_stub.bin mismatch ({len(stub_blob)} vs {len(exp_stub)} B)", flush=True)
                self.sim_failed = True
                return "stub mismatch\n", 5
            exp_dl = build_remote_dlopen_elf(self.im_pid, self.mmap_base, self.mmap_base + 0xF800, trap_addr)
            self._check_elf_live(self.vfs.get("/tmp_bt/sdk_dlopen", b""), exp_dl, "sdk_dlopen")
            # simulate execution of stub: dlopen(target_so)
            mem = self.proc_mem.get(self.mmap_base, b"")
            path_bytes = mem[0x100:0x200].split(b"\0")[0]
            target = path_bytes.decode("latin1") if path_bytes else ""
            content = self.vfs.get(target)
            if content is None or hashlib.md5(content).hexdigest() != self.so_md5 or target != self._current_target_so:
                print(f"[SIM-ERR] dlopen target {target!r} md5 mismatch or not target_so", flush=True)
                self.sim_failed = True
                return "", 3
            # write handle + 0 into res slot at mmap_base + 0x200
            handle = 0x6A120000 + (len(self.loaded_slots) + 1) * 0x1000
            full_mem = bytearray(0x300)
            old_mem = self.proc_mem.get(self.mmap_base, b"")
            full_mem[:min(len(old_mem), 0x300)] = old_mem[:0x300]
            struct.pack_into("<II", full_mem, 0x200, handle, 0)
            # store the 8-byte result in a dict keyed by address for show_hex lookup
            self.proc_mem[self.mmap_base + 0x200] = bytes(full_mem[0x200:0x208])
            self.loaded_slots.append(target)
            self.module_live = True
            self.vfs["/tmp_bt/addon_live"] = b"1"
            abi = "0x3" if self.kmod_loaded else "0x0"
            self.addon_log += [
                f"dlopen {target} handle={handle:#x}",
                "SDK_TAB7_INSTALLED=0x1",
                "SA_READY_BASIC=0x1",
                "SA_READY_EV=0x1",
                "SDK_EVDIAL_READY=0x1",
                f"SDK_LUT_ABI={abi}",
                f"SDK_LUT_READY={'0x1' if self.kmod_loaded else '0x0'}",
                "SDK_CFG_RESTORE=0x1",
            ]
            time.sleep(0.15)  # brief simulated screen freeze during dlopen
            return "", 0

        print(f"[SIM] unhandled shell command: {part!r}", flush=True)
        return "", 0

    def _check_elf_live(self, got: bytes, exp: bytes, name: str):
        if got != exp:
            print(f"[SIM-ERR] LIVE ELF BYTES MISMATCH {name}: got {len(got)}B exp {len(exp)}B", flush=True)
            self.sim_failed = True
            raise RuntimeError(f"Live ELF mismatch: {name}")
        self.stats["elf_checks"] += 1

    @property
    def _current_target_so(self):
        # slot selection rule mirrors host: first /tmp_bt/addon_ram[_N].so not present in maps
        for idx in range(1, 32):
            cand = "/tmp_bt/addon_ram.so" if idx == 1 else f"/tmp_bt/addon_ram_{idx}.so"
            if cand not in self.loaded_slots:
                return cand
        return "/tmp_bt/addon_ram.so"

    # upload-time ELF verification hook (called on senserWriteFile)

    def verify_uploaded_elf(self, name: str, content: bytes):
        libc_base = REQUIRED_LIBS[0][0]
        svc_addr = libc_base + A7R3A_SVC_OFF
        if name == "/tmp_bt/sdk_show_hex":
            self._check_elf_live(content, build_show_hex_elf(source_path=f"/proc/{self.im_pid}/mem", max_bytes=256), "sdk_show_hex")
        elif name == "/tmp_bt/sdk_mem_writer":
            self._check_elf_live(content, build_mem_writer_elf(pid=self.im_pid), "sdk_mem_writer")


# patch _dispatch_senser_locked to run upload ELF verification
_orig_dispatch = CameraSim._dispatch_senser_locked
def _dispatch_wrapper(self, pfunc, body):
    ret, rdata = _orig_dispatch(self, pfunc, body)
    if pfunc == 0xFF01 and ret == 1:
        _, fsize = struct.unpack("<HH", body[:4])
        name = body[4:4 + fsize].rstrip(b"\0").decode("latin1")
        self.verify_uploaded_elf(name, self.vfs[name])
        if self.sim_failed:
            return 9, b""
    return ret, rdata
CameraSim._dispatch_senser_locked = _dispatch_wrapper


# ---------------- TCP binary RPC server ----------------

def read_exact(conn, n):
    out = bytearray()
    while len(out) < n:
        chunk = conn.recv(n - len(out))
        if not chunk:
            raise EOFError("client closed")
        out.extend(chunk)
    return bytes(out)


def put_str(s: str) -> bytes:
    b = s.encode("utf-8")
    return struct.pack(">H", len(b)) + b


def get_str(buf: bytes, off: int):
    n = struct.unpack_from(">H", buf, off)[0]
    off += 2
    s = buf[off:off + n].decode("utf-8")
    return s, off + n


def serve(sim: CameraSim, port: int):
    threading.Thread(target=sim.tty_worker, daemon=True).start()
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(8)
    print(f"[SIM] listening on 127.0.0.1:{port}", flush=True)
    # signal readiness on stdout via line
    while True:
        conn, _ = srv.accept()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        try:
            while True:
                hdr = read_exact(conn, 4)
                (ln,) = struct.unpack(">I", hdr)
                body = read_exact(conn, ln)
                op = body[0]
                p = body[1:]
                resp = bytearray()
                try:
                    if op == 1:  # ENUM
                        devs = sim.enum_payload()
                        resp += struct.pack(">H", len(devs))
                        for name, vid, pid, ifs in devs:
                            resp += put_str(name)
                            resp += struct.pack(">HHH", vid, pid, len(ifs))
                            for iid, icls, eps in ifs:
                                resp += struct.pack(">BBB", iid, icls, len(eps))
                                for addr, typ, direction in eps:
                                    resp += struct.pack(">BBB", addr, typ, direction)
                    elif op == 2:  # OPEN
                        name, _ = get_str(p, 0)
                        h = sim.handle_open(name)
                        resp += struct.pack(">i", h)
                    elif op == 3:  # CLAIM
                        h, iid = struct.unpack_from(">iB", p, 0)
                        resp.append(1 if sim.handle_claim(h, iid) else 0)
                    elif op == 4:  # RELEASE
                        h, iid = struct.unpack_from(">iB", p, 0)
                        sim.handle_release(h, iid)
                        resp.append(1)
                    elif op == 5:  # CLOSE
                        (h,) = struct.unpack_from(">i", p, 0)
                        sim.handle_close(h)
                        resp.append(1)
                    elif op == 6:  # CTRL OUT
                        h, rt, req, val, idx, length, tmo = struct.unpack_from(">iBBHHHI", p, 0)
                        data = p[19:19 + length]
                        n = sim.ctrl_out(h, rt, req, val, idx, data)
                        resp += struct.pack(">i", n)
                    elif op == 7:  # BULK OUT
                        h, ep, tmo, length = struct.unpack_from(">iBII", p, 0)
                        data = p[13:13 + length]
                        n = sim.bulk_out(h, ep, data)
                        resp += struct.pack(">i", n)
                    elif op == 8:  # BULK IN
                        h, ep, mlen, tmo = struct.unpack_from(">iBII", p, 0)
                        data, n = sim.bulk_in(h, ep, mlen, tmo)
                        resp += struct.pack(">i", n)
                        if n > 0:
                            resp += data
                    elif op == 99:  # SIM_CTRL string command
                        cmd, _ = get_str(p, 0)
                        out_s = handle_sim_ctrl(sim, cmd)
                        resp += put_str(out_s)
                    else:
                        raise RuntimeError(f"unknown op {op}")
                except Exception as e:
                    print(f"[SIM-ERR] RPC op={op} exception: {type(e).__name__}: {e}", flush=True)
                    # return protocol-safe error
                    resp = struct.pack(">i", -99)
                conn.sendall(struct.pack(">I", len(resp)) + bytes(resp))
        except EOFError:
            print("[SIM] client disconnected", flush=True)
        except Exception as e:
            print(f"[SIM] connection error: {e}", flush=True)
        finally:
            conn.close()


def handle_sim_ctrl(sim: CameraSim, cmd: str) -> str:
    import json
    parts = cmd.split(" ")
    op = parts[0]
    with sim.lock:
        if op == "scenario":
            sim._init_scenario(parts[1])
            return "ok"
        if op == "perm_delay":
            # informational; Java side sets its own SimUsbTransport.permDelayMs
            return "ok"
        if op == "state":
            st = {
                "pid": sim.pid,
                "gen": sim.gen,
                "dev_name": sim.dev_name,
                "terminal_enabled": sim.terminal_enabled,
                "tmpfs_mounted": sim.tmpfs_mounted,
                "kmod_loaded": sim.kmod_loaded,
                "module_live": sim.module_live,
                "loaded_slots": list(sim.loaded_slots),
                "insmod_attempts": sim.insmod_attempts,
                "auth_ok_count": sim.auth_ok_count,
                "file_writes": list(sim.file_writes),
                "sim_failed": getattr(sim, "sim_failed", False),
                "stats": dict(sim.stats),
            }
            return json.dumps(st)
        if op == "quit":
            sim.running = False
            return "bye"
        return "unknown"


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=18765)
    ap.add_argument("--so", type=Path, default=EM / "build/addon_lut_sa.so")
    args = ap.parse_args()
    sim = CameraSim(args.so)
    serve(sim, args.port)
