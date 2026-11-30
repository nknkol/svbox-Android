import { common, Want } from '@kit.AbilityKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { window } from '@kit.ArkUI';
import native, { DisplayStats, RuntimeStatus } from 'libentry.so';
import {
  AndroidAppItem,
  AppWindowPref,
  appWindowPrefs,
  computeAdaptiveDpi,
  computeDpiForSize,
  findPresetByKey,
  getCachedIconsDir,
  loadCachedAppList,
  ResolutionPresetItem
} from '../common/AppWindowPrefs';
import {
  CtrlVKeyTracker,
  pasteFromCtrlV,
  pasteHostClipboardToAndroid,
  pollSharedWmEvents
} from '../common/InputBridgeHelper';
import { hostImeManager } from '../common/HostImeController';
import { supportsPcKeymap } from '../common/DeviceProfile';
import {
  applyKeymapToNative,
  KeymapProfile,
  keymapStore
} from '../common/KeymapStore';
import {
  KeymapEditorOverlay,
  KeymapHintLayer,
  MacroAutomationOverlay
} from '../components/KeymapOverlay';
import { DeviceInstance, instanceManager } from '../model/InstanceModel';
import { daemonClient, DaemonRuntimeStatus, daemonXComponentId } from '../common/DaemonClient';
import { isPcDevice } from '../common/DeviceProfile';
import {
  applyMissionIconAndQuickBar,
  argbToHex,
  getSlotWindow,
  isColorDark,
  snapWindowToStageAspect,
  updateDecorButtonTheme,
  WindowSnapResult
} from '../common/WindowHelper';

const TAG: string = 'SvboxAppPage';

interface WmBasicReply {
  ok?: boolean;
  displayId?: number;
  rc?: number;
  error?: string;
}

@Entry({ useSharedStorage: true })
@Component
struct AppWindowPage {
  @LocalStorageProp('instanceId') instanceId: string = 'inst_0';
  @LocalStorageProp('androidPkg') androidPkg: string = '';
  @LocalStorageProp('androidComp') androidComp: string = '';
  @LocalStorageProp('androidLabel') androidLabel: string = '';
  @LocalStorageLink('displaySlot') displaySlot: number = -1;
  @LocalStorageProp('moveTaskId') moveTaskId: number = -1;
  @LocalStorageProp('relaunchSeq') @Watch('onRelaunchSeq') relaunchSeq: number = 0;
  @LocalStorageProp('sandboxTempDir') sandboxTempDir: string = '';
  @LocalStorageProp('sandboxFilesDir') sandboxFilesDir: string = '';
  @LocalStorageProp('safeTopVp') safeTopVp: number = 0;
  @LocalStorageProp('safeBottomVp') safeBottomVp: number = 0;
  @LocalStorageProp('winPxW') @Watch('onWindowSizeChanged') winPxW: number = 860;
  @LocalStorageProp('winPxH') @Watch('onWindowSizeChanged') winPxH: number = 1380;
  @LocalStorageProp('decorRightAvoidVp') decorRightAvoidVp: number = 136;
  @LocalStorageProp('iconSetupStarted') iconSetupStarted: boolean = false;
  @StorageProp('hostImeAttachedSlot') hostImeAttachedSlot: number = -1;

  @State private winMode: string = 'adaptive';
  @State private presetKey: string = '720x1280';
  @State private curHz: number = 120;
  @State private dispW: number = 720;
  @State private dispH: number = 1080;
  @State private stageVpW: number = 0;
  @State private stageVpH: number = 0;
  @State private barVpW: number = 430;
  @State private stageReady: boolean = false;
  @State private ready: boolean = false;
  @State private launchError: boolean = false;
  @State private bannerText: string = '';
  @State private iconUri: string = '';
  @State private topBarHex: string = isPcDevice() ? '#161920' : '#FFFFFF';
  @State private isDarkBar: boolean = isPcDevice();
  @State private keymapProfile: KeymapProfile = { pkg: '', enabled: false, showHints: true, items: [] };
  @State private showKeymapEditor: boolean = false;
  @State private showMacroPanel: boolean = false;

  private bootPollTimer: number = -1;
  private resizeDebounceTimer: number = -1;
  private compatSnapTimer: number = -1;
  private compatSnapInFlight: boolean = false;
  private compatIgnoreSnapUntilMs: number = 0;
  private compatLastSnapW: number = 0;
  private compatLastSnapH: number = 0;
  private resizeInFlight: boolean = false;
  private pendingResizeW: number = 0;
  private pendingResizeH: number = 0;
  private lastAppliedW: number = 0;
  private lastAppliedH: number = 0;
  private displayCreated: boolean = false;
  private iconApplied: boolean = false;
  private lastSampledArgb: number = 0;
  private curAppMeta: AndroidAppItem | undefined = undefined;
  private ctrlVTracker: CtrlVKeyTracker = new CtrlVKeyTracker();
  private svboxPath: string = '/storage/Users/currentUser/Workspace/svbox/build/svbox';
  private androidDir: string = '/storage/Users/currentUser/Workspace/svbox-Android';

  private lookupAppMeta(): AndroidAppItem | undefined {
    let cached: AndroidAppItem[] | undefined = AppStorage.get<AndroidAppItem[]>('androidApps');
    if (!cached || cached.length === 0) {
      const filesDir: string = this.sandboxFilesDir.length > 0
        ? this.sandboxFilesDir : '/data/storage/el2/base/haps/entry/files';
      const primary: DeviceInstance | undefined =
        instanceManager.getById(filesDir, 'inst_0') ?? instanceManager.getAll(filesDir)[0];
      cached = loadCachedAppList(filesDir, primary ? primary.dataSubdir : 'userdata14');
    }
    if (cached) {
      for (let i: number = 0; i < cached.length; i++) {
        if (cached[i].packageName === this.androidPkg) {
          return cached[i];
        }
      }
    }
    return undefined;
  }

  private computeAdaptiveTargetSize(): number[] {
    let physW: number = 860;
    let physH: number = 1300;
    if (this.stageVpW > 100 && this.stageVpH > 100) {
      try {
        const uiCtx = this.getUIContext();
        physW = Math.round(uiCtx.vp2px(this.stageVpW));
        physH = Math.round(uiCtx.vp2px(this.stageVpH));
      } catch (_e) {
        physW = Math.round(this.stageVpW * 2);
        physH = Math.round(this.stageVpH * 2);
      }
    } else if (this.winPxW > 200 && this.winPxH > 260) {
      physW = this.winPxW;
      physH = Math.max(320, this.winPxH - 80);
    }

    // Uniform scale down only if longer side exceeds 2400px, keeping 1:1 aspect ratio
    const maxSide: number = Math.max(physW, physH);
    const scale: number = maxSide > 2400 ? (2400 / maxSide) : 1.0;
    let targetW: number = Math.max(320, Math.round(physW * scale));
    let targetH: number = Math.max(320, Math.round(physH * scale));
    targetW = targetW - (targetW % 2);
    targetH = targetH - (targetH % 2);
    return [targetW, targetH];
  }

  private loadPrefs(): void {
    this.curAppMeta = this.lookupAppMeta();
    const globalHz: number = AppStorage.get<number>('refreshRate') ?? 120;
    const pref: AppWindowPref = appWindowPrefs.getPref(
      this.sandboxFilesDir, this.androidPkg, this.curAppMeta, globalHz
    );
    this.winMode = pref.mode;
    this.presetKey = pref.presetKey;
    this.curHz = pref.refreshRate;
    if (this.winMode === 'adaptive') {
      const sz: number[] = this.computeAdaptiveTargetSize();
      this.dispW = sz[0];
      this.dispH = sz[1];
    } else {
      const p: ResolutionPresetItem = findPresetByKey(this.presetKey);
      this.dispW = p.w;
      this.dispH = p.h;
    }
    this.refreshIconUri();
  }

  private refreshIconUri(): void {
    const filesDir: string = this.sandboxFilesDir.length > 0
      ? this.sandboxFilesDir : '/data/storage/el2/base/haps/entry/files';
    const targetInst: DeviceInstance | undefined =
      instanceManager.getById(filesDir, this.instanceId) ??
      instanceManager.getById(filesDir, 'inst_0') ??
      instanceManager.getAll(filesDir)[0];
    const fallbackIconsDir: string = getCachedIconsDir(filesDir, targetInst ? targetInst.dataSubdir : 'userdata14');
    const runtimeIconsDir: string = native.daemonGetIconsDir(this.instanceId);
    const iconsDir: string = runtimeIconsDir.length > 0 ? runtimeIconsDir : fallbackIconsDir;
    if (iconsDir.length > 0 && this.androidPkg.length > 0) {
      this.iconUri = `file://${iconsDir}/${this.androidPkg}.png`;
      if (!this.iconApplied && !this.iconSetupStarted) {
        const win: window.Window | undefined = getSlotWindow(this.displaySlot);
        const ctx: common.UIAbilityContext | undefined =
          this.getUIContext().getHostContext() as common.UIAbilityContext;
        if (win && ctx) {
          this.iconApplied = true;
          const label: string = this.androidLabel.length > 0 ? this.androidLabel : this.androidPkg;
          applyMissionIconAndQuickBar(ctx, win, this.androidPkg, label, `${iconsDir}/${this.androidPkg}.png`);
        }
      }
    }
  }

  private persistPref(): void {
    appWindowPrefs.savePref(this.sandboxFilesDir, this.androidPkg, {
      mode: this.winMode,
      presetKey: this.presetKey,
      refreshRate: this.curHz,
      winW: this.winPxW > 200 ? this.winPxW : 860,
      winH: this.winPxH > 200 ? this.winPxH : 1380,
    });
  }

  private bindSlotHelpers(): void {
    if (this.displaySlot < 1) return;
    try {
      native.setCtrlVHandler(this.displaySlot, (slot: number): void => {
        pasteFromCtrlV(slot);
      });
      native.daemonSetRefreshRate(this.instanceId, this.displaySlot, this.curHz);
      if (supportsPcKeymap()) {
        const kmDir: string = this.sandboxFilesDir.length > 0
          ? this.sandboxFilesDir : '/data/storage/el2/base/haps/entry/files';
        this.keymapProfile = keymapStore.getProfile(kmDir, this.androidPkg);
        applyKeymapToNative(this.displaySlot, this.keymapProfile);
      }
    } catch (_e) {
    }
  }

  aboutToAppear(): void {
    this.loadPrefs();
    this.bindSlotHelpers();

    // Direct cold-launch from HarmonyOS desktop shortcut:
    // silently start the Fusion daemon while showing a clean native-style app splash screen.
    if (!daemonClient.isRunning(this.instanceId)) {
      this.bannerText = '';
      const tempDir: string = this.sandboxTempDir.length > 0
        ? this.sandboxTempDir
        : '/data/storage/el2/base/haps/entry/temp';
      const filesDir: string = this.sandboxFilesDir.length > 0
        ? this.sandboxFilesDir
        : '/data/storage/el2/base/haps/entry/files';
      const targetInst: DeviceInstance | undefined =
        instanceManager.getById(filesDir, this.instanceId) ??
        instanceManager.getById(filesDir, 'inst_0') ??
        instanceManager.getAll(filesDir)[0];
      if (targetInst) {
        daemonClient.startForInstance(targetInst, tempDir, this.svboxPath, this.androidDir, 'full')
          .then(() => {
            if (this.displaySlot < 1 && this.androidPkg.length > 0) {
              this.displaySlot = native.daemonAllocDisplaySlot(this.instanceId, this.androidPkg);
              this.bindSlotHelpers();
            }
          })
          .catch((e: Error) => {
            this.launchError = true;
            this.bannerText = `启动融合模式失败：${String(e)}`;
          });
      }
    } else if (this.displaySlot < 1 && this.androidPkg.length > 0) {
      this.displaySlot = native.daemonAllocDisplaySlot(this.instanceId, this.androidPkg);
      this.bindSlotHelpers();
    }

    this.bootPollTimer = setInterval(() => {
      this.tickStatus();
    }, 350);
    this.tickStatus();
  }

  aboutToDisappear(): void {
    if (this.bootPollTimer !== -1) {
      clearInterval(this.bootPollTimer);
      this.bootPollTimer = -1;
    }
    if (this.resizeDebounceTimer !== -1) {
      clearTimeout(this.resizeDebounceTimer);
      this.resizeDebounceTimer = -1;
    }
    if (this.compatSnapTimer !== -1) {
      clearTimeout(this.compatSnapTimer);
      this.compatSnapTimer = -1;
    }
    try {
      this.ctrlVTracker.reset();
      if (this.displaySlot >= 1) {
        native.clearCtrlVHandler(this.displaySlot);
        native.daemonSetKeymap(this.instanceId, this.displaySlot, false, '');
      }
    } catch (_e) {
    }
  }

  private applySampledTopColor(argb: number): void {
    if (argb === 0 || argb === this.lastSampledArgb) return;
    this.lastSampledArgb = argb;
    const hex: string = argbToHex(argb);
    const dark: boolean = isColorDark(argb);
    this.topBarHex = hex;
    hilog.info(0x0000, TAG, 'immersive topBar slot=%{public}d color=%{public}s dark=%{public}d',
      this.displaySlot, hex, dark ? 1 : 0);
    if (dark !== this.isDarkBar) {
      this.isDarkBar = dark;
      updateDecorButtonTheme(getSlotWindow(this.displaySlot), dark);
    }
  }

  private openCrossAppInNewWindow(pkg: string, comp: string, label: string, moveTaskId: number): void {
    try {
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const want: Want = {
        bundleName: 'org.svbox.android',
        abilityName: 'AppWindowAbility',
        parameters: {
          'instanceId': this.instanceId,
          'androidPkg': pkg,
          'androidComp': comp,
          'androidLabel': label.length > 0 ? label : pkg,
          'moveTaskId': String(moveTaskId),
        },
      };
      ctx.startAbility(want).catch((err: Error) => {
        hilog.warn(0x0000, TAG, 'openCrossAppInNewWindow(%{public}s) failed: %{public}s', pkg, String(err));
      });
    } catch (_e) {
    }
  }

  private tickStatus(): void {
    try {
      const st: DaemonRuntimeStatus = daemonClient.getStatus(this.instanceId, false);
      if (st.running && this.displaySlot < 1 && this.androidPkg.length > 0) {
        this.displaySlot = native.daemonAllocDisplaySlot(this.instanceId, this.androidPkg);
        this.bindSlotHelpers();
      }
      if (!this.displayCreated) {
        if (st.wmAgentReady && this.displaySlot >= 1 && (this.stageReady || this.winMode !== 'adaptive')) {
          if (this.winMode === 'adaptive') {
            const sz: number[] = this.computeAdaptiveTargetSize();
            this.dispW = sz[0];
            this.dispH = sz[1];
          }
          this.refreshIconUri();
          this.createAndLaunchDisplay();
        } else {
          this.bannerText = '';
        }
        return;
      }
      if (this.displaySlot >= 1) {
        try {
          const dStats: DisplayStats = native.getDisplayStats(this.displaySlot);
          if (dStats && dStats.topBarColor !== 0) {
            this.applySampledTopColor(dStats.topBarColor);
          }
        } catch (_ds) {
        }
      }
      pollSharedWmEvents(this.instanceId, (pkg: string, comp: string, label: string, taskId: number): void => {
        this.openCrossAppInNewWindow(pkg, comp, label, taskId);
      });
    } catch (_e) {
    }
  }

  private measureCompatChromePx(): number | undefined {
    if (this.winPxH <= 0 || this.stageVpH <= 100) return undefined;
    try {
      const stagePxH: number = Math.round(this.getUIContext().vp2px(this.stageVpH));
      const diff: number = this.winPxH - stagePxH;
      if (diff > 20 && diff < 260) {
        return diff;
      }
    } catch (_e) {
    }
    return undefined;
  }

  private applyWindowAspectPolicy(needUpdateRect: boolean): void {
    if (!isPcDevice()) return;
    const win: window.Window | undefined = getSlotWindow(this.displaySlot);
    if (!win) return;
    if (this.winMode === 'adaptive') {
      try {
        win.resetAspectRatio().catch(() => {});
      } catch (_e) {
      }
    } else {
      this.compatIgnoreSnapUntilMs = Date.now() + 280;
      snapWindowToStageAspect(
        win,
        this.dispW,
        this.dispH,
        38,
        this.measureCompatChromePx(),
        needUpdateRect ? (this.dispW > this.dispH ? 1480 : 760) : undefined
      ).then((res: WindowSnapResult) => {
        if (res.width > 0 && res.height > 0) {
          this.compatLastSnapW = res.width;
          this.compatLastSnapH = res.height;
        }
      }).catch(() => {});
    }
  }

  private modePillLabel(): string {
    if (this.winMode === 'adaptive') return '支持·自由';
    if (this.winMode === 'fixed_landscape') return '兼容·横屏';
    return '兼容·竖屏';
  }

  private async switchWindowMode(nextMode: string): Promise<void> {
    if (this.winMode === nextMode) return;
    const win: window.Window | undefined = getSlotWindow(this.displaySlot);
    this.winMode = nextMode;
    if (nextMode === 'adaptive') {
      this.applyWindowAspectPolicy(false);
      const sz: number[] = this.computeAdaptiveTargetSize();
      this.dispW = sz[0];
      this.dispH = sz[1];
      this.persistPref();
      if (this.ready && this.displaySlot >= 1) {
        this.queueAdaptiveResize(sz[0], sz[1]);
      }
      return;
    }

    const isLand: boolean = nextMode === 'fixed_landscape';
    const preset: ResolutionPresetItem = findPresetByKey(isLand ? '1280x720' : '720x1280');
    this.presetKey = preset.key;
    this.dispW = preset.w;
    this.dispH = preset.h;
    this.lastAppliedW = preset.w;
    this.lastAppliedH = preset.h;
    this.pendingResizeW = 0;
    this.pendingResizeH = 0;
    if (win) {
      this.compatIgnoreSnapUntilMs = Date.now() + 320;
      const res: WindowSnapResult = await snapWindowToStageAspect(
        win,
        preset.w,
        preset.h,
        38,
        this.measureCompatChromePx(),
        isLand ? 1480 : 760
      );
      if (res.width > 0 && res.height > 0) {
        this.compatLastSnapW = res.width;
        this.compatLastSnapH = res.height;
      }
    }
    this.persistPref();
    if (this.ready && this.displaySlot >= 1) {
      const dpi: number = computeDpiForSize(preset.w, preset.h);
      try {
        await native.daemonWmRpcAsync(this.instanceId, `RESIZE_DISPLAY ${this.displaySlot} ${preset.w} ${preset.h} ${dpi}`);
      } catch (_e) {
      }
    }
  }

  private async handleToggleHostIme(): Promise<void> {
    if (!this.ready) return;
    await hostImeManager.toggleManualAttach(this.displaySlot);
  }

  private async handlePasteClipboard(): Promise<void> {
    if (!this.ready) return;
    await pasteHostClipboardToAndroid(this.displaySlot);
  }

  private availBarVp(): number {
    return Math.max(0, this.barVpW - Math.max(152, this.decorRightAvoidVp) - 18);
  }

  private showModePillInBar(): boolean {
    return this.availBarVp() >= 250;
  }

  private showImeInBar(): boolean {
    return this.availBarVp() >= 290;
  }

  private showKeymapInBar(): boolean {
    return supportsPcKeymap() && this.availBarVp() >= 330;
  }

  private showMacroInBar(): boolean {
    return supportsPcKeymap() && this.availBarVp() >= 366;
  }

  @Builder
  private modeMenuBuilder() {
    Menu() {
      MenuItem({ content: this.winMode === 'adaptive' ? '✓ 支持模式（自由调整尺寸）' : '支持模式（自由调整尺寸）' })
        .onClick(() => { this.switchWindowMode('adaptive'); })
      MenuItem({ content: this.winMode === 'fixed_portrait' ? '✓ 兼容模式 · 竖屏（等比缩放）' : '兼容模式 · 竖屏（等比缩放）' })
        .onClick(() => { this.switchWindowMode('fixed_portrait'); })
      MenuItem({ content: this.winMode === 'fixed_landscape' ? '✓ 兼容模式 · 横屏（等比缩放）' : '兼容模式 · 横屏（等比缩放）' })
        .onClick(() => { this.switchWindowMode('fixed_landscape'); })
      MenuItem({
        content: this.hostImeAttachedSlot === this.displaySlot
          ? '关闭鸿蒙共享输入法'
          : '手动唤起鸿蒙共享输入法'
      })
        .enabled(this.ready)
        .onClick(() => { this.handleToggleHostIme(); })
      if (supportsPcKeymap()) {
        MenuItem({ content: this.showKeymapEditor ? '关闭键鼠映射编辑' : '键鼠映射布局...' })
          .onClick(() => {
            this.showMacroPanel = false;
            this.showKeymapEditor = !this.showKeymapEditor;
          })
        MenuItem({ content: this.showMacroPanel ? '关闭自动化宏面板' : '自动化脚本 / 宏录制...' })
          .onClick(() => {
            this.showKeymapEditor = false;
            this.showMacroPanel = !this.showMacroPanel;
          })
      }
    }
  }

  private async launchOrMoveIntoDisplay(): Promise<boolean> {
    if (this.moveTaskId > 0) {
      this.bannerText = `正在将「${this.androidLabel}」移至独立窗口...`;
      const mvJson: string = await native.daemonWmRpcAsync(
        this.instanceId,
        `MOVE_TASK ${this.moveTaskId} ${this.displaySlot} ${this.androidPkg}`
      );
      const mvRep: WmBasicReply = JSON.parse(mvJson) as WmBasicReply;
      if (mvRep.ok) {
        return true;
      }
      hilog.warn(0x0000, TAG, 'MOVE_TASK failed (%{public}s), falling back to LAUNCH_APP for %{public}s',
        mvRep.error ?? 'unknown', this.androidPkg);
    }
    this.bannerText = `正在打开「${this.androidLabel}」...`;
    const compArg: string = this.androidComp.length > 0 ? ` ${this.androidComp}` : '';
    const launchJson: string = await native.daemonWmRpcAsync(
      this.instanceId,
      `LAUNCH_APP ${this.displaySlot} ${this.androidPkg}${compArg}`
    );
    const lRep: WmBasicReply = JSON.parse(launchJson) as WmBasicReply;
    if (!lRep.ok) {
      const rcTxt: string = lRep.rc !== undefined ? ` (rc=${lRep.rc})` : '';
      this.launchError = true;
      this.bannerText = `无法启动「${this.androidLabel}」：应用可能未安装或已退出${rcTxt}`;
      hilog.error(0x0000, TAG, 'LAUNCH_APP failed pkg=%{public}s reply=%{public}s', this.androidPkg, launchJson);
      return false;
    }
    return true;
  }

  private async createAndLaunchDisplay(): Promise<void> {
    if (this.displayCreated || this.displaySlot < 1) return;
    this.displayCreated = true;
    this.launchError = false;
    const dpi: number = this.winMode === 'adaptive'
      ? computeAdaptiveDpi(this.dispW, this.dispH)
      : computeDpiForSize(this.dispW, this.dispH);
    this.bannerText = `正在打开「${this.androidLabel}」...`;
    try {
      const createJson: string = await native.daemonWmRpcAsync(
        this.instanceId,
        `CREATE_DISPLAY ${this.displaySlot} ${this.dispW} ${this.dispH} ${dpi} ${this.curHz} ${this.androidPkg}`
      );
      const rep: WmBasicReply = JSON.parse(createJson) as WmBasicReply;
      if (!rep.ok) {
        this.displayCreated = false;
        this.launchError = true;
        this.bannerText = `建屏失败: ${rep.error ?? 'unknown'}`;
        return;
      }

      const launched: boolean = await this.launchOrMoveIntoDisplay();
      this.lastAppliedW = this.dispW;
      this.lastAppliedH = this.dispH;
      this.applyWindowAspectPolicy(false);
      native.daemonSetRefreshRate(this.instanceId, this.displaySlot, this.curHz);
      native.daemonSetDisplayVisible(this.instanceId, this.displaySlot, true);
      if (!launched) {
        return;
      }
      this.ready = true;
      this.launchError = false;
      this.bannerText = '';
    } catch (err) {
      this.displayCreated = false;
      this.launchError = true;
      this.bannerText = `启动异常: ${String(err)}`;
      hilog.error(0x0000, TAG, 'createAndLaunchDisplay failed: %{public}s', String(err));
    }
  }

  private async retryLaunch(): Promise<void> {
    if (this.displaySlot < 1) return;
    this.launchError = false;
    if (!this.displayCreated) {
      await this.createAndLaunchDisplay();
      return;
    }
    try {
      const launched: boolean = await this.launchOrMoveIntoDisplay();
      if (launched) {
        this.ready = true;
        this.launchError = false;
        this.bannerText = '';
      }
    } catch (err) {
      this.launchError = true;
      this.bannerText = `启动异常: ${String(err)}`;
    }
  }

  private onRelaunchSeq(): void {
    if (!this.ready || this.displaySlot < 1) return;
    if (this.moveTaskId > 0) {
      native.daemonWmRpcAsync(this.instanceId, `MOVE_TASK ${this.moveTaskId} ${this.displaySlot} ${this.androidPkg}`)
        .then((raw: string) => {
          try {
            const rep: WmBasicReply = JSON.parse(raw) as WmBasicReply;
            if (!rep.ok) {
              native.daemonWmRpcAsync(this.instanceId, `FOCUS_DISPLAY ${this.displaySlot}`).catch(() => {});
            }
          } catch (_e) {
          }
        })
        .catch(() => {});
    } else {
      native.daemonWmRpcAsync(this.instanceId, `FOCUS_DISPLAY ${this.displaySlot}`).catch(() => {});
    }
  }

  private onWindowSizeChanged(): void {
    this.persistPref();
    if (this.winMode === 'adaptive') {
      this.scheduleAdaptiveResize();
    } else {
      this.scheduleCompatAspectSnap();
    }
  }

  private scheduleCompatAspectSnap(): void {
    if (this.winMode === 'adaptive' || this.winPxW <= 100 || this.winPxH <= 100) return;
    if (Date.now() < this.compatIgnoreSnapUntilMs) return;
    if (Math.abs(this.winPxW - this.compatLastSnapW) <= 1 && Math.abs(this.winPxH - this.compatLastSnapH) <= 1) {
      return;
    }
    if (this.compatSnapTimer !== -1) {
      clearTimeout(this.compatSnapTimer);
    }
    this.compatSnapTimer = setTimeout(() => {
      this.compatSnapTimer = -1;
      this.runCompatAspectSnap();
    }, 90);
  }

  private async runCompatAspectSnap(): Promise<void> {
    if (this.compatSnapInFlight || this.winMode === 'adaptive') return;
    const win: window.Window | undefined = getSlotWindow(this.displaySlot);
    if (!win) return;
    this.compatSnapInFlight = true;
    try {
      const res: WindowSnapResult = await snapWindowToStageAspect(
        win,
        this.dispW,
        this.dispH,
        38,
        this.measureCompatChromePx()
      );
      if (res.width > 0 && res.height > 0) {
        this.compatLastSnapW = res.width;
        this.compatLastSnapH = res.height;
        if (res.resized) {
          this.compatIgnoreSnapUntilMs = Date.now() + 260;
        }
      }
    } catch (_e) {
    } finally {
      this.compatSnapInFlight = false;
    }
  }

  private scheduleAdaptiveResize(): void {
    if (!this.ready || this.winMode !== 'adaptive' || !this.stageReady) return;
    if (this.resizeDebounceTimer !== -1) {
      clearTimeout(this.resizeDebounceTimer);
    }
    this.resizeDebounceTimer = setTimeout(() => {
      this.resizeDebounceTimer = -1;
      const sz: number[] = this.computeAdaptiveTargetSize();
      this.queueAdaptiveResize(sz[0], sz[1]);
    }, 80);
  }

  private queueAdaptiveResize(targetW: number, targetH: number): void {
    if (!this.ready || this.winMode !== 'adaptive' || this.displaySlot < 1) return;
    if (Math.abs(targetW - this.lastAppliedW) < 4 && Math.abs(targetH - this.lastAppliedH) < 4 && !this.resizeInFlight) {
      return;
    }
    this.pendingResizeW = targetW;
    this.pendingResizeH = targetH;
    if (this.resizeInFlight) {
      return;
    }
    this.drainAdaptiveResizeQueue();
  }

  private async drainAdaptiveResizeQueue(): Promise<void> {
    if (this.resizeInFlight) return;
    this.resizeInFlight = true;
    try {
      while (this.pendingResizeW > 0 && this.pendingResizeH > 0 && this.winMode === 'adaptive' && this.ready) {
        const w: number = this.pendingResizeW;
        const h: number = this.pendingResizeH;
        this.pendingResizeW = 0;
        this.pendingResizeH = 0;
        if (Math.abs(w - this.lastAppliedW) < 4 && Math.abs(h - this.lastAppliedH) < 4) {
          continue;
        }
        const dpi: number = computeAdaptiveDpi(w, h);
        this.dispW = w;
        this.dispH = h;
        try {
          await native.daemonWmRpcAsync(this.instanceId, `RESIZE_DISPLAY ${this.displaySlot} ${w} ${h} ${dpi}`);
          this.lastAppliedW = w;
          this.lastAppliedH = h;
        } catch (_e) {
          break;
        }
      }
    } finally {
      this.resizeInFlight = false;
    }
  }

  private async toggleOrientation(): Promise<void> {
    const win: window.Window | undefined = getSlotWindow(this.displaySlot);
    const isLandscapeNow: boolean = this.dispW > this.dispH;
    if (this.winMode === 'adaptive') {
      const targetWinW: number = isLandscapeNow ? 860 : 1480;
      const targetWinH: number = isLandscapeNow ? 1380 : 940;
      if (win) {
        try {
          await win.resize(targetWinW, targetWinH);
        } catch (_e) {
        }
      }
      return;
    }

    // Compat mode: switch between fixed_portrait (720x1280) and fixed_landscape (1280x720)
    await this.switchWindowMode(isLandscapeNow ? 'fixed_portrait' : 'fixed_landscape');
  }

  private computeFitWidth(): number {
    if (!this.stageReady || this.stageVpW <= 0 || this.stageVpH <= 0) {
      return 120;
    }
    const padW: number = Math.max(120, this.stageVpW);
    const padH: number = Math.max(120, this.stageVpH);
    const aspect: number = this.dispW / Math.max(1, this.dispH);
    const stageAspect: number = padW / padH;
    if (Math.abs(stageAspect - aspect) / aspect < 0.015) {
      return padW;
    }
    if (stageAspect > aspect) {
      return Math.max(120, padH * aspect);
    }
    return padW;
  }

  private computeFitHeight(): number {
    if (!this.stageReady || this.stageVpW <= 0 || this.stageVpH <= 0) {
      return 120;
    }
    const padW: number = Math.max(120, this.stageVpW);
    const padH: number = Math.max(120, this.stageVpH);
    const aspect: number = this.dispW / Math.max(1, this.dispH);
    const stageAspect: number = padW / padH;
    if (Math.abs(stageAspect - aspect) / aspect < 0.015) {
      return padH;
    }
    if (stageAspect > aspect) {
      return padH;
    }
    return Math.max(120, padW / aspect);
  }

  private getOverlayW(): number {
    return this.winMode === 'adaptive' ? Math.max(120, this.stageVpW) : this.computeFitWidth();
  }

  private getOverlayH(): number {
    return this.winMode === 'adaptive' ? Math.max(120, this.stageVpH) : this.computeFitHeight();
  }

  private handleSaveKeymap(profile: KeymapProfile): void {
    const filesDir: string = this.sandboxFilesDir.length > 0
      ? this.sandboxFilesDir : '/data/storage/el2/base/haps/entry/files';
    this.keymapProfile = profile;
    this.showKeymapEditor = false;
    keymapStore.saveProfile(filesDir, profile);
    applyKeymapToNative(this.displaySlot, profile);
  }

  private titleInkColor(): string {
    return this.isDarkBar ? '#F3F4F6' : '#181C24';
  }

  private buttonHoverBg(): string {
    return this.isDarkBar ? '#1FFFFFFF' : '#14000000';
  }

  build() {
    Column() {
      // PC keeps an immersive 38vp desktop titlebar; Mobile/Tablet has NO custom titlebar
      // so the Fusion app window looks and behaves identically to a native HarmonyOS app.
      if (isPcDevice()) {
      Row({ space: 6 }) {
        // Back button (native HarmonyOS SymbolGlyph)
        Button({ type: ButtonType.Normal }) {
          SymbolGlyph($r('sys.symbol.chevron_left'))
            .fontSize(16)
            .fontColor([this.titleInkColor()])
        }
        .width(28)
        .height(28)
        .flexShrink(0)
        .borderRadius(6)
        .backgroundColor(Color.Transparent)
        .stateStyles({
          pressed: { .backgroundColor(this.buttonHoverBg()) }
        })
        .onClick(() => {
          if (this.ready) {
            native.daemonWmRpcAsync(this.instanceId, `SEND_KEY ${this.displaySlot} 4`).catch(() => {});
          }
        })

        if (this.iconUri.length > 0) {
          Image(this.iconUri)
            .width(18)
            .height(18)
            .flexShrink(0)
            .borderRadius(4)
            .objectFit(ImageFit.Contain)
        }

        Text(this.androidLabel.length > 0 ? this.androidLabel : this.androidPkg)
          .fontSize(13)
          .fontWeight(FontWeight.Medium)
          .fontColor(this.titleInkColor())
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)

        if (this.showModePillInBar()) {
          Button({ type: ButtonType.Normal }) {
            Text(this.modePillLabel())
              .fontSize(11)
              .fontWeight(FontWeight.Medium)
              .fontColor(this.titleInkColor())
              .maxLines(1)
          }
          .height(24)
          .flexShrink(0)
          .padding({ left: 8, right: 8 })
          .borderRadius(12)
          .backgroundColor(this.buttonHoverBg())
          .bindMenu(this.modeMenuBuilder())
        }

        if (this.showKeymapInBar()) {
          Button({ type: ButtonType.Normal }) {
            SymbolGlyph($r('sys.symbol.gamecontroller'))
              .fontSize(15)
              .fontColor([this.keymapProfile.enabled || this.showKeymapEditor ? '#38BDF8' : this.titleInkColor()])
          }
          .width(28)
          .height(28)
          .flexShrink(0)
          .borderRadius(6)
          .backgroundColor(Color.Transparent)
          .stateStyles({
            pressed: { .backgroundColor(this.buttonHoverBg()) }
          })
          .onClick(() => {
            this.showMacroPanel = false;
            this.showKeymapEditor = !this.showKeymapEditor;
          })
        }

        if (this.showMacroInBar()) {
          Button({ type: ButtonType.Normal }) {
            SymbolGlyph($r('sys.symbol.bolt_fill'))
              .fontSize(15)
              .fontColor([this.showMacroPanel ? '#38BDF8' : this.titleInkColor()])
          }
          .width(28)
          .height(28)
          .flexShrink(0)
          .borderRadius(6)
          .backgroundColor(Color.Transparent)
          .stateStyles({
            pressed: { .backgroundColor(this.buttonHoverBg()) }
          })
          .onClick(() => {
            this.showKeymapEditor = false;
            this.showMacroPanel = !this.showMacroPanel;
          })
        }

        if (this.showImeInBar()) {
          Button({ type: ButtonType.Normal }) {
            SymbolGlyph($r('sys.symbol.keyboard'))
              .fontSize(15)
              .fontColor([this.hostImeAttachedSlot === this.displaySlot ? '#38BDF8' : this.titleInkColor()])
          }
          .width(28)
          .height(28)
          .flexShrink(0)
          .borderRadius(6)
          .backgroundColor(Color.Transparent)
          .stateStyles({
            pressed: { .backgroundColor(this.buttonHoverBg()) }
          })
          .onClick(() => {
            this.handleToggleHostIme();
          })
        }

        // Single Portrait/Landscape toggle button
        Button({ type: ButtonType.Normal }) {
          SymbolGlyph($r('sys.symbol.screen_rotation'))
            .fontSize(16)
            .fontColor([this.titleInkColor()])
        }
        .width(28)
        .height(28)
        .flexShrink(0)
        .borderRadius(6)
        .backgroundColor(Color.Transparent)
        .stateStyles({
          pressed: { .backgroundColor(this.buttonHoverBg()) }
        })
        .onClick(() => {
          this.toggleOrientation();
        })

        PasteButton({
          icon: PasteIconStyle.LINES,
          buttonType: ButtonType.Normal
        })
          .width(28)
          .height(28)
          .iconSize(16)
          .iconColor('#F3F4F6')
          .backgroundColor('#2B313D')
          .borderRadius(6)
          .enabled(this.ready)
          .onClick((_event: ClickEvent, result: PasteButtonOnClickResult): void => {
            if (result === PasteButtonOnClickResult.SUCCESS) {
              this.handlePasteClipboard();
            }
          })

        // Overflow More menu (always accessible even at narrow window widths)
        if (!this.showModePillInBar() || !this.showMacroInBar()) {
          Button({ type: ButtonType.Normal }) {
            SymbolGlyph($r('sys.symbol.dot_grid_1x2'))
              .fontSize(15)
              .fontColor([this.titleInkColor()])
          }
          .width(28)
          .height(28)
          .flexShrink(0)
          .borderRadius(6)
          .backgroundColor(Color.Transparent)
          .stateStyles({
            pressed: { .backgroundColor(this.buttonHoverBg()) }
          })
          .bindMenu(this.modeMenuBuilder())
        }
      }
      .width('100%')
      .height(38 + (isPcDevice() ? 0 : this.safeTopVp))
      .padding({
        top: isPcDevice() ? 0 : this.safeTopVp,
        left: 8,
        right: isPcDevice() ? Math.max(152, this.decorRightAvoidVp) : 12
      })
      .backgroundColor(this.topBarHex)
      .animation({ duration: 220, curve: Curve.EaseOut })
      .alignItems(VerticalAlign.Center)
      .onAreaChange((_oldVal: Area, newVal: Area) => {
        const w: number = Number(newVal.width);
        if (w > 100 && Math.abs(w - this.barVpW) >= 1) {
          this.barVpW = w;
        }
      })
      } else if (this.safeTopVp > 0) {
        Row()
          .width('100%')
          .height(this.safeTopVp)
          .backgroundColor(this.topBarHex)
          .animation({ duration: 220, curve: Curve.EaseOut })
      }

      // Zero-copy Vulkan surface viewport for this Android VirtualDisplay (cross-process via OHIPC)
      Stack({ alignContent: Alignment.Center }) {
        if (this.displaySlot >= 1) {
          XComponent({
            id: daemonXComponentId(this.instanceId, this.displaySlot),
            type: XComponentType.SURFACE,
            libraryname: 'entry'
          })
            .focusable(true)
            .defaultFocus(true)
            .onKeyPreIme((ev: KeyEvent): boolean => this.ctrlVTracker.handleKeyEvent(ev, this.displaySlot))
            .width(this.winMode === 'adaptive' ? '100%' : this.computeFitWidth())
            .height(this.winMode === 'adaptive' ? '100%' : this.computeFitHeight())
            .backgroundColor('#000000')
        }

        if (this.keymapProfile.enabled && this.keymapProfile.showHints &&
            !this.showKeymapEditor && this.keymapProfile.items.length > 0 && this.stageReady) {
          KeymapHintLayer({
            items: this.keymapProfile.items,
            viewW: this.getOverlayW(),
            viewH: this.getOverlayH(),
          })
        }

        if (this.showKeymapEditor && this.stageReady) {
          KeymapEditorOverlay({
            pkg: this.androidPkg,
            viewW: this.getOverlayW(),
            viewH: this.getOverlayH(),
            initialProfile: this.keymapProfile,
            onSave: (p: KeymapProfile) => { this.handleSaveKeymap(p); },
            onClose: () => { this.showKeymapEditor = false; },
          })
        }

        if (this.showMacroPanel && this.stageReady) {
          MacroAutomationOverlay({
            filesDir: this.sandboxFilesDir.length > 0
              ? this.sandboxFilesDir : '/data/storage/el2/base/haps/entry/files',
            pkg: this.androidPkg,
            displaySlot: this.displaySlot,
            viewW: this.getOverlayW(),
            viewH: this.getOverlayH(),
            onClose: () => { this.showMacroPanel = false; },
          })
        }

        if (!this.ready || this.launchError) {
          Column({ space: 16 }) {
            if (this.iconUri.length > 0) {
              Image(this.iconUri)
                .width(72)
                .height(72)
                .borderRadius(18)
                .objectFit(ImageFit.Contain)
            } else {
              SymbolGlyph($r('sys.symbol.square_grid_2x2'))
                .fontSize(48)
                .fontColor([$r('sys.color.brand')])
            }
            Text(this.androidLabel.length > 0 ? this.androidLabel : this.androidPkg)
              .fontSize(16)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_primary'))
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
            if (!this.launchError) {
              LoadingProgress()
                .width(26)
                .height(26)
                .color($r('sys.color.brand'))
            } else {
              Text(this.bannerText.length > 0 ? this.bannerText : '应用启动失败')
                .fontSize(13)
                .fontColor($r('sys.color.font_secondary'))
                .textAlign(TextAlign.Center)
                .constraintSize({ maxWidth: 280 })
              Row({ space: 10 }) {
                Button('重试', { type: ButtonType.Capsule })
                  .height(32)
                  .fontSize(13)
                  .fontColor($r('sys.color.font_on_primary'))
                  .backgroundColor($r('sys.color.brand'))
                  .onClick(() => { this.retryLaunch(); })
                Button('关闭', { type: ButtonType.Capsule })
                  .height(32)
                  .fontSize(13)
                  .fontColor($r('sys.color.font_primary'))
                  .backgroundColor($r('sys.color.comp_background_tertiary'))
                  .onClick(() => {
                    const ctx: common.UIAbilityContext =
                      this.getUIContext().getHostContext() as common.UIAbilityContext;
                    ctx.terminateSelf().catch(() => {});
                  })
              }
            }
          }
          .width('100%')
          .height('100%')
          .justifyContent(FlexAlign.Center)
          .alignItems(HorizontalAlign.Center)
          .backgroundColor($r('sys.color.background_primary'))
        }
      }
      .width('100%')
      .layoutWeight(1)
      .backgroundColor(this.topBarHex)
      .animation({ duration: 220, curve: Curve.EaseOut })
      .onAreaChange((_oldVal: Area, newVal: Area) => {
        const w: number = Number(newVal.width);
        const h: number = Number(newVal.height);
        if (w > 100 && h > 100) {
          const changed: boolean = Math.abs(w - this.stageVpW) >= 1 || Math.abs(h - this.stageVpH) >= 1;
          this.stageVpW = w;
          this.stageVpH = h;
          if (!this.stageReady) {
            this.stageReady = true;
            if (this.winMode === 'adaptive') {
              const sz: number[] = this.computeAdaptiveTargetSize();
              this.dispW = sz[0];
              this.dispH = sz[1];
            }
            this.tickStatus();
          } else if (changed) {
            this.scheduleAdaptiveResize();
          }
        }
      })
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.topBarHex)
    .onKeyPreIme((ev: KeyEvent): boolean => this.ctrlVTracker.handleKeyEvent(ev, this.displaySlot))
  }
}
