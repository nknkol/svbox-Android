#!/usr/bin/env python3
"""Build, pack, sign, and audit the dual-track Native Mode Release packages for org.svbox.android.

Produces slim (0 HSP, ~21 MB) release artifacts:
  1. PC/Tablet AppGallery .app : entry-default.hap only (deviceTypes=["2in1", "tablet"], WCM Native)
  2. Phone GitCode .hap        : entry-phone.hap standalone (deviceTypes=["phone"], WCM Native)

Usage:
  python3 scripts/build-unified-release-app.py [--skip-stage] [--skip-build]
"""
import argparse
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HAP_DIR = os.path.join(REPO, "hap")
SIGNING_DIR = os.path.join(REPO, "signing-release")
OUT_DIR = os.path.join(REPO, "release-out")
CLT = "/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0"
SIGN_TOOL = os.path.join(CLT, "sdk/default/openharmony/toolchains/lib/hap-sign-tool")
PACK_TOOL = os.path.join(CLT, "sdk/default/openharmony/toolchains/lib/ohos_packing_tool")

PHONE_FORBIDDEN_PERMS = {
    "ohos.permission.kernel.ALLOW_EXECUTABLE_FORT_MEMORY",
    "ohos.permission.READ_WRITE_DOWNLOAD_DIRECTORY",
    "ohos.permission.READ_WRITE_DOCUMENTS_DIRECTORY",
    "ohos.permission.READ_WRITE_DESKTOP_DIRECTORY",
}


def make_build_env(extra: dict | None = None) -> dict:
    env = os.environ.copy()
    # Explicitly strip any local-test override for clean release builds!
    for k in (
        "SVBOX_PHONE_LOCAL_PC_TEST",
        "SVBOX_PHONE_ADD_FORT",
        "SVBOX_ZERO_WCM_TEST",
        "SVBOX_PC_FORT_DEBUG",
        "SVBOX_HSP_DELIVERY_WITH_INSTALL",
    ):
        env.pop(k, None)
    env["TMPDIR"] = "/tmp"
    env["DEVECO_SDK_HOME"] = os.path.join(CLT, "sdk")
    env["PATH"] = f"{CLT}/node/bin:{CLT}/ohpm/bin:{CLT}/hvigor/bin:" + env.get("PATH", "")
    if extra:
        env.update(extra)
    return env


def read_app_meta():
    app_json = os.path.join(HAP_DIR, "AppScope", "app.json5")
    with open(app_json, "r", encoding="utf-8") as f:
        txt = f.read()
    bundle = re.search(r'"bundleName"\s*:\s*"([^"]+)"', txt)
    ver_name = re.search(r'"versionName"\s*:\s*"([^"]+)"', txt)
    ver_code = re.search(r'"versionCode"\s*:\s*(\d+)', txt)
    return (
        bundle.group(1) if bundle else "org.svbox.android",
        ver_name.group(1) if ver_name else "0.2.0",
        int(ver_code.group(1)) if ver_code else 1000200,
    )


def find_matching_release_profile(bundle_name: str):
    for path in sorted(glob.glob(os.path.join(SIGNING_DIR, "*.p7b"))):
        with open(path, "rb") as f:
            raw = f.read()
        s = raw.find(b'{"version-code"')
        if s < 0:
            s = raw.find(b'{"version-name"')
        if s < 0:
            continue
        dec = json.JSONDecoder()
        try:
            obj, _ = dec.raw_decode(raw[s:].decode("utf-8", errors="ignore"))
        except Exception:
            continue
        if obj.get("bundle-info", {}).get("bundle-name") == bundle_name and obj.get("type") == "release":
            return path, obj
    raise FileNotFoundError(f"No release .p7b matching bundle '{bundle_name}' in {SIGNING_DIR}")


def load_signing_material(bundle_name: str):
    cfg_path = os.path.join(SIGNING_DIR, "signing-config.json")
    with open(cfg_path, "r", encoding="utf-8") as f:
        cfg = json.load(f)
    profile_file, profile_json = find_matching_release_profile(bundle_name)
    cert_file = os.path.join(SIGNING_DIR, cfg["certFile"])
    if not os.path.exists(cert_file):
        for alt in ("release.cer",):
            cand = os.path.join(SIGNING_DIR, alt)
            if os.path.exists(cand):
                cert_file = cand
                break
    return {
        "storeFile": os.path.join(SIGNING_DIR, cfg["storeFile"]),
        "certFile": cert_file,
        "profileFile": profile_file,
        "profileJson": profile_json,
        "keyAlias": cfg["keyAlias"],
        "signAlg": cfg.get("signAlg", "SHA256withECDSA"),
        "storePassword": cfg["storePassword"],
        "keyPassword": cfg["keyPassword"],
    }


def sign_package(mat: dict, in_file: str, out_file: str, is_hap_or_hsp: bool, compat_ver: int = 23):
    cmd = [
        SIGN_TOOL,
        "sign-app",
        "-mode", "localSign",
        "-keyAlias", mat["keyAlias"],
        "-keyPwd", mat["keyPassword"],
        "-appCertFile", mat["certFile"],
        "-profileFile", mat["profileFile"],
        "-profileSigned", "1",
        "-inForm", "zip",
        "-signAlg", mat["signAlg"],
        "-keystoreFile", mat["storeFile"],
        "-keystorePwd", mat["storePassword"],
        "-inFile", in_file,
        "-outFile", out_file,
    ]
    if is_hap_or_hsp:
        cmd += ["-signCode", "1", "-compatibleVersion", str(compat_ver)]
    else:
        cmd += ["-signCode", "0"]
    print(f"==> Signing {os.path.basename(in_file)} -> {os.path.basename(out_file)}")
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        sys.stderr.write(res.stdout + "\n" + res.stderr + "\n")
        raise RuntimeError(f"hap-sign-tool sign-app failed for {in_file}")


def verify_package(signed_file: str):
    with tempfile.TemporaryDirectory(dir="/tmp") as td:
        cmd = [
            SIGN_TOOL,
            "verify-app",
            "-inFile", signed_file,
            "-inForm", "zip",
            "-outCertChain", os.path.join(td, "chain.cer"),
            "-outProfile", os.path.join(td, "profile.p7b"),
        ]
        res = subprocess.run(cmd, capture_output=True, text=True)
        if res.returncode != 0:
            sys.stderr.write(res.stdout + "\n" + res.stderr + "\n")
            raise RuntimeError(f"hap-sign-tool verify-app failed for {signed_file}")
        print(f"    Verified signature OK: {os.path.basename(signed_file)}")


def read_module_json(pkg_path: str) -> dict:
    with zipfile.ZipFile(pkg_path, "r") as zf:
        return json.loads(zf.read("module.json").decode("utf-8"))


def build_module_summary(mod_json: dict) -> dict:
    app = mod_json["app"]
    mod = mod_json["module"]
    entry = {
        "deviceType": mod.get("deviceTypes", []),
        "distro": {
            "moduleType": mod.get("type", "entry"),
            "installationFree": bool(mod.get("installationFree", False)),
            "deliveryWithInstall": bool(mod.get("deliveryWithInstall", True)),
            "moduleName": mod.get("name", ""),
        },
        "apiVersion": {
            "compatible": int(app.get("minAPIVersion", 60100023)) % 1000,
            "releaseType": app.get("apiReleaseType", "Release"),
            "target": int(app.get("targetAPIVersion", 26)) % 1000,
        },
    }
    if mod.get("mainElement"):
        entry["mainAbility"] = mod["mainElement"]
    if mod.get("abilities"):
        entry["abilities"] = [
            {"name": a["name"], "label": a.get("label", "")}
            for a in mod["abilities"]
        ]
    if mod.get("extensionAbilities"):
        entry["extensionAbilities"] = [{"name": e["name"]} for e in mod["extensionAbilities"]]
    return entry


def build_pack_info(pkgs: list[tuple[str, str]]) -> dict:
    """pkgs: list of (package_stem_name, path_to_hap_or_hsp)"""
    first_mod = read_module_json(pkgs[0][1])
    app = first_mod["app"]
    modules = []
    packages = []
    for pkg_name, pkg_path in pkgs:
        mj = read_module_json(pkg_path)
        modules.append(build_module_summary(mj))
        mod = mj["module"]
        packages.append({
            "deviceType": mod.get("deviceTypes", []),
            "moduleType": mod.get("type", "entry"),
            "deliveryWithInstall": bool(mod.get("deliveryWithInstall", True)),
            "name": pkg_name,
        })
    return {
        "summary": {
            "app": {
                "bundleName": app["bundleName"],
                "bundleType": app.get("bundleType", "app"),
                "version": {
                    "code": int(app["versionCode"]),
                    "name": app["versionName"],
                },
            },
            "modules": modules,
        },
        "packages": packages,
    }


def audit_all(
    default_hap: str,
    phone_hap: str,
    pc_app: str,
    expected_bundle: str,
    expected_ver_name: str,
    expected_ver_code: int,
):
    print("\n==> Running Comprehensive Dual-Track Native Release Audit (0 HSP)...")

    # 1. entry-default.hap (PC / Tablet)
    with zipfile.ZipFile(default_hap, "r") as zf:
        names = zf.namelist()
        if any("hnp" in n.lower() for n in names):
            raise RuntimeError("entry-default.hap contains HNP entries")
        mj = json.loads(zf.read("module.json").decode("utf-8"))
        app, mod = mj["app"], mj["module"]
        assert app["bundleName"] == expected_bundle, app["bundleName"]
        assert app["versionName"] == expected_ver_name, app["versionName"]
        assert int(app["versionCode"]) == expected_ver_code, app["versionCode"]
        assert int(app["minAPIVersion"]) % 1000 == 23, f"expected minAPI=23, got {app['minAPIVersion']}"
        assert set(mod["deviceTypes"]) == {"2in1", "tablet"}, mod["deviceTypes"]
        perms = [p["name"] for p in mod.get("requestPermissions", [])]
        assert "ohos.permission.kernel.ALLOW_WRITABLE_CODE_MEMORY" in perms
        assert "ohos.permission.kernel.ALLOW_EXECUTABLE_FORT_MEMORY" not in perms
        print(f"    [PASS] entry-default.hap: deviceTypes={mod['deviceTypes']} minAPI={app['minAPIVersion']}(23) perms={len(perms)} HNP=0 size={os.path.getsize(default_hap):,}B")

    # 2. entry-phone.hap (Phone Native WCM — GitCode release)
    with zipfile.ZipFile(phone_hap, "r") as zf:
        names = zf.namelist()
        if any("hnp" in n.lower() for n in names):
            raise RuntimeError("entry-phone.hap contains HNP entries")
        mj = json.loads(zf.read("module.json").decode("utf-8"))
        app, mod = mj["app"], mj["module"]
        assert app["bundleName"] == expected_bundle
        assert app["versionName"] == expected_ver_name
        assert int(app["versionCode"]) == expected_ver_code
        assert int(app["minAPIVersion"]) % 1000 == 23, f"expected minAPI=23, got {app['minAPIVersion']}"
        assert mod["deviceTypes"] == ["phone"], mod["deviceTypes"]
        perms = [p["name"] for p in mod.get("requestPermissions", [])]
        for req_perm in (
            "ohos.permission.kernel.ALLOW_WRITABLE_CODE_MEMORY",
            "ohos.permission.READ_PASTEBOARD",
            "ohos.permission.WRITE_IMAGEVIDEO",
        ):
            if req_perm not in perms:
                raise RuntimeError(f"entry-phone.hap missing required Native permission: {req_perm}")
        leaked = sorted(set(perms) & PHONE_FORBIDDEN_PERMS)
        if leaked:
            raise RuntimeError(f"PC-only/FORT ACLs leaked into entry-phone.hap: {leaked}")
        exts = [e.get("type") for e in mod.get("extensionAbilities", [])]
        if "statusBarView" in exts:
            raise RuntimeError("statusBarView leaked into entry-phone.hap")
        so = zf.read("libs/arm64-v8a/libentry.so")
        if b"svbox-touchscreen" not in so:
            raise RuntimeError("entry-phone libentry.so missing svbox-touchscreen")
        print(f"    [PASS] entry-phone.hap  : deviceTypes={mod['deviceTypes']} minAPI={app['minAPIVersion']}(23) perms={len(perms)} WCM=YES HNP=0 size={os.path.getsize(phone_hap):,}B")

    # 3. PC/Tablet AppGallery .app (slim: entry-default.hap + pack.info ONLY, 0 HSP!)
    with zipfile.ZipFile(pc_app, "r") as zf:
        names = set(zf.namelist())
        expected_entries = {"entry-default.hap", "pack.info"}
        if names != expected_entries:
            raise RuntimeError(f"PC .app entries mismatch: expected {sorted(expected_entries)}, got {sorted(names)}")
        print(f"    [PASS] PC/Tablet .app   : entries={sorted(names)} HSP=0 size={os.path.getsize(pc_app):,}B")

    # 4. svbox purity check
    svbox_repo = os.path.join(os.path.dirname(REPO), "svbox")
    if os.path.isdir(svbox_repo):
        diff = subprocess.run(["git", "-C", svbox_repo, "diff"], capture_output=True, text=True).stdout
        hits = [
            line for line in diff.splitlines()
            if line.startswith("+") and not line.startswith("+++")
            and re.search(r"android|harmony|ohos|gms|gsf", line, re.I)
        ]
        if hits:
            raise RuntimeError(f"svbox repo purity violation: {hits[:5]}")
        print("    [PASS] svbox purity     : 0 Android/HarmonyOS references in git diff")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--skip-stage", action="store_true", help="Skip staging guest bundle assets")
    ap.add_argument("--skip-build", action="store_true", help="Reuse already-built unsigned HAPs")
    args = ap.parse_args()

    bundle_name, ver_name, ver_code = read_app_meta()
    env = make_build_env()

    if not args.skip_stage:
        print("==> Staging guest bundle assets (0 HSP)...")
        subprocess.run([sys.executable, os.path.join(REPO, "scripts", "stage_bundle_assets.py")], cwd=REPO, env=env, check=True)

    if not args.skip_build:
        for stale in (
            os.path.join(HAP_DIR, "entry", "build", "default", "outputs"),
            os.path.join(HAP_DIR, "entry", "build", "phone", "outputs"),
        ):
            if os.path.exists(stale):
                shutil.rmtree(stale)

        print("==> [1/2] Building entry@default (PC/Tablet Native Release HAP)...")
        subprocess.run(
            ["hvigorw", "assembleHap", "--mode", "module", "-p", "module=entry@default", "-p", "product=default", "-p", "buildMode=release", "--no-daemon"],
            cwd=HAP_DIR, env=env, check=True,
        )

        print("==> [2/2] Building entry@phone (Phone Native WCM Release HAP — GitCode)...")
        subprocess.run(
            ["hvigorw", "assembleHap", "--mode", "module", "-p", "module=entry@phone", "-p", "product=phone", "-p", "buildMode=release", "--no-daemon"],
            cwd=HAP_DIR, env=env, check=True,
        )

    default_hap = os.path.join(HAP_DIR, "entry", "build", "default", "outputs", "default", "entry-default-unsigned.hap")
    phone_hap = os.path.join(HAP_DIR, "entry", "build", "phone", "outputs", "phone", "entry-phone-unsigned.hap")

    for p in (default_hap, phone_hap):
        if not os.path.isfile(p):
            raise FileNotFoundError(f"Missing built package: {p}")

    ver_out_dir = os.path.join(OUT_DIR, f"v{ver_name}")
    os.makedirs(ver_out_dir, exist_ok=True)
    unsigned_app = os.path.join(ver_out_dir, f"svbox-Android-pc-tablet-{ver_name}-{ver_code}-release-unsigned.app")

    with tempfile.TemporaryDirectory(dir="/tmp", prefix="svbox_pack_") as td:
        staged_default = os.path.join(td, "entry-default.hap")
        shutil.copy2(default_hap, staged_default)

        pack_info = build_pack_info([
            ("entry-default", default_hap),
        ])
        pack_info_path = os.path.join(td, "pack.info")
        with open(pack_info_path, "w", encoding="utf-8") as f:
            json.dump(pack_info, f, indent="\t")

        print(f"==> Packing slim PC/Tablet .app (0 HSP) via ohos_packing_tool -> {os.path.basename(unsigned_app)}")
        cmd = [
            PACK_TOOL,
            "pack",
            "--mode", "app",
            "--hap-path", staged_default,
            "--pack-info-path", pack_info_path,
            "--out-path", unsigned_app,
            "--force", "true",
        ]
        res = subprocess.run(cmd, capture_output=True, text=True)
        if res.returncode != 0:
            sys.stderr.write(res.stdout + "\n" + res.stderr + "\n")
            raise RuntimeError("ohos_packing_tool --mode app failed")

    audit_all(default_hap, phone_hap, unsigned_app, bundle_name, ver_name, ver_code)

    mat = load_signing_material(bundle_name)
    unsigned_default_hap_out = os.path.join(ver_out_dir, f"svbox-Android-pc-tablet-{ver_name}-{ver_code}-unsigned.hap")
    signed_default_hap = os.path.join(ver_out_dir, f"svbox-Android-pc-tablet-{ver_name}-{ver_code}-release-signed.hap")
    signed_app = os.path.join(ver_out_dir, f"svbox-Android-pc-tablet-{ver_name}-{ver_code}-release-signed.app")
    unsigned_phone_hap_out = os.path.join(ver_out_dir, f"svbox-Android-phone-native-{ver_name}-{ver_code}-unsigned.hap")
    debug_signed_phone_hap = os.path.join(ver_out_dir, f"svbox-Android-phone-native-{ver_name}-{ver_code}-debug-signed.hap")

    shutil.copy2(default_hap, unsigned_default_hap_out)
    shutil.copy2(phone_hap, unsigned_phone_hap_out)

    sign_package(mat, default_hap, signed_default_hap, is_hap_or_hsp=True, compat_ver=23)
    verify_package(signed_default_hap)

    sign_package(mat, unsigned_app, signed_app, is_hap_or_hsp=False, compat_ver=23)
    verify_package(signed_app)
    if os.path.isfile(unsigned_app):
        os.remove(unsigned_app)

    # Phone package uses debug signing via `hapin --keep-signed` (NEVER formal release cert!)
    hapin_bin = shutil.which("hapin") or "/storage/Users/currentUser/.harmonybrew/bin/hapin"
    print(f"==> Debug-signing phone HAP via hapin -> {os.path.basename(debug_signed_phone_hap)}")
    res_hapin = subprocess.run(
        [
            hapin_bin,
            "install",
            unsigned_phone_hap_out,
            "--keep-signed",
            debug_signed_phone_hap,
            "--acl",
            "ohos.permission.kernel.ALLOW_WRITABLE_CODE_MEMORY",
        ],
        capture_output=True,
        text=True,
    )
    if res_hapin.returncode != 0 or not os.path.isfile(debug_signed_phone_hap):
        sys.stderr.write(res_hapin.stdout + "\n" + res_hapin.stderr + "\n")
        raise RuntimeError("hapin debug signing failed for phone HAP")
    verify_package(debug_signed_phone_hap)

    print(f"\n=== DUAL-TRACK NATIVE RELEASE {ver_name} READY (0 HSP) ===")
    for label, path in [
        ("AppGallery PC/Tablet .app   ", signed_app),
        ("PC/Tablet Release .hap      ", signed_default_hap),
        ("GitCode PC/Tablet Unsigned  ", unsigned_default_hap_out),
        ("GitCode Phone Unsigned .hap ", unsigned_phone_hap_out),
        ("Phone Debug-Signed .hap     ", debug_signed_phone_hap),
    ]:
        print(f"  {label}: {path} ({os.path.getsize(path):,} bytes)")


if __name__ == "__main__":
    main()
