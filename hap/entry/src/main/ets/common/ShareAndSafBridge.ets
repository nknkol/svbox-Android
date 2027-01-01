import { common, Want } from '@kit.AbilityKit';
import { buffer } from '@kit.ArkTS';
import { uniformTypeDescriptor as utd } from '@kit.ArkData';
import { fileIo as fs, fileUri } from '@kit.CoreFileKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { systemShare } from '@kit.ShareKit';
import { pasteboard } from '@kit.BasicServicesKit';
import native from 'libentry.so';
import { daemonClient } from './DaemonClient';
import { getAppLang, tr } from './I18n';
import {
  buildAndroidMediaScanCmd,
  copyUriToLocalFile,
  exportFileViaPicker,
  importMultipleFilesToDir,
  pickPhotosToDir,
  resolveBestShareDir
} from './UserDirHelper';
import { DeviceInstance, GlobalSettings, instanceManager } from '../model/InstanceModel';

const TAG: string = 'SvboxShareSaf';

interface BridgeShareFile {
  rel?: string;
  name?: string;
  mime?: string;
}

interface BridgeSharePayload {
  reqId?: string;
  mime?: string;
  title?: string;
  text?: string;
  files?: BridgeShareFile[];
}

interface BridgePickPayload {
  reqId?: string;
  mode?: string;
  mime?: string;
  multi?: boolean;
  maxCount?: number;
}

interface BridgeSavePayload {
  reqId?: string;
  rel?: string;
  name?: string;
  mime?: string;
}

let gPrimaryCtx: common.UIAbilityContext | undefined = undefined;
let gActiveCtx: common.UIAbilityContext | undefined = undefined;
const gHandledReqs: Set<string> = new Set<string>();
const gAppliedSafKey: Map<string, string> = new Map<string, string>();

export function registerPrimaryBridgeContext(ctx: common.UIAbilityContext): void {
  gPrimaryCtx = ctx;
  if (!gActiveCtx) {
    gActiveCtx = ctx;
  }
}

export function registerActiveBridgeContext(ctx: common.UIAbilityContext): void {
  gActiveCtx = ctx;
}

export function getActiveBridgeContext(): common.UIAbilityContext | undefined {
  return gActiveCtx ?? gPrimaryCtx;
}

/**
 * Exact TypeScript equivalent of C++ SanitizeInstanceTag() in android_runtime.cpp.
 */
export function sanitizeInstanceTag(raw: string): string {
  let out: string = '';
  for (let i: number = 0; i < raw.length; i++) {
    const code: number = raw.charCodeAt(i);
    if ((code >= 97 && code <= 122) || (code >= 65 && code <= 90) ||
        (code >= 48 && code <= 57) || code === 95 || code === 45) {
      out += raw.charAt(i);
    }
  }
  if (out.length === 0) return 'inst_0';
  if (out.length <= 20) return out;
  let h: number = 2166136261;
  for (let i: number = 0; i < out.length; i++) {
    h ^= out.charCodeAt(i);
    h = Math.imul(h, 16777619) >>> 0;
  }
  const hex: string = (h >>> 0).toString(16).padStart(8, '0');
  const tail: string = out.substring(out.length - 8);
  return `i_${hex}_${tail}`;
}

export function resolveBridgeHostDir(instanceId: string): string {
  const tempDir: string = AppStorage.get<string>('sandboxTempDir') ?? '/data/storage/el2/base/haps/entry/temp';
  const tag: string = sanitizeInstanceTag(instanceId);
  return `${tempDir}/svbox-inst-${tag}/ipc/host_bridge`;
}

export function resetSafBridgeCache(instanceId?: string): void {
  if (instanceId && instanceId.length > 0) {
    gAppliedSafKey.delete(instanceId);
  } else {
    gAppliedSafKey.clear();
  }
}

export function syncSafBridgeForInstance(instanceId: string, enabled: boolean, force: boolean = false): void {
  if (instanceId.length === 0 || !daemonClient.isRunning(instanceId)) return;
  const pid: number = daemonClient.getStatus(instanceId, false).pid;
  const key: string = `${pid}:${enabled ? 1 : 0}`;
  if (!force && gAppliedSafKey.get(instanceId) === key) return;
  gAppliedSafKey.set(instanceId, key);
  native.daemonWmRpcAsync(instanceId, `SET_SAF_BRIDGE ${enabled ? 1 : 0}`, 4000).catch((err: Error) => {
    hilog.warn(0x0000, TAG, 'SET_SAF_BRIDGE failed for %{public}s: %{public}s', instanceId, String(err));
  });
}

export function syncSafBridgeForAllRunning(enabled: boolean): void {
  const list = daemonClient.listRunning();
  for (let i: number = 0; i < list.length; i++) {
    if (list[i].running && list[i].wmAgentReady) {
      syncSafBridgeForInstance(list[i].instanceId, enabled, true);
    }
  }
}

function decodeBase64Json(b64: string): string {
  try {
    return buffer.from(b64, 'base64').toString('utf-8');
  } catch (_e) {
    return '';
  }
}

function markReqHandled(key: string): boolean {
  if (gHandledReqs.has(key)) return false;
  gHandledReqs.add(key);
  if (gHandledReqs.size > 200) {
    gHandledReqs.clear();
    gHandledReqs.add(key);
  }
  return true;
}

function resolveUtdForFile(fileName: string, mime: string): string {
  try {
    const dot: number = fileName.lastIndexOf('.');
    if (dot >= 0 && dot + 1 < fileName.length) {
      const ext: string = fileName.substring(dot).toLowerCase();
      const byExt: string = utd.getUniformDataTypeByFilenameExtension(ext);
      if (byExt && byExt.length > 0) {
        return byExt;
      }
    }
  } catch (_e) {
  }
  try {
    if (mime && mime.length > 0 && mime !== '*/*') {
      const byMime: string = utd.getUniformDataTypeByMIMEType(mime);
      if (byMime && byMime.length > 0) {
        return byMime;
      }
    }
  } catch (_e) {
  }
  const low: string = mime.toLowerCase();
  if (low.startsWith('image/')) return utd.UniformDataType.IMAGE;
  if (low.startsWith('video/')) return utd.UniformDataType.VIDEO;
  if (low.startsWith('audio/')) return utd.UniformDataType.AUDIO;
  if (low.startsWith('text/')) return utd.UniformDataType.PLAIN_TEXT;
  return utd.UniformDataType.FILE;
}

function safeReqId(raw: string | undefined): string {
  const s: string = (raw ?? '').trim();
  if (s.length === 0 || s.length > 64) return '';
  return /^[A-Za-z0-9_-]+$/.test(s) ? s : '';
}

function safeCleanRel(rel: string): string {
  if (rel.length === 0 || rel.includes('..') || rel.includes('\\') ||
      rel.includes('\0') || rel.startsWith('/')) {
    return '';
  }
  return rel;
}

function resolveSafeBridgeFile(bridgeDir: string, rawRel: string): string {
  const rel: string = safeCleanRel(rawRel);
  if (rel.length === 0) return '';
  const segs: string[] = rel.split('/');
  let cur: string = bridgeDir;
  for (let i: number = 0; i < segs.length; i++) {
    const seg: string = segs[i];
    if (seg.length === 0 || seg === '.' || seg === '..') return '';
    cur = `${cur}/${seg}`;
    try {
      const st: fs.Stat = fs.lstatSync(cur);
      if (st.isSymbolicLink()) {
        hilog.warn(0x0000, TAG, 'Blocked symlink in host_bridge path: %{public}s', rel);
        return '';
      }
      if (i + 1 === segs.length && !st.isFile()) {
        return '';
      }
    } catch (_e) {
      return '';
    }
  }
  return cur;
}

function sanitizeIncomingFileName(raw: string, fallback: string): string {
  let s: string = raw.trim();
  try {
    s = decodeURIComponent(s);
  } catch (_e) {
  }
  const slash: number = Math.max(s.lastIndexOf('/'), s.lastIndexOf('\\'));
  if (slash >= 0 && slash + 1 < s.length) {
    s = s.substring(slash + 1);
  }
  const cleaned: string = s.replace(/[/\\:*?"<>|]/g, '_').replace(/^\.+/, '').trim();
  return cleaned.length > 0 ? cleaned : fallback;
}

/**
 * Android ACTION_SEND / ACTION_SEND_MULTIPLE -> HarmonyOS native System Share sheet.
 */
export async function handleHostShareEvent(instanceId: string, b64Json: string): Promise<void> {
  const ctx: common.UIAbilityContext | undefined = getActiveBridgeContext();
  if (!ctx) {
    hilog.warn(0x0000, TAG, 'handleHostShareEvent: no active UIAbilityContext');
    return;
  }
  const raw: string = decodeBase64Json(b64Json);
  if (raw.length === 0) return;
  let payload: BridgeSharePayload;
  try {
    payload = JSON.parse(raw) as BridgeSharePayload;
  } catch (e) {
    hilog.error(0x0000, TAG, 'handleHostShareEvent parse error: %{public}s', String(e));
    return;
  }
  const reqId: string = safeReqId(payload.reqId) || String(Date.now());
  if (!markReqHandled(`share_${reqId}`)) return;

  const bridgeDir: string = resolveBridgeHostDir(instanceId);
  const files: BridgeShareFile[] = Array.isArray(payload.files) ? payload.files : [];
  const text: string = (payload.text ?? '').trim();
  const title: string = (payload.title ?? '').trim();

  let sharedData: systemShare.SharedData | undefined = undefined;
  let recordCount: number = 0;

  for (let i: number = 0; i < files.length; i++) {
    const f: BridgeShareFile = files[i];
    const hostPath: string = resolveSafeBridgeFile(bridgeDir, f.rel ?? '');
    if (hostPath.length === 0) continue;
    try {
      const uriStr: string = fileUri.getUriFromPath(hostPath);
      const name: string = f.name && f.name.length > 0 ? f.name : `file_${i}`;
      const mime: string = f.mime ?? '*/*';
      const rec: systemShare.SharedRecord = {
        utd: resolveUtdForFile(name, mime),
        uri: uriStr,
        title: title.length > 0 ? title : name,
      };
      if (!sharedData) {
        sharedData = new systemShare.SharedData(rec);
      } else {
        sharedData.addRecord(rec);
      }
      recordCount += 1;
    } catch (e) {
      hilog.warn(0x0000, TAG, 'handleHostShareEvent skip file %{public}s: %{public}s', hostPath, String(e));
    }
  }

  if (!sharedData && text.length > 0) {
    const isUrl: boolean = text.startsWith('http://') || text.startsWith('https://');
    const rec: systemShare.SharedRecord = {
      utd: isUrl ? utd.UniformDataType.HYPERLINK : utd.UniformDataType.PLAIN_TEXT,
      content: text,
      title: title.length > 0 ? title : (text.length > 48 ? text.substring(0, 48) : text),
    };
    sharedData = new systemShare.SharedData(rec);
    recordCount = 1;
  }

  if (!sharedData) return;

  try {
    const controller: systemShare.ShareController = new systemShare.ShareController(sharedData);
    await controller.show(ctx, {
      previewMode: systemShare.SharePreviewMode.DEFAULT,
      selectionMode: recordCount > 1 ? systemShare.SelectionMode.BATCH : systemShare.SelectionMode.SINGLE,
    });
    hilog.info(0x0000, TAG, 'System share sheet opened for reqId=%{public}s records=%{public}d', reqId, recordCount);
  } catch (e) {
    hilog.error(0x0000, TAG, 'ShareController.show failed: %{public}s', String(e));
  }
}

function writeSafResponseFile(bridgeDir: string, reqId: string, names: string[]): void {
  const tmpPath: string = `${bridgeDir}/resp_${reqId}.txt.tmp`;
  const finalPath: string = `${bridgeDir}/resp_${reqId}.txt`;
  try {
    native.ensureDir(bridgeDir);
    const body: string = names.length > 0 ? `OK\n${names.join('\n')}\n` : 'CANCEL\n';
    const f: fs.File = fs.openSync(tmpPath, fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC);
    try {
      fs.writeSync(f.fd, body);
    } finally {
      fs.closeSync(f);
    }
    fs.renameSync(tmpPath, finalPath);
  } catch (e) {
    hilog.error(0x0000, TAG, 'writeSafResponseFile failed: %{public}s', String(e));
  }
}

/**
 * Android SAF / PhotoPicker hijack -> HarmonyOS DocumentViewPicker / PhotoViewPicker.
 */
export async function handleHostPickEvent(instanceId: string, b64Json: string): Promise<void> {
  const raw: string = decodeBase64Json(b64Json);
  if (raw.length === 0) return;
  let payload: BridgePickPayload;
  try {
    payload = JSON.parse(raw) as BridgePickPayload;
  } catch (_e) {
    return;
  }
  const reqId: string = safeReqId(payload.reqId);
  if (reqId.length === 0 || !markReqHandled(`pick_${reqId}`)) return;

  const bridgeDir: string = resolveBridgeHostDir(instanceId);
  const ctx: common.UIAbilityContext | undefined = getActiveBridgeContext();
  if (!ctx) {
    writeSafResponseFile(bridgeDir, reqId, []);
    return;
  }

  const mode: string = payload.mode ?? 'open';
  const mime: string = payload.mime ?? '*/*';
  const multi: boolean = payload.multi === true;
  const maxSelect: number = multi ? Math.max(1, Math.min(payload.maxCount ?? 9, 20)) : 1;
  const dstDir: string = `${bridgeDir}/in_${reqId}`;

  try {
    let picked: string[] = [];
    if (mode === 'photo') {
      picked = await pickPhotosToDir(ctx, dstDir, maxSelect, mime);
    } else {
      picked = await importMultipleFilesToDir(ctx, dstDir, maxSelect);
    }
    writeSafResponseFile(bridgeDir, reqId, picked);
    hilog.info(0x0000, TAG, 'SAF pick reqId=%{public}s mode=%{public}s returned %{public}d file(s)',
      reqId, mode, picked.length);
  } catch (e) {
    hilog.error(0x0000, TAG, 'handleHostPickEvent failed: %{public}s', String(e));
    writeSafResponseFile(bridgeDir, reqId, []);
  }
}

/**
 * Android ACTION_CREATE_DOCUMENT completion -> HarmonyOS DocumentViewPicker.save().
 */
export async function handleHostSaveEvent(instanceId: string, b64Json: string): Promise<void> {
  const raw: string = decodeBase64Json(b64Json);
  if (raw.length === 0) return;
  let payload: BridgeSavePayload;
  try {
    payload = JSON.parse(raw) as BridgeSavePayload;
  } catch (_e) {
    return;
  }
  const reqId: string = safeReqId(payload.reqId) || String(Date.now());
  if (!markReqHandled(`save_${reqId}`)) return;

  const ctx: common.UIAbilityContext | undefined = getActiveBridgeContext();
  if (!ctx) return;

  const bridgeDir: string = resolveBridgeHostDir(instanceId);
  const hostPath: string = resolveSafeBridgeFile(bridgeDir, payload.rel ?? '');
  if (hostPath.length === 0) return;
  const suggestedName: string = payload.name && payload.name.length > 0 ? payload.name : `export_${reqId}.bin`;

  try {
    await exportFileViaPicker(ctx, hostPath, suggestedName);
    hilog.info(0x0000, TAG, 'SAF export completed for %{public}s', suggestedName);
  } catch (e) {
    hilog.error(0x0000, TAG, 'handleHostSaveEvent failed: %{public}s', String(e));
  }
}

function isMediaRecord(utdStr: string, fileName: string): boolean {
  const u: string = utdStr.toLowerCase();
  if (u.includes('image') || u.includes('video') || u.includes('jpeg') || u.includes('png') || u.includes('mp4')) {
    return true;
  }
  const dot: number = fileName.lastIndexOf('.');
  if (dot < 0) return false;
  const ext: string = fileName.substring(dot + 1).toLowerCase();
  return ext === 'jpg' || ext === 'jpeg' || ext === 'png' || ext === 'webp' || ext === 'gif' ||
    ext === 'heic' || ext === 'mp4' || ext === 'mkv' || ext === 'mov' || ext === 'webm';
}

function resolveIncomingTargetInstance(filesDir: string): DeviceInstance | undefined {
  const gs: GlobalSettings = instanceManager.getGlobalSettings(filesDir);
  const all: DeviceInstance[] = instanceManager.getAll(filesDir);
  const runningList = daemonClient.listRunning();

  // Prefer fusion device if running
  if (gs.fusionDeviceId.length > 0 && daemonClient.isRunning(gs.fusionDeviceId)) {
    const f: DeviceInstance | undefined = instanceManager.getById(filesDir, gs.fusionDeviceId);
    if (f) return f;
  }
  // Next prefer any running device
  for (let i: number = 0; i < runningList.length; i++) {
    if (runningList[i].running) {
      const r: DeviceInstance | undefined = instanceManager.getById(filesDir, runningList[i].instanceId);
      if (r) return r;
    }
  }
  // Fallback to fusion device or first device
  if (gs.fusionDeviceId.length > 0) {
    const f: DeviceInstance | undefined = instanceManager.getById(filesDir, gs.fusionDeviceId);
    if (f) return f;
  }
  return all.length > 0 ? all[0] : undefined;
}

/**
 * HarmonyOS System Share (ohos.want.action.sendData) -> SVBox Emulator.
 * Routes APKs to installer, images/videos to Pictures/HarmonyShare,
 * other files to Download/HarmonyShare, and text/URLs to clipboard.
 */
export async function handleIncomingHarmonyShare(
  ctx: common.UIAbilityContext,
  filesDir: string,
  want: Want
): Promise<void> {
  if (!want || want.action !== 'ohos.want.action.sendData') return;
  const lang: string = getAppLang();
  try {
    const data: systemShare.SharedData = await systemShare.getSharedData(want);
    const records: Array<systemShare.SharedRecord> = data.getRecords();
    if (!records || records.length === 0) return;

    const target: DeviceInstance | undefined = resolveIncomingTargetInstance(filesDir);
    if (!target) return;
    const isRunning: boolean = daemonClient.isRunning(target.id);
    const tempDir: string = AppStorage.get<string>('sandboxTempDir') ?? ctx.tempDir;

    let fileCount: number = 0;
    let mediaCount: number = 0;
    let apkCount: number = 0;
    let textCopied: boolean = false;
    let scanCmds: string = '';

    for (let i: number = 0; i < records.length; i++) {
      const rec: systemShare.SharedRecord = records[i];
      const recUri: string = rec.uri ?? '';
      const recContent: string = (rec.content ?? '').trim();
      const recUtd: string = rec.utd ?? '';

      if (recUri.length > 0) {
        const rawName: string = rec.title && rec.title.includes('.') ? rec.title : recUri;
        const cleanName: string = sanitizeIncomingFileName(rawName, `shared_${Date.now()}_${i}.bin`);
        const lowName: string = cleanName.toLowerCase();

        if (lowName.endsWith('.apk') || lowName.endsWith('.xapk')) {
          const apkStageDir: string = `${tempDir}/incoming_apk`;
          native.ensureDir(apkStageDir);
          const apkDst: string = `${apkStageDir}/${cleanName}`;
          if (copyUriToLocalFile(recUri, apkDst)) {
            apkCount += 1;
            if (isRunning) {
              native.daemonInstallApkAsync(target.id, apkDst).catch((err: Error) => {
                hilog.warn(0x0000, TAG, 'incoming APK install warn: %{public}s', String(err));
              });
            } else {
              // Store in active shareHostDir (mounted at /storage/emulated/0/Download/HarmonyShare)
              const fallbackDir: string = resolveBestShareDir(filesDir);
              native.ensureDir(fallbackDir);
              native.chmodWorldRw(fallbackDir);
              if (copyUriToLocalFile(recUri, `${fallbackDir}/${cleanName}`)) {
                native.chmodWorldRw(`${fallbackDir}/${cleanName}`);
              }
            }
          }
        } else if (isMediaRecord(recUtd, cleanName)) {
          const dstDir: string = `${filesDir}/${target.dataSubdir}/data/media/0/Pictures/HarmonyShare`;
          native.ensureDir(dstDir);
          native.chmodWorldRw(dstDir);
          if (copyUriToLocalFile(recUri, `${dstDir}/${cleanName}`)) {
            native.chmodWorldRw(`${dstDir}/${cleanName}`);
            mediaCount += 1;
            scanCmds += buildAndroidMediaScanCmd([`/storage/emulated/0/Pictures/HarmonyShare/${cleanName}`]);
          }
        } else {
          // Write directly into active shareHostDir (mounted at /storage/emulated/0/Download/HarmonyShare)
          const dstDir: string = resolveBestShareDir(filesDir);
          native.ensureDir(dstDir);
          native.chmodWorldRw(dstDir);
          if (copyUriToLocalFile(recUri, `${dstDir}/${cleanName}`)) {
            native.chmodWorldRw(`${dstDir}/${cleanName}`);
            fileCount += 1;
            scanCmds += buildAndroidMediaScanCmd([`/storage/emulated/0/Download/HarmonyShare/${cleanName}`]);
          }
        }
      } else if (recContent.length > 0) {
        try {
          const sysPb: pasteboard.SystemPasteboard = pasteboard.getSystemPasteboard();
          const pd: pasteboard.PasteData = pasteboard.createData(pasteboard.MIMETYPE_TEXT_PLAIN, recContent);
          await sysPb.setData(pd);
        } catch (_e) {
        }
        if (isRunning) {
          const b64: string = buffer.from(recContent, 'utf-8').toString('base64');
          native.daemonWmRpcAsync(target.id, `SET_CLIPBOARD ${b64}`, 3000).catch(() => {});
        }
        textCopied = true;
      }
    }

    if (isRunning && scanCmds.length > 0) {
      native.daemonRunGuestCmdAsync(target.id, scanCmds, `${tempDir}/share_scan_${Date.now()}.txt`).catch(() => {});
    }

    let toastMsg: string = '';
    if (apkCount > 0) {
      toastMsg = isRunning
        ? tr(`正在向「${target.name}」安装 ${apkCount} 个应用`, `Installing ${apkCount} APK(s) into "${target.name}"`, lang)
        : tr(`已保存 ${apkCount} 个安装包至「${target.name}」的 Download/HarmonyShare`, `Saved ${apkCount} APK(s) to "${target.name}" Download/HarmonyShare`, lang);
    } else if (mediaCount > 0 || fileCount > 0) {
      const total: number = mediaCount + fileCount;
      toastMsg = tr(
        `已接收 ${total} 项分享至「${target.name}」`,
        `Received ${total} shared item(s) into "${target.name}"`,
        lang
      );
    } else if (textCopied) {
      toastMsg = tr(
        `已将分享内容同步至「${target.name}」剪贴板`,
        `Synced shared text to "${target.name}" clipboard`,
        lang
      );
    }
    if (toastMsg.length > 0) {
      AppStorage.setOrCreate<string>('incomingShareToast', toastMsg);
      AppStorage.setOrCreate<number>('incomingShareToastSeq', (AppStorage.get<number>('incomingShareToastSeq') ?? 0) + 1);
    }
  } catch (e) {
    hilog.error(0x0000, TAG, 'handleIncomingHarmonyShare failed: %{public}s', String(e));
  }
}
