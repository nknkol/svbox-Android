import { http } from '@kit.NetworkKit';
import { cryptoFramework } from '@kit.CryptoArchitectureKit';
import { fileIo } from '@kit.CoreFileKit';
import { buffer, util } from '@kit.ArkTS';
import native from 'libentry.so';
import { tr } from './I18n';

export interface TangoOtaPreset {
  id: string;
  label: string;
  model: string;
  letter: string;
  rui: number;
  reqMode: string;
}

export interface TangoOtaProgress {
  phase: string;      // 'query' | 'manifest' | 'erofs' | 'extract' | 'install' | 'done' | 'error' | 'cancelled'
  percent: number;    // 0..100
  fetchedMb: number;
  detail: string;
}

export const TANGO_OTA_PRESETS: TangoOtaPreset[] = [
  { id: 'op16', label: tr('一加 16 · Android 17（推荐）', 'OnePlus 16 · Android 17 (Recommended)'), model: 'PYB110', letter: 'A', rui: 7, reqMode: 'manual' },
  { id: 'op15', label: tr('一加 15 · Android 16', 'OnePlus 15 · Android 16'), model: 'PLK110', letter: 'A', rui: 6, reqMode: 'manual' },
  { id: 'op13', label: tr('一加 13 · Android 16', 'OnePlus 13 · Android 16'), model: 'PJZ110', letter: 'C', rui: 6, reqMode: 'manual' },
];

export function formatTangoOtaPresetLabel(preset: TangoOtaPreset, lang?: string): string {
  if (preset.id === 'op16') return tr('一加 16 · Android 17（推荐）', 'OnePlus 16 · Android 17 (Recommended)', lang);
  if (preset.id === 'op15') return tr('一加 15 · Android 16', 'OnePlus 15 · Android 16', lang);
  if (preset.id === 'op13') return tr('一加 13 · Android 16', 'OnePlus 13 · Android 16', lang);
  return preset.label;
}

const CN_OTA_SERVER_URL: string = 'https://component-otapc-cn.allawntech.com/update/v3';
const CN_OTA_PUBKEY_B64: string =
  'MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEApXYGXQpNL7gmMzzvajHa' +
  'oZIHQQvBc2cOEhJc7/tsaO4sT0unoQnwQKfNQCuv7qC1Nu32eCLuewe9LSYhDXr9' +
  'KSBWjOcCFXVXteLO9WCaAh5hwnUoP/5/Wz0jJwBA+yqs3AaGLA9wJ0+B2lB1vLE4' +
  'FZNE7exUfwUc03fJxHG9nCLKjIZlrnAAHjRCd8mpnADwfkCEIPIGhnwq7pdkbamZ' +
  'coZfZud1+fPsELviB9u447C6bKnTU4AaMcR9Y2/uI6TJUTcgyCp+ilgU0JxemrSI' +
  'PFk3jbCbzamQ6Shkw/jDRzYoXpBRg/2QDkbq+j3ljInu0RHDfOeXf3VBfHSnQ66H' +
  'CwIDAQAB';
const CN_OTA_NEGOTIATION_VER: string = '1615879139745';
// sha256("0")
const ZERO_DEV_ID: string = '5feceb66ffc86f38d952786c6d696c79c2dbc239dd4e91b46729d73a27fb57e9';
const POW2_32: number = 4294967296;

interface TangoOtaOuterResp {
  responseCode?: number;
  errMsg?: string;
  body?: string;
}

interface TangoOtaProtectedScene {
  protectedKey: string;
  version: string;
  negotiationVersion: string;
}

interface TangoOtaProtectedHdr {
  SCENE_1: TangoOtaProtectedScene;
}

interface TangoOtaEncBody {
  cipher?: string;
  iv?: string;
}

interface TangoOtaCompPkts {
  url?: string;
  manualUrl?: string;
  size?: string | number;
}

interface TangoOtaComponent {
  componentName?: string;
  componentPackets?: TangoOtaCompPkts;
}

interface TangoOtaPayloadResp {
  versionName?: string;
  realOtaVersion?: string;
  otaVersion?: string;
  realAndroidVersion?: string;
  androidVersion?: string;
  components?: TangoOtaComponent[];
}

interface TangoOtaQueryResult {
  url: string;
  versionName: string;
  androidVersion: string;
}

interface TangoOtaZipEntryLoc {
  dataOffset: number;
  size: number;
}

interface TangoOtaExtent {
  startBlock: number;
  numBlocks: number;
}

interface TangoOtaInstallOp {
  opType: number;
  dataOffset: number;
  dataLength: number;
  extents: TangoOtaExtent[];
}

interface TangoOtaPartManifest {
  blockSize: number;
  partSize: number;
  ops: TangoOtaInstallOp[];
}

interface TangoOtaSpan {
  startBlock: number;
  endBlock: number;
  opIdx: number;
  inOpBlock: number;
}

interface TangoOtaErofsInode {
  nid: number;
  off: number;
  layout: number;
  mode: number;
  size: number;
  iU: number;
  tailOff: number;
}

interface TangoOtaErofsDirEntry {
  name: string;
  nid: number;
  ftype: number;
}

interface TangoOtaLCluster {
  ltype: number;
  cofs: number;
  blkaddr: number;
  pblks: number;
}

interface TangoOtaCompactEnt {
  ltype: number;
  cofs: number;
}

interface TangoOtaCompactPack {
  ents: TangoOtaCompactEnt[];
  blkaddr: number;
}

interface TangoOtaErrObj {
  code?: number;
  message?: string;
}

function formatOtaErr(e: Object | string | undefined): string {
  if (e === undefined) return tr('未知错误', 'Unknown error');
  if (typeof e === 'string') return e;
  if (e instanceof Error) {
    return e.message && e.message.length > 0 ? e.message : String(e);
  }
  const obj: TangoOtaErrObj = e as TangoOtaErrObj;
  if (obj.message && obj.message.length > 0) {
    return obj.code !== undefined ? `[${obj.code}] ${obj.message}` : obj.message;
  }
  if (obj.code !== undefined) {
    return tr(`错误码 ${obj.code}`, `Error ${obj.code}`);
  }
  return String(e);
}

function readU16LE(b: Uint8Array, o: number): number {
  return (b[o] | (b[o + 1] << 8)) >>> 0;
}

function readU32LE(b: Uint8Array, o: number): number {
  return ((b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24)) >>> 0);
}

function readU64LE(b: Uint8Array, o: number): number {
  const lo: number = readU32LE(b, o);
  const hi: number = readU32LE(b, o + 4);
  return lo + hi * POW2_32;
}

function readU32BE(b: Uint8Array, o: number): number {
  return (((b[o] << 24) | (b[o + 1] << 16) | (b[o + 2] << 8) | b[o + 3]) >>> 0);
}

function readU64BE(b: Uint8Array, o: number): number {
  const hi: number = readU32BE(b, o);
  const lo: number = readU32BE(b, o + 4);
  return lo + hi * POW2_32;
}

function getHeaderCI(hdrObj: Object | undefined, lowerKey: string): string {
  if (!hdrObj) return '';
  const rec: Record<string, Object> = hdrObj as Record<string, Object>;
  const keys: string[] = Object.keys(rec);
  for (let i: number = 0; i < keys.length; i++) {
    const k: string = keys[i];
    if (k.toLowerCase() === lowerKey) {
      const v: Object = rec[k];
      if (typeof v === 'string') return v;
      if (Array.isArray(v) && v.length > 0) return String(v[0]);
      return String(v);
    }
  }
  return '';
}

function resolveRelativeUrl(baseUrl: string, loc: string): string {
  if (loc.startsWith('http://') || loc.startsWith('https://')) {
    return loc;
  }
  const protoIdx: number = baseUrl.indexOf('://');
  if (protoIdx < 0) return loc;
  const hostStart: number = protoIdx + 3;
  const slashIdx: number = baseUrl.indexOf('/', hostStart);
  const origin: string = slashIdx >= 0 ? baseUrl.substring(0, slashIdx) : baseUrl;
  if (loc.startsWith('/')) {
    return origin + loc;
  }
  const lastSlash: number = baseUrl.lastIndexOf('/');
  const dir: string = lastSlash >= hostStart ? baseUrl.substring(0, lastSlash + 1) : (origin + '/');
  return dir + loc;
}

function lz4DecompressBlock(src: Uint8Array, expectedLen: number): Uint8Array {
  const out: Uint8Array = new Uint8Array(expectedLen);
  let outPos: number = 0;
  let pos: number = 0;
  const n: number = src.length;
  while (pos < n && outPos < expectedLen) {
    const token: number = src[pos++];
    let litLen: number = token >>> 4;
    if (litLen === 15) {
      while (pos < n) {
        const b: number = src[pos++];
        litLen += b;
        if (b !== 255) break;
      }
    }
    if (pos + litLen > n) {
      litLen = n - pos;
    }
    const litTake: number = Math.min(litLen, expectedLen - outPos);
    out.set(src.subarray(pos, pos + litTake), outPos);
    outPos += litTake;
    pos += litLen;
    if (pos >= n || outPos >= expectedLen) break;
    if (pos + 2 > n) break;
    const matchOff: number = src[pos] | (src[pos + 1] << 8);
    pos += 2;
    if (matchOff === 0 || matchOff > outPos) break;
    let matchLen: number = (token & 0x0F) + 4;
    if ((token & 0x0F) === 15) {
      while (pos < n) {
        const b: number = src[pos++];
        matchLen += b;
        if (b !== 255) break;
      }
    }
    for (let k: number = 0; k < matchLen && outPos < expectedLen; k++) {
      out[outPos] = out[outPos - matchOff];
      outPos++;
    }
  }
  return outPos === expectedLen ? out : out.subarray(0, outPos);
}

interface TangoOtaPbField {
  field: number;
  wtype: number;
  numVal: number;
  bytesVal: Uint8Array;
}

function decodeProtobufFields(buf: Uint8Array): TangoOtaPbField[] {
  const out: TangoOtaPbField[] = [];
  let pos: number = 0;
  const n: number = buf.length;
  const emptyBytes: Uint8Array = new Uint8Array(0);
  while (pos < n) {
    let tag: number = 0;
    let mult: number = 1;
    while (pos < n) {
      const b: number = buf[pos++];
      tag += (b & 0x7F) * mult;
      if ((b & 0x80) === 0) break;
      mult *= 128;
    }
    const field: number = Math.floor(tag / 8);
    const wtype: number = tag & 7;
    if (wtype === 0) {
      let val: number = 0;
      let vm: number = 1;
      while (pos < n) {
        const b: number = buf[pos++];
        val += (b & 0x7F) * vm;
        if ((b & 0x80) === 0) break;
        vm *= 128;
      }
      out.push({ field: field, wtype: wtype, numVal: val, bytesVal: emptyBytes });
    } else if (wtype === 1) {
      const slice: Uint8Array = buf.subarray(pos, pos + 8);
      pos += 8;
      out.push({ field: field, wtype: wtype, numVal: 0, bytesVal: slice });
    } else if (wtype === 2) {
      let ln: number = 0;
      let lm: number = 1;
      while (pos < n) {
        const b: number = buf[pos++];
        ln += (b & 0x7F) * lm;
        if ((b & 0x80) === 0) break;
        lm *= 128;
      }
      const slice: Uint8Array = buf.subarray(pos, pos + ln);
      pos += ln;
      out.push({ field: field, wtype: wtype, numVal: ln, bytesVal: slice });
    } else if (wtype === 5) {
      const slice: Uint8Array = buf.subarray(pos, pos + 4);
      pos += 4;
      out.push({ field: field, wtype: wtype, numVal: 0, bytesVal: slice });
    } else {
      throw new Error(tr('升级包校验失败，请重试或更换镜像源', 'Package verification failed, please retry or switch mirror'));
    }
  }
  return out;
}

function parseSystemExtManifest(manifestBytes: Uint8Array): TangoOtaPartManifest {
  let blockSize: number = 4096;
  const topFields: TangoOtaPbField[] = decodeProtobufFields(manifestBytes);
  for (let i: number = 0; i < topFields.length; i++) {
    const tf: TangoOtaPbField = topFields[i];
    if (tf.field === 3 && tf.wtype === 0) {
      blockSize = tf.numVal;
    } else if (tf.field === 13 && tf.wtype === 2) {
      const pFields: TangoOtaPbField[] = decodeProtobufFields(tf.bytesVal);
      let pname: string = '';
      let partSize: number = 0;
      const ops: TangoOtaInstallOp[] = [];
      let isTarget: boolean = false;
      for (let j: number = 0; j < pFields.length; j++) {
        const pf: TangoOtaPbField = pFields[j];
        if (pf.field === 1 && pf.wtype === 2) {
          pname = buffer.from(pf.bytesVal).toString('utf-8');
          if (pname !== 'system_ext') {
            isTarget = false;
            break;
          }
          isTarget = true;
        } else if (pf.field === 7 && pf.wtype === 2) {
          const sFields: TangoOtaPbField[] = decodeProtobufFields(pf.bytesVal);
          for (let k: number = 0; k < sFields.length; k++) {
            if (sFields[k].field === 1 && sFields[k].wtype === 0) {
              partSize = sFields[k].numVal;
            }
          }
        } else if (pf.field === 8 && pf.wtype === 2) {
          const oFields: TangoOtaPbField[] = decodeProtobufFields(pf.bytesVal);
          let opType: number = 0;
          let dataOff: number = 0;
          let dataLen: number = 0;
          const extents: TangoOtaExtent[] = [];
          for (let k: number = 0; k < oFields.length; k++) {
            const of: TangoOtaPbField = oFields[k];
            if (of.field === 1 && of.wtype === 0) opType = of.numVal;
            else if (of.field === 2 && of.wtype === 0) dataOff = of.numVal;
            else if (of.field === 3 && of.wtype === 0) dataLen = of.numVal;
            else if (of.field === 6 && of.wtype === 2) {
              const eFields: TangoOtaPbField[] = decodeProtobufFields(of.bytesVal);
              let sb: number = 0;
              let nb: number = 0;
              for (let m: number = 0; m < eFields.length; m++) {
                if (eFields[m].field === 1 && eFields[m].wtype === 0) sb = eFields[m].numVal;
                else if (eFields[m].field === 2 && eFields[m].wtype === 0) nb = eFields[m].numVal;
              }
              extents.push({ startBlock: sb, numBlocks: nb });
            }
          }
          ops.push({ opType: opType, dataOffset: dataOff, dataLength: dataLen, extents: extents });
        }
      }
      if (isTarget) {
        return { blockSize: blockSize, partSize: partSize, ops: ops };
      }
    }
  }
  throw new Error(
    tr('该升级包中未找到 32 位加速组件，请切换其他预设重试', '32-bit accelerator not found in this package, please switch preset and retry')
  );
}

class TangoOtaFetcherService {
  private busy: boolean = false;
  private cancelRequested: boolean = false;
  private activeReq: http.HttpRequest | undefined = undefined;
  private fetchedBytes: number = 0;
  private rangeReqs: number = 0;

  public isBusy(): boolean {
    return this.busy;
  }

  public cancel(): void {
    this.cancelRequested = true;
    if (this.activeReq) {
      try {
        this.activeReq.destroy();
      } catch (_e) {
      }
      this.activeReq = undefined;
    }
  }

  private checkCancel(): void {
    if (this.cancelRequested) {
      throw new Error('CANCELLED');
    }
  }

  private async aes256Ctr(data: Uint8Array, keyBytes: Uint8Array, ivBytes: Uint8Array, decrypt: boolean): Promise<Uint8Array> {
    const symGen: cryptoFramework.SymKeyGenerator = cryptoFramework.createSymKeyGenerator('AES256');
    const symKey: cryptoFramework.SymKey = await symGen.convertKey({ data: keyBytes });
    const cipher: cryptoFramework.Cipher = cryptoFramework.createCipher('AES256|CTR|NoPadding');
    const ivSpec: cryptoFramework.IvParamsSpec = {
      algName: 'IvParamsSpec',
      iv: { data: ivBytes },
    };
    const mode: cryptoFramework.CryptoMode = decrypt
      ? cryptoFramework.CryptoMode.DECRYPT_MODE
      : cryptoFramework.CryptoMode.ENCRYPT_MODE;
    await cipher.init(mode, symKey, ivSpec);
    const res: cryptoFramework.DataBlob = await cipher.doFinal({ data: data });
    return res.data;
  }

  private async rsaOaepSha1Encrypt(plainBytes: Uint8Array, pubDerB64: string): Promise<Uint8Array> {
    const b64: util.Base64Helper = new util.Base64Helper();
    const pubDer: Uint8Array = b64.decodeSync(pubDerB64);
    const keyGen: cryptoFramework.AsyKeyGenerator = cryptoFramework.createAsyKeyGenerator('RSA2048');
    const keyPair: cryptoFramework.KeyPair = await keyGen.convertKey({ data: pubDer }, null);
    let cipher: cryptoFramework.Cipher;
    try {
      cipher = cryptoFramework.createCipher('RSA2048|PKCS1_OAEP|SHA1|MGF1_SHA1');
    } catch (_e) {
      cipher = cryptoFramework.createCipher('RSA|PKCS1_OAEP|SHA1|MGF1_SHA1');
    }
    await cipher.init(cryptoFramework.CryptoMode.ENCRYPT_MODE, keyPair.pubKey, null);
    const res: cryptoFramework.DataBlob = await cipher.doFinal({ data: plainBytes });
    return res.data;
  }

  private async queryOplusCnOta(preset: TangoOtaPreset): Promise<TangoOtaQueryResult> {
    this.checkCancel();
    const otaVer: string = `${preset.model}_11.${preset.letter}.01_0001_197001010000`;
    const otaPrefix: string = `${preset.model}_11.${preset.letter}.01`;
    let androidVer: number = 16;
    let cosVer: number = 16;
    if (preset.rui >= 11) {
      androidVer = preset.rui;
      cosVer = preset.rui;
    } else if (preset.rui >= 6) {
      androidVer = 10 + preset.rui;
      cosVer = 10 + preset.rui;
    } else {
      androidVer = 10 + preset.rui - 1;
      cosVer = 11 + preset.rui - 2;
    }
    const androidStr: string = androidVer >= 17 ? `Android ${androidVer}` : `Android${androidVer}.0`;
    const cosStr: string = cosVer >= 17 ? `ColorOS ${cosVer}.0` : `ColorOS${cosVer}`;
    const nowMs: number = Date.now();

    const bodyObj: Record<string, string> = {
      'language': 'zh-CN',
      'romVersion': otaPrefix,
      'otaVersion': otaVer,
      'androidVersion': androidStr,
      'colorOSVersion': cosStr,
      'model': preset.model,
      'productName': preset.model,
      'operator': 'unknown',
      'uRegion': 'CN',
      'trackRegion': 'CN',
      'imei': '000000000000000',
      'imei1': '000000000000000',
      'mode': '0',
      'registrationId': 'unknown',
      'deviceId': ZERO_DEV_ID,
      'version': '3',
      'type': '1',
      'otaPrefix': otaPrefix,
      'isRealme': '0',
      'time': String(nowMs),
      'canCheckSelf': '0',
      'gray': '0',
      'reqMode': preset.reqMode,
    };

    const rand: cryptoFramework.Random = cryptoFramework.createRandom();
    const aesKeyBlob: cryptoFramework.DataBlob = await rand.generateRandom(32);
    const ivBlob: cryptoFramework.DataBlob = await rand.generateRandom(16);
    const aesKey: Uint8Array = aesKeyBlob.data;
    const iv: Uint8Array = ivBlob.data;

    const b64: util.Base64Helper = new util.Base64Helper();
    const aesKeyB64: string = b64.encodeToStringSync(aesKey);
    const ivB64: string = b64.encodeToStringSync(iv);

    const plainBytes: Uint8Array = new Uint8Array(buffer.from(JSON.stringify(bodyObj), 'utf-8').buffer);
    const encBytes: Uint8Array = await this.aes256Ctr(plainBytes, aesKey, iv, false);
    const cipherB64: string = b64.encodeToStringSync(encBytes);

    const paramsRec: Record<string, string> = { 'cipher': cipherB64, 'iv': ivB64 };
    const paramsStr: string = JSON.stringify(paramsRec);
    const reqRec: Record<string, string> = { 'params': paramsStr };
    const reqBodyStr: string = JSON.stringify(reqRec);

    const keyPlainBytes: Uint8Array = new Uint8Array(buffer.from(aesKeyB64, 'utf-8').buffer);
    const encKeyBytes: Uint8Array = await this.rsaOaepSha1Encrypt(keyPlainBytes, CN_OTA_PUBKEY_B64);
    const protectedKeyB64: string = b64.encodeToStringSync(encKeyBytes);

    const protectedObj: TangoOtaProtectedHdr = {
      SCENE_1: {
        protectedKey: protectedKeyB64,
        version: String(nowMs + 86400 * 1000),
        negotiationVersion: CN_OTA_NEGOTIATION_VER,
      },
    };
    const protectedHdr: string = JSON.stringify(protectedObj);

    const headers: Record<string, string> = {
      'language': 'zh-CN',
      'romVersion': otaPrefix,
      'otaVersion': otaVer,
      'androidVersion': androidStr,
      'colorOSVersion': cosStr,
      'model': preset.model,
      'infVersion': '1',
      'operator': 'unknown',
      'nvCarrier': '10010111',
      'uRegion': 'CN',
      'trackRegion': 'CN',
      'imei': '000000000000000',
      'imei1': '000000000000000',
      'deviceId': ZERO_DEV_ID,
      'mode': preset.reqMode,
      'channel': 'pc',
      'version': '2',
      'Accept': 'application/json',
      'Content-Type': 'application/json',
      'User-Agent': 'NULL',
      'protectedKey': protectedHdr,
    };

    const req: http.HttpRequest = http.createHttp();
    this.activeReq = req;
    let rawResp: string = '';
    try {
      const resp: http.HttpResponse = await req.request(CN_OTA_SERVER_URL, {
        method: http.RequestMethod.POST,
        header: headers,
        extraData: reqBodyStr,
        expectDataType: http.HttpDataType.STRING,
        usingCache: false,
        usingProxy: true,
        connectTimeout: 20000,
        readTimeout: 20000,
      });
      this.checkCancel();
      if (resp.responseCode < 200 || resp.responseCode >= 300) {
        throw new Error(tr(
          `升级包服务器响应异常 (HTTP ${resp.responseCode})，请稍后重试`,
          `Update server returned HTTP ${resp.responseCode}, please try again later`
        ));
      }
      rawResp = typeof resp.result === 'string' ? resp.result : String(resp.result);
    } finally {
      try { req.destroy(); } catch (_e) {}
      if (this.activeReq === req) this.activeReq = undefined;
    }

    const outer: TangoOtaOuterResp = JSON.parse(rawResp) as TangoOtaOuterResp;
    if (outer.responseCode !== undefined && outer.responseCode !== 200) {
      throw new Error(tr(
        '暂未查询到可用升级包，请稍后重试或切换来源',
        'No available update package found, please retry or switch source'
      ));
    }
    if (!outer.body || outer.body.length === 0) {
      throw new Error(tr(
        '升级包响应数据为空，请稍后重试',
        'Empty response from update server, please retry'
      ));
    }
    const encBody: TangoOtaEncBody = JSON.parse(outer.body) as TangoOtaEncBody;
    if (!encBody.cipher || !encBody.iv) {
      throw new Error(tr(
        '升级包信息校验失败，请重试或切换来源',
        'Package info verification failed, please retry or switch source'
      ));
    }
    const decBytes: Uint8Array = await this.aes256Ctr(
      b64.decodeSync(encBody.cipher),
      aesKey,
      b64.decodeSync(encBody.iv),
      true
    );
    const decJson: string = buffer.from(decBytes).toString('utf-8');
    const parsed: TangoOtaPayloadResp = JSON.parse(decJson) as TangoOtaPayloadResp;
    const comps: TangoOtaComponent[] = parsed.components ?? [];
    let otaUrl: string = '';
    for (let i: number = 0; i < comps.length; i++) {
      const pkts: TangoOtaCompPkts | undefined = comps[i].componentPackets;
      if (pkts) {
        const u: string = (pkts.url ?? pkts.manualUrl ?? '').trim();
        if (u.length > 0) {
          otaUrl = u;
          break;
        }
      }
    }
    if (otaUrl.length === 0) {
      throw new Error(tr(
        '暂未找到可用的升级包下载地址，请切换其他来源重试',
        'No download URL available for this preset, please try another source'
      ));
    }
    return {
      url: otaUrl,
      versionName: parsed.versionName ?? parsed.realOtaVersion ?? parsed.otaVersion ?? preset.model,
      androidVersion: parsed.realAndroidVersion ?? parsed.androidVersion ?? '',
    };
  }

  private async resolveOtaRedirect(initialUrl: string): Promise<string> {
    let cur: string = initialUrl;
    for (let hop: number = 0; hop < 10; hop++) {
      this.checkCancel();
      const isCheck: boolean = cur.indexOf('downloadCheck') >= 0;
      const hdrs: Record<string, string> = isCheck
        ? {
            'Accept': '*/*',
            'Accept-Encoding': 'identity',
            'Cache-Control': 'no-cache',
            'userId': 'oplus-ota|16002018',
            'User-Agent': 'okhttp/3.12.12',
          }
        : {
            'Accept': '*/*',
            'Accept-Encoding': 'identity',
            'Cache-Control': 'no-cache',
            'User-Agent': 'Dalvik/2.1.0',
            'Range': 'bytes=0-0',
          };

      const req: http.HttpRequest = http.createHttp();
      this.activeReq = req;
      try {
        const resp: http.HttpResponse = await req.request(cur, {
          method: isCheck ? http.RequestMethod.HEAD : http.RequestMethod.GET,
          header: hdrs,
          expectDataType: http.HttpDataType.ARRAY_BUFFER,
          usingCache: false,
          usingProxy: true,
          maxRedirects: 0,
          connectTimeout: 20000,
          readTimeout: 20000,
        });
        const loc: string = getHeaderCI(resp.header, 'location').trim();
        if ((resp.responseCode === 301 || resp.responseCode === 302 ||
             resp.responseCode === 303 || resp.responseCode === 307 ||
             resp.responseCode === 308) && loc.length > 0) {
          cur = resolveRelativeUrl(cur, loc);
          continue;
        }
        if (loc.length > 0 && resp.responseCode >= 300 && resp.responseCode < 400) {
          cur = resolveRelativeUrl(cur, loc);
          continue;
        }
        return cur;
      } finally {
        try { req.destroy(); } catch (_e) {}
        if (this.activeReq === req) this.activeReq = undefined;
      }
    }
    return cur;
  }

  private async probeRemoteSize(url: string): Promise<number> {
    this.checkCancel();
    const req: http.HttpRequest = http.createHttp();
    this.activeReq = req;
    try {
      const resp: http.HttpResponse = await req.request(url, {
        method: http.RequestMethod.GET,
        header: {
          'Range': 'bytes=0-0',
          'User-Agent': 'Dalvik/2.1.0',
          'Accept-Encoding': 'identity',
        },
        expectDataType: http.HttpDataType.ARRAY_BUFFER,
        usingCache: false,
        usingProxy: true,
        connectTimeout: 20000,
        readTimeout: 20000,
      });
      if (resp.responseCode !== 206 && resp.responseCode !== 200) {
        throw new Error(tr(
          `连接升级包节点失败 (HTTP ${resp.responseCode})`,
          `Failed to connect to package server (HTTP ${resp.responseCode})`
        ));
      }
      const cr: string = getHeaderCI(resp.header, 'content-range');
      const slashIdx: number = cr.lastIndexOf('/');
      if (slashIdx >= 0) {
        const total: number = Number(cr.substring(slashIdx + 1).trim());
        if (total > 0) return total;
      }
      const cl: string = getHeaderCI(resp.header, 'content-length');
      const clNum: number = Number(cl.trim());
      if (clNum > 0) return clNum;
      throw new Error(tr(
        '下载节点暂不支持按需提取，请切换来源重试',
        'Download server does not support on-demand extraction, please switch source'
      ));
    } finally {
      try { req.destroy(); } catch (_e) {}
      if (this.activeReq === req) this.activeReq = undefined;
    }
  }

  private async httpRangeRead(url: string, totalSize: number, offset: number, length: number): Promise<Uint8Array> {
    this.checkCancel();
    if (length <= 0) return new Uint8Array(0);
    const end: number = Math.min(offset + length - 1, totalSize - 1);
    const req: http.HttpRequest = http.createHttp();
    this.activeReq = req;
    try {
      const resp: http.HttpResponse = await req.request(url, {
        method: http.RequestMethod.GET,
        header: {
          'Range': `bytes=${offset}-${end}`,
          'User-Agent': 'Dalvik/2.1.0',
          'Accept-Encoding': 'identity',
        },
        expectDataType: http.HttpDataType.ARRAY_BUFFER,
        maxLimit: 24 * 1024 * 1024,
        usingCache: false,
        usingProxy: true,
        connectTimeout: 25000,
        readTimeout: 30000,
      });
      this.checkCancel();
      if (resp.responseCode !== 206 && resp.responseCode !== 200) {
        throw new Error(tr(
          `拉取升级包数据失败 (HTTP ${resp.responseCode})`,
          `Failed to fetch package data (HTTP ${resp.responseCode})`
        ));
      }
      const ab: ArrayBuffer = resp.result as ArrayBuffer;
      const u8: Uint8Array = new Uint8Array(ab);
      this.fetchedBytes += u8.length;
      this.rangeReqs += 1;
      return u8;
    } finally {
      try { req.destroy(); } catch (_e) {}
      if (this.activeReq === req) this.activeReq = undefined;
    }
  }

  private async findZipPayloadOffset(url: string, fileSize: number): Promise<TangoOtaZipEntryLoc> {
    const tailLen: number = Math.min(65536 + 22, fileSize);
    const tailOff: number = fileSize - tailLen;
    const tail: Uint8Array = await this.httpRangeRead(url, fileSize, tailOff, tailLen);

    let eocdPos: number = -1;
    for (let i: number = tail.length - 22; i >= 0; i--) {
      if (tail[i] === 0x50 && tail[i + 1] === 0x4B && tail[i + 2] === 0x05 && tail[i + 3] === 0x06) {
        eocdPos = i;
        break;
      }
    }
    if (eocdPos < 0) {
      throw new Error(tr('升级包校验失败，请重试或更换镜像源', 'Package verification failed, please retry or switch mirror'));
    }

    let cdSize: number = readU32LE(tail, eocdPos + 12);
    let cdOffset: number = readU32LE(tail, eocdPos + 16);

    if (cdOffset === 0xFFFFFFFF || cdSize === 0xFFFFFFFF) {
      let locPos: number = -1;
      for (let i: number = eocdPos - 20; i >= 0; i--) {
        if (tail[i] === 0x50 && tail[i + 1] === 0x4B && tail[i + 2] === 0x06 && tail[i + 3] === 0x07) {
          locPos = i;
          break;
        }
      }
      if (locPos < 0) {
        throw new Error(tr('升级包校验失败，请重试或更换镜像源', 'Package verification failed, please retry or switch mirror'));
      }
      const z64Off: number = readU64LE(tail, locPos + 8);
      const z64: Uint8Array = await this.httpRangeRead(url, fileSize, z64Off, 56);
      if (z64[0] !== 0x50 || z64[1] !== 0x4B || z64[2] !== 0x06 || z64[3] !== 0x06) {
        throw new Error(tr('升级包校验失败，请重试或更换镜像源', 'Package verification failed, please retry or switch mirror'));
      }
      cdSize = readU64LE(z64, 40);
      cdOffset = readU64LE(z64, 48);
    }

    const cd: Uint8Array = await this.httpRangeRead(url, fileSize, cdOffset, cdSize);
    let pos: number = 0;
    while (pos + 46 <= cd.length) {
      if (cd[pos] !== 0x50 || cd[pos + 1] !== 0x4B || cd[pos + 2] !== 0x01 || cd[pos + 3] !== 0x02) {
        break;
      }
      const method: number = readU16LE(cd, pos + 10);
      let compSz: number = readU32LE(cd, pos + 20);
      let uncompSz: number = readU32LE(cd, pos + 24);
      const nameLen: number = readU16LE(cd, pos + 28);
      const extraLen: number = readU16LE(cd, pos + 30);
      const cmtLen: number = readU16LE(cd, pos + 32);
      let lhOff: number = readU32LE(cd, pos + 42);
      const name: string = buffer.from(cd.subarray(pos + 46, pos + 46 + nameLen)).toString('utf-8');
      const extraStart: number = pos + 46 + nameLen;
      const extraEnd: number = extraStart + extraLen;

      if (lhOff === 0xFFFFFFFF || compSz === 0xFFFFFFFF || uncompSz === 0xFFFFFFFF) {
        let ep: number = extraStart;
        while (ep + 4 <= extraEnd) {
          const hid: number = readU16LE(cd, ep);
          const hsz: number = readU16LE(cd, ep + 2);
          if (hid === 0x0001) {
            let zp: number = ep + 4;
            const zEnd: number = ep + 4 + hsz;
            if (uncompSz === 0xFFFFFFFF && zp + 8 <= zEnd) {
              uncompSz = readU64LE(cd, zp);
              zp += 8;
            }
            if (compSz === 0xFFFFFFFF && zp + 8 <= zEnd) {
              compSz = readU64LE(cd, zp);
              zp += 8;
            }
            if (lhOff === 0xFFFFFFFF && zp + 8 <= zEnd) {
              lhOff = readU64LE(cd, zp);
              zp += 8;
            }
            break;
          }
          ep += 4 + hsz;
        }
      }

      if (name === 'payload.bin') {
        if (method !== 0) {
          throw new Error(tr('该升级包格式暂不支持按需提取，请切换其他来源重试', 'This package format does not support on-demand extraction, please switch source'));
        }
        const lh: Uint8Array = await this.httpRangeRead(url, fileSize, lhOff, 30);
        if (lh[0] !== 0x50 || lh[1] !== 0x4B || lh[2] !== 0x03 || lh[3] !== 0x04) {
          throw new Error(tr('升级包校验失败，请重试或更换镜像源', 'Package verification failed, please retry or switch mirror'));
        }
        const lnLen: number = readU16LE(lh, 26);
        const leLen: number = readU16LE(lh, 28);
        return { dataOffset: lhOff + 30 + lnLen + leLen, size: uncompSz };
      }
      pos += 46 + nameLen + extraLen + cmtLen;
    }
    throw new Error(tr('升级包校验失败，请重试或更换镜像源', 'Package verification failed, please retry or switch mirror'));
  }

  public async fetchAndInstallFromOta(
    preset: TangoOtaPreset,
    filesDir: string,
    onProgress: (p: TangoOtaProgress) => void
  ): Promise<string> {
    if (this.busy) {
      return `ERR:${tr('已有正在进行的获取任务', 'A fetch task is already in progress')}`;
    }
    this.busy = true;
    this.cancelRequested = false;
    this.fetchedBytes = 0;
    this.rangeReqs = 0;

    const emit = (phase: string, percent: number, detail: string): void => {
      onProgress({
        phase: phase,
        percent: percent,
        fetchedMb: this.fetchedBytes / (1024 * 1024),
        detail: detail,
      });
    };

    try {
      emit(
        'query',
        5,
        tr(`正在查询 ${preset.model} 最新官方升级包...`, `Querying latest official update package (${preset.model})...`)
      );
      const qRes: TangoOtaQueryResult = await this.queryOplusCnOta(preset);
      emit(
        'query',
        12,
        tr(`已匹配系统版本 ${qRes.versionName}，正在连接高速节点...`, `Matched version ${qRes.versionName}, connecting to download node...`)
      );

      const directUrl: string = await this.resolveOtaRedirect(qRes.url);
      const totalSize: number = await this.probeRemoteSize(directUrl);

      emit('manifest', 20, tr('正在解析系统升级包清单...', 'Parsing OTA package manifest...'));
      const payloadLoc: TangoOtaZipEntryLoc = await this.findZipPayloadOffset(directUrl, totalSize);
      const pHdr: Uint8Array = await this.httpRangeRead(directUrl, totalSize, payloadLoc.dataOffset, 24);
      if (pHdr[0] !== 0x43 || pHdr[1] !== 0x72 || pHdr[2] !== 0x41 || pHdr[3] !== 0x55) {
        throw new Error(tr('升级包校验失败，请重试或更换镜像源', 'Package verification failed, please retry or switch mirror'));
      }
      const manifestSz: number = readU64BE(pHdr, 12);
      const sigSz: number = readU32BE(pHdr, 20);
      const manifestBytes: Uint8Array = await this.httpRangeRead(
        directUrl,
        totalSize,
        payloadLoc.dataOffset + 24,
        manifestSz
      );
      const blobBase: number = payloadLoc.dataOffset + 24 + manifestSz + sigSz;
      const partInfo: TangoOtaPartManifest = parseSystemExtManifest(manifestBytes);

      // Build sorted span index for lazy block reads
      const spans: TangoOtaSpan[] = [];
      for (let i: number = 0; i < partInfo.ops.length; i++) {
        const op: TangoOtaInstallOp = partInfo.ops[i];
        let inOp: number = 0;
        for (let j: number = 0; j < op.extents.length; j++) {
          const ext: TangoOtaExtent = op.extents[j];
          spans.push({
            startBlock: ext.startBlock,
            endBlock: ext.startBlock + ext.numBlocks,
            opIdx: i,
            inOpBlock: inOp,
          });
          inOp += ext.numBlocks;
        }
      }
      spans.sort((a: TangoOtaSpan, b: TangoOtaSpan): number => a.startBlock - b.startBlock);

      const opCache: Map<number, Uint8Array> = new Map<number, Uint8Array>();
      const bs: number = partInfo.blockSize;

      const fetchOp = async (opIdx: number): Promise<Uint8Array> => {
        const cached: Uint8Array | undefined = opCache.get(opIdx);
        if (cached !== undefined) return cached;
        const op: TangoOtaInstallOp = partInfo.ops[opIdx];
        let totalBlocks: number = 0;
        for (let k: number = 0; k < op.extents.length; k++) {
          totalBlocks += op.extents[k].numBlocks;
        }
        const rawLen: number = totalBlocks * bs;
        let outBytes: Uint8Array;
        if (op.opType === 6) {
          outBytes = new Uint8Array(rawLen);
        } else {
          const blob: Uint8Array = await this.httpRangeRead(
            directUrl,
            totalSize,
            blobBase + op.dataOffset,
            op.dataLength
          );
          if (op.opType === 0) {
            outBytes = blob;
          } else if (op.opType === 8) {
            const copyAb: ArrayBuffer = blob.buffer.slice(blob.byteOffset, blob.byteOffset + blob.byteLength);
            const decAb: ArrayBuffer = await native.decompressXzAsync(copyAb);
            outBytes = new Uint8Array(decAb);
          } else {
            throw new Error(tr('该升级包格式暂不支持按需提取，请切换其他预设重试', 'This package format is not supported, please switch preset and retry'));
          }
        }
        if (outBytes.length < rawLen) {
          const padded: Uint8Array = new Uint8Array(rawLen);
          padded.set(outBytes, 0);
          outBytes = padded;
        }
        if (opCache.size > 24) {
          opCache.clear();
        }
        opCache.set(opIdx, outBytes);
        return outBytes;
      };

      const findSpanIdx = (blk: number): number => {
        let lo: number = 0;
        let hi: number = spans.length;
        while (lo < hi) {
          const mid: number = (lo + hi) >>> 1;
          if (spans[mid].startBlock <= blk) {
            lo = mid + 1;
          } else {
            hi = mid;
          }
        }
        return lo - 1;
      };

      const partRead = async (offset: number, length: number): Promise<Uint8Array> => {
        if (length <= 0) return new Uint8Array(0);
        const result: Uint8Array = new Uint8Array(length);
        let dstOff: number = 0;
        let cur: number = offset;
        let rem: number = length;
        while (rem > 0) {
          const blk: number = Math.floor(cur / bs);
          const offInBlk: number = cur - blk * bs;
          const take: number = Math.min(rem, bs - offInBlk);
          const sIdx: number = findSpanIdx(blk);
          if (sIdx >= 0) {
            const sp: TangoOtaSpan = spans[sIdx];
            if (blk < sp.endBlock) {
              const opBytes: Uint8Array = await fetchOp(sp.opIdx);
              const relBlk: number = sp.inOpBlock + (blk - sp.startBlock);
              const start: number = relBlk * bs + offInBlk;
              result.set(opBytes.subarray(start, start + take), dstOff);
            }
          }
          dstOff += take;
          cur += take;
          rem -= take;
        }
        return result;
      };

      // EROFS superblock & directory walk
      emit('erofs', 45, tr('正在定位 32 位加速组件...', 'Locating 32-bit accelerator...'));
      const sb: Uint8Array = await partRead(1024, 128);
      const erofsMagic: number = readU32LE(sb, 0);
      if (erofsMagic !== 0xE0F5E1E2) {
        throw new Error(tr('升级包格式暂不兼容，请切换其他预设重试', 'Incompatible package format, please switch preset and retry'));
      }
      const blkszBits: number = sb[12];
      const erofsBlksz: number = 1 << blkszBits;
      const rootNid: number = readU16LE(sb, 14);
      const metaBlkAddr: number = readU32LE(sb, 40);

      const readInode = async (nid: number): Promise<TangoOtaErofsInode> => {
        const off: number = metaBlkAddr * erofsBlksz + nid * 32;
        const raw: Uint8Array = await partRead(off, 64);
        const iFormat: number = readU16LE(raw, 0);
        const version: number = iFormat & 1;
        const layout: number = (iFormat >>> 1) & 7;
        const iXattrIcount: number = readU16LE(raw, 2);
        const iMode: number = readU16LE(raw, 4);
        const xattrSize: number = iXattrIcount === 0 ? 0 : (12 + (iXattrIcount - 1) * 4);
        let iSize: number = 0;
        let iU: number = 0;
        let inodeSz: number = 32;
        if (version === 0) {
          iSize = readU32LE(raw, 8);
          iU = readU32LE(raw, 16);
          inodeSz = 32;
        } else {
          iSize = readU64LE(raw, 8);
          iU = readU32LE(raw, 24);
          inodeSz = 64;
        }
        return {
          nid: nid,
          off: off,
          layout: layout,
          mode: iMode,
          size: iSize,
          iU: iU,
          tailOff: off + inodeSz + xattrSize,
        };
      };

      const decodeBits = (data: Uint8Array, bitPos: number, width: number): number => {
        const byteI: number = bitPos >>> 3;
        const bitI: number = bitPos & 7;
        const b0: number = byteI < data.length ? data[byteI] : 0;
        const b1: number = byteI + 1 < data.length ? data[byteI + 1] : 0;
        const b2: number = byteI + 2 < data.length ? data[byteI + 2] : 0;
        const b3: number = byteI + 3 < data.length ? data[byteI + 3] : 0;
        const val: number = ((b0 | (b1 << 8) | (b2 << 16) | (b3 << 24)) >>> 0);
        return (val >>> bitI) & ((1 << width) - 1);
      };

      const decodeCompactLClusters = async (
        hdrOff: number,
        nLc: number,
        compacted2b: boolean,
        lcBits: number
      ): Promise<TangoOtaLCluster[]> => {
        const pos: number = hdrOff + 8;
        const buf: Uint8Array = await partRead(pos, nLc * 4 + 128);
        const entryBits: number = lcBits + 2;
        const loMask: number = (1 << lcBits) - 1;
        const packs: TangoOtaCompactPack[] = [];
        let off: number = 0;
        let rem: number = nLc;
        while (rem > 0) {
          const absOff: number = pos + off;
          if (compacted2b && (absOff % 32 === 0) && rem >= 16) {
            const packBlk: number = readU32LE(buf, off + 28);
            const entBytes: Uint8Array = buf.subarray(off, off + 28);
            const ents: TangoOtaCompactEnt[] = [];
            for (let k: number = 0; k < 16; k++) {
              const v: number = decodeBits(entBytes, k * entryBits, entryBits);
              ents.push({ ltype: (v >>> lcBits) & 3, cofs: v & loMask });
            }
            packs.push({ ents: ents, blkaddr: packBlk });
            off += 32;
            rem -= 16;
          } else {
            const cnt: number = Math.min(2, rem);
            const packBlk: number = readU32LE(buf, off + 4);
            const ents: TangoOtaCompactEnt[] = [];
            for (let k: number = 0; k < cnt; k++) {
              const v: number = readU16LE(buf, off + k * 2);
              ents.push({ ltype: (v >>> lcBits) & 3, cofs: v & loMask });
            }
            packs.push({ ents: ents, blkaddr: packBlk });
            off += 8;
            rem -= cnt;
          }
        }
        const flat: TangoOtaCompactEnt[] = [];
        for (let pi: number = 0; pi < packs.length; pi++) {
          const pe: TangoOtaCompactEnt[] = packs[pi].ents;
          for (let ei: number = 0; ei < pe.length; ei++) {
            flat.push(pe[ei]);
          }
        }
        const res: TangoOtaLCluster[] = [];
        let curBlk: number = packs.length > 0 ? packs[0].blkaddr : 0;
        for (let idx: number = 0; idx < flat.length && res.length < nLc; idx++) {
          const lt: number = flat[idx].ltype;
          const cofs: number = flat[idx].cofs;
          if (lt === 0 || lt === 1 || lt === 3) {
            let pblks: number = 1;
            if (idx + 1 < flat.length && flat[idx + 1].ltype === 2 && (flat[idx + 1].cofs & 0x800) !== 0) {
              pblks = flat[idx + 1].cofs & 0x7FF;
              if (pblks === 0) pblks = 1;
            }
            res.push({ ltype: lt, cofs: cofs, blkaddr: curBlk, pblks: pblks });
            curBlk += pblks;
          } else {
            res.push({ ltype: lt, cofs: cofs, blkaddr: 0, pblks: 0 });
          }
        }
        return res;
      };

      const readErofsFile = async (ino: TangoOtaErofsInode, trackProgress: boolean): Promise<Uint8Array> => {
        if (ino.size === 0) return new Uint8Array(0);
        if (ino.layout === 0) {
          return await partRead(ino.iU * erofsBlksz, ino.size);
        }
        if (ino.layout === 2) {
          const fullBlks: number = Math.floor(ino.size / erofsBlksz);
          const tail: number = ino.size % erofsBlksz;
          const out: Uint8Array = new Uint8Array(ino.size);
          if (fullBlks > 0) {
            const head: Uint8Array = await partRead(ino.iU * erofsBlksz, fullBlks * erofsBlksz);
            out.set(head, 0);
          }
          if (tail > 0) {
            const tailBytes: Uint8Array = await partRead(ino.tailOff, tail);
            out.set(tailBytes, fullBlks * erofsBlksz);
          }
          return out;
        }
        if (ino.layout !== 1 && ino.layout !== 3) {
          throw new Error(tr('升级包格式暂不兼容，请切换其他预设重试', 'Incompatible package format, please switch preset and retry'));
        }
        const hdrOff: number = (ino.tailOff + 3) & ~3;
        const nLclusters: number = Math.floor((ino.size + erofsBlksz - 1) / erofsBlksz);
        const idxMeta: Uint8Array = await partRead(hdrOff, 8 + nLclusters * 8 + 64);
        const hAdvise: number = readU16LE(idxMeta, 4);
        const hAlgType: number = idxMeta[6];
        const hClusterBits: number = idxMeta[7];
        const lclusterBits: number = blkszBits + (hClusterBits & 7);
        const lclusterSz: number = 1 << lclusterBits;
        const algHead1: number = hAlgType & 0x0F;
        const isCompact: boolean = (ino.layout === 3);
        const compacted2b: boolean = (hAdvise & 1) !== 0;

        let lclusters: TangoOtaLCluster[] = [];
        if (!isCompact) {
          const base: number = ((hdrOff + 8 + 7) & ~7) - hdrOff;
          for (let i: number = 0; i < nLclusters; i++) {
            const diAdvise: number = readU16LE(idxMeta, base + i * 8);
            const diCofs: number = readU16LE(idxMeta, base + i * 8 + 2);
            const diU: number = readU32LE(idxMeta, base + i * 8 + 4);
            lclusters.push({ ltype: diAdvise & 3, cofs: diCofs, blkaddr: diU, pblks: 1 });
          }
        } else {
          lclusters = await decodeCompactLClusters(hdrOff, nLclusters, compacted2b, lclusterBits);
        }

        const out: Uint8Array = new Uint8Array(ino.size);
        let i: number = 0;
        let lastPct: number = 60;
        while (i < lclusters.length) {
          this.checkCancel();
          const lc: TangoOtaLCluster = lclusters[i];
          if (lc.ltype === 0) {
            const raw: Uint8Array = await partRead(lc.blkaddr * erofsBlksz, lc.pblks * erofsBlksz);
            const dst: number = i * lclusterSz + lc.cofs;
            let j: number = i + 1;
            while (j < lclusters.length && lclusters[j].ltype === 2) j++;
            const endOut: number = Math.min(ino.size, j * lclusterSz + (j < lclusters.length ? lclusters[j].cofs : 0));
            const want: number = endOut - dst;
            if (want > 0) {
              out.set(raw.subarray(0, Math.min(want, raw.length)), dst);
            }
            i = j;
          } else if (lc.ltype === 1 || lc.ltype === 3) {
            let j: number = i + 1;
            while (j < lclusters.length && lclusters[j].ltype === 2) j++;
            const startOut: number = i * lclusterSz + lc.cofs;
            const endOut: number = Math.min(ino.size, j * lclusterSz + (j < lclusters.length ? lclusters[j].cofs : 0));
            const want: number = endOut - startOut;
            if (want > 0) {
              const comp: Uint8Array = await partRead(lc.blkaddr * erofsBlksz, lc.pblks * erofsBlksz);
              let nz: number = 0;
              while (nz < comp.length && comp[nz] === 0) nz++;
              const alg: number = lc.ltype === 1 ? algHead1 : ((hAlgType >>> 4) & 0x0F);
              if (alg !== 0) {
                throw new Error(tr('升级包压缩格式暂不兼容，请切换其他预设重试', 'Incompatible package compression, please switch preset and retry'));
              }
              const decomp: Uint8Array = lz4DecompressBlock(comp.subarray(nz), want);
              const take: number = Math.min(want, decomp.length);
              out.set(decomp.subarray(0, take), startOut);
            }
            i = j;
          } else {
            i++;
          }
          if (trackProgress && lclusters.length > 0) {
            const pct: number = Math.min(92, 60 + Math.floor((i * 32) / lclusters.length));
            if (pct > lastPct) {
              lastPct = pct;
              emit('extract', pct, tr(`正在提取 32 位加速组件 (${pct}%)...`, `Extracting 32-bit accelerator (${pct}%)...`));
            }
          }
        }
        return out;
      };

      const listErofsDir = async (nid: number): Promise<TangoOtaErofsDirEntry[]> => {
        const ino: TangoOtaErofsInode = await readInode(nid);
        const data: Uint8Array = await readErofsFile(ino, false);
        const entries: TangoOtaErofsDirEntry[] = [];
        let pos: number = 0;
        while (pos < data.length) {
          const endBlk: number = Math.min(pos + erofsBlksz, data.length);
          const blk: Uint8Array = data.subarray(pos, endBlk);
          if (blk.length < 12) break;
          const firstNameOff: number = readU16LE(blk, 8);
          if (firstNameOff < 12 || firstNameOff > blk.length) break;
          const nDirents: number = Math.floor(firstNameOff / 12);
          for (let k: number = 0; k < nDirents; k++) {
            const dNid: number = readU64LE(blk, k * 12);
            const dNameOff: number = readU16LE(blk, k * 12 + 8);
            const dFtype: number = blk[k * 12 + 10];
            const nextOff: number = (k + 1 < nDirents) ? readU16LE(blk, (k + 1) * 12 + 8) : blk.length;
            let nameEnd: number = dNameOff;
            while (nameEnd < nextOff && blk[nameEnd] !== 0) nameEnd++;
            if (nameEnd > dNameOff) {
              const nm: string = buffer.from(blk.subarray(dNameOff, nameEnd)).toString('utf-8');
              entries.push({ name: nm, nid: dNid, ftype: dFtype });
            }
          }
          pos += erofsBlksz;
        }
        return entries;
      };

      const lookupPath = async (relParts: string[]): Promise<TangoOtaErofsInode> => {
        let curNid: number = rootNid;
        for (let p: number = 0; p < relParts.length; p++) {
          const ents: TangoOtaErofsDirEntry[] = await listErofsDir(curNid);
          let foundNid: number = -1;
          for (let e: number = 0; e < ents.length; e++) {
            if (ents[e].name === relParts[p]) {
              foundNid = ents[e].nid;
              break;
            }
          }
          if (foundNid < 0) {
            throw new Error(tr(
              '该升级包中未包含 32 位加速组件，请切换其他预设重试',
              '32-bit accelerator not found in this package, please switch preset and retry'
            ));
          }
          curNid = foundNid;
        }
        return await readInode(curNid);
      };

      const tangoIno: TangoOtaErofsInode = await lookupPath(['bin', 'tango_translator']);
      emit(
        'extract',
        60,
        tr(
          `已定位 32 位加速组件（约 ${(tangoIno.size / 1024).toFixed(0)} KB），正在提取...`,
          `Located 32-bit accelerator (~${(tangoIno.size / 1024).toFixed(0)} KB), extracting...`
        )
      );
      const tangoBytes: Uint8Array = await readErofsFile(tangoIno, true);

      emit('install', 95, tr('正在校验并安装 32 位加速组件...', 'Verifying and installing 32-bit accelerator...'));
      const transDir: string = `${filesDir}/translators`;
      native.ensureDir(transDir);
      const tmpPath: string = `${transDir}/.ota_tango_${Date.now()}.bin`;
      const f: fileIo.File = fileIo.openSync(
        tmpPath,
        fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC | fileIo.OpenMode.WRITE_ONLY
      );
      try {
        const writeAb: ArrayBuffer = tangoBytes.buffer.slice(
          tangoBytes.byteOffset,
          tangoBytes.byteOffset + tangoBytes.byteLength
        );
        fileIo.writeSync(f.fd, writeAb);
      } finally {
        try { fileIo.closeSync(f); } catch (_e) {}
      }

      let instRes: string = '';
      try {
        instRes = await native.installArm32TranslatorAsync(filesDir, tmpPath, 'tango_translator');
      } finally {
        try { fileIo.unlinkSync(tmpPath); } catch (_e) {}
      }

      if (!instRes.startsWith('OK:')) {
        emit('error', 0, instRes.replace('ERR:', ''));
        return instRes;
      }

      const mbStr: string = (this.fetchedBytes / (1024 * 1024)).toFixed(2);
      emit(
        'done',
        100,
        tr(`获取并安装完成（仅消耗约 ${mbStr} MB 流量）`, `Downloaded and installed (only ${mbStr} MB transferred)`)
      );
      return instRes;
    } catch (e) {
      const msg: string = formatOtaErr(e);
      if (this.cancelRequested || msg === 'CANCELLED') {
        emit('cancelled', 0, tr('已取消在线获取', 'Download cancelled'));
        return 'CANCELLED';
      }
      emit('error', 0, msg);
      return `ERR:${msg}`;
    } finally {
      this.busy = false;
      this.activeReq = undefined;
    }
  }
}

export const tangoOtaFetcher: TangoOtaFetcherService = new TangoOtaFetcherService();
