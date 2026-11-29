import { buffer } from '@kit.ArkTS';
import { pasteboard } from '@kit.BasicServicesKit';
import { KeyCode } from '@kit.InputKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import native from 'libentry.so';

const TAG: string = 'SvboxInputBridge';

// Android KeyEvent constants: KEYCODE_V = 50, META_CTRL_ON (0x1000) | META_CTRL_LEFT_ON (0x2000) = 12288
const ANDROID_KEYCODE_V: number = 50;
const ANDROID_META_CTRL_LEFT_ON: number = 12288;

export type CrossAppLaunchHandler = (pkg: string, comp: string, label: string, taskId: number) => void;

let gLastSyncedClip: string = '';
let gLastCtrlVPasteMs: number = 0;
let gCrossAppLaunchHandler: CrossAppLaunchHandler | undefined = undefined;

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

export async function syncHostClipboardToAndroid(
  force: boolean = false,
  retryOnDeny: boolean = false
): Promise<string> {
  if (!native.isWmAgentReady()) return '';
  try {
    const txt: string = await readHostClipboardText(retryOnDeny);
    if (txt.length === 0) return '';
    if (!force && txt === gLastSyncedClip) return txt;
    gLastSyncedClip = txt;
    await native.wmRpcAsync(`SET_CLIPBOARD ${utf8ToBase64(txt)}`);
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
    const sysPb: pasteboard.SystemPasteboard = pasteboard.getSystemPasteboard();
    const pd: pasteboard.PasteData = pasteboard.createData(pasteboard.MIMETYPE_TEXT_PLAIN, txt);
    await sysPb.setData(pd);
  } catch (err) {
    hilog.warn(0x0000, TAG, 'applyAndroidClipboardToHost failed: %{public}s', String(err));
  }
}

export async function sendTextToAndroid(displaySlot: number, text: string): Promise<boolean> {
  if (!native.isWmAgentReady() || text.length === 0) return false;
  try {
    gLastSyncedClip = text;
    const raw: string = await native.wmRpcAsync(`INPUT_TEXT ${displaySlot} ${utf8ToBase64(text)}`);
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
export async function pasteHostClipboardToAndroid(displaySlot: number): Promise<boolean> {
  if (!native.isWmAgentReady()) return false;
  try {
    const txt: string = await syncHostClipboardToAndroid(true, false);
    if (txt.length === 0) return false;
    await native.wmRpcAsync(`SEND_KEY_COMBO ${displaySlot} ${ANDROID_KEYCODE_V} ${ANDROID_META_CTRL_LEFT_ON}`);
    return true;
  } catch (err) {
    hilog.warn(0x0000, TAG, 'pasteHostClipboardToAndroid failed: %{public}s', String(err));
    return false;
  }
}

/**
 * Paste triggered by physical Ctrl+V inside a focused emulator/app window.
 * HarmonyOS pasteboard_service grants temporary clipboard read authorization during
 * Ctrl+V (IsCtrlVProcess). We sync HarmonyOS -> Android BEFORE injecting Ctrl+V into
 * Android, and still inject Ctrl+V even if host clipboard is empty so intra-Android
 * copy/paste continues to work seamlessly.
 */
export async function pasteFromCtrlV(displaySlot: number): Promise<boolean> {
  const now: number = Date.now();
  if (now - gLastCtrlVPasteMs < 120) {
    return true;
  }
  gLastCtrlVPasteMs = now;
  if (!native.isWmAgentReady()) return false;
  try {
    const txt: string = await syncHostClipboardToAndroid(true, true);
    hilog.info(0x0000, TAG, 'pasteFromCtrlV slot=%{public}d hostClipLen=%{public}d',
      displaySlot, txt.length);
    await native.wmRpcAsync(`SEND_KEY_COMBO ${displaySlot} ${ANDROID_KEYCODE_V} ${ANDROID_META_CTRL_LEFT_ON}`);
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

  handleKeyEvent(ev: KeyEvent, displaySlot: number): boolean {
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
        pasteFromCtrlV(displaySlot);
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

export function pollSharedWmEvents(): void {
  if (!native.isWmAgentReady()) return;
  try {
    const raw: string = native.pollWmEvents();
    if (!raw || raw === '[]') return;
    const items: Record<string, Object>[] = JSON.parse(raw) as Record<string, Object>[];
    for (let i: number = 0; i < items.length; i++) {
      const ev: Record<string, Object> = items[i];
      const evName: string = String(ev['event'] ?? '');
      if (evName === 'CLIPBOARD_CHANGED') {
        const b64: string = String(ev['b64'] ?? '');
        if (b64.length > 0) {
          applyAndroidClipboardToHost(b64);
        }
      } else if (evName === 'CROSS_APP_LAUNCH' && gCrossAppLaunchHandler) {
        const pkg: string = String(ev['packageName'] ?? '');
        if (pkg.length > 0) {
          gCrossAppLaunchHandler(
            pkg,
            String(ev['component'] ?? ''),
            String(ev['label'] ?? pkg),
            Number(ev['taskId'] ?? -1)
          );
        }
      }
    }
  } catch (_e) {
  }
}
