#!/usr/bin/env python3
"""
Fetch `tango_translator` (and optionally `tango_pretranslator`) directly from
official OnePlus/OPPO CN OTA servers using HTTP byte-range requests.

Instead of downloading an 8 GB full OTA or extracting a 2 GB system_ext.img,
this script treats the remote payload.bin `system_ext` partition as a lazy
block device over HTTP Range requests and reads ONLY the EROFS/ext4 metadata
and file extents for `bin/tango_translator` (~5-15 MB total, ~5 seconds).

Zero third-party Python dependencies (uses stdlib + system `openssl`, and
optional `zstd` CLI if a payload uses ZSTD operations).
"""

import argparse
import base64
import bisect
import bz2
import hashlib
import json
import lzma
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request

# ---------------------------------------------------------------------------
# 1. Official OnePlus / OPPO CN OTA Query (matching OTA-Pulse v2 protocol)
# ---------------------------------------------------------------------------

CN_SERVER_URL = "https://component-otapc-cn.allawntech.com/update/v3"
CN_PUBKEY_B64 = (
    "MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEApXYGXQpNL7gmMzzvajHa"
    "oZIHQQvBc2cOEhJc7/tsaO4sT0unoQnwQKfNQCuv7qC1Nu32eCLuewe9LSYhDXr9"
    "KSBWjOcCFXVXteLO9WCaAh5hwnUoP/5/Wz0jJwBA+yqs3AaGLA9wJ0+B2lB1vLE4"
    "FZNE7exUfwUc03fJxHG9nCLKjIZlrnAAHjRCd8mpnADwfkCEIPIGhnwq7pdkbamZ"
    "coZfZud1+fPsELviB9u447C6bKnTU4AaMcR9Y2/uI6TJUTcgyCp+ilgU0JxemrSI"
    "PFk3jbCbzamQ6Shkw/jDRzYoXpBRg/2QDkbq+j3ljInu0RHDfOeXf3VBfHSnQ66H"
    "CwIDAQAB"
)
CN_NEGOTIATION_VER = "1615879139745"

PRESETS = {
    "op16": {"name": "OnePlus 16 CN (Android 17)", "model": "PYB110", "letter": "A", "rui": 7, "req_mode": "manual"},
    "op15": {"name": "OnePlus 15 CN (Android 16)", "model": "PLK110", "letter": "A", "rui": 6, "req_mode": "manual"},
    "op15-a17": {"name": "OnePlus 15 CN (Android 17 beta)", "model": "PLK110", "letter": "C", "rui": 7, "req_mode": "taste"},
    "op13": {"name": "OnePlus 13 CN (Android 16)", "model": "PJZ110", "letter": "C", "rui": 6, "req_mode": "manual"},
    "op13-a15": {"name": "OnePlus 13 CN (Android 15)", "model": "PJZ110", "letter": "A", "rui": 5, "req_mode": "manual"},
    "op12": {"name": "OnePlus 12 CN (Android 16)", "model": "PJD110", "letter": "F", "rui": 6, "req_mode": "manual"},
    "op12-a14": {"name": "OnePlus 12 CN (Android 14)", "model": "PJD110", "letter": "A", "rui": 4, "req_mode": "manual"},
    "op13t": {"name": "OnePlus 13T CN", "model": "PKX110", "letter": "A", "rui": 6, "req_mode": "manual"},
}


def _aes256_ctr(data: bytes, key: bytes, iv: bytes, decrypt: bool = False) -> bytes:
    cmd = [
        "openssl", "enc", "-aes-256-ctr",
        "-d" if decrypt else "-e",
        "-K", key.hex(),
        "-iv", iv.hex(),
        "-nopad",
    ]
    res = subprocess.run(cmd, input=data, capture_output=True, check=True)
    return res.stdout


def _rsa_oaep_sha1_encrypt(data: bytes, pubkey_der_b64: str) -> bytes:
    pem_lines = [pubkey_der_b64[i:i + 64] for i in range(0, len(pubkey_der_b64), 64)]
    pem = "-----BEGIN PUBLIC KEY-----\n" + "\n".join(pem_lines) + "\n-----END PUBLIC KEY-----\n"
    with tempfile.NamedTemporaryFile("w", suffix=".pem", delete=False) as tf:
        tf.write(pem)
        pem_path = tf.name
    try:
        cmd = [
            "openssl", "pkeyutl", "-encrypt",
            "-pubin", "-inkey", pem_path,
            "-pkeyopt", "rsa_padding_mode:oaep",
            "-pkeyopt", "rsa_oaep_md:sha1",
            "-pkeyopt", "rsa_mgf1_md:sha1",
        ]
        res = subprocess.run(cmd, input=data, capture_output=True, check=True)
        return res.stdout
    finally:
        try:
            os.unlink(pem_path)
        except OSError:
            pass


def query_oplus_cn_ota(model: str, letter: str = "A", rui_version: int = 6, req_mode: str = "manual") -> dict:
    ota_ver = f"{model}_11.{letter}.01_0001_197001010000"
    ota_prefix = f"{model}_11.{letter}.01"
    if rui_version >= 11:
        android_ver, cos_ver = rui_version, rui_version
    elif rui_version >= 6:
        android_ver, cos_ver = 10 + rui_version, 10 + rui_version
    else:
        android_ver, cos_ver = 10 + rui_version - 1, 11 + rui_version - 2

    android_str = f"Android {android_ver}" if android_ver >= 17 else f"Android{android_ver}.0"
    cos_str = f"ColorOS {cos_ver}.0" if cos_ver >= 17 else f"ColorOS{cos_ver}"
    now_ms = int(time.time() * 1000)
    dev_id = hashlib.sha256(b"0").hexdigest()

    body = {
        "language": "zh-CN",
        "romVersion": ota_prefix,
        "otaVersion": ota_ver,
        "androidVersion": android_str,
        "colorOSVersion": cos_str,
        "model": model,
        "productName": model,
        "operator": "unknown",
        "uRegion": "CN",
        "trackRegion": "CN",
        "imei": "000000000000000",
        "imei1": "000000000000000",
        "mode": "0",
        "registrationId": "unknown",
        "deviceId": dev_id,
        "version": "3",
        "type": "1",
        "otaPrefix": ota_prefix,
        "isRealme": "0",
        "time": str(now_ms),
        "canCheckSelf": "0",
        "gray": "0",
        "reqMode": req_mode,
    }

    aes_key = os.urandom(32)
    iv = os.urandom(16)
    aes_key_b64 = base64.b64encode(aes_key).decode()
    iv_b64 = base64.b64encode(iv).decode()

    plaintext = json.dumps(body, separators=(",", ":")).encode("utf-8")
    cipher_b64 = base64.b64encode(_aes256_ctr(plaintext, aes_key, iv, decrypt=False)).decode()
    params_str = json.dumps({"cipher": cipher_b64, "iv": iv_b64}, separators=(",", ":"))
    req_body = json.dumps({"params": params_str}, separators=(",", ":")).encode("utf-8")

    protected_key = base64.b64encode(
        _rsa_oaep_sha1_encrypt(aes_key_b64.encode("utf-8"), CN_PUBKEY_B64)
    ).decode()
    protected_hdr = json.dumps({
        "SCENE_1": {
            "protectedKey": protected_key,
            "version": str(now_ms + 86400 * 1000),
            "negotiationVersion": CN_NEGOTIATION_VER,
        }
    }, separators=(",", ":"))

    headers = {
        "language": "zh-CN",
        "romVersion": ota_prefix,
        "otaVersion": ota_ver,
        "androidVersion": android_str,
        "colorOSVersion": cos_str,
        "model": model,
        "infVersion": "1",
        "operator": "unknown",
        "nvCarrier": "10010111",
        "uRegion": "CN",
        "trackRegion": "CN",
        "imei": "000000000000000",
        "imei1": "000000000000000",
        "deviceId": dev_id,
        "mode": req_mode,
        "channel": "pc",
        "version": "2",
        "Accept": "application/json",
        "Content-Type": "application/json",
        "User-Agent": "NULL",
        "protectedKey": protected_hdr,
    }

    req = urllib.request.Request(CN_SERVER_URL, data=req_body, headers=headers, method="POST")
    with urllib.request.urlopen(req, timeout=20) as resp:
        raw = resp.read().decode("utf-8")
    outer = json.loads(raw)
    if outer.get("responseCode", 200) != 200:
        raise RuntimeError(f"OTA server error {outer.get('responseCode')}: {outer.get('errMsg')}")
    enc_body = json.loads(outer["body"])
    dec = _aes256_ctr(
        base64.b64decode(enc_body["cipher"]),
        aes_key,
        base64.b64decode(enc_body["iv"]),
        decrypt=True,
    )
    return json.loads(dec.decode("utf-8"))


# ---------------------------------------------------------------------------
# 2. HTTP Byte-Range Reader & Remote ZIP64 Parser
# ---------------------------------------------------------------------------

class HttpRangeFile:
    def __init__(self, url: str):
        self.url = self._resolve_redirects(url)
        self.size = self._probe_size()
        self.bytes_fetched = 0
        self.requests = 0

    def _resolve_redirects(self, url: str) -> str:
        cur = url
        for _ in range(10):
            hdrs = {
                "Accept": "*/*",
                "Accept-Encoding": "identity",
                "Cache-Control": "no-cache",
            }
            if "downloadCheck" in cur:
                hdrs["userId"] = "oplus-ota|16002018"
                hdrs["User-Agent"] = "okhttp/3.12.12"
            else:
                hdrs["User-Agent"] = "Dalvik/2.1.0"
                hdrs["Range"] = "bytes=0-0"

            class _NoRedirect(urllib.request.HTTPRedirectHandler):
                def redirect_request(self, req, fp, code, msg, headers, newurl):
                    return None

            opener = urllib.request.build_opener(_NoRedirect)
            req = urllib.request.Request(cur, headers=hdrs, method="HEAD" if "downloadCheck" in cur else "GET")
            try:
                with opener.open(req, timeout=20) as resp:
                    loc = resp.headers.get("Location")
                    if loc:
                        cur = urllib.parse.urljoin(cur, loc)
                        continue
                    return cur
            except urllib.error.HTTPError as e:
                if e.code in (301, 302, 303, 307, 308):
                    loc = e.headers.get("Location")
                    if loc:
                        cur = urllib.parse.urljoin(cur, loc)
                        continue
                raise
        return cur

    def _probe_size(self) -> int:
        req = urllib.request.Request(self.url, headers={"Range": "bytes=0-0", "User-Agent": "Dalvik/2.1.0"})
        with urllib.request.urlopen(req, timeout=20) as resp:
            cr = resp.headers.get("Content-Range", "")
            if "/" in cr:
                return int(cr.split("/")[-1])
            cl = resp.headers.get("Content-Length")
            if cl:
                return int(cl)
            raise RuntimeError("Server does not return Content-Range or Content-Length")

    def read(self, offset: int, length: int) -> bytes:
        if length <= 0:
            return b""
        end = min(offset + length - 1, self.size - 1)
        req = urllib.request.Request(
            self.url,
            headers={"Range": f"bytes={offset}-{end}", "User-Agent": "Dalvik/2.1.0"},
        )
        with urllib.request.urlopen(req, timeout=30) as resp:
            data = resp.read()
        self.bytes_fetched += len(data)
        self.requests += 1
        return data


def find_zip_entry_data_offset(rf: HttpRangeFile, target_name: str = "payload.bin") -> tuple[int, int]:
    tail_len = min(65536 + 22, rf.size)
    tail_off = rf.size - tail_len
    tail = rf.read(tail_off, tail_len)

    eocd_pos = tail.rfind(b"PK\x05\x06")
    if eocd_pos < 0:
        raise RuntimeError("ZIP EOCD not found")
    cd_size, cd_offset = struct.unpack_from("<II", tail, eocd_pos + 12)

    # Check ZIP64 EOCD locator right before EOCD
    if cd_offset == 0xFFFFFFFF or cd_size == 0xFFFFFFFF:
        loc_pos = tail.rfind(b"PK\x06\x07", 0, eocd_pos)
        if loc_pos < 0:
            raise RuntimeError("ZIP64 EOCD locator not found")
        z64_eocd_off = struct.unpack_from("<Q", tail, loc_pos + 8)[0]
        z64 = rf.read(z64_eocd_off, 56)
        if z64[:4] != b"PK\x06\x06":
            raise RuntimeError("Invalid ZIP64 EOCD")
        cd_size, cd_offset = struct.unpack_from("<QQ", z64, 40)

    cd = rf.read(cd_offset, cd_size)
    pos = 0
    while pos + 46 <= len(cd):
        if cd[pos:pos + 4] != b"PK\x01\x02":
            break
        method = struct.unpack_from("<H", cd, pos + 10)[0]
        comp_sz, uncomp_sz, name_len, extra_len, cmt_len = struct.unpack_from("<IIHHH", cd, pos + 20)
        lh_off = struct.unpack_from("<I", cd, pos + 42)[0]
        name = cd[pos + 46:pos + 46 + name_len].decode("utf-8", errors="replace")
        extra = cd[pos + 46 + name_len:pos + 46 + name_len + extra_len]

        if lh_off == 0xFFFFFFFF or comp_sz == 0xFFFFFFFF or uncomp_sz == 0xFFFFFFFF:
            ep = 0
            while ep + 4 <= len(extra):
                hid, hsz = struct.unpack_from("<HH", extra, ep)
                if hid == 0x0001:
                    zp = ep + 4
                    if uncomp_sz == 0xFFFFFFFF and zp + 8 <= ep + 4 + hsz:
                        uncomp_sz = struct.unpack_from("<Q", extra, zp)[0]
                        zp += 8
                    if comp_sz == 0xFFFFFFFF and zp + 8 <= ep + 4 + hsz:
                        comp_sz = struct.unpack_from("<Q", extra, zp)[0]
                        zp += 8
                    if lh_off == 0xFFFFFFFF and zp + 8 <= ep + 4 + hsz:
                        lh_off = struct.unpack_from("<Q", extra, zp)[0]
                        zp += 8
                    break
                ep += 4 + hsz

        if name == target_name:
            if method != 0:
                raise RuntimeError(f"{target_name} is compressed (method={method}), expected STORED")
            lh = rf.read(lh_off, 30)
            if lh[:4] != b"PK\x03\x04":
                raise RuntimeError("Invalid local file header")
            ln_len, le_len = struct.unpack_from("<HH", lh, 26)
            return lh_off + 30 + ln_len + le_len, uncomp_sz

        pos += 46 + name_len + extra_len + cmt_len

    raise RuntimeError(f"Entry {target_name!r} not found in remote ZIP")


# ---------------------------------------------------------------------------
# 3. Minimal Protobuf Wire Decoder for Android payload.bin DeltaArchiveManifest
# ---------------------------------------------------------------------------

def _pb_iter(buf: bytes):
    pos = 0
    n = len(buf)
    while pos < n:
        tag = 0
        shift = 0
        while True:
            b = buf[pos]; pos += 1
            tag |= (b & 0x7F) << shift
            if not (b & 0x80):
                break
            shift += 7
        field = tag >> 3
        wtype = tag & 7
        if wtype == 0:
            val = 0; shift = 0
            while True:
                b = buf[pos]; pos += 1
                val |= (b & 0x7F) << shift
                if not (b & 0x80):
                    break
                shift += 7
            yield field, wtype, val
        elif wtype == 1:
            yield field, wtype, buf[pos:pos + 8]; pos += 8
        elif wtype == 2:
            ln = 0; shift = 0
            while True:
                b = buf[pos]; pos += 1
                ln |= (b & 0x7F) << shift
                if not (b & 0x80):
                    break
                shift += 7
            yield field, wtype, buf[pos:pos + ln]; pos += ln
        elif wtype == 5:
            yield field, wtype, buf[pos:pos + 4]; pos += 4
        else:
            raise RuntimeError(f"Unsupported protobuf wire type {wtype}")


def parse_partition_manifest(manifest: bytes, wanted: set[str]) -> tuple[int, dict]:
    block_size = 4096
    parts = {}
    for field, wtype, val in _pb_iter(manifest):
        if field == 3 and wtype == 0:
            block_size = val
        elif field == 13 and wtype == 2:
            pname = ""
            ops = []
            part_size = 0
            for pf, pw, pv in _pb_iter(val):
                if pf == 1 and pw == 2:
                    pname = pv.decode("utf-8", errors="replace")
                    if pname not in wanted:
                        break
                elif pf == 7 and pw == 2:
                    # PartitionInfo new_partition_info: field 1 = size
                    for sf, sw, sv in _pb_iter(pv):
                        if sf == 1 and sw == 0:
                            part_size = sv
                elif pf == 8 and pw == 2:
                    # InstallOperation
                    op_type = 0
                    data_off = 0
                    data_len = 0
                    extents = []
                    for of, ow, ov in _pb_iter(pv):
                        if of == 1 and ow == 0:
                            op_type = ov
                        elif of == 2 and ow == 0:
                            data_off = ov
                        elif of == 3 and ow == 0:
                            data_len = ov
                        elif of == 6 and ow == 2:
                            sb = nb = 0
                            for ef, ew, ev in _pb_iter(ov):
                                if ef == 1 and ew == 0:
                                    sb = ev
                                elif ef == 2 and ew == 0:
                                    nb = ev
                            extents.append((sb, nb))
                    ops.append((op_type, data_off, data_len, extents))
            if pname in wanted:
                parts[pname] = {"size": part_size, "ops": ops}
    return block_size, parts


class RemotePayloadPartition:
    """Random-access lazy reader for one partition inside a remote payload.bin."""

    def __init__(self, rf: HttpRangeFile, blob_base: int, block_size: int, part_info: dict):
        self.rf = rf
        self.blob_base = blob_base
        self.block_size = block_size
        self.size = part_info["size"]
        self.ops = part_info["ops"]
        # Build sorted index of (start_block, end_block, op_idx, offset_in_op_blocks)
        self.spans = []
        for idx, (_t, _do, _dl, exts) in enumerate(self.ops):
            in_op = 0
            for sb, nb in exts:
                self.spans.append((sb, sb + nb, idx, in_op))
                in_op += nb
        self.spans.sort(key=lambda x: x[0])
        self.starts = [s[0] for s in self.spans]
        self.op_cache: dict[int, bytes] = {}

    def _fetch_op(self, op_idx: int) -> bytes:
        if op_idx in self.op_cache:
            return self.op_cache[op_idx]
        op_type, data_off, data_len, exts = self.ops[op_idx]
        total_blocks = sum(nb for _, nb in exts)
        raw_len = total_blocks * self.block_size
        if op_type == 6:  # ZERO
            out = b"\x00" * raw_len
        else:
            blob = self.rf.read(self.blob_base + data_off, data_len)
            if op_type == 0:  # REPLACE
                out = blob
            elif op_type == 1:  # REPLACE_BZ
                out = bz2.decompress(blob)
            elif op_type == 8:  # REPLACE_XZ
                out = lzma.decompress(blob)
            elif op_type == 14:  # ZSTD
                res = subprocess.run(["zstd", "-d", "-c"], input=blob, capture_output=True, check=True)
                out = res.stdout
            else:
                raise RuntimeError(f"Unsupported InstallOperation type {op_type} (full OTA required)")
        if len(out) < raw_len:
            out += b"\x00" * (raw_len - len(out))
        # Keep cache modest
        if len(self.op_cache) > 64:
            self.op_cache.clear()
        self.op_cache[op_idx] = out
        return out

    def read(self, offset: int, length: int) -> bytes:
        if length <= 0:
            return b""
        out = bytearray()
        cur = offset
        rem = length
        bs = self.block_size
        while rem > 0:
            blk = cur // bs
            off_in_blk = cur % bs
            take = min(rem, bs - off_in_blk)
            pos = bisect.bisect_right(self.starts, blk) - 1
            if pos < 0:
                out.extend(b"\x00" * take)
            else:
                sb, eb, op_idx, in_op = self.spans[pos]
                if blk >= eb:
                    out.extend(b"\x00" * take)
                else:
                    op_bytes = self._fetch_op(op_idx)
                    rel_blk = in_op + (blk - sb)
                    start = rel_blk * bs + off_in_blk
                    out.extend(op_bytes[start:start + take])
            cur += take
            rem -= take
        return bytes(out)


# ---------------------------------------------------------------------------
# 4. Pure-Python EROFS (with LZ4/LZMA compressed & uncompressed) + ext4 Reader
# ---------------------------------------------------------------------------

def lz4_decompress_block(src: bytes, expected_len: int) -> bytes:
    out = bytearray()
    pos = 0
    n = len(src)
    while pos < n and len(out) < expected_len:
        token = src[pos]; pos += 1
        lit_len = token >> 4
        if lit_len == 15:
            while pos < n:
                b = src[pos]; pos += 1
                lit_len += b
                if b != 255:
                    break
        if pos + lit_len > n:
            lit_len = n - pos
        out.extend(src[pos:pos + lit_len])
        pos += lit_len
        if pos >= n or len(out) >= expected_len:
            break
        if pos + 2 > n:
            break
        match_off = src[pos] | (src[pos + 1] << 8)
        pos += 2
        if match_off == 0 or match_off > len(out):
            break
        match_len = (token & 0x0F) + 4
        if (token & 0x0F) == 15:
            while pos < n:
                b = src[pos]; pos += 1
                match_len += b
                if b != 255:
                    break
        # Copy byte-by-byte to support overlapping matches
        for _ in range(match_len):
            out.append(out[-match_off])
            if len(out) >= expected_len:
                break
    return bytes(out)


class ErofsReader:
    MAGIC = 0xE0F5E1E2
    LAYOUT_FLAT_PLAIN = 0
    LAYOUT_COMPRESSED_FULL = 1
    LAYOUT_FLAT_INLINE = 2
    LAYOUT_COMPRESSED_COMPACT = 3
    LAYOUT_CHUNK_BASED = 4

    def __init__(self, dev: RemotePayloadPartition):
        self.dev = dev
        sb = dev.read(1024, 128)
        magic = struct.unpack_from("<I", sb, 0)[0]
        if magic != self.MAGIC:
            raise RuntimeError(f"Not an EROFS image (magic=0x{magic:08x})")
        self.blkszbits = sb[12]
        self.blksz = 1 << self.blkszbits
        self.root_nid = struct.unpack_from("<H", sb, 14)[0]
        self.meta_blkaddr = struct.unpack_from("<I", sb, 40)[0]
        self.feature_incompat = struct.unpack_from("<I", sb, 80)[0]
        self.available_compr_algs = struct.unpack_from("<H", sb, 84)[0]

    def _inode_offset(self, nid: int) -> int:
        return self.meta_blkaddr * self.blksz + nid * 32

    def read_inode(self, nid: int) -> dict:
        off = self._inode_offset(nid)
        raw = self.dev.read(off, 64)
        i_format = struct.unpack_from("<H", raw, 0)[0]
        version = i_format & 1
        layout = (i_format >> 1) & 7
        i_xattr_icount = struct.unpack_from("<H", raw, 2)[0]
        i_mode = struct.unpack_from("<H", raw, 4)[0]
        xattr_size = 0 if i_xattr_icount == 0 else 12 + (i_xattr_icount - 1) * 4
        if version == 0:  # compact (32 bytes)
            i_size = struct.unpack_from("<I", raw, 8)[0]
            i_u = struct.unpack_from("<I", raw, 16)[0]
            inode_sz = 32
        else:  # extended (64 bytes)
            i_size = struct.unpack_from("<Q", raw, 8)[0]
            i_u = struct.unpack_from("<I", raw, 24)[0]
            inode_sz = 64
        return {
            "nid": nid,
            "off": off,
            "layout": layout,
            "mode": i_mode,
            "size": i_size,
            "i_u": i_u,
            "tail_off": off + inode_sz + xattr_size,
        }

    def _read_compressed_file(self, ino: dict) -> bytes:
        # Read z_erofs_map_header (8 bytes) aligned to 4 bytes after inode+xattr
        hdr_off = (ino["tail_off"] + 3) & ~3
        size = ino["size"]
        if size == 0:
            return b""
        n_lclusters = (size + self.blksz - 1) // self.blksz
        # Read header + enough index bytes
        idx_meta = self.dev.read(hdr_off, 8 + n_lclusters * 8 + 64)
        h_advise, h_algtype, h_clusterbits = struct.unpack_from("<HBB", idx_meta, 4)
        lcluster_bits = self.blkszbits + (h_clusterbits & 7)
        lcluster_sz = 1 << lcluster_bits
        alg_head1 = h_algtype & 0x0F
        is_compact = (ino["layout"] == self.LAYOUT_COMPRESSED_COMPACT)
        compacted_2b = bool(h_advise & 1)
        big_pcluster = bool(h_advise & 2)

        # Decode logical clusters -> list of (lcluster_type, clusterofs, blkaddr)
        # types: 0=PLAIN, 1=HEAD1, 2=NONHEAD, 3=HEAD2
        lclusters = []
        if not is_compact:
            # Z_EROFS_VLE_CLUSTER_TYPE: each index is 8 bytes aligned to 8
            base = ((hdr_off + 8 + 7) & ~7) - hdr_off
            for i in range(n_lclusters):
                di_advise, di_clusterofs, di_u = struct.unpack_from("<HHI", idx_meta, base + i * 8)
                lclusters.append((di_advise & 3, di_clusterofs, di_u, 1))
        else:
            lclusters = self._decode_compact_lclusters(hdr_off, n_lclusters, compacted_2b, lcluster_bits)

        # Now reconstruct file bytes from lclusters
        # In EROFS zmap.c, each HEAD1/HEAD2/PLAIN starts a pcluster of `pblks` blocks:
        # - For compact + big_pcluster: if the immediately following lcluster is NONHEAD
        #   with `cblkcnt` (first NONHEAD of a big pcluster stores compressedblks in `cofs`
        #   when bit 11 or big_pcluster applies; wait: in compact format with big_pcluster,
        #   we know the EXACT pblks from the blkaddr delta to the next pack, OR from the
        #   first NONHEAD's delta0!).
        out = bytearray(size)
        i = 0
        while i < len(lclusters):
            ltype, cofs, blkaddr, pblks = lclusters[i]
            if ltype == 0:  # PLAIN
                raw = self.dev.read(blkaddr * self.blksz, pblks * self.blksz)
                dst = i * lcluster_sz + cofs
                j = i + 1
                while j < len(lclusters) and lclusters[j][0] == 2:
                    j += 1
                end_out = min(size, j * lcluster_sz + (lclusters[j][1] if j < len(lclusters) else 0))
                want = end_out - dst
                if want > 0:
                    out[dst:dst + want] = raw[:want]
                i = j
            elif ltype in (1, 3):  # HEAD1 / HEAD2
                j = i + 1
                while j < len(lclusters) and lclusters[j][0] == 2:
                    j += 1
                start_out = i * lcluster_sz + cofs
                end_out = min(size, j * lcluster_sz + (lclusters[j][1] if j < len(lclusters) else 0))
                want = end_out - start_out
                if want > 0:
                    comp = self.dev.read(blkaddr * self.blksz, pblks * self.blksz)
                    # EROFS FEATURE_INCOMPAT_ZERO_PADDING puts 0x00 padding at the START of LZ4 pclusters
                    nz = 0
                    while nz < len(comp) and comp[nz] == 0:
                        nz += 1
                    alg = alg_head1 if ltype == 1 else ((h_algtype >> 4) & 0x0F)
                    if alg == 0:  # LZ4
                        decomp = lz4_decompress_block(comp[nz:], want)
                    elif alg == 1:  # LZMA
                        decomp = lzma.decompress(comp[nz:])[:want]
                    else:
                        raise RuntimeError(f"Unsupported EROFS compression alg {alg}")
                    take = min(want, len(decomp))
                    out[start_out:start_out + take] = decomp[:take]
                i = j
            else:
                i += 1
        return bytes(out)

    def _decode_compact_lclusters(self, hdr_off: int, n_lc: int, compacted_2b: bool, lc_bits: int):
        # Exact Linux fs/erofs/zmap.c compacted index decoder (4B packs & 2B packs):
        # - 4B pack (8 bytes -> 2 lclusters): 2 x uint16 (<HH) entries + uint32 blkaddr at [4:8]
        # - 2B pack (32 bytes, 32B aligned -> 16 lclusters): 16 x 14-bit entries (28B) + uint32 blkaddr at [28:32]
        # - In each entry: bits [0..11] = clusterofs/delta0, bits [12..13] = lcluster type (0=PLAIN, 1=HEAD1, 2=NONHEAD, 3=HEAD2)
        # - With BIG_PCLUSTER, the first NONHEAD right after a HEAD has bit 11 (0x800, CBLKCNT) set
        #   and bits [0..10] = compressed physical block count (`pblks`).
        # - `pack_blkaddr` is the physical blkaddr of the FIRST HEAD/PLAIN inside that pack.
        pos = hdr_off + 8
        total_bytes = n_lc * 4 + 128
        buf = self.dev.read(pos, total_bytes)
        lobits = lc_bits  # 12
        entry_bits = lobits + 2  # 14

        def decode_bits(data: bytes, bit_pos: int, width: int) -> int:
            byte_i = bit_pos // 8
            bit_i = bit_pos % 8
            chunk = data[byte_i:byte_i + 4].ljust(4, b"\x00")
            val = int.from_bytes(chunk, "little")
            return (val >> bit_i) & ((1 << width) - 1)

        packs = []
        off = 0
        rem = n_lc
        while rem > 0:
            abs_off = pos + off
            if compacted_2b and (abs_off % 32 == 0) and rem >= 16:
                pack_blkaddr = struct.unpack_from("<I", buf, off + 28)[0]
                ent_bytes = buf[off:off + 28]
                ents = []
                for k in range(16):
                    v = decode_bits(ent_bytes, k * entry_bits, entry_bits)
                    ents.append(((v >> lobits) & 3, v & ((1 << lobits) - 1)))
                packs.append((ents, pack_blkaddr))
                off += 32
                rem -= 16
            else:
                cnt = min(2, rem)
                pack_blkaddr = struct.unpack_from("<I", buf, off + 4)[0]
                ents = []
                for k in range(cnt):
                    v = struct.unpack_from("<H", buf, off + k * 2)[0]
                    ents.append(((v >> lobits) & 3, v & ((1 << lobits) - 1)))
                packs.append((ents, pack_blkaddr))
                off += 8
                rem -= cnt

        flat = []
        for p_idx, (ents, p_blk) in enumerate(packs):
            for e_idx, (ltype, cofs) in enumerate(ents):
                flat.append((ltype, cofs, p_blk if e_idx == 0 else None, e_idx))

        res = []
        cur_blk = packs[0][1]
        for idx, (ltype, cofs, _p_blk, _e_idx) in enumerate(flat):
            if ltype in (0, 1, 3):  # PLAIN / HEAD1 / HEAD2
                if idx + 1 < len(flat) and flat[idx + 1][0] == 2 and (flat[idx + 1][1] & 0x800):
                    pblks = flat[idx + 1][1] & 0x7FF
                    if pblks == 0:
                        pblks = 1
                else:
                    pblks = 1
                res.append((ltype, cofs, cur_blk, pblks))
                cur_blk += pblks
            else:
                res.append((ltype, cofs, 0, 0))
        return res[:n_lc]

    def read_file(self, ino: dict) -> bytes:
        layout = ino["layout"]
        size = ino["size"]
        if layout == self.LAYOUT_FLAT_PLAIN:
            return self.dev.read(ino["i_u"] * self.blksz, size)
        elif layout == self.LAYOUT_FLAT_INLINE:
            full_blks = size // self.blksz
            tail = size % self.blksz
            data = bytearray()
            if full_blks > 0:
                data.extend(self.dev.read(ino["i_u"] * self.blksz, full_blks * self.blksz))
            if tail > 0:
                data.extend(self.dev.read(ino["tail_off"], tail))
            return bytes(data)
        elif layout in (self.LAYOUT_COMPRESSED_FULL, self.LAYOUT_COMPRESSED_COMPACT):
            return self._read_compressed_file(ino)
        else:
            raise RuntimeError(f"Unsupported EROFS data layout {layout}")

    def list_dir(self, nid: int) -> dict[str, tuple[int, int]]:
        ino = self.read_inode(nid)
        data = self.read_file(ino)
        entries = {}
        pos = 0
        while pos < len(data):
            blk = data[pos:pos + self.blksz]
            if len(blk) < 12:
                break
            first_nameoff = struct.unpack_from("<H", blk, 8)[0]
            if first_nameoff < 12 or first_nameoff > len(blk):
                break
            n_dirents = first_nameoff // 12
            for i in range(n_dirents):
                d_nid, d_nameoff, d_ftype = struct.unpack_from("<QHB", blk, i * 12)
                if i + 1 < n_dirents:
                    next_off = struct.unpack_from("<H", blk, (i + 1) * 12 + 8)[0]
                else:
                    next_off = len(blk)
                raw_name = blk[d_nameoff:next_off].split(b"\x00", 1)[0]
                name = raw_name.decode("utf-8", errors="replace")
                if name:
                    entries[name] = (d_nid, d_ftype)
            pos += self.blksz
        return entries

    def lookup(self, path: str) -> dict:
        cur = self.root_nid
        for part in [p for p in path.strip("/").split("/") if p]:
            ents = self.list_dir(cur)
            if part not in ents:
                raise FileNotFoundError(f"{path!r} (missing component {part!r})")
            cur, _ft = ents[part]
        return self.read_inode(cur)


def inspect_elf(path: str):
    data = open(path, "rb").read()
    if data[:4] != b"\x7fELF":
        print(f"  [WARN] {path} is not an ELF file")
        return
    cls = "ELF64" if data[4] == 2 else "ELF32"
    mach = struct.unpack_from("<H", data, 18)[0]
    mname = {183: "AArch64", 40: "ARM32"}.get(mach, f"0x{mach:x}")
    print(f"  ELF: {cls} {mname}, size={len(data):,} bytes")
    # Search for version & license strings
    import re
    for pat in [rb"v2\.\d+\.\d+", rb"Licensed to [^\x00]{1,64}", rb"perpetual[^\x00]{1,80}", rb"Copyright \(c\)[^\x00]{1,64}"]:
        for m in re.findall(pat, data):
            print("   ", m.decode("utf-8", errors="replace").strip())


def main():
    ap = argparse.ArgumentParser(description="Stream-extract tango_translator directly from OnePlus/OPPO CN OTA")
    ap.add_argument("--preset", choices=sorted(PRESETS.keys()), default="op15",
                    help="Built-in CN device preset (default: op15)")
    ap.add_argument("--url", help="Skip OTA query and extract directly from an OTA .zip URL")
    ap.add_argument("--out-dir", default="/tmp/tango_ota_out", help="Output directory")
    ap.add_argument("--query-only", action="store_true", help="Only query OTA URL and print info")
    ap.add_argument("--list-bin", action="store_true", help="List tango* files in system_ext/bin")
    ap.add_argument("--extract", nargs="+", default=["bin/tango_translator", "bin/tango_pretranslator"],
                    help="Paths inside system_ext to extract")
    args = ap.parse_args()

    if args.url:
        ota_url = args.url
    else:
        p = PRESETS[args.preset]
        print(f"[1/4] Querying official CN OTA for {p['name']} ({p['model']})...")
        info = query_oplus_cn_ota(p["model"], p["letter"], p["rui"], p["req_mode"])
        ver_name = info.get("versionName") or info.get("realOtaVersion") or info.get("otaVersion") or "?"
        android_v = info.get("realAndroidVersion") or info.get("androidVersion") or "?"
        print(f"  Found OTA: {ver_name} (Android {android_v})")
        comps = info.get("components") or []
        ota_url = None
        for c in comps:
            pkts = c.get("componentPackets") or {}
            u = (pkts.get("url") or pkts.get("manualUrl") or "").strip()
            if u:
                ota_url = u
                sz_gb = int(pkts.get("size") or 0) / (1024 ** 3)
                print(f"  Component: {c.get('componentName')} ({sz_gb:.2f} GB)")
                print(f"  URL: {ota_url}")
                break
        if not ota_url:
            print("ERROR: No download URL in OTA response:", json.dumps(info, ensure_ascii=False)[:600])
            sys.exit(1)

    if args.query_only:
        return

    t0 = time.monotonic()
    print("[2/4] Reading remote ZIP64 directory & payload.bin manifest via HTTP Range...")
    rf = HttpRangeFile(ota_url)
    payload_off, payload_sz = find_zip_entry_data_offset(rf, "payload.bin")
    hdr = rf.read(payload_off, 24)
    if hdr[:4] != b"CrAU":
        raise RuntimeError(f"Invalid payload.bin magic: {hdr[:4]!r}")
    ver, manifest_sz, sig_sz = struct.unpack(">QQI", hdr[4:24])
    manifest = rf.read(payload_off + 24, manifest_sz)
    blob_base = payload_off + 24 + manifest_sz + sig_sz
    block_size, parts = parse_partition_manifest(manifest, {"system_ext", "system"})
    if "system_ext" not in parts:
        raise RuntimeError("Partition 'system_ext' not found in payload.bin")
    se = parts["system_ext"]
    print(f"  payload.bin v{ver}, block_size={block_size}, system_ext={se['size']/1e6:.1f} MB ({len(se['ops'])} ops)")

    print("[3/4] Mounting remote system_ext lazily over HTTP Range...")
    part = RemotePayloadPartition(rf, blob_base, block_size, se)
    fs = ErofsReader(part)
    print(f"  EROFS detected! blksz={fs.blksz}, root_nid={fs.root_nid}, meta_blkaddr={fs.meta_blkaddr}")

    if args.list_bin:
        bin_ino = fs.lookup("bin")
        ents = fs.list_dir(bin_ino["nid"])
        matches = sorted(k for k in ents if "tango" in k.lower())
        print("  system_ext/bin/*tango*:", matches)

    os.makedirs(args.out_dir, exist_ok=True)
    print(f"[4/4] Extracting {args.extract}...")
    for rel in args.extract:
        try:
            ino = fs.lookup(rel)
        except FileNotFoundError as e:
            print(f"  [SKIP] {e}")
            continue
        print(f"  Reading {rel} (size={ino['size']:,} B, layout={ino['layout']})...")
        content = fs.read_file(ino)
        dst = os.path.join(args.out_dir, os.path.basename(rel))
        with open(dst, "wb") as f:
            f.write(content)
        os.chmod(dst, 0o755)
        print(f"  Saved -> {dst}")
        inspect_elf(dst)

    dt = time.monotonic() - t0
    print(f"DONE in {dt:.2f}s! Total HTTP downloaded: {rf.bytes_fetched / (1024*1024):.2f} MB across {rf.requests} Range requests.")


if __name__ == "__main__":
    main()
