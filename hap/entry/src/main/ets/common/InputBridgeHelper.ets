import { buffer } from '@kit.ArkTS';
import { pasteboard } from '@kit.BasicServicesKit';
import { KeyCode } from '@kit.InputKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import native from 'libentry.so';
import { daemonClient } from './DaemonClient';
import { isPcDevice } from './DeviceProfile';
import { notificationBridge } from './NotificationBridge';
import { isPermissionGranted } from './UserDirHelper';
import {
  handleHostPickEvent,
  handleHostSaveEvent,
  handleHostShareEvent
} from './ShareAndSafBridge';

const TAG: string = 'SvboxInputBridge';

// Android KeyEvent constants: KEYCODE_V = 50, META_CTRL_ON (0x1000) | META_CTRL_LEFT_ON (0x2000) = 12288
const ANDROID_KEYCODE_V: number = 50;
const ANDROID_META_CTRL_LEFT_ON: number = 12288;

export type CrossAppLaunchHandler = (pkg: string, comp: string, label: string, taskId: number) => void;
export type SystemBarChangedHandler = (
  lightStatusBar: boolean,
  statusBarVisible: boolean,
  lightNavBar: boolean,
  navBarVisible: boolean
) => void;
export type AppOrientationChangedHandler = (androidOrientation: number) => void;

let gLastSyncedClip: string = '';
let gLastHostChangeCount: number = -1;
let gLastCtrlVPasteMs: number = 0;
let gClipboardWatcherRegistered: boolean = false;
let gHostForegroundActive: boolean = false;
let gHostForegroundInstanceId: string = '';
let gSelfWriteSuppressUntilMs: number = 0;
let gCrossAppLaunchHandler: CrossAppLaunchHandler | undefined = undefined;
const gSystemBarHandlers: Map<number, SystemBarChangedHandler> = new Map<number, SystemBarChangedHandler>();
const gAppOrientationHandlers: Map<number, AppOrientationChangedHandler> = new Map<number, AppOrientationChangedHandler>();

export function registerSystemBarHandler(slot: number, handler: SystemBarChangedHandler): void {
  if (slot >= 1) {
    gSystemBarHandlers.set(slot, handler);
  }
}

export function unregisterSystemBarHandler(slot: number): void {
  gSystemBarHandlers.delete(slot);
}

export function registerAppOrientationHandler(slot: number, handler: AppOrientationChangedHandler): void {
  if (slot >= 1) {
    gAppOrientationHandlers.set(slot, handler);
  }
}

export function unregisterAppOrientationHandler(slot: number): void {
  gAppOrientationHandlers.delete(slot);
}

export function dispatchAppOrientationEvent(slot: number, androidOrientation: number): void {
  const fn: AppOrientationChangedHandler | undefined = gAppOrientationHandlers.get(slot);
  if (fn) {
    fn(androidOrientation);
  }
}

export function dispatchSystemBarEvent(
  slot: number,
  lightStatusBar: boolean,
  statusBarVisible: boolean,
  lightNavBar: boolean,
  navBarVisible: boolean
): void {
  const fn: SystemBarChangedHandler | undefined = gSystemBarHandlers.get(slot);
  if (fn) {
    fn(lightStatusBar, statusBarVisible, lightNavBar, navBarVisible);
  }
}

function resolveTargetInstanceId(instanceId?: string): string {
  if (instanceId && instanceId.length > 0) return instanceId;
  const list = daemonClient.listRunning();
  if (list.length > 0) return list[0].instanceId;
  return 'inst_0';
}

function isDaemonWmReady(instanceId?: string): boolean {
  const id: string = resolveTargetInstanceId(instanceId);
  if (daemonClient.getStatus(id, false).wmAgentReady) return true;
  return native.isWmAgentReady();
}

async function execWmRpc(cmd: string, instanceId?: string): Promise<string> {
  const id: string = resolveTargetInstanceId(instanceId);
  if (daemonClient.isRunning(id)) {
    return await native.daemonWmRpcAsync(id, cmd);
  }
  return await native.wmRpcAsync(cmd);
}

function delayMs(ms: number): Promise<void> {
  return new Promise<void>((resolve: () => void): void => {
    setTimeout((): void => {
      resolve();
    }, ms);
  });
}

export function utf8ToBase64(text: string): string {
  return buffer.from(text, 'utf-8').toString('base64');
}

export function base64ToUtf8(b64: string): string {
  try {
    return buffer.from(b64, 'base64').toString('utf-8');
  } catch (_e) {
    return '';
  }
}

export async function readHostClipboardText(retryOnDeny: boolean = false): Promise<string> {
  const maxAttempts: number = retryOnDeny ? 2 : 1;
  for (let attempt: number = 0; attempt < maxAttempts; attempt++) {
    try {
      const sysPb: pasteboard.SystemPasteboard = pasteboard.getSystemPasteboard();
      const data: pasteboard.PasteData = await sysPb.getData();
      if (data) {
        const txt: string = data.getPrimaryText();
        if (typeof txt === 'string' && txt.length > 0) {
          return txt;
        }
      }
      return '';
    } catch (err) {
      hilog.warn(0x0000, TAG, 'readHostClipboardText attempt=%{public}d failed: %{public}s',
        attempt + 1, String(err));
      if (attempt + 1 < maxAttempts) {
        await delayMs(45);
      }
    }
  }
  return '';
}

function getHostPasteboardChangeCount(): number {
  try {
    const sysPb: pasteboard.SystemPasteboard = pasteboard.getSystemPasteboard();
    return sysPb.getChangeCount();
  } catch (_e) {
    return -1;
  }
}

function canAutoReadHostClipboard(): boolean {
  if (isPcDevice()) {
    return true;
  }
  return isPermissionGranted('ohos.permission.READ_PASTEBOARD');
}

export function ensureHostClipboardWatcher(): void {
  if (gClipboardWatcherRegistered || !canAutoReadHostClipboard()) return;
  try {
    const sysPb: pasteboard.SystemPasteboard = pasteboard.getSystemPasteboard();
    sysPb.on('update', (): void => {
      if (!gHostForegroundActive || !canAutoReadHostClipboard()) return;
      if (Date.now() < gSelfWriteSuppressUntilMs) return;
      const targetId: string | undefined = gHostForegroundInstanceId.length > 0
        ? gHostForegroundInstanceId
        : undefined;
      syncHostClipboardToAndroid(false, false, targetId).catch(() => {});
    });
    gClipboardWatcherRegistered = true;
    hilog.info(0x0000, TAG, 'Registered event-driven Pasteboard update listener');
  } catch (err) {
    hilog.warn(0x0000, TAG, 'ensureHostClipboardWatcher warn: %{public}s', String(err));
  }
}

export function setHostClipboardForeground(active: boolean, instanceId?: string): void {
  gHostForegroundActive = active;
  if (instanceId && instanceId.length > 0) {
    gHostForegroundInstanceId = instanceId;
  }
  if (!active || !canAutoReadHostClipboard()) return;
  ensureHostClipboardWatcher();
  if (Date.now() < gSelfWriteSuppressUntilMs) return;
  // Zero-permission change-count pre-check: skips getData() (and avoids any
  // unnecessary HarmonyOS clipboard read banner) when clipboard has not changed.
  const curCount: number = getHostPasteboardChangeCount();
  if (curCount >= 0 && curCount === gLastHostChangeCount) {
    return;
  }
  syncHostClipboardToAndroid(false, false, instanceId).catch(() => {});
}

export async function syncHostClipboardToAndroid(
  force: boolean = false,
  retryOnDeny: boolean = false,
  instanceId?: string
): Promise<string> {
  if (!isDaemonWmReady(instanceId)) return '';
  try {
    const curCount: number = getHostPasteboardChangeCount();
    if (!force && curCount >= 0 && curCount === gLastHostChangeCount && gLastSyncedClip.length > 0) {
      return gLastSyncedClip;
    }
    const txt: string = await readHostClipboardText(retryOnDeny);
    if (curCount >= 0) {
      gLastHostChangeCount = curCount;
    }
    if (txt.length === 0) return '';
    if (!force && txt === gLastSyncedClip) return txt;
    gLastSyncedClip = txt;
    await execWmRpc(`SET_CLIPBOARD ${utf8ToBase64(txt)}`, instanceId);
    return txt;
  } catch (err) {
    hilog.warn(0x0000, TAG, 'syncHostClipboardToAndroid failed: %{public}s', String(err));
    return '';
  }
}

export async function applyAndroidClipboardToHost(b64: string): Promise<void> {
  if (!b64 || b64.length === 0) return;
  const txt: string = base64ToUtf8(b64);
  if (txt.length === 0) return;
  try {
    gLastSyncedClip = txt;
    gSelfWriteSuppressUntilMs = Date.now() + 800;
    const sysPb: pasteboard.SystemPasteboard = pasteboard.getSystemPasteboard();
    const pd: pasteboard.PasteData = pasteboard.createData(pasteboard.MIMETYPE_TEXT_PLAIN, txt);
    await sysPb.setData(pd);
    const afterCount: number = getHostPasteboardChangeCount();
    if (afterCount >= 0) {
      gLastHostChangeCount = afterCount;
    }
  } catch (err) {
    hilog.warn(0x0000, TAG, 'applyAndroidClipboardToHost failed: %{public}s', String(err));
  }
}

export async function sendTextToAndroid(displaySlot: number, text: string, instanceId?: string): Promise<boolean> {
  if (!isDaemonWmReady(instanceId) || text.length === 0) return false;
  try {
    gLastSyncedClip = text;
    const raw: string = await execWmRpc(`INPUT_TEXT ${displaySlot} ${utf8ToBase64(text)}`, instanceId);
    return raw.indexOf('"ok":true') >= 0;
  } catch (err) {
    hilog.warn(0x0000, TAG, 'sendTextToAndroid failed: %{public}s', String(err));
    return false;
  }
}

/**
 * Paste HarmonyOS clipboard into Android from an authorized PasteButton click.
 * Uses Ctrl+V (KEYCODE_V + META_CTRL_ON) which works universally across EditText,
 * Android System WebView / Chromium (e.g. Google login), Compose, and Terminal apps.
 */
export async function pasteHostClipboardToAndroid(displaySlot: number, instanceId?: string): Promise<boolean> {
  if (!isDaemonWmReady(instanceId)) return false;
  try {
    const txt: string = await syncHostClipboardToAndroid(true, false, instanceId);
    if (txt.length === 0) return false;
    await execWmRpc(`SEND_KEY_COMBO ${displaySlot} ${ANDROID_KEYCODE_V} ${ANDROID_META_CTRL_LEFT_ON}`, instanceId);
    return true;
  } catch (err) {
    hilog.warn(0x0000, TAG, 'pasteHostClipboardToAndroid failed: %{public}s', String(err));
    return false;
  }
}

export async function pasteFromCtrlV(displaySlot: number, instanceId?: string): Promise<boolean> {
  const now: number = Date.now();
  if (now - gLastCtrlVPasteMs < 120) {
    return true;
  }
  gLastCtrlVPasteMs = now;
  if (!isDaemonWmReady(instanceId)) return false;
  try {
    const txt: string = await syncHostClipboardToAndroid(true, true, instanceId);
    hilog.info(0x0000, TAG, 'pasteFromCtrlV slot=%{public}d hostClipLen=%{public}d',
      displaySlot, txt.length);
    await execWmRpc(`SEND_KEY_COMBO ${displaySlot} ${ANDROID_KEYCODE_V} ${ANDROID_META_CTRL_LEFT_ON}`, instanceId);
    return true;
  } catch (err) {
    hilog.warn(0x0000, TAG, 'pasteFromCtrlV failed: %{public}s', String(err));
    return false;
  }
}

export class CtrlVKeyTracker {
  private ctrlLeftDown: boolean = false;
  private ctrlRightDown: boolean = false;
  private swallowVUp: boolean = false;

  reset(): void {
    this.ctrlLeftDown = false;
    this.ctrlRightDown = false;
    this.swallowVUp = false;
  }

  handleKeyEvent(ev: KeyEvent, displaySlot: number, instanceId?: string): boolean {
    if (!ev) return false;
    const isDown: boolean = ev.type === KeyType.Down;
    const isUp: boolean = ev.type === KeyType.Up;
    if (ev.keyCode === KeyCode.KEYCODE_CTRL_LEFT) {
      this.ctrlLeftDown = isDown;
      return false;
    }
    if (ev.keyCode === KeyCode.KEYCODE_CTRL_RIGHT) {
      this.ctrlRightDown = isDown;
      return false;
    }
    if (ev.keyCode === KeyCode.KEYCODE_V) {
      let modCtrl: boolean = this.ctrlLeftDown || this.ctrlRightDown;
      try {
        if (ev.getModifierKeyState && ev.getModifierKeyState(['Ctrl'])) {
          modCtrl = true;
        }
      } catch (_e) {
      }
      if (isDown && modCtrl) {
        this.swallowVUp = true;
        hilog.info(0x0000, TAG, 'onKeyPreIme intercepted Ctrl+V slot=%{public}d', displaySlot);
        pasteFromCtrlV(displaySlot, instanceId);
        return true;
      }
      if (isUp && this.swallowVUp) {
        this.swallowVUp = false;
        return true;
      }
    }
    return false;
  }
}

export function registerCrossAppLaunchHandler(handler: CrossAppLaunchHandler | undefined): void {
  gCrossAppLaunchHandler = handler;
}

export function pollSharedWmEvents(
  instanceId?: string,
  fallbackCrossApp?: CrossAppLaunchHandler
): void {
  const id: string = resolveTargetInstanceId(instanceId);
  const runningDaemon: boolean = daemonClient.isRunning(id);
  if (!runningDaemon && !native.isWmAgentReady()) return;
  try {
    const raw: string = runningDaemon ? native.daemonPollWmEvents(id) : native.pollWmEvents();
    if (!raw || raw.length <= 2 || raw === '[]') return;
    const items: Record<string, Object>[] = JSON.parse(raw) as Record<string, Object>[];
    for (let i: number = 0; i < items.length; i++) {
      const ev: Record<string, Object> = items[i];
      const evName: string = String(ev['event'] ?? '');
      if (evName === 'CLIPBOARD_CHANGED') {
        const b64: string = String(ev['b64'] ?? '');
        if (b64.length > 0) {
          applyAndroidClipboardToHost(b64);
        }
      } else if (evName === 'NOTIFICATION_POSTED') {
        notificationBridge.onAndroidNotificationPosted(
          id,
          String(ev['key'] ?? ''),
          String(ev['pkg'] ?? ''),
          String(ev['appName'] ?? ''),
          String(ev['title'] ?? ''),
          String(ev['text'] ?? '')
        );
      } else if (evName === 'NOTIFICATION_REMOVED') {
        notificationBridge.onAndroidNotificationRemoved(String(ev['key'] ?? ''));
      } else if (evName === 'SYSTEM_BAR_CHANGED') {
        const slot: number = Number(ev['slot'] ?? -1);
        if (slot >= 1) {
          dispatchSystemBarEvent(
            slot,
            Boolean(ev['lightStatusBar']),
            ev['statusBarVisible'] !== false,
            Boolean(ev['lightNavBar']),
            ev['navBarVisible'] !== false
          );
        }
      } else if (evName === 'APP_ORIENTATION_CHANGED') {
        const slot: number = Number(ev['slot'] ?? -1);
        const ori: number = Number(ev['orientation'] ?? -1);
        if (slot >= 1 && !isNaN(ori)) {
          dispatchAppOrientationEvent(slot, ori);
        }
      } else if (evName === 'CROSS_APP_LAUNCH') {
        const pkg: string = String(ev['packageName'] ?? ev['pkg'] ?? '');
        const comp: string = String(ev['component'] ?? ev['comp'] ?? '');
        const label: string = String(ev['label'] ?? pkg);
        const taskId: number = Number(ev['taskId'] ?? -1);
        const handler: CrossAppLaunchHandler | undefined = gCrossAppLaunchHandler ?? fallbackCrossApp;
        if (pkg.length > 0 && handler) {
          handler(pkg, comp, label, taskId);
        }
      } else if (evName === 'HOST_SHARE') {
        const b64: string = String(ev['b64'] ?? '');
        if (b64.length > 0) {
          handleHostShareEvent(id, b64);
        }
      } else if (evName === 'HOST_PICK_FILE') {
        const b64: string = String(ev['b64'] ?? '');
        if (b64.length > 0) {
          handleHostPickEvent(id, b64);
        }
      } else if (evName === 'HOST_SAVE_FILE') {
        const b64: string = String(ev['b64'] ?? '');
        if (b64.length > 0) {
          handleHostSaveEvent(id, b64);
        }
      }
    }
  } catch (_e) {
  }
}
