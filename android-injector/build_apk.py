#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Offline APK build pipeline without Gradle/Android Studio:
aapt2 compile/link -> javac -> d8 -> zipalign -> apksigner.
Uses the self-contained toolchain under .apk_toolchain/.
"""
import os
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
WS = HERE.parent
EXE = ".exe" if os.name == "nt" else ""


def _find_jdk():
    env_home = os.environ.get("JAVA_HOME")
    if env_home and (Path(env_home) / f"bin/javac{EXE}").exists():
        return Path(env_home)
    for base in (WS, WS.parent, HERE.parent):
        cands = sorted((base / ".apk_toolchain/jdk").glob("jdk-*")) if (base / ".apk_toolchain/jdk").exists() else []
        for c in cands:
            if (c / f"bin/javac{EXE}").exists():
                return c
    raise SystemExit("找不到 JDK：请安装 JDK 17 并设置环境变量 JAVA_HOME（或在仓库同级放置 .apk_toolchain/jdk）。")


def _find_sdk():
    for var in ("ANDROID_HOME", "ANDROID_SDK_ROOT"):
        p = os.environ.get(var)
        if p and (Path(p) / "platforms/android-34/android.jar").exists():
            return Path(p)
    for base in (WS, WS.parent, HERE.parent):
        s = base / ".apk_toolchain/sdk"
        if (s / "platforms/android-34/android.jar").exists():
            return s
    raise SystemExit("找不到 Android SDK：请安装 platform android-34 与 build-tools 34.0.0，并设置环境变量 ANDROID_HOME。")


JDK = _find_jdk()
JAVA = JDK / f"bin/java{EXE}"
JAVAC = JDK / f"bin/javac{EXE}"
KEYTOOL = JDK / f"bin/keytool{EXE}"
SDK = _find_sdk()
BT = SDK / "build-tools/34.0.0"
AAPT2 = BT / f"aapt2{EXE}"
AAPT = BT / f"aapt{EXE}"
ZIPALIGN = BT / f"zipalign{EXE}"
ANDROID_JAR = SDK / "platforms/android-34/android.jar"
D8_JAR = BT / "lib/d8.jar"
APKSIGNER_JAR = BT / "lib/apksigner.jar"

APP = HERE / "app"
BUILD = HERE / "build"
ASSETS = APP / "assets"

# Firmware assets in app/assets/ are authoritative. Only sync from an external firmware
# build tree when explicitly requested, to avoid accidentally packaging a different
# branch's .so (e.g. upstream DisplayCal instead of SA2).
EM = Path(os.environ["A7R3A_FIRMWARE_TREE"]) if os.environ.get("A7R3A_FIRMWARE_TREE") else None
if EM is not None and not (EM / "dist/a7r3_fl4_r3a.ko").exists():
    raise SystemExit(f"A7R3A_FIRMWARE_TREE 不是有效的固件构建目录: {EM}")
KS_PATH = Path(os.environ.get("A7R3A_KS_PATH", str(HERE / "keystore/a7r3a-sa2.jks")))
# Local self-signed keystore password (only used when auto-generating a keystore on your machine).
# Set A7R3A_KS_PASS to use your own password. Your official release signing key is never committed to git.
KS_PASS = os.environ.get("A7R3A_KS_PASS", "a7r3asa2")
ALIAS = "a7r3a"
OUT_APK = HERE / "dist/A7R3A_SA2_Injector.apk"


def run(cmd, **kw):
    print("+", " ".join(str(c) for c in cmd[:8]) + (" ..." if len(cmd) > 8 else ""))
    env = os.environ.copy()
    env["JAVA_HOME"] = str(JDK)
    r = subprocess.run([str(c) for c in cmd], env=env, capture_output=True, text=True, errors="replace", **kw)
    if r.stdout.strip():
        print(r.stdout.strip())
    if r.stderr.strip():
        print(r.stderr.strip(), file=sys.stderr)
    if r.returncode != 0:
        raise RuntimeError(f"Command failed with code {r.returncode}: {cmd[0]}")
    return r.stdout


def main():
    if BUILD.exists():
        shutil.rmtree(BUILD)
    (BUILD / "classes").mkdir(parents=True)
    (BUILD / "gen_src").mkdir(parents=True)
    (BUILD / "dex").mkdir(parents=True)
    (HERE / "dist").mkdir(parents=True, exist_ok=True)
    KS_PATH.parent.mkdir(parents=True, exist_ok=True)

    ASSETS.mkdir(parents=True, exist_ok=True)
    if os.environ.get("A7R3A_SKIP_ASSET_SYNC") != "1" and EM is not None and (EM / "build/addon_lut_sa.so").exists():
        shutil.copy2(EM / "build/addon_lut_sa.so", ASSETS / "addon_lut_sa.so")
        shutil.copy2(EM / "dist/a7r3_fl4_r3a.ko", ASSETS / "a7r3_fl4_r3a.ko")
        hud = EM / "build/dual_hud_payload.bin"
        if not hud.exists():
            hud = EM / "dist/dual_hud_payload.bin"
        shutil.copy2(hud, ASSETS / "dual_hud_payload.bin")
        print("Assets refreshed from firmware tree:", EM)
    for name in ("addon_lut_sa.so", "a7r3_fl4_r3a.ko", "dual_hud_payload.bin"):
        if not (ASSETS / name).exists():
            raise SystemExit(f"缺少打包资产 {ASSETS / name}（可从仓库 app/assets/ 或 Release 获取）。")
    print("Assets ready (addon_lut_sa.so, a7r3_fl4_r3a.ko, dual_hud_payload.bin)")

    # 1. aapt2 compile resources
    compiled_zip = BUILD / "compiled_res.zip"
    run([AAPT2, "compile", "--dir", APP / "res", "-o", compiled_zip])

    # 2. aapt2 link -> base APK + R.java
    base_apk = BUILD / "base.apk"
    run([
        AAPT2, "link",
        "-o", base_apk,
        "-I", ANDROID_JAR,
        "--manifest", APP / "AndroidManifest.xml",
        "--java", BUILD / "gen_src",
        "--min-sdk-version", "23",
        "--target-sdk-version", "34",
        "-A", ASSETS,
        compiled_zip,
    ])

    # 3. javac all Java sources + generated R.java
    java_files = sorted(str(p) for p in (HERE / "src").rglob("*.java"))
    java_files += sorted(str(p) for p in (BUILD / "gen_src").rglob("*.java"))
    run([
        JAVAC, "-encoding", "UTF-8", "-source", "8", "-target", "8",
        "-bootclasspath", ANDROID_JAR,
        "-d", BUILD / "classes",
    ] + java_files)
    print("javac compiled", len(java_files), "sources")

    # 4. d8 -> classes.dex
    class_files = sorted(str(p) for p in (BUILD / "classes").rglob("*.class"))
    run([
        JAVA, "-cp", D8_JAR, "com.android.tools.r8.D8",
        "--min-api", "23", "--lib", ANDROID_JAR,
        "--output", BUILD / "dex",
    ] + class_files)

    # 5. merge classes.dex into base APK
    merged_apk = BUILD / "merged.apk"
    with zipfile.ZipFile(base_apk, "r") as zin, zipfile.ZipFile(merged_apk, "w", compression=zipfile.ZIP_DEFLATED) as zout:
        for item in zin.infolist():
            zout.writestr(item, zin.read(item.filename))
        zout.write(BUILD / "dex/classes.dex", "classes.dex")

    # 6. zipalign (before signing!)
    aligned_apk = BUILD / "aligned.apk"
    run([ZIPALIGN, "-f", "-p", "4", merged_apk, aligned_apk])

    # 7. keystore (create once, reuse so updates work without signature conflict)
    if not KS_PATH.exists():
        run([
            KEYTOOL, "-genkeypair", "-v",
            "-keystore", KS_PATH, "-storetype", "PKCS12",
            "-alias", ALIAS, "-keyalg", "RSA", "-keysize", "2048",
            "-validity", "10000",
            "-storepass", KS_PASS, "-keypass", KS_PASS,
            "-dname", "CN=A7R3A SA2 Injector, OU=Personal, O=A7R3A, C=CN",
        ])

    # 8. apksigner sign + verify
    run([
        JAVA, "-cp", APKSIGNER_JAR, "com.android.apksigner.ApkSignerTool", "sign",
        "--ks", KS_PATH, "--ks-type", "PKCS12",
        "--ks-key-alias", ALIAS,
        "--ks-pass", f"pass:{KS_PASS}", "--key-pass", f"pass:{KS_PASS}",
        "--out", OUT_APK, aligned_apk,
    ])
    run([
        JAVA, "-cp", APKSIGNER_JAR, "com.android.apksigner.ApkSignerTool", "verify",
        "--verbose", "--print-certs", OUT_APK,
    ])
    run([AAPT, "dump", "badging", OUT_APK])

    size_mb = OUT_APK.stat().st_size / 1024 / 1024
    print(f"\nSUCCESS: {OUT_APK} ({size_mb:.2f} MB)")


if __name__ == "__main__":
    main()
