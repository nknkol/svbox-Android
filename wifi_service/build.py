#!/usr/bin/env python3
"""Build wifi_service/svbox-wifi-service.jar (Android 14 DEX replacement for service-wifi.jar)."""
import os
import shutil
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
R8_JAR = os.path.join(REPO, "wm_agent", ".tools", "r8.jar")
BUILD_DIR = os.path.join(HERE, "build")


def run(cmd, **kw):
    print("+", " ".join(cmd))
    subprocess.run(cmd, check=True, **kw)


def collect_java(root_dir):
    out = []
    for root, _, files in os.walk(root_dir):
        for f in sorted(files):
            if f.endswith(".java"):
                out.append(os.path.join(root, f))
    return out


def build_dex():
    if not os.path.exists(R8_JAR):
        raise FileNotFoundError(f"Missing {R8_JAR}")
    classes_dir = os.path.join(BUILD_DIR, "classes")
    stubs_dir = os.path.join(BUILD_DIR, "stubs_classes")
    if os.path.exists(BUILD_DIR):
        shutil.rmtree(BUILD_DIR)
    os.makedirs(classes_dir)
    os.makedirs(stubs_dir)

    javac = shutil.which("javac") or "/storage/Users/currentUser/.harmonybrew/bin/javac"
    java = shutil.which("java") or "/storage/Users/currentUser/.harmonybrew/bin/java"

    stub_files = collect_java(os.path.join(HERE, "stubs"))
    if stub_files:
        run([javac, "--release", "11", "-d", stubs_dir] + stub_files)

    src_files = collect_java(os.path.join(HERE, "src"))
    if not src_files:
        raise RuntimeError("No Java sources in wifi_service/src")
    run([javac, "--release", "11", "-cp", stubs_dir, "-d", classes_dir] + src_files)

    class_files = []
    for root, _, files in os.walk(classes_dir):
        for f in sorted(files):
            if f.endswith(".class"):
                class_files.append(os.path.join(root, f))

    out_jar = os.path.join(HERE, "svbox-wifi-service.jar")
    if os.path.exists(out_jar):
        os.remove(out_jar)
    run([
        java, "-cp", R8_JAR, "com.android.tools.r8.D8",
        "--min-api", "30",
        "--output", out_jar,
    ] + class_files)
    print(f"Built {out_jar} ({os.path.getsize(out_jar)} bytes)")


if __name__ == "__main__":
    build_dex()
