import { inputMethod } from '@kit.IMEKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { window } from '@kit.ArkUI';
import native, { ImeState } from 'libentry.so';
import { daemonClient } from './DaemonClient';
import { syncHostClipboardToAndroid, utf8ToBase64 } from './InputBridgeHelper';
import { isPcDevice } from './DeviceProfile';

const TAG: string = 'SvboxHostIme';

// Android InputType bitmasks
const ANDROID_TYPE_MASK_CLASS: number = 0x0000000f;
const ANDROID_TYPE_MASK_VARIATION: number = 0x00000ff0;
const ANDROID_TYPE_CLASS_TEXT: number = 0x00000001;
const ANDROID_TYPE_CLASS_NUMBER: number = 0x00000002;
const ANDROID_TYPE_CLASS_PHONE: number = 0x00000003;
const ANDROID_TYPE_CLASS_DATETIME: number = 0x00000004;
const ANDROID_TYPE_TEXT_FLAG_MULTI_LINE: number = 0x00020000;
const ANDROID_TYPE_TEXT_VARIATION_URI: number = 0x00000010;
const ANDROID_TYPE_TEXT_VARIATION_EMAIL_ADDRESS: number = 0x00000020;
const ANDROID_TYPE_TEXT_VARIATION_PASSWORD: number = 0x00000080;
const ANDROID_TYPE_TEXT_VARIATION_VISIBLE_PASSWORD: number = 0x00000090;
const ANDROID_TYPE_TEXT_VARIATION_WEB_EMAIL_ADDRESS: number = 0x000000d0;
const ANDROID_TYPE_TEXT_VARIATION_WEB_PASSWORD: number = 0x000000e0;
const ANDROID_TYPE_NUMBER_VARIATION_PASSWORD: number = 0x00000010;
const ANDROID_IME_MASK_ACTION: number = 0x000000ff;

interface SlotImeWindowInfo {
  key: string;
  instanceId: string;
  slot: number;
  win: window.Window;
  topBarVp: number;
  active: boolean;
}

interface DaemonImeState {
  seq: number;
  active: boolean;
  slot: number;
  inputType: number;
  imeOptions: number;
  showView: number;
  cursorSeq: number;
  cursorSlot: number;
  cursorX: number;
  cursorY: number;
  cursorH: number;
  lastTapX: number;
  lastTapY: number;
  dispW: number;
  dispH: number;
  pkg: string;
}

function makeSlotKey(instanceId: string, slot: number): string {
  const id: string = instanceId && instanceId.length > 0 ? instanceId : 'inst_0';
  return `${id}#${slot}`;
}

/**
 * On HarmonyOS PC (2in1), password/number/phone/datetime inputs should use direct
 * physical keyboard passthrough rather than HarmonyOS XiaoYi IME:
 *  - XiaoYi refuses physical key interception for `pwdkbd` ("current device is pwdkbd on pc, return")
 *    and ignores numeric keys ("ignore keyCodeNumber").
 *  - Users never compose Chinese Pinyin inside passwords, OTP codes, numbers, or phone fields.
 * On touch-only mobile/tablet devices, we still attach the system IME so the soft keyboard pops up.
 */
function shouldBypassHostImeOnPc(inputType: number): boolean {
  if (!isPcDevice()) return false;
  const cls: number = inputType & ANDROID_TYPE_MASK_CLASS;
  const variation: number = inputType & ANDROID_TYPE_MASK_VARIATION;
  if (cls === ANDROID_TYPE_CLASS_NUMBER ||
      cls === ANDROID_TYPE_CLASS_PHONE ||
      cls === ANDROID_TYPE_CLASS_DATETIME) {
    return true;
  }
  if (cls === ANDROID_TYPE_CLASS_TEXT) {
    if (variation === ANDROID_TYPE_TEXT_VARIATION_PASSWORD ||
        variation === ANDROID_TYPE_TEXT_VARIATION_VISIBLE_PASSWORD ||
        variation === ANDROID_TYPE_TEXT_VARIATION_WEB_PASSWORD) {
      return true;
    }
  }
  return false;
}

function mapAndroidInputType(inputType: number, forceGenericOnPc: boolean): inputMethod.TextInputType {
  // On HarmonyOS PC, XiaoYi's password/email/url sub-layouts emit "unknown layout id" or
  // "GetImeByInputType type: 3 not supported". Use standard TEXT / MULTILINE on PC so
  // CN/EN switching works smoothly without triggering broken pc-pwdkbd paths.
  if (forceGenericOnPc || isPcDevice()) {
    if ((inputType & ANDROID_TYPE_MASK_CLASS) === ANDROID_TYPE_CLASS_TEXT &&
        (inputType & ANDROID_TYPE_TEXT_FLAG_MULTI_LINE) !== 0) {
      return inputMethod.TextInputType.MULTILINE;
    }
    return inputMethod.TextInputType.TEXT;
  }
  const cls: number = inputType & ANDROID_TYPE_MASK_CLASS;
  const variation: number = inputType & ANDROID_TYPE_MASK_VARIATION;
  if (cls === ANDROID_TYPE_CLASS_NUMBER) {
    if (variation === ANDROID_TYPE_NUMBER_VARIATION_PASSWORD) {
      return inputMethod.TextInputType.NUMBER_PASSWORD;
    }
    return inputMethod.TextInputType.NUMBER;
  }
  if (cls === ANDROID_TYPE_CLASS_PHONE) {
    return inputMethod.TextInputType.PHONE;
  }
  if (cls === ANDROID_TYPE_CLASS_DATETIME) {
    return inputMethod.TextInputType.DATETIME;
  }
  if (cls === ANDROID_TYPE_CLASS_TEXT) {
    if (variation === ANDROID_TYPE_TEXT_VARIATION_URI) {
      return inputMethod.TextInputType.URL;
    }
    if (variation === ANDROID_TYPE_TEXT_VARIATION_EMAIL_ADDRESS ||
        variation === ANDROID_TYPE_TEXT_VARIATION_WEB_EMAIL_ADDRESS) {
      return inputMethod.TextInputType.EMAIL_ADDRESS;
    }
    if (variation === ANDROID_TYPE_TEXT_VARIATION_PASSWORD ||
        variation === ANDROID_TYPE_TEXT_VARIATION_VISIBLE_PASSWORD ||
        variation === ANDROID_TYPE_TEXT_VARIATION_WEB_PASSWORD) {
      return inputMethod.TextInputType.VISIBLE_PASSWORD;
    }
    if ((inputType & ANDROID_TYPE_TEXT_FLAG_MULTI_LINE) !== 0) {
      return inputMethod.TextInputType.MULTILINE;
    }
  }
  return inputMethod.TextInputType.TEXT;
}

function mapAndroidEnterKey(imeOptions: number, inputType: number): inputMethod.EnterKeyType {
  const action: number = imeOptions & ANDROID_IME_MASK_ACTION;
  switch (action) {
    case 2: return inputMethod.EnterKeyType.GO;
    case 3: return inputMethod.EnterKeyType.SEARCH;
    case 4: return inputMethod.EnterKeyType.SEND;
    case 5: return inputMethod.EnterKeyType.NEXT;
    case 6: return inputMethod.EnterKeyType.DONE;
    case 7: return inputMethod.EnterKeyType.PREVIOUS;
    default:
      if ((inputType & ANDROID_TYPE_TEXT_FLAG_MULTI_LINE) !== 0) {
        return inputMethod.EnterKeyType.NEWLINE;
      }
      return inputMethod.EnterKeyType.DONE;
  }
}

/**
 * WSA-style shared HarmonyOS system IME controller (daemon-aware, multi-instance safe).
 *
 * Watches Android SvboxHostIme focus events via daemon IPC / local runtime state,
 * attaches the focused HarmonyOS window directly to HarmonyOS's native system IME
 * (XiaoYi/Sogou/etc.) without any intermediate ArkUI TextInput bridge, and streams
 * preedit/commit/delete/action/cursor events straight into Android's InputConnection.
 */
class HostImeManager {
  private slots: Map<string, SlotImeWindowInfo> = new Map<string, SlotImeWindowInfo>();
  private lastSeqByInst: Map<string, number> = new Map<string, number>();
  private lastCursorSeqByInst: Map<string, number> = new Map<string, number>();
  private lastDispWByKey: Map<string, number> = new Map<string, number>();
  private lastDispHByKey: Map<string, number> = new Map<string, number>();
  private controller: inputMethod.InputMethodController | undefined = undefined;
  private preAttachBound: boolean = false;
  private postAttachBound: boolean = false;
  private pollTimer: number = -1;
  private attached: boolean = false;
  private attachedKey: string = '';
  private attachedInstanceId: string = 'inst_0';
  private attachedSlot: number = -1;
  private attachedInputType: number = -1;
  private attachedImeOptions: number = -1;
  private attachBusy: boolean = false;
  private manualForced: boolean = false;
  private manualBypassedKey: string = '';
  private bypassLostFocusAtMs: number = 0;

  private resolveInstId(instanceId?: string): string {
    if (instanceId && instanceId.length > 0) return instanceId;
    if (this.attachedInstanceId && this.attachedInstanceId.length > 0) return this.attachedInstanceId;
    return 'inst_0';
  }

  private isWmReady(instanceId: string): boolean {
    if (daemonClient.isRunning(instanceId)) {
      return daemonClient.getStatus(instanceId, false).wmAgentReady;
    }
    return native.isWmAgentReady();
  }

  private sendWmRpc(instanceId: string, cmd: string): void {
    if (daemonClient.isRunning(instanceId)) {
      native.daemonWmRpcAsync(instanceId, cmd).catch(() => {});
    } else if (native.isWmAgentReady()) {
      native.wmRpcAsync(cmd).catch(() => {});
    }
  }

  private setNativeHostImeActive(instanceId: string, slot: number, active: boolean): void {
    try {
      if (daemonClient.isRunning(instanceId)) {
        native.daemonSetHostImeActive(instanceId, slot, active);
      } else {
        native.setHostImeActive(slot, active);
      }
    } catch (_e) {
    }
  }

  private readImeState(instanceId: string): DaemonImeState | undefined {
    try {
      if (daemonClient.isRunning(instanceId)) {
        const raw: string = native.daemonGetImeState(instanceId);
        if (!raw || raw.length < 2) return undefined;
        const obj: Record<string, Object> = JSON.parse(raw) as Record<string, Object>;
        return {
          seq: typeof obj['seq'] === 'number' ? Number(obj['seq']) : 0,
          active: obj['active'] === true,
          slot: typeof obj['slot'] === 'number' ? Number(obj['slot']) : 0,
          inputType: typeof obj['inputType'] === 'number' ? Number(obj['inputType']) : 0,
          imeOptions: typeof obj['imeOptions'] === 'number' ? Number(obj['imeOptions']) : 0,
          showView: typeof obj['showView'] === 'number' ? Number(obj['showView']) : 0,
          cursorSeq: typeof obj['cursorSeq'] === 'number' ? Number(obj['cursorSeq']) : 0,
          cursorSlot: typeof obj['cursorSlot'] === 'number' ? Number(obj['cursorSlot']) : 0,
          cursorX: typeof obj['cursorX'] === 'number' ? Number(obj['cursorX']) : -1,
          cursorY: typeof obj['cursorY'] === 'number' ? Number(obj['cursorY']) : -1,
          cursorH: typeof obj['cursorH'] === 'number' ? Number(obj['cursorH']) : 36,
          lastTapX: typeof obj['lastTapX'] === 'number' ? Number(obj['lastTapX']) : -1,
          lastTapY: typeof obj['lastTapY'] === 'number' ? Number(obj['lastTapY']) : -1,
          dispW: typeof obj['dispW'] === 'number' ? Number(obj['dispW']) : 0,
          dispH: typeof obj['dispH'] === 'number' ? Number(obj['dispH']) : 0,
          pkg: typeof obj['pkg'] === 'string' ? (obj['pkg'] as string) : '',
        };
      }
      if (native.isWmAgentReady()) {
        const st: ImeState = native.getImeState();
        return {
          seq: st.seq,
          active: st.active,
          slot: st.slot,
          inputType: st.inputType,
          imeOptions: st.imeOptions,
          showView: st.showView,
          cursorSeq: st.cursorSeq,
          cursorSlot: st.cursorSlot,
          cursorX: st.cursorX,
          cursorY: st.cursorY,
          cursorH: st.cursorH,
          lastTapX: st.lastTapX,
          lastTapY: st.lastTapY,
          dispW: 0,
          dispH: 0,
          pkg: st.pkg,
        };
      }
    } catch (_e) {
    }
    return undefined;
  }

  // Stored bound listener references so ctrl.off(type, fn) unregisters cleanly without ImsaKit nullptr warnings
  private readonly insertTextCb = (text: string): void => {
    const instId: string = this.resolveInstId();
    if (!this.isWmReady(instId) || !text || text.length === 0) return;
    const slot: number = this.attachedSlot >= 0 ? this.attachedSlot : 0;
    this.sendWmRpc(instId, `IME_COMMIT ${utf8ToBase64(text)} ${slot}`);
  };

  private readonly deleteLeftCb = (length: number): void => {
    const instId: string = this.resolveInstId();
    if (!this.isWmReady(instId)) return;
    const n: number = Math.max(1, Math.floor(length));
    this.sendWmRpc(instId, `IME_DELETE ${n} 0`);
  };

  private readonly deleteRightCb = (length: number): void => {
    const instId: string = this.resolveInstId();
    if (!this.isWmReady(instId)) return;
    const n: number = Math.max(1, Math.floor(length));
    this.sendWmRpc(instId, `IME_DELETE 0 ${n}`);
  };

  private readonly sendFunctionKeyCb = (fnKey: inputMethod.FunctionKey): void => {
    const instId: string = this.resolveInstId();
    if (!this.isWmReady(instId)) return;
    const ek: number = fnKey ? Number(fnKey.enterKeyType) : 0;
    this.sendWmRpc(instId, `IME_ACTION ${ek}`);
  };

  private readonly moveCursorCb = (direction: inputMethod.Direction): void => {
    const instId: string = this.resolveInstId();
    if (!this.isWmReady(instId)) return;
    this.sendWmRpc(instId, `IME_MOVE ${Number(direction)}`);
  };

  private readonly extendActionCb = (action: inputMethod.ExtendAction): void => {
    const instId: string = this.resolveInstId();
    if (!this.isWmReady(instId)) return;
    if (action === inputMethod.ExtendAction.PASTE) {
      syncHostClipboardToAndroid(true, false, instId).then(() => {
        this.sendWmRpc(instId, 'IME_EXTEND 5');
      }).catch(() => {
        this.sendWmRpc(instId, 'IME_EXTEND 5');
      });
    } else {
      this.sendWmRpc(instId, `IME_EXTEND ${Number(action)}`);
    }
  };

  private readonly getLeftTextCb = (_length: number): string => {
    return '';
  };

  private readonly getRightTextCb = (_length: number): string => {
    return '';
  };

  private readonly getTextIndexCb = (): number => {
    return 0;
  };

  private ensureController(): inputMethod.InputMethodController | undefined {
    if (!this.controller) {
      try {
        this.controller = inputMethod.getController();
      } catch (err) {
        hilog.error(0x0000, TAG, 'inputMethod.getController failed: %{public}s', String(err));
        return undefined;
      }
    }
    if (this.controller && !this.preAttachBound) {
      this.bindPreAttachListeners(this.controller);
      this.preAttachBound = true;
    }
    return this.controller;
  }

  private bindPreAttachListeners(ctrl: inputMethod.InputMethodController): void {
    // Per @ohos.inputMethod spec, setPreviewText & finishTextPreview must be registered BEFORE attach().
    try {
      ctrl.on('setPreviewText', (text: string, _range: inputMethod.Range) => {
        const instId: string = this.resolveInstId();
        if (!this.isWmReady(instId)) return;
        const payload: string = text && text.length > 0 ? utf8ToBase64(text) : '-';
        this.sendWmRpc(instId, `IME_PREEDIT ${payload}`);
      });
    } catch (err) {
      hilog.warn(0x0000, TAG, 'on(setPreviewText) warn: %{public}s', String(err));
    }

    try {
      ctrl.on('finishTextPreview', () => {
        const instId: string = this.resolveInstId();
        if (!this.isWmReady(instId)) return;
        this.sendWmRpc(instId, 'IME_FINISH_PREEDIT');
      });
    } catch (err) {
      hilog.warn(0x0000, TAG, 'on(finishTextPreview) warn: %{public}s', String(err));
    }
  }

  private bindPostAttachListeners(ctrl: inputMethod.InputMethodController): void {
    if (this.postAttachBound) return;
    // Per HarmonyOS IMF runtime, insertText/delete/functionKey/moveCursor require an attached client first.
    try {
      ctrl.on('insertText', this.insertTextCb);
    } catch (err) {
      hilog.warn(0x0000, TAG, 'on(insertText) warn: %{public}s', String(err));
    }

    try {
      ctrl.on('deleteLeft', this.deleteLeftCb);
    } catch (err) {
      hilog.warn(0x0000, TAG, 'on(deleteLeft) warn: %{public}s', String(err));
    }

    try {
      ctrl.on('deleteRight', this.deleteRightCb);
    } catch (err) {
      hilog.warn(0x0000, TAG, 'on(deleteRight) warn: %{public}s', String(err));
    }

    try {
      ctrl.on('sendFunctionKey', this.sendFunctionKeyCb);
    } catch (err) {
      hilog.warn(0x0000, TAG, 'on(sendFunctionKey) warn: %{public}s', String(err));
    }

    try {
      ctrl.on('moveCursor', this.moveCursorCb);
    } catch (err) {
      hilog.warn(0x0000, TAG, 'on(moveCursor) warn: %{public}s', String(err));
    }

    try {
      ctrl.on('handleExtendAction', this.extendActionCb);
    } catch (err) {
      hilog.warn(0x0000, TAG, 'on(handleExtendAction) warn: %{public}s', String(err));
    }

    try {
      ctrl.on('getLeftTextOfCursor', this.getLeftTextCb);
      ctrl.on('getRightTextOfCursor', this.getRightTextCb);
      ctrl.on('getTextIndexAtCursor', this.getTextIndexCb);
    } catch (_e) {
    }
    this.postAttachBound = true;
  }

  private unbindPostAttachListeners(ctrl: inputMethod.InputMethodController): void {
    if (!this.postAttachBound) return;
    try { ctrl.off('insertText', this.insertTextCb); } catch (_e) {}
    try { ctrl.off('deleteLeft', this.deleteLeftCb); } catch (_e) {}
    try { ctrl.off('deleteRight', this.deleteRightCb); } catch (_e) {}
    try { ctrl.off('sendFunctionKey', this.sendFunctionKeyCb); } catch (_e) {}
    try { ctrl.off('moveCursor', this.moveCursorCb); } catch (_e) {}
    try { ctrl.off('handleExtendAction', this.extendActionCb); } catch (_e) {}
    try { ctrl.off('getLeftTextOfCursor', this.getLeftTextCb); } catch (_e) {}
    try { ctrl.off('getRightTextOfCursor', this.getRightTextCb); } catch (_e) {}
    try { ctrl.off('getTextIndexAtCursor', this.getTextIndexCb); } catch (_e) {}
    this.postAttachBound = false;
  }

  public registerWindow(slot: number, win: window.Window, topBarVp: number, instanceId?: string): void {
    const instId: string = instanceId && instanceId.length > 0 ? instanceId : 'inst_0';
    const key: string = makeSlotKey(instId, slot);
    const existing: SlotImeWindowInfo | undefined = this.slots.get(key);
    this.slots.set(key, {
      key: key,
      instanceId: instId,
      slot: slot,
      win: win,
      topBarVp: topBarVp,
      active: existing ? existing.active : true,
    });
    this.ensurePolling();
  }

  public updateTopBarVp(slot: number, topBarVp: number, instanceId?: string): void {
    const instId: string = instanceId && instanceId.length > 0 ? instanceId : 'inst_0';
    const info: SlotImeWindowInfo | undefined = this.slots.get(makeSlotKey(instId, slot));
    if (info) {
      info.topBarVp = topBarVp;
    }
  }

  public unregisterWindow(slot: number, instanceId?: string): void {
    const instId: string = instanceId && instanceId.length > 0 ? instanceId : 'inst_0';
    const key: string = makeSlotKey(instId, slot);
    this.slots.delete(key);
    this.lastDispWByKey.delete(key);
    this.lastDispHByKey.delete(key);
    if (this.manualBypassedKey === key) {
      this.manualBypassedKey = '';
      this.bypassLostFocusAtMs = 0;
    }
    if (this.attached && this.attachedKey === key) {
      this.detachCurrent();
    }
    if (this.slots.size === 0 && this.pollTimer !== -1) {
      clearInterval(this.pollTimer);
      this.pollTimer = -1;
    }
  }

  public setWindowActive(slot: number, active: boolean, instanceId?: string): void {
    const instId: string = instanceId && instanceId.length > 0 ? instanceId : 'inst_0';
    const key: string = makeSlotKey(instId, slot);
    const info: SlotImeWindowInfo | undefined = this.slots.get(key);
    if (info) {
      info.active = active;
    }
    if (!active && this.attached && this.attachedKey === key) {
      this.detachCurrent();
    } else if (active) {
      // Re-sync if Android already has an editable non-bypassed field focused in this window
      try {
        const st: DaemonImeState | undefined = this.readImeState(instId);
        if (st && st.active && st.slot === slot && !this.attached &&
            this.manualBypassedKey !== key && !shouldBypassHostImeOnPc(st.inputType)) {
          this.attachToSlot(instId, slot, st.inputType, st.imeOptions, st.lastTapX, st.lastTapY, false);
        }
      } catch (_e) {
      }
    }
  }

  public isAttachedForSlot(slot: number, instanceId?: string): boolean {
    const key: string = makeSlotKey(instanceId && instanceId.length > 0 ? instanceId : 'inst_0', slot);
    return this.attached && this.attachedKey === key;
  }

  public async toggleManualAttach(slot: number, instanceId?: string): Promise<boolean> {
    const instId: string = instanceId && instanceId.length > 0 ? instanceId : 'inst_0';
    const key: string = makeSlotKey(instId, slot);
    if (this.attached && this.attachedKey === key) {
      // User explicitly chose direct keyboard passthrough — remember until they leave text input
      // or click the keyboard icon again so focus hops (e.g. multi-box OTP) do not hijack it back.
      this.manualBypassedKey = key;
      this.bypassLostFocusAtMs = 0;
      await this.detachCurrent();
      return false;
    }
    this.manualBypassedKey = '';
    this.bypassLostFocusAtMs = 0;
    const st: DaemonImeState | undefined = this.readImeState(instId);
    const ok: boolean = await this.attachToSlot(
      instId,
      slot,
      st && st.active && st.slot === slot ? st.inputType : ANDROID_TYPE_CLASS_TEXT,
      st && st.active && st.slot === slot ? st.imeOptions : 0,
      st ? st.lastTapX : -1,
      st ? st.lastTapY : -1,
      true
    );
    return ok;
  }

  private ensurePolling(): void {
    if (this.pollTimer !== -1) return;
    this.pollTimer = setInterval(() => {
      this.pollOnce();
    }, 60);
  }

  private pollOnce(): void {
    if (this.slots.size === 0) return;
    const instIds: Set<string> = new Set<string>();
    this.slots.forEach((info: SlotImeWindowInfo) => {
      if (info.active || (this.attached && this.attachedKey === info.key)) {
        instIds.add(info.instanceId);
      }
    });
    if (instIds.size === 0) return;

    instIds.forEach((instId: string) => {
      this.pollInstance(instId);
    });
  }

  private pollInstance(instId: string): void {
    try {
      const st: DaemonImeState | undefined = this.readImeState(instId);
      if (!st) return;

      const slotKey: string = makeSlotKey(instId, st.slot);
      const cursorKey: string = makeSlotKey(instId, st.cursorSlot >= 0 ? st.cursorSlot : st.slot);
      if (st.dispW > 0 && st.dispH > 0) {
        this.lastDispWByKey.set(cursorKey, st.dispW);
        this.lastDispHByKey.set(cursorKey, st.dispH);
        this.lastDispWByKey.set(slotKey, st.dispW);
        this.lastDispHByKey.set(slotKey, st.dispH);
      }

      // Clear manual bypass only after Android genuinely leaves text input for >= 1.5s,
      // preventing brief active=0 -> active=1 focus hops across OTP boxes from re-attaching.
      if (this.manualBypassedKey.length > 0 && this.manualBypassedKey.startsWith(`${instId}#`)) {
        if (!st.active) {
          const now: number = Date.now();
          if (this.bypassLostFocusAtMs === 0) {
            this.bypassLostFocusAtMs = now;
          } else if (now - this.bypassLostFocusAtMs >= 1500) {
            this.manualBypassedKey = '';
            this.bypassLostFocusAtMs = 0;
          }
        } else {
          this.bypassLostFocusAtMs = 0;
        }
      }

      const prevSeq: number = this.lastSeqByInst.get(instId) ?? -1;
      if (st.seq !== prevSeq) {
        this.lastSeqByInst.set(instId, st.seq);
        if (st.active) {
          if (this.manualBypassedKey === slotKey) {
            // Respect user's explicit release into direct keyboard passthrough.
          } else if (!this.manualForced && shouldBypassHostImeOnPc(st.inputType)) {
            if (this.attached && this.attachedKey === slotKey) {
              hilog.info(0x0000, TAG, 'Detaching Host IME for direct ASCII/password/number field inputType=0x%{public}s',
                st.inputType.toString(16));
              this.detachCurrent();
            }
          } else {
            const target: SlotImeWindowInfo | undefined = this.slots.get(slotKey);
            if (target && target.active) {
              if (this.attached && this.attachedKey === slotKey) {
                // Already attached to this slot: avoid re-calling ctrl.attach(newEditBox=true) on
                // redundant WebView showSoftInput/onStartInput storms.
                if (this.attachedInputType !== st.inputType || this.attachedImeOptions !== st.imeOptions) {
                  this.updateAttachedAttribute(st.inputType, st.imeOptions);
                }
              } else {
                this.attachToSlot(instId, st.slot, st.inputType, st.imeOptions, st.lastTapX, st.lastTapY, false);
              }
            }
          }
        } else if (!this.manualForced && this.attached && this.attachedInstanceId === instId) {
          this.detachCurrent();
        }
      }

      const prevCursorSeq: number = this.lastCursorSeqByInst.get(instId) ?? -1;
      if (st.cursorSeq !== prevCursorSeq) {
        this.lastCursorSeqByInst.set(instId, st.cursorSeq);
        if (this.attached && this.attachedKey === cursorKey && st.cursorX >= 0 && st.cursorY >= 0) {
          this.updateCursorForSlot(instId, st.cursorSlot, st.cursorX, st.cursorY, st.cursorH);
        }
      }
    } catch (_e) {
    }
  }

  private updateAttachedAttribute(inputType: number, imeOptions: number): void {
    const ctrl: inputMethod.InputMethodController | undefined = this.controller;
    if (!ctrl || !this.attached) return;
    this.attachedInputType = inputType;
    this.attachedImeOptions = imeOptions;
    try {
      ctrl.updateAttribute({
        textInputType: mapAndroidInputType(inputType, this.manualForced),
        enterKeyType: mapAndroidEnterKey(imeOptions, inputType),
      }).catch(() => {});
    } catch (_e) {
    }
  }

  private computeScreenCursor(
    info: SlotImeWindowInfo,
    localX: number,
    localY: number,
    heightPx: number,
    isAndroidCoord: boolean
  ): inputMethod.CursorInfo {
    let winLeft: number = 0;
    let winTop: number = 0;
    let winW: number = 820;
    let winH: number = 1280;
    let topBarPx: number = Math.round(info.topBarVp * 2);
    try {
      const props: window.WindowProperties = info.win.getWindowProperties();
      winLeft = props.windowRect.left;
      winTop = props.windowRect.top;
      winW = props.windowRect.width > 0 ? props.windowRect.width : winW;
      winH = props.windowRect.height > 0 ? props.windowRect.height : winH;
    } catch (_e) {
    }
    try {
      topBarPx = Math.round(info.win.getUIContext().vp2px(info.topBarVp));
    } catch (_e) {
    }
    const stageH: number = Math.max(120, winH - topBarPx);
    let sx: number = localX;
    let sy: number = localY;
    let sh: number = heightPx > 0 ? heightPx : 36;
    if (isAndroidCoord && localX >= 0 && localY >= 0) {
      try {
        let dw: number = this.lastDispWByKey.get(info.key) ?? 0;
        let dh: number = this.lastDispHByKey.get(info.key) ?? 0;
        if ((dw <= 0 || dh <= 0) && !daemonClient.isRunning(info.instanceId)) {
          const ds = native.getDisplayStats(info.slot);
          dw = ds.width;
          dh = ds.height;
        }
        if (dw <= 0) dw = 720;
        if (dh <= 0) dh = 1280;
        // If stage aspect is flipped relative to native display (rotated Display 0), swap dw/dh
        if ((winW > stageH) !== (dw > dh)) {
          const tmp: number = dw;
          dw = dh;
          dh = tmp;
        }
        sx = localX * (winW / Math.max(1, dw));
        sy = localY * (stageH / Math.max(1, dh));
        sh = sh * (stageH / Math.max(1, dh));
      } catch (_e) {
      }
    }
    const cx: number = sx >= 0 ? Math.min(Math.max(12, sx), Math.max(12, winW - 12)) : Math.floor(winW * 0.35);
    const cy: number = sy >= 0
      ? Math.min(Math.max(12, sy), Math.max(12, stageH - 12))
      : Math.floor(stageH * 0.35);
    return {
      left: Math.round(winLeft + cx),
      top: Math.round(winTop + topBarPx + cy),
      width: 2,
      height: Math.max(40, Math.min(96, Math.round(sh + 12))),
    };
  }

  private updateCursorForSlot(instanceId: string, slot: number, x: number, y: number, h: number): void {
    const key: string = makeSlotKey(instanceId, slot);
    const info: SlotImeWindowInfo | undefined = this.slots.get(key);
    const ctrl: inputMethod.InputMethodController | undefined = this.controller;
    if (!info || !ctrl || !this.attached) return;
    try {
      const cur: inputMethod.CursorInfo = this.computeScreenCursor(info, x, y, h, true);
      ctrl.updateCursor(cur).catch(() => {});
    } catch (_e) {
    }
  }

  private async attachToSlot(
    instanceId: string,
    slot: number,
    inputType: number,
    imeOptions: number,
    tapX: number,
    tapY: number,
    isManual: boolean
  ): Promise<boolean> {
    if (this.attachBusy) return this.attached;
    const key: string = makeSlotKey(instanceId, slot);
    const info: SlotImeWindowInfo | undefined = this.slots.get(key);
    if (!info) return false;
    const ctrl: inputMethod.InputMethodController | undefined = this.ensureController();
    if (!ctrl) return false;

    this.attachBusy = true;
    try {
      if (this.attached && this.attachedKey !== key) {
        this.setNativeHostImeActive(this.attachedInstanceId, this.attachedSlot, false);
        this.unbindPostAttachListeners(ctrl);
        try {
          await ctrl.detach();
        } catch (_e) {
        }
        this.attached = false;
        this.attachedKey = '';
        this.attachedSlot = -1;
        this.attachedInputType = -1;
        this.attachedImeOptions = -1;
      }

      let winId: number = 0;
      try {
        winId = info.win.getWindowProperties().id;
      } catch (_e) {
      }

      const cursor: inputMethod.CursorInfo = this.computeScreenCursor(info, tapX, tapY, 36, false);
      const textConfig: inputMethod.TextConfig = {
        inputAttribute: {
          textInputType: mapAndroidInputType(inputType, isManual),
          enterKeyType: mapAndroidEnterKey(imeOptions, inputType),
        },
        cursorInfo: cursor,
        windowId: winId > 0 ? winId : undefined,
        newEditBox: true,
      };

      // Mark active BEFORE await ctrl.attach so game touch keymaps are suppressed immediately
      // with zero async race window while IMF attaches.
      this.attachedInstanceId = instanceId;
      this.attachedSlot = slot;
      this.setNativeHostImeActive(instanceId, slot, true);
      await ctrl.attach(true, textConfig);
      this.bindPostAttachListeners(ctrl);
      if (winId > 0) {
        try {
          await ctrl.setCallingWindow(winId);
        } catch (_e) {
        }
      }
      try {
        await ctrl.updateCursor(cursor);
      } catch (_e) {
      }

      this.attached = true;
      this.attachedKey = key;
      this.attachedInstanceId = instanceId;
      this.attachedSlot = slot;
      this.attachedInputType = inputType;
      this.attachedImeOptions = imeOptions;
      this.manualForced = isManual;
      AppStorage.setOrCreate<number>('hostImeAttachedSlot', slot);
      hilog.info(0x0000, TAG, 'Host IME attached inst=%{public}s slot=%{public}d winId=%{public}d inputType=0x%{public}s cursor=(%{public}d,%{public}d) manual=%{public}d',
        instanceId, slot, winId, inputType.toString(16), cursor.left, cursor.top, isManual ? 1 : 0);
      return true;
    } catch (err) {
      hilog.warn(0x0000, TAG, 'Host IME attach(inst=%{public}s slot=%{public}d) warn: %{public}s',
        instanceId, slot, String(err));
      this.setNativeHostImeActive(instanceId, slot, false);
      this.attached = false;
      this.attachedKey = '';
      this.attachedSlot = -1;
      return false;
    } finally {
      this.attachBusy = false;
    }
  }

  public async detachCurrent(): Promise<void> {
    if (!this.attached && this.attachedSlot < 0) return;
    const prevInst: string = this.attachedInstanceId;
    const prevSlot: number = this.attachedSlot;
    this.attached = false;
    this.attachedKey = '';
    this.attachedSlot = -1;
    this.attachedInputType = -1;
    this.attachedImeOptions = -1;
    this.manualForced = false;
    if (prevSlot >= 0) {
      this.setNativeHostImeActive(prevInst, prevSlot, false);
    }
    AppStorage.setOrCreate<number>('hostImeAttachedSlot', -1);
    if (this.controller) {
      this.unbindPostAttachListeners(this.controller);
      try {
        await this.controller.detach();
        hilog.info(0x0000, TAG, 'Host IME detached (inst=%{public}s prevSlot=%{public}d)', prevInst, prevSlot);
      } catch (_e) {
      }
    }
  }
}

export const hostImeManager: HostImeManager = new HostImeManager();
