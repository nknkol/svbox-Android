#!/usr/bin/env python3
"""Stage universal (PC + Tablet + Phone, zero-HNP) runtime binaries & guest assets into the HAP.

All host-side static ELFs (svbox, svbox-net, svbox-binderd, svbox-propd) and
container-internal assets (qemu-arm, guest GPU libs, audio/camera/sensors HALs,
netd, wm_agent, HostIME) are packed into:
  hap/entry/src/main/resources/rawfile/svbox_guest.tar.gz + svbox_guest.ver

Host-side static ELFs are launched via UserspaceExecStaticElf (fork + anonymous
RX PT_LOAD trampoline) without execve(2), eliminating HNP and file-backed code
signing requirements across HarmonyOS PC (2in1), Tablet (tablet), and Phone (phone).
"""
import hashlib
import io
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile


def add_file_to_tar(tf: tarfile.TarFile, src: str, arcname: str, mode: int) -> None:
    with open(src, "rb") as f:
        data = f.read()
    ti = tarfile.TarInfo(name=arcname)
    ti.size = len(data)
    ti.mode = mode
    ti.uid = 0
    ti.gid = 0
    ti.mtime = 0
    tf.addfile(ti, io.BytesIO(data))


def verify_static_et_exec(path: str, readelf: str) -> None:
    if not readelf:
        return
    out = subprocess.check_output([readelf, "-h", "-l", path], text=True)
    if "Type:" not in out or "EXEC (Executable file)" not in out:
        raise RuntimeError(f"{path} is not ET_EXEC:\n{out[:400]}")
    if "INTERP" in out or "DYNAMIC" in out:
        raise RuntimeError(f"{path} is NOT static (contains PT_INTERP/PT_DYNAMIC):\n{out[:400]}")


def main() -> None:
    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    svbox_repo = os.path.abspath(os.path.join(repo, "..", "svbox"))
    svbox_bin = sys.argv[1] if len(sys.argv) > 1 else os.path.join(svbox_repo, "build", "svbox")

    libs_dir = os.path.join(repo, "hap", "entry", "libs", "arm64-v8a")
    rawfile_dir = os.path.join(repo, "hap", "entry", "src", "main", "resources", "rawfile")
    os.makedirs(rawfile_dir, exist_ok=True)

    # Remove any legacy staged fake-so executables from libs/arm64-v8a/
    for old_name in ("libsvbox.so", "libsvbox_net.so", "libsvbox_binderd.so", "libsvbox_propd.so"):
        old_path = os.path.join(libs_dir, old_name)
        if os.path.exists(old_path):
            os.remove(old_path)
            print(f"Removed legacy {old_name}")

    clang = shutil.which("clang") or "/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0/sdk/default/openharmony/native/llvm/bin/clang"
    llvm_strip = "/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0/sdk/default/openharmony/native/llvm/bin/llvm-strip"
    if not os.path.exists(llvm_strip):
        llvm_strip = shutil.which("llvm-strip") or ""
    llvm_readelf = "/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0/sdk/default/openharmony/native/llvm/bin/llvm-readelf"
    if not os.path.exists(llvm_readelf):
        llvm_readelf = shutil.which("llvm-readelf") or shutil.which("readelf") or ""

    # Rebuild built-in no-ptrace Zygisk (libsvbox_zygisk.so + svbox-zygiskd)
    zygisk_build = os.path.join(repo, "zygisk", "build.py")
    if os.path.exists(zygisk_build):
        subprocess.run([sys.executable, zygisk_build], check=True)

    qemu_arm_bin = os.path.join(repo, "third_party_build", "qemu-arm-static")
    guest_bins = [
        (os.path.join(repo, "audio_hal", "audio.primary.svbox.so"), "bin/audio.primary.svbox.so", 0o644),
        (os.path.join(repo, "audio_hal", "audio.primary.svbox.32.so"), "bin/audio.primary.svbox.32.so", 0o644),
        (os.path.join(repo, "audio_hal", "svbox-audio-service"), "bin/svbox-audio-service", 0o755),
        (os.path.join(repo, "camera_stub", "svbox-cameraserver"), "bin/svbox-cameraserver", 0o755),
        (os.path.join(repo, "sensors_hal", "svbox-sensors-service"), "bin/svbox-sensors-service", 0o755),
        (os.path.join(repo, "graphics_hal", "mapper.ranchu.so"), "bin/mapper.ranchu.so", 0o644),
        (os.path.join(repo, "graphics_hal", "mapper.ranchu.32.so"), "bin/mapper.ranchu.32.so", 0o644),
        (os.path.join(repo, "graphics_hal", "vendor_libcutils.so"), "bin/vendor_libcutils.so", 0o644),
        (os.path.join(repo, "graphics_hal", "vendor_libcutils.32.so"), "bin/vendor_libcutils.32.so", 0o644),
        (os.path.join(repo, "graphics_hal", "vendor_libutils.so"), "bin/vendor_libutils.so", 0o644),
        (os.path.join(repo, "graphics_hal", "vendor_libutils.32.so"), "bin/vendor_libutils.32.so", 0o644),
        (os.path.join(repo, "graphics_hal", "svbox-allocator-service"), "bin/svbox-allocator-service", 0o755),
        (os.path.join(repo, "graphics_hal", "svbox-composer-service"), "bin/svbox-composer-service", 0o755),
        (os.path.join(repo, "graphics_hal", "svbox-keymint-service"), "bin/svbox-keymint-service", 0o755),
        (os.path.join(repo, "wm_agent", "libsvbox_wm_jni.so"), "bin/libsvbox_wm_jni.so", 0o755),
        (os.path.join(repo, "wm_agent", "svbox-wm-agent.jar"), "bin/svbox-wm-agent.jar", 0o644),
        (os.path.join(repo, "wifi_service", "svbox-wifi-service.jar"), "bin/svbox-wifi-service.jar", 0o644),
        (os.path.join(repo, "zygisk", "libsvbox_zygisk.so"), "bin/libsvbox_zygisk.so", 0o644),
        (os.path.join(repo, "zygisk", "svbox-zygiskd"), "bin/svbox-zygiskd", 0o755),
        (os.path.join(repo, "ime_bridge", "SvboxHostIme.apk"), "bin/SvboxHostIme.apk", 0o644),
        (os.path.join(repo, "browser", "SvboxBrowser.apk"), "bin/SvboxBrowser.apk", 0o644),
    ]
    if os.path.exists(qemu_arm_bin):
        guest_bins.append((qemu_arm_bin, "bin/qemu-arm", 0o755))

    guest_gpu_dir = os.path.join(repo, "gpu", "build_guest", "out", "lib64")
    guest_gpu32_dir = os.path.join(repo, "gpu", "build_guest32", "out", "lib")
    guest_gpu_files = [
        "libandroidemu.so",
        "libOpenglCodecCommon.so",
        "lib_renderControl_enc.so",
        "libGLESv1_enc.so",
        "libGLESv2_enc.so",
        "libvulkan_enc.so",
        "libOpenglSystemCommon.so",
        "libGoldfishProfiler.so",
        "egl/libEGL_emulation.so",
        "egl/libGLESv1_CM_emulation.so",
        "egl/libGLESv2_emulation.so",
        "hw/gralloc.ranchu.so",
        "hw/hwcomposer.ranchu.so",
        "hw/vulkan.ranchu.so",
    ]
    has_gpu64 = all(os.path.exists(os.path.join(guest_gpu_dir, rel)) for rel in guest_gpu_files)
    has_gpu32 = all(os.path.exists(os.path.join(guest_gpu32_dir, rel)) for rel in guest_gpu_files)

    tar_path = os.path.join(rawfile_dir, "svbox_guest.tar.gz")
    ver_path = os.path.join(rawfile_dir, "svbox_guest.ver")

    with tempfile.TemporaryDirectory() as td:
        if not os.path.exists(svbox_bin):
            raise FileNotFoundError(f"Missing svbox binary: {svbox_bin}")

        # Compile static ET_EXEC host helper daemons so UserspaceExecStaticElf can launch them
        svbox_inc = os.path.join(svbox_repo, "src", "payload", "include")
        cc_env = dict(os.environ, TMPDIR=td)
        binderd_static = os.path.join(td, "svbox-binderd")
        subprocess.run([
            clang, "-O2", "-static", "-I", svbox_inc,
            os.path.join(repo, "binderd", "svbox_binderd.c"),
            "-o", binderd_static, "-lpthread"
        ], env=cc_env, check=True)

        net_static = os.path.join(td, "svbox-net")
        subprocess.run([
            clang, "-O2", "-static", "-I", svbox_inc,
            os.path.join(svbox_repo, "tools", "net", "svbox_net.c"),
            os.path.join(svbox_repo, "tools", "net", "tcp_stack.c"),
            "-o", net_static
        ], env=cc_env, check=True)

        pty_static = os.path.join(td, "svbox-pty")
        subprocess.run([
            clang, "-O2", "-static", "-I", svbox_inc,
            os.path.join(svbox_repo, "tools", "pty", "svbox_pty.c"),
            "-o", pty_static
        ], env=cc_env, check=True)

        netd_static = os.path.join(td, "svbox-netd")
        subprocess.run([
            clang, "-O2", "-static", "-I", svbox_inc,
            os.path.join(repo, "netd", "svbox_netd.c"),
            "-o", netd_static, "-lpthread"
        ], env=cc_env, check=True)

        propd_static = os.path.join(td, "svbox-propd")
        subprocess.run([
            clang, "-O2", "-static",
            os.path.join(repo, "propd", "svbox_propd.c"),
            "-o", propd_static
        ], env=cc_env, check=True)

        ksu_static = os.path.join(td, "svbox-ksu")
        subprocess.run([
            clang, "-O2", "-static",
            os.path.join(repo, "ksu", "svbox_ksu.c"),
            "-o", ksu_static
        ], env=cc_env, check=True)

        if llvm_strip:
            subprocess.run([llvm_strip, binderd_static, net_static, pty_static, netd_static, propd_static, ksu_static], check=True)

        static_host_bins = [
            (svbox_bin, "bin/svbox"),
            (net_static, "bin/svbox-net"),
            (pty_static, "bin/svbox-pty"),
            (netd_static, "bin/svbox-netd"),
            (binderd_static, "bin/svbox-binderd"),
            (propd_static, "bin/svbox-propd"),
            (ksu_static, "bin/svbox-ksu"),
        ]
        for path, arc in static_host_bins:
            verify_static_et_exec(path, llvm_readelf)
            print(f"Verified static ET_EXEC: {arc} ({os.path.getsize(path):,} bytes)")

        with tarfile.open(tar_path, "w:gz", compresslevel=6) as tf:
            for src, arc in static_host_bins:
                add_file_to_tar(tf, src, arc, 0o644)

            for src, arc, mode in guest_bins:
                if not os.path.exists(src):
                    raise FileNotFoundError(f"Missing guest asset: {src}")
                add_file_to_tar(tf, src, arc, mode)

            if has_gpu64:
                for rel in guest_gpu_files:
                    src = os.path.join(guest_gpu_dir, rel)
                    payload = src
                    if llvm_strip:
                        stripped = os.path.join(td, "64_" + os.path.basename(rel))
                        shutil.copy2(src, stripped)
                        subprocess.run([llvm_strip, "--strip-unneeded", stripped], check=True)
                        payload = stripped
                    add_file_to_tar(tf, payload, f"gpu_guest/lib64/{rel}", 0o644)
                print(f"Packed {len(guest_gpu_files)} ARM64 guest GPU libs into rawfile")
                libcpp64 = os.path.join(repo, "rootfs14_3264", "vendor", "lib64", "libc++_shared.so")
                if not os.path.exists(libcpp64):
                    libcpp64 = os.path.join(repo, "gpu", "ndk_sysroot", "sysroot", "usr", "lib", "aarch64-linux-android", "libc++_shared.so")
                if os.path.exists(libcpp64):
                    payload = libcpp64
                    if llvm_strip:
                        stripped = os.path.join(td, "64_libc++_shared.so")
                        shutil.copy2(libcpp64, stripped)
                        subprocess.run([llvm_strip, "--strip-unneeded", stripped], check=True)
                        payload = stripped
                    add_file_to_tar(tf, payload, "gpu_guest/lib64/libc++_shared.so", 0o644)
                    print("Packed ARM64 libc++_shared.so for GSI vendor layer")

            if has_gpu32:
                for rel in guest_gpu_files:
                    src = os.path.join(guest_gpu32_dir, rel)
                    payload = src
                    if llvm_strip:
                        stripped = os.path.join(td, "32_" + os.path.basename(rel))
                        shutil.copy2(src, stripped)
                        subprocess.run([llvm_strip, "--strip-unneeded", stripped], check=True)
                        payload = stripped
                    add_file_to_tar(tf, payload, f"gpu_guest/lib/{rel}", 0o644)
                print(f"Packed {len(guest_gpu_files)} ARM32 guest GPU libs into rawfile")
                libcpp32 = os.path.join(repo, "rootfs14_3264", "vendor", "lib", "libc++_shared.so")
                if os.path.exists(libcpp32):
                    payload = libcpp32
                    if llvm_strip:
                        stripped = os.path.join(td, "32_libc++_shared.so")
                        shutil.copy2(libcpp32, stripped)
                        subprocess.run([llvm_strip, "--strip-unneeded", stripped], check=True)
                        payload = stripped
                    add_file_to_tar(tf, payload, "gpu_guest/lib/libc++_shared.so", 0o644)
                    print("Packed ARM32 libc++_shared.so for GSI vendor layer")

    with open(tar_path, "rb") as f:
        digest = hashlib.sha256(f.read()).hexdigest()[:16]
    with open(ver_path, "w", encoding="utf-8") as f:
        f.write(digest + "\n")
    print(f"Built {tar_path} ({os.path.getsize(tar_path):,} bytes, ver={digest})")


if __name__ == "__main__":
    main()
