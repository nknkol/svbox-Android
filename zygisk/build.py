#!/usr/bin/env python3
"""Build SVBox no-ptrace Zygisk (libsvbox_zygisk.so + svbox-zygiskd) for Android 14 ARM64."""
import os
import shutil
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
SYSROOT = os.path.join(REPO, "gpu", "ndk_sysroot", "sysroot")
CLANG_RES = os.path.join(REPO, "gpu", "ndk_sysroot", "clang_res")


def run(cmd):
    print("+", " ".join(cmd))
    subprocess.run(cmd, check=True)


def main():
    ohos_llvm = "/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0/sdk/default/openharmony/native/llvm/bin/clang++"
    clangxx = ohos_llvm if os.path.exists(ohos_llvm) else (shutil.which("clang++") or "clang++")
    strip = "/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0/sdk/default/openharmony/native/llvm/bin/llvm-strip"
    if not os.path.exists(strip):
        strip = shutil.which("llvm-strip") or ""

    res_dir = os.path.join(CLANG_RES, "14.0.7")
    lib_dir = os.path.join(SYSROOT, "usr", "lib", "aarch64-linux-android", "30")
    base_lib_dir = os.path.join(SYSROOT, "usr", "lib", "aarch64-linux-android")

    common = [
        clangxx,
        "--target=aarch64-linux-android30",
        f"--sysroot={SYSROOT}",
        f"-resource-dir={res_dir}",
        "-stdlib=libc++",
        "-std=c++17",
        "-O2",
        "-Wall", "-Wextra",
        "-fno-exceptions",
        "-fno-rtti",
        "-fno-stack-protector",
        "-fuse-ld=lld",
        f"-L{lib_dir}",
        f"-L{base_lib_dir}",
        "-Wl,--build-id=sha1",
        "-static-libstdc++",
    ]

    out_so = os.path.join(HERE, "libsvbox_zygisk.so")
    run(common + [
        "-shared", "-fPIC",
        "-fvisibility=hidden",
        "-Wl,--gc-sections",
        os.path.join(HERE, "elf_plt.cpp"),
        os.path.join(HERE, "svbox_zygisk.cpp"),
        "-o", out_so,
        "-llog", "-ldl",
    ])

    out_daemon = os.path.join(HERE, "svbox-zygiskd")
    run(common + [
        "-fPIE", "-pie",
        os.path.join(HERE, "svbox_zygiskd.cpp"),
        "-o", out_daemon,
        "-llog", "-ldl",
    ])

    if strip:
        run([strip, "--strip-unneeded", out_so])
        run([strip, out_daemon])

    print(f"Built {out_so} ({os.path.getsize(out_so):,} bytes)")
    print(f"Built {out_daemon} ({os.path.getsize(out_daemon):,} bytes)")


if __name__ == "__main__":
    main()
