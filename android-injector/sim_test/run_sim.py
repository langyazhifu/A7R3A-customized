#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Compile app classes against PC test doubles, launch Python camera simulator, run SimRun E2E."""
import json
import os
import shutil
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
APP_DIR = HERE.parent
WS = APP_DIR.parent
EXE = ".exe" if os.name == "nt" else ""


def _find_jdk():
    env_home = os.environ.get("JAVA_HOME")
    if env_home and (Path(env_home) / f"bin/javac{EXE}").exists():
        return Path(env_home)
    for base in (WS, WS.parent):
        d = base / ".apk_toolchain/jdk"
        for c in sorted(d.glob("jdk-*")) if d.exists() else []:
            if (c / f"bin/javac{EXE}").exists():
                return c
    raise SystemExit("找不到 JDK（请设置环境变量 JAVA_HOME）")


JDK = _find_jdk()
JAVAC = JDK / f"bin/javac{EXE}"
JAVA = JDK / f"bin/java{EXE}"


def _find_py_cmd():
    if sys.version_info[:2] >= (3, 13):
        return [sys.executable]
    if os.name == "nt":
        for v in ("-3.14", "-3.13"):
            try:
                t = subprocess.run(["py", v, "-c", "import sys; print(1)"], capture_output=True, text=True)
                if t.returncode == 0 and t.stdout.strip() == "1":
                    return ["py", v]
            except Exception:
                pass
    return [sys.executable]


PY_CMD = _find_py_cmd()
ASSETS = APP_DIR / "app/assets"


def main():
    classes_dir = HERE / "classes"
    # javac overwrites all classes in place; avoid bulk-deleting prior test artifacts.
    classes_dir.mkdir(parents=True, exist_ok=True)

    java_files = [str(p) for p in (HERE / "jstub").rglob("*.java")]
    java_files += [str(p) for p in (APP_DIR / "src").rglob("*.java")]
    java_files.append(str(HERE / "src/com/a7r3a/sa2injector/SimRun.java"))

    print(f"Compiling {len(java_files)} Java sources (real app code + test doubles, NO android.jar)...")
    r = subprocess.run(
        [str(JAVAC), "-encoding", "UTF-8", "-source", "8", "-target", "8", "-d", str(classes_dir)] + java_files,
        capture_output=True, text=True, errors="replace",
    )
    if r.stdout.strip():
        print(r.stdout)
    if r.stderr.strip():
        print(r.stderr)
    if r.returncode != 0:
        print("javac FAILED rc=", r.returncode)
        return 1
    print("javac OK")

    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]

    cam_log_path = HERE / "sim_camera_output.log"
    sim_log_lines = []
    cam_proc = subprocess.Popen(
        PY_CMD + [str(HERE / "sim_camera.py"), "--port", str(port), "--so", str(ASSETS / "addon_lut_sa.so")],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8", errors="replace",
    )

    def pump():
        with open(cam_log_path, "w", encoding="utf-8") as f:
            for line in cam_proc.stdout:
                sim_log_lines.append(line)
                f.write(line)
                f.flush()
                if "[SIM" in line:
                    print("  " + line.rstrip())

    t = threading.Thread(target=pump, daemon=True)
    t.start()

    # wait for listen port
    for _ in range(100):
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                break
        except OSError:
            time.sleep(0.1)
    else:
        cam_proc.kill()
        print("Simulator failed to start:\n" + "".join(sim_log_lines))
        return 1

    t0 = time.time()
    try:
        rj = subprocess.run(
            [str(JAVA), "-Dfile.encoding=UTF-8", "-Dsim.port=" + str(port), "-cp", str(classes_dir), "com.a7r3a.sa2injector.SimRun", str(ASSETS), str(port)],
            capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=420,
        )
    except subprocess.TimeoutExpired as e:
        print("SimRun timed out!")
        out = e.stdout or ""
        (HERE / "sim_run_output.log").write_text(out, encoding="utf-8")
        print(out[-8000:])
        cam_proc.kill()
        return 1
    finally:
        time.sleep(0.5)
        cam_proc.terminate()

    elapsed = time.time() - t0
    out = rj.stdout or ""
    (HERE / "sim_run_output.log").write_text(out, encoding="utf-8")
    print(out)
    print(f"SimRun wall time: {elapsed:.1f}s, java exit code: {rj.returncode}")

    states = {}
    for line in out.splitlines():
        if line.startswith("SIMSTATE "):
            _, tag, payload = line.split(" ", 2)
            try:
                states[tag] = json.loads(payload)
            except Exception as e:
                print("Bad JSON for", tag, e)

    checks = []

    def expect(cond, msg):
        checks.append((cond, msg))
        print(("  [PASS] " if cond else "  [FAIL] ") + msg)

    s1 = states.get("S1_COLD_MSC", {})
    expect(s1.get("pid") == 0x0336, "S1: MSC 切换到了 Senser 模式 0x0336")
    expect(s1.get("tmpfs_mounted") is True, "S1: 自动挂载了纯内存 tmpfs")
    expect(s1.get("module_live") is True and s1.get("kmod_loaded") is True, "S1: 内核模块与 SA2 扩展均已运行")
    expect(s1.get("loaded_slots") == ["/tmp_bt/addon_ram.so"], "S1: 首个槽位 addon_ram.so 加载正确")
    expect(s1.get("stats", {}).get("elf_checks", 0) >= 6, "S1: 现场生成的远程辅助 ELF 与 Python 原版逐字节一致 (>=6 组)")
    expect(s1.get("auth_ok_count", 0) >= 2, "S1: 独立 pmca 密码学验签通过 >=2 次（MSC 与 0336 二次认证）")

    s2 = states.get("S2_HOT_SWAP", {})
    expect(s2.get("loaded_slots") == ["/tmp_bt/addon_ram.so", "/tmp_bt/addon_ram_2.so"], "S2: 热换版避开已映射槽位 1，选择 addon_ram_2.so")
    expect(s2.get("insmod_attempts") == 0, "S2: FL4 内核模块已加载时直接复用（insmod 次数为 0）")
    expect(s2.get("module_live") is True and not s2.get("sim_failed"), "S2: 旧模块卸载并干净重注成功")

    s3 = states.get("S3_MTP_REJECT", {})
    expect(s3.get("file_writes") == [] and s3.get("stats", {}).get("senser_pkts") == 0 and s3.get("auth_ok_count") == 0,
           "S3: MTP 模式在认证/写文件前被拦截，未发送任何 Senser 数据")

    s4 = states.get("S4_INSMOD_RETRY_SLOW_PERM", {})
    expect(s4.get("insmod_attempts") == 2 and s4.get("kmod_loaded") is True, "S4: 首次 insmod 失败后重试第 2 次成功")
    expect(s4.get("module_live") is True, "S4: 慢授权弹窗 (1.2s) 后完整注入成功")

    s5a = states.get("S5A_UNLOAD_BTN", {})
    s5c = states.get("S5C_REINJECT_AFTER_UNLOAD", {})
    expect(s5a.get("module_live") is False and s5a.get("kmod_loaded") is True, "S5A: 卸载按钮停掉钩子并保留可复用 FL4 驱动")
    expect(s5c.get("module_live") is True and len(s5c.get("loaded_slots", [])) == 2, "S5C: 同一开机周期内卸载后再次注入成功并占用新槽位")

    all_no_sim_err = all(not st.get("sim_failed") for st in states.values()) and len(states) == 7
    expect(all_no_sim_err, "全局：7 个检查点全部上报状态，且模拟器侧无验签/ELF 校验失败")

    failed = [m for ok, m in checks if not ok]
    print(f"\n=== PYTHON ASSERTIONS: {len(checks) - len(failed)}/{len(checks)} passed ===")
    return 0 if (rj.returncode == 0 and not failed) else 1


if __name__ == "__main__":
    sys.exit(main())
