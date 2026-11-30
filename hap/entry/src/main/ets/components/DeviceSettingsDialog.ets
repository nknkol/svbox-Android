import { common } from '@kit.AbilityKit';
import { LengthUnit } from '@kit.ArkUI';
import { pasteboard } from '@kit.BasicServicesKit';
import { fileIo, picker } from '@kit.CoreFileKit';
import native, { Arm32TranslatorInfo, HostCapabilityInfo, RuntimeStatus } from 'libentry.so';
import {
  computeDpiForSize,
  REFRESH_RATES,
  RESOLUTION_PRESETS,
  ResolutionPresetItem
} from '../common/AppWindowPrefs';
import {
  AspectResolutionPreset,
  buildSameAspectResolutionPresets,
  formatMbToGb,
  getHostCapability,
  isSystemFreeformWindow,
  requiresSameAspectResolution
} from '../common/DeviceProfile';
import {
  ControlSize,
  FontSize,
  IconSize,
  Motion,
  Radius,
  Spacing
} from '../common/DesignTokens';
import {
  TANGO_OTA_PRESETS,
  tangoOtaFetcher,
  TangoOtaPreset,
  TangoOtaProgress
} from '../common/TangoOtaFetcher';
import {
  cloneInstanceRecord,
  DEVICE_MODEL_PRESETS,
  DeviceInstance,
  DeviceModelPreset,
  DISK_SIZE_OPTIONS_GB,
  formatDiskSize,
  formatGpuModeLabel,
  formatRunModeLabel,
  normalizeArm32TranslatorMode,
  normalizeCloseAction,
  normalizeDiskLimitGb,
  normalizeDisplayHost,
  normalizeGmsMode,
  normalizeSyscallMode,
  profileToCpuCores
} from '../model/InstanceModel';

interface SettingsNavTab {
  key: string;
  label: string;
  icon: Resource;
}

interface ShortcutRow {
  action: string;
  keys: string;
}

const SHORTCUT_ITEMS: ShortcutRow[] = [
  { action: '返回上一级', keys: 'Esc / 顶栏返回按钮' },
  { action: '回到桌面', keys: '顶栏主页按钮' },
  { action: '切换多任务', keys: '顶栏多任务按钮' },
  { action: '横竖屏切换', keys: '顶栏旋转按钮' },
  { action: '鼠标滚轮滚动页面', keys: '滚轮上下滚动' },
  { action: '将当前应用拆出为融合窗口', keys: '顶栏「拆出」按钮' },
];

const NAV_ITEM_H: number = 38;
const NAV_ITEM_GAP: number = 4;

@Component
struct SettingsOptionPill {
  @Prop label: string = '';
  @Prop active: boolean = false;
  onTap: () => void = (): void => {};

  build() {
    Button({ type: ButtonType.Normal }) {
      Text(this.label)
        .fontSize(FontSize.CAPTION)
        .fontWeight(this.active ? FontWeight.Medium : FontWeight.Normal)
        .fontColor(this.active ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
    }
    .height(ControlSize.BTN_SM)
    .padding({ left: Spacing.MD, right: Spacing.MD })
    .borderRadius(Radius.CAPSULE)
    .backgroundColor(this.active ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
    .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
    .hoverEffect(HoverEffect.Highlight)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
    .onClick(() => {
      this.onTap();
    })
  }
}

@Component
struct SettingsToggleRow {
  @Prop title: string = '';
  @Prop desc: string = '';
  @Prop checked: boolean = false;
  onToggle: (v: boolean) => void = (_v: boolean): void => {};

  build() {
    Row({ space: Spacing.MD }) {
      Column({ space: Spacing.XS }) {
        Text(this.title)
          .fontSize(FontSize.BODY_LG)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_primary'))
        Text(this.desc)
          .fontSize(FontSize.MICRO)
          .fontColor($r('sys.color.font_tertiary'))
      }
      .alignItems(HorizontalAlign.Start)
      .layoutWeight(1)

      Toggle({ type: ToggleType.Switch, isOn: this.checked })
        .selectedColor($r('sys.color.brand'))
        .onChange((v: boolean) => {
          this.onToggle(v);
        })
    }
    .width('100%')
    .padding({ top: Spacing.XS, bottom: Spacing.XS })
  }
}

@Component
struct SettingsDiagRow {
  @Prop label: string = '';
  @Prop textVal: string = '';
  @Prop compact: boolean = false;

  build() {
    Row({ space: Spacing.SM }) {
      Text(this.label)
        .fontSize(FontSize.CAPTION)
        .fontColor($r('sys.color.font_secondary'))
        .width(this.compact ? 90 : 116)
      Text(this.textVal)
        .fontSize(FontSize.CAPTION)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('sys.color.font_primary'))
        .layoutWeight(1)
        .maxLines(2)
        .textOverflow({ overflow: TextOverflow.Ellipsis })
    }
    .width('100%')
    .padding({ top: Spacing.XS, bottom: Spacing.XS })
  }
}

@Component
export struct DeviceSettingsSheet {
  instance: DeviceInstance | undefined = undefined;
  filesDir: string = '';
  backupDir: string = '/storage/Users/currentUser/Download/svbox-backups';
  @Prop isInstanceRunning: boolean = false;
  @Prop compactLayout: boolean = false;
  @Prop embeddedTab: boolean = false;
  onSave: (updated: DeviceInstance) => void = (): void => {};
  onCancel: () => void = (): void => {};
  onToast: (msg: string) => void = (): void => {};
  onOpenGmsRegister: () => void = (): void => {};
  onResetGmsCache: () => void = (): void => {};

  @State private containerWidthVp: number = 0;
  @State private savedEpoch: number = 0;
  @State private activeTab: string = 'perf';
  @State private activeMainTabIndex: number = 0;
  @State private draftProfile: string = 'Balanced';
  @State private draftCpuCores: number = 4;
  @State private draftMemMb: number = 4096;
  @State private draftDiskLimitGb: number = 64;
  @State private draftGpuMode: string = 'vulkan';
  @State private draftSyscallMode: string = 'adaptive';
  @State private draftArm32TranslatorMode: string = 'auto';
  @State private draftRefreshRate: number = 120;
  @State private draftRunMode: string = 'emulator';
  @State private draftDeviceType: string = 'phone';
  @State private draftResKey: string = '720x1280';
  @State private draftWidth: number = 720;
  @State private draftHeight: number = 1280;
  @State private draftDpi: number = 320;
  @State private draftEnableAudio: boolean = true;
  @State private draftEnableRoot: boolean = true;
  @State private draftEnableGms: boolean = false;
  @State private draftGmsMode: string = 'none';
  @State private draftKeepAlive: boolean = true;
  @State private draftDisplayHost: string = 'standalone';
  @State private draftFullscreenFollowOrientation: boolean = true;
  @State private draftCloseAction: string = 'background';
  @State private draftUseSharedApps: boolean = true;
  @State private draftPreventSleep: boolean = false;
  @State private draftAutoGamepad: boolean = true;
  @State private draftCompactDisk: boolean = false;
  @State private draftBrand: string = '';
  @State private draftModel: string = '';
  @State private draftAdbPort: number = 5555;

  @State private diskUsageMb: number = 0;
  @State private loadingDisk: boolean = false;
  @State private diskMeasured: boolean = false;
  @State private gsfAndroidId: string = '';
  @State private gsfBackups: string[] = [];
  @State private gsfBusy: boolean = false;
  @State private shareDir: string = '/storage/Users/currentUser/Download/svbox-share';
  @State private cleaningDisk: boolean = false;
  @State private diagStatus: RuntimeStatus | undefined = undefined;
  @State private hostCap: HostCapabilityInfo | undefined = undefined;
  @State private aspectLandscape: boolean = false;

  // 32-bit Translator Management State
  @State private translatorInfo: Arm32TranslatorInfo | undefined = undefined;
  @State private translatorBusy: boolean = false;
  @State private otaPresetId: string = 'op16';
  @State private otaFetching: boolean = false;
  @State private otaProgressPct: number = 0;
  @State private otaFetchedMb: number = 0;
  @State private otaStatusText: string = '';

  private savedBaseline: DeviceInstance | undefined = undefined;

  private readonly mainTabs: SettingsNavTab[] = [
    { key: 'perf', label: '性能', icon: $r('sys.symbol.bolt_fill') },
    { key: 'display', label: '显示', icon: $r('sys.symbol.display') },
    { key: 'audio', label: '声音', icon: $r('sys.symbol.speaker_wave_2') },
    { key: 'disk', label: '磁盘', icon: $r('sys.symbol.externaldrive') },
    { key: 'network', label: '网络', icon: $r('sys.symbol.wifi') },
    { key: 'model', label: '机型', icon: $r('sys.symbol.phone_1') },
    { key: 'shortcuts', label: '快捷键', icon: $r('sys.symbol.keyboard') },
    { key: 'other', label: '其他', icon: $r('sys.symbol.slider_horizontal_2') },
  ];

  aboutToAppear(): void {
    if (this.instance) {
      const snap: DeviceInstance = cloneInstanceRecord(this.instance);
      this.savedBaseline = snap;
      this.draftProfile = snap.profile;
      this.draftCpuCores = snap.cpuCores;
      this.draftMemMb = snap.memLimitMb;
      this.draftDiskLimitGb = normalizeDiskLimitGb(snap.diskLimitGb);
      this.draftGpuMode = snap.gpuMode;
      this.draftSyscallMode = normalizeSyscallMode(snap.syscallMode);
      this.draftArm32TranslatorMode = normalizeArm32TranslatorMode(snap.arm32TranslatorMode);
      this.draftRefreshRate = snap.refreshRate;
      this.draftRunMode = snap.runMode;
      this.draftDeviceType = snap.deviceType;
      this.draftResKey = snap.resolutionKey;
      this.draftWidth = snap.width;
      this.draftHeight = snap.height;
      this.draftDpi = snap.dpi;
      this.draftEnableAudio = snap.enableAudio;
      this.draftEnableRoot = snap.enableRoot;
      this.draftGmsMode = normalizeGmsMode(snap.gmsMode, snap.enableGms);
      this.draftEnableGms = this.draftGmsMode !== 'none';
      this.draftKeepAlive = snap.keepAlive;
      this.draftDisplayHost = normalizeDisplayHost(snap.displayHost, snap.scenario);
      this.draftFullscreenFollowOrientation = snap.fullscreenFollowOrientation !== false;
      this.draftCloseAction = normalizeCloseAction(snap.closeAction);
      this.draftUseSharedApps = snap.useSharedApps !== false;
      this.draftPreventSleep = snap.preventSleep;
      this.draftAutoGamepad = snap.autoGamepad;
      this.draftCompactDisk = snap.compactDisk;
      this.draftBrand = snap.deviceBrand;
      this.draftModel = snap.deviceModel;
      this.draftAdbPort = snap.adbPort;
      this.aspectLandscape = snap.width > snap.height;
    }
    this.hostCap = getHostCapability(this.filesDir);
    this.refreshLightState();
    this.refreshTranslatorInfo();
  }

  private getAllowedCpuCoreOptions(): number[] {
    const maxC: number = this.hostCap ? Math.max(2, this.hostCap.maxGuestCores) : 8;
    const all: number[] = [1, 2, 4, 6, 8];
    const out: number[] = [];
    for (let i: number = 0; i < all.length; i++) {
      if (all[i] <= maxC || all[i] === this.draftCpuCores) {
        out.push(all[i]);
      }
    }
    return out;
  }

  private getAllowedMemOptionsMb(): number[] {
    const maxM: number = this.hostCap ? Math.max(2048, this.hostCap.maxSingleInstanceMemMb) : 8192;
    const all: number[] = [1024, 1536, 2048, 3072, 4096, 6144, 8192];
    const out: number[] = [];
    for (let i: number = 0; i < all.length; i++) {
      if (all[i] <= maxM || all[i] === this.draftMemMb) {
        out.push(all[i]);
      }
    }
    return out;
  }

  private getSameAspectPresets(): AspectResolutionPreset[] {
    const cap: HostCapabilityInfo = this.hostCap ?? getHostCapability(this.filesDir);
    return buildSameAspectResolutionPresets(cap, this.aspectLandscape);
  }

  aboutToDisappear(): void {
    if (this.otaFetching) {
      tangoOtaFetcher.cancel();
    }
  }

  private isCompact(): boolean {
    return this.compactLayout || (this.containerWidthVp > 0 && this.containerWidthVp < 640);
  }

  private hasUnsavedChanges(): boolean {
    const _e: number = this.savedEpoch;
    if (!this.savedBaseline || _e < 0) return false;
    const b: DeviceInstance = this.savedBaseline;
    return this.draftProfile !== b.profile ||
      this.draftCpuCores !== b.cpuCores ||
      this.draftMemMb !== b.memLimitMb ||
      normalizeDiskLimitGb(this.draftDiskLimitGb) !== normalizeDiskLimitGb(b.diskLimitGb) ||
      this.draftGpuMode !== b.gpuMode ||
      normalizeSyscallMode(this.draftSyscallMode) !== normalizeSyscallMode(b.syscallMode) ||
      normalizeArm32TranslatorMode(this.draftArm32TranslatorMode) !== normalizeArm32TranslatorMode(b.arm32TranslatorMode) ||
      this.draftRefreshRate !== b.refreshRate ||
      this.draftRunMode !== b.runMode ||
      this.draftDeviceType !== b.deviceType ||
      this.draftResKey !== b.resolutionKey ||
      this.draftWidth !== b.width ||
      this.draftHeight !== b.height ||
      this.draftDpi !== b.dpi ||
      this.draftEnableAudio !== b.enableAudio ||
      this.draftEnableRoot !== b.enableRoot ||
      this.draftGmsMode !== normalizeGmsMode(b.gmsMode, b.enableGms) ||
      this.draftKeepAlive !== b.keepAlive ||
      normalizeDisplayHost(this.draftDisplayHost, b.scenario) !== normalizeDisplayHost(b.displayHost, b.scenario) ||
      this.draftFullscreenFollowOrientation !== (b.fullscreenFollowOrientation !== false) ||
      normalizeCloseAction(this.draftCloseAction) !== normalizeCloseAction(b.closeAction) ||
      this.draftUseSharedApps !== (b.useSharedApps !== false) ||
      this.draftPreventSleep !== b.preventSleep ||
      this.draftAutoGamepad !== b.autoGamepad ||
      this.draftCompactDisk !== b.compactDisk ||
      this.draftBrand.trim() !== b.deviceBrand.trim() ||
      this.draftModel.trim() !== b.deviceModel.trim() ||
      this.draftAdbPort !== b.adbPort;
  }

  private isModifiedFromDefault(): boolean {
    return this.draftProfile !== 'Balanced' ||
      this.draftCpuCores !== 4 ||
      this.draftMemMb !== 4096 ||
      this.draftDiskLimitGb !== 64 ||
      this.draftGpuMode !== 'vulkan' ||
      this.draftSyscallMode !== 'adaptive' ||
      this.draftArm32TranslatorMode !== 'auto' ||
      this.draftRefreshRate !== 120 ||
      this.draftRunMode !== 'emulator' ||
      this.draftDeviceType !== 'phone' ||
      this.draftResKey !== '720x1280' ||
      this.draftDpi !== 320 ||
      this.draftEnableAudio !== true ||
      this.draftEnableRoot !== true ||
      this.draftGmsMode !== 'none' ||
      this.draftKeepAlive !== true ||
      this.draftCloseAction !== 'stop' ||
      this.draftUseSharedApps !== true ||
      this.draftPreventSleep !== false ||
      this.draftAutoGamepad !== true ||
      this.draftCompactDisk !== false ||
      this.draftBrand.trim().length > 0 ||
      this.draftModel.trim().length > 0 ||
      this.draftAdbPort !== 5555;
  }

  private refreshTranslatorInfo(): void {
    try {
      this.translatorInfo = native.getArm32TranslatorInfo(this.filesDir);
    } catch (_e) {
    }
  }

  private getSelectedOtaPreset(): TangoOtaPreset {
    for (let i: number = 0; i < TANGO_OTA_PRESETS.length; i++) {
      if (TANGO_OTA_PRESETS[i].id === this.otaPresetId) {
        return TANGO_OTA_PRESETS[i];
      }
    }
    return TANGO_OTA_PRESETS[0];
  }

  private formatTranslatorBadge(): string {
    if (this.draftArm32TranslatorMode === 'qemu') {
      return '内置通用引擎';
    }
    if (this.translatorInfo && this.translatorInfo.installed) {
      const ver: string = this.translatorInfo.version.length > 0 ? ` ${this.translatorInfo.version}` : '';
      return `高速引擎${ver} 已就绪`;
    }
    return '内置通用引擎';
  }

  private async startOtaFetch(): Promise<void> {
    if (this.otaFetching || this.translatorBusy) return;
    if (this.filesDir.length === 0) {
      this.onToast('应用目录尚未就绪');
      return;
    }
    const preset: TangoOtaPreset = this.getSelectedOtaPreset();
    this.otaFetching = true;
    this.otaProgressPct = 2;
    this.otaFetchedMb = 0;
    this.otaStatusText = `正在连接加速引擎源 (${preset.model})...`;
    try {
      const res: string = await tangoOtaFetcher.fetchAndInstallFromOta(
        preset,
        this.filesDir,
        (p: TangoOtaProgress) => {
          this.otaProgressPct = p.percent;
          this.otaFetchedMb = p.fetchedMb;
          this.otaStatusText = p.detail;
        }
      );
      if (res.startsWith('OK:')) {
        this.refreshTranslatorInfo();
        this.onToast('32 位高速加速引擎安装成功，重启 32/64 位设备后生效');
      } else if (res === 'CANCELLED') {
        this.onToast('已取消在线获取');
      } else {
        this.onToast(`在线获取失败：${res.replace('ERR:', '')}`);
      }
    } catch (e) {
      this.otaStatusText = `获取异常：${String(e)}`;
      this.onToast(`在线获取异常：${String(e)}`);
    } finally {
      this.otaFetching = false;
    }
  }

  private async pickAndImportTranslator(): Promise<void> {
    if (this.translatorBusy || this.otaFetching) return;
    if (this.filesDir.length === 0) {
      this.onToast('应用私有目录尚未就绪');
      return;
    }
    try {
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(ctx);
      const opts: picker.DocumentSelectOptions = new picker.DocumentSelectOptions();
      opts.maxSelectNumber = 1;
      const uris: string[] = await docPicker.select(opts);
      if (!uris || uris.length === 0 || !uris[0]) {
        return;
      }
      this.translatorBusy = true;
      const srcUri: string = uris[0];
      const transDir: string = `${this.filesDir}/translators`;
      native.ensureDir(transDir);
      const tmpPath: string = `${transDir}/.import_${Date.now()}.bin`;

      const srcFile: fileIo.File = fileIo.openSync(srcUri, fileIo.OpenMode.READ_ONLY);
      const dstFile: fileIo.File = fileIo.openSync(
        tmpPath,
        fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC | fileIo.OpenMode.WRITE_ONLY
      );
      const buf: ArrayBuffer = new ArrayBuffer(131072);
      try {
        let n: number = fileIo.readSync(srcFile.fd, buf);
        while (n > 0) {
          fileIo.writeSync(dstFile.fd, buf, { length: n });
          n = fileIo.readSync(srcFile.fd, buf);
        }
      } finally {
        try { fileIo.closeSync(dstFile); } catch (_e) {}
        try { fileIo.closeSync(srcFile); } catch (_e) {}
      }

      let res: string = '';
      try {
        res = await native.installArm32TranslatorAsync(this.filesDir, tmpPath, 'auto');
      } finally {
        try { fileIo.unlinkSync(tmpPath); } catch (_e) {}
      }

      if (res.startsWith('OK:')) {
        this.refreshTranslatorInfo();
        this.otaStatusText = '已从本地成功导入 32 位高速加速引擎';
        this.onToast('已成功导入加速引擎，重启 32/64 位设备后生效');
      } else {
        this.onToast(`导入失败：${res.replace('ERR:', '')}`);
      }
    } catch (e) {
      this.onToast(`选择或导入文件失败：${String(e)}`);
    } finally {
      this.translatorBusy = false;
    }
  }

  private async removeExternalTranslator(): Promise<void> {
    if (this.translatorBusy || this.otaFetching) return;
    this.translatorBusy = true;
    try {
      const res: string = await native.removeArm32TranslatorAsync(this.filesDir);
      this.refreshTranslatorInfo();
      if (res === 'OK') {
        this.otaStatusText = '已清除外部加速引擎，自动恢复内置通用引擎';
        this.onToast('已恢复内置 32 位兼容引擎，重启设备后生效');
      } else {
        this.onToast(`清除失败：${res}`);
      }
    } catch (e) {
      this.onToast(`清除异常：${String(e)}`);
    } finally {
      this.translatorBusy = false;
    }
  }

  private switchTab(tabKey: string, idx: number): void {
    if (this.activeTab === tabKey) return;
    try {
      this.getUIContext().animateTo({
        duration: Motion.DUR_SHORT,
        curve: Motion.SPRING_SNAPPY
      }, () => {
        this.activeTab = tabKey;
        this.activeMainTabIndex = idx;
      });
    } catch (_e) {
      this.activeTab = tabKey;
      this.activeMainTabIndex = idx;
    }
    if (tabKey === 'disk') {
      this.refreshDiskUsageAsync();
    } else if (tabKey === 'diag') {
      this.refreshFullDiagAsync();
    } else if (tabKey === 'other') {
      this.refreshLightState();
      this.refreshGsfBackups();
    }
  }

  private animateOption(fn: () => void): void {
    try {
      this.getUIContext().animateTo({
        duration: Motion.DUR_MICRO,
        curve: Motion.SPRING_SNAPPY
      }, fn);
    } catch (_e) {
      fn();
    }
  }

  private refreshLightState(): void {
    try {
      const st: RuntimeStatus = native.getStatus(false);
      this.diagStatus = st;
      if (st.shareDir && st.shareDir.length > 0) {
        this.shareDir = st.shareDir;
      }
      if (this.instance && this.filesDir.length > 0) {
        this.gsfAndroidId = native.getGsfAndroidId(this.filesDir, this.instance.dataSubdir);
      }
    } catch (_e) {
    }
  }

  private refreshGsfBackups(): void {
    try {
      if (this.backupDir.length > 0) {
        this.gsfBackups = native.listGsfBackupFiles(this.backupDir);
      }
    } catch (_e) {
      this.gsfBackups = [];
    }
  }

  private async refreshDiskUsageAsync(): Promise<void> {
    if (!this.instance || this.filesDir.length === 0 || this.loadingDisk) return;
    this.loadingDisk = true;
    try {
      const mb: number = await native.getInstanceDiskMbAsync(this.filesDir, this.instance.dataSubdir);
      this.diskUsageMb = mb;
      this.diskMeasured = true;
    } catch (_e) {
    } finally {
      this.loadingDisk = false;
    }
  }

  private async refreshFullDiagAsync(): Promise<void> {
    try {
      const st: RuntimeStatus = native.getStatus(true);
      this.diagStatus = st;
      if (st.shareDir && st.shareDir.length > 0) {
        this.shareDir = st.shareDir;
      }
    } catch (_e) {
    }
    await this.refreshDiskUsageAsync();
  }

  private formatGsfBackupLabel(fileName: string): string {
    // Expected: gsf_id_<digits>_<YYYYMMDD_HHMMSS>.tar.gz
    if (fileName.startsWith('gsf_id_')) {
      const rest: string = fileName.substring(7);
      const parts: string[] = rest.split('_');
      if (parts.length >= 2) {
        const idPart: string = parts[0];
        const datePart: string = parts[1];
        if (datePart.length === 8) {
          return `ID ${idPart} · ${datePart.substring(0, 4)}-${datePart.substring(4, 6)}-${datePart.substring(6, 8)}`;
        }
        return `ID ${idPart}`;
      }
    }
    return fileName;
  }

  private async exportGsfIdentity(): Promise<void> {
    if (!this.instance || this.gsfBusy) return;
    if (this.gsfAndroidId.length === 0) {
      this.onToast('尚未检测到 GSF 设备 ID，请先开启 GMS 并启动设备联网');
      return;
    }
    this.gsfBusy = true;
    try {
      native.ensureDir(this.backupDir);
      const d: Date = new Date();
      const stamp: string =
        `${d.getFullYear()}${String(d.getMonth() + 1).padStart(2, '0')}${String(d.getDate()).padStart(2, '0')}_` +
        `${String(d.getHours()).padStart(2, '0')}${String(d.getMinutes()).padStart(2, '0')}${String(d.getSeconds()).padStart(2, '0')}`;
      const fileName: string = `gsf_id_${this.gsfAndroidId}_${stamp}.tar.gz`;
      const outPath: string = `${this.backupDir}/${fileName}`;
      const res: string = await native.exportGsfIdentityAsync(this.filesDir, this.instance.dataSubdir, outPath);
      if (res.startsWith('OK:')) {
        this.refreshGsfBackups();
        this.onToast(`已备份认证 ID 至 ${fileName}`);
      } else {
        this.onToast(`备份失败：${res.replace('ERR:', '')}`);
      }
    } catch (e) {
      this.onToast(`备份异常：${String(e)}`);
    } finally {
      this.gsfBusy = false;
    }
  }

  private async importGsfIdentityFromPath(tarPath: string, deleteAfter: boolean): Promise<void> {
    if (!this.instance || this.gsfBusy) return;
    if (this.isInstanceRunning) {
      this.onToast('请先停止当前设备，再导入已认证的 GSF ID');
      return;
    }
    this.gsfBusy = true;
    try {
      const res: string = await native.importGsfIdentityAsync(this.filesDir, this.instance.dataSubdir, tarPath);
      if (res.startsWith('OK:')) {
        const importedId: string = res.substring(3);
        this.gsfAndroidId = importedId;
        this.onToast(`已成功导入认证 ID：${importedId}，启动设备后自动生效`);
      } else {
        this.onToast(`导入失败：${res.replace('ERR:', '')}`);
      }
    } catch (e) {
      this.onToast(`导入异常：${String(e)}`);
    } finally {
      if (deleteAfter) {
        try { fileIo.unlinkSync(tarPath); } catch (_e) {}
      }
      this.gsfBusy = false;
    }
  }

  private async pickAndImportGsfIdentity(): Promise<void> {
    if (!this.instance || this.gsfBusy) return;
    if (this.isInstanceRunning) {
      this.onToast('请先停止当前设备，再导入已认证的 GSF ID');
      return;
    }
    try {
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(ctx);
      const opts: picker.DocumentSelectOptions = new picker.DocumentSelectOptions();
      opts.maxSelectNumber = 1;
      opts.fileSuffixFilters = ['GSF 认证备份|.gz,.tar'];
      const uris: string[] = await docPicker.select(opts);
      if (!uris || uris.length === 0 || !uris[0]) {
        return;
      }
      const srcUri: string = uris[0];
      const tmpPath: string = `${this.filesDir}/tmp_gsf_import_${Date.now()}.tar.gz`;
      const srcFile: fileIo.File = fileIo.openSync(srcUri, fileIo.OpenMode.READ_ONLY);
      const dstFile: fileIo.File = fileIo.openSync(
        tmpPath,
        fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC | fileIo.OpenMode.WRITE_ONLY
      );
      const buf: ArrayBuffer = new ArrayBuffer(131072);
      try {
        let n: number = fileIo.readSync(srcFile.fd, buf);
        while (n > 0) {
          fileIo.writeSync(dstFile.fd, buf, { length: n });
          n = fileIo.readSync(srcFile.fd, buf);
        }
      } finally {
        try { fileIo.closeSync(dstFile); } catch (_e) {}
        try { fileIo.closeSync(srcFile); } catch (_e) {}
      }
      await this.importGsfIdentityFromPath(tmpPath, true);
    } catch (e) {
      this.onToast(`选择备份文件失败：${String(e)}`);
    }
  }

  private async deleteGsfBackupFile(fileName: string): Promise<void> {
    if (this.gsfBusy) return;
    const fullPath: string = `${this.backupDir}/${fileName}`;
    try {
      const ok: boolean = await native.deleteManagedPathAsync(fullPath);
      this.refreshGsfBackups();
      this.onToast(ok ? `已删除备份：${fileName}` : '删除备份失败');
    } catch (e) {
      this.onToast(`删除失败：${String(e)}`);
    }
  }

  private copyToHostClipboard(txt: string, okToast: string): void {
    try {
      const sysPb: pasteboard.SystemPasteboard = pasteboard.getSystemPasteboard();
      const pd: pasteboard.PasteData = pasteboard.createData(pasteboard.MIMETYPE_TEXT_PLAIN, txt);
      sysPb.setData(pd).then(() => {
        this.onToast(okToast);
      }).catch(() => {
        this.onToast('复制到剪贴板失败');
      });
    } catch (_e) {
      this.onToast('复制到剪贴板失败');
    }
  }

  private resetToDefaults(): void {
    this.animateOption(() => {
      this.draftProfile = 'Balanced';
      this.draftCpuCores = 4;
      this.draftMemMb = 4096;
      this.draftDiskLimitGb = 64;
      this.draftGpuMode = 'vulkan';
      this.draftSyscallMode = 'adaptive';
      this.draftArm32TranslatorMode = 'auto';
      this.draftRefreshRate = 120;
      this.draftRunMode = 'emulator';
      this.draftDeviceType = 'phone';
      this.draftResKey = '720x1280';
      this.draftWidth = 720;
      this.draftHeight = 1280;
      this.draftDpi = 320;
      this.draftEnableAudio = true;
      this.draftEnableRoot = true;
      this.draftEnableGms = false;
      this.draftGmsMode = 'none';
      this.draftKeepAlive = true;
      this.draftDisplayHost = 'standalone';
      this.draftFullscreenFollowOrientation = true;
      this.draftCloseAction = 'background';
      this.draftUseSharedApps = true;
      this.draftPreventSleep = false;
      this.draftAutoGamepad = true;
      this.draftCompactDisk = false;
      this.draftBrand = '';
      this.draftModel = '';
      this.draftAdbPort = 5555;
    });
    if (this.hasUnsavedChanges()) {
      this.onToast('已恢复默认配置，点击顶部「保存」后生效');
    } else {
      this.onToast('当前已是默认配置');
    }
  }

  private handleSave(): void {
    if (!this.instance) {
      this.onCancel();
      return;
    }
    const next: DeviceInstance = cloneInstanceRecord(this.instance);
    next.profile = this.draftProfile;
    next.cpuCores = this.draftCpuCores;
    next.memLimitMb = this.draftMemMb;
    next.diskLimitGb = normalizeDiskLimitGb(this.draftDiskLimitGb);
    next.gpuMode = this.draftGpuMode;
    next.syscallMode = normalizeSyscallMode(this.draftSyscallMode);
    next.arm32TranslatorMode = normalizeArm32TranslatorMode(this.draftArm32TranslatorMode);
    next.refreshRate = this.draftRefreshRate;
    next.runMode = this.draftRunMode;
    next.deviceType = this.draftDeviceType;
    next.resolutionKey = this.draftResKey;
    next.width = this.draftWidth;
    next.height = this.draftHeight;
    next.dpi = this.draftDpi;
    next.enableAudio = this.draftEnableAudio;
    next.enableRoot = this.draftEnableRoot;
    next.gmsMode = this.draftGmsMode;
    next.enableGms = this.draftGmsMode !== 'none';
    next.keepAlive = this.draftKeepAlive;
    next.displayHost = normalizeDisplayHost(this.draftDisplayHost, next.scenario);
    next.fullscreenFollowOrientation = this.draftFullscreenFollowOrientation;
    next.closeAction = normalizeCloseAction(this.draftCloseAction);
    next.useSharedApps = this.draftUseSharedApps;
    next.preventSleep = this.draftPreventSleep;
    next.autoGamepad = this.draftAutoGamepad;
    next.compactDisk = this.draftCompactDisk;
    next.deviceBrand = this.draftBrand.trim();
    next.deviceModel = this.draftModel.trim();
    next.adbPort = this.draftAdbPort;
    this.savedBaseline = cloneInstanceRecord(next);
    this.savedEpoch += 1;
    this.onSave(next);
  }

  @Builder
  private perfTabBody() {
    Column({ space: Spacing.MD }) {
      if (this.isInstanceRunning) {
        Row({ space: Spacing.SM }) {
          SymbolGlyph($r('sys.symbol.info_circle'))
            .fontSize(IconSize.SM)
            .fontColor([$r('sys.color.icon_emphasize')])
          Text('设备运行中，部分 CPU/内存/渲染设置将在重启设备后生效')
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_emphasize'))
            .layoutWeight(1)
        }
        .width('100%')
        .padding({ left: Spacing.MD, right: Spacing.MD, top: Spacing.SM, bottom: Spacing.SM })
        .borderRadius(Radius.MD)
        .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
      }

      Column({ space: Spacing.MD }) {
        Text('性能方案')
          .fontSize(FontSize.BODY_MD)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_secondary'))
        Flex({
          wrap: FlexWrap.Wrap,
          space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
        }) {
          SettingsOptionPill({
            label: '性能模式',
            active: this.draftProfile === 'Performance',
            onTap: () => {
              this.animateOption(() => {
                this.draftProfile = 'Performance';
                this.draftCpuCores = profileToCpuCores('Performance');
              });
            }
          })
          SettingsOptionPill({
            label: '均衡模式（推荐）',
            active: this.draftProfile === 'Balanced',
            onTap: () => {
              this.animateOption(() => {
                this.draftProfile = 'Balanced';
                this.draftCpuCores = profileToCpuCores('Balanced');
              });
            }
          })
          SettingsOptionPill({
            label: '极省多开 (1核/1.5G/30Hz)',
            active: this.draftProfile === 'Eco' && this.draftCpuCores === 1 && this.draftRefreshRate === 30,
            onTap: () => {
              this.animateOption(() => {
                this.draftProfile = 'Eco';
                this.draftCpuCores = 1;
                this.draftMemMb = 1536;
                this.draftRefreshRate = 30;
              });
            }
          })
          SettingsOptionPill({
            label: '多开游戏 (2核/2G/30Hz)',
            active: this.draftProfile === 'Eco' && this.draftCpuCores === 2 && this.draftRefreshRate === 30,
            onTap: () => {
              this.animateOption(() => {
                this.draftProfile = 'Eco';
                this.draftCpuCores = 2;
                this.draftMemMb = 2048;
                this.draftRefreshRate = 30;
              });
            }
          })
          SettingsOptionPill({
            label: '节能模式',
            active: this.draftProfile === 'Eco' && this.draftRefreshRate !== 30,
            onTap: () => {
              this.animateOption(() => {
                this.draftProfile = 'Eco';
                this.draftCpuCores = profileToCpuCores('Eco');
              });
            }
          })
        }
        .width('100%')
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)

      Column({ space: Spacing.MD }) {
        Text('计算资源分配')
          .fontSize(FontSize.BODY_MD)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_secondary'))

        if (this.isCompact()) {
          Column({ space: Spacing.SM }) {
            Text('CPU 核数')
              .fontSize(FontSize.BODY_MD)
              .fontColor($r('sys.color.font_primary'))
            Flex({
              wrap: FlexWrap.Wrap,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
            }) {
              ForEach(
                this.getAllowedCpuCoreOptions(),
                (cores: number) => {
                  SettingsOptionPill({
                    label: `${cores} 核`,
                    active: this.draftCpuCores === cores,
                    onTap: () => { this.animateOption(() => { this.draftCpuCores = cores; }); }
                  })
                },
                (cores: number): string => `c_cpu_${cores}`
              )
            }
            .width('100%')
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)
        } else {
          Row({ space: Spacing.MD }) {
            Text('CPU 核数')
              .fontSize(FontSize.BODY_MD)
              .fontColor($r('sys.color.font_primary'))
              .width(64)
            Flex({
              wrap: FlexWrap.Wrap,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
            }) {
              ForEach(
                this.getAllowedCpuCoreOptions(),
                (cores: number) => {
                  SettingsOptionPill({
                    label: `${cores} 核`,
                    active: this.draftCpuCores === cores,
                    onTap: () => { this.animateOption(() => { this.draftCpuCores = cores; }); }
                  })
                },
                (cores: number): string => `w_cpu_${cores}`
              )
            }
            .layoutWeight(1)
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)
        }

        Text(
          this.hostCap
            ? `本机单设备推荐上限：最多 ${this.hostCap.maxGuestCores} 核 / ${formatMbToGb(this.hostCap.maxSingleInstanceMemMb)}（已自动为系统预留流畅余量）`
            : '系统会根据本机硬件自动智能调度性能核心，并为宿主保留流畅余量'
        )
          .fontSize(FontSize.MICRO)
          .fontColor($r('sys.color.font_tertiary'))

        if (this.isCompact()) {
          Column({ space: Spacing.SM }) {
            Text('内存上限')
              .fontSize(FontSize.BODY_MD)
              .fontColor($r('sys.color.font_primary'))
            Flex({
              wrap: FlexWrap.Wrap,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
            }) {
              ForEach(
                this.getAllowedMemOptionsMb(),
                (mem: number) => {
                  SettingsOptionPill({
                    label: formatMbToGb(mem),
                    active: this.draftMemMb === mem,
                    onTap: () => { this.animateOption(() => { this.draftMemMb = mem; }); }
                  })
                },
                (mem: number): string => `c_mem_${mem}`
              )
            }
            .width('100%')
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)
        } else {
          Row({ space: Spacing.MD }) {
            Text('内存上限')
              .fontSize(FontSize.BODY_MD)
              .fontColor($r('sys.color.font_primary'))
              .width(64)
            Flex({
              wrap: FlexWrap.Wrap,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
            }) {
              ForEach(
                this.getAllowedMemOptionsMb(),
                (mem: number) => {
                  SettingsOptionPill({
                    label: formatMbToGb(mem),
                    active: this.draftMemMb === mem,
                    onTap: () => { this.animateOption(() => { this.draftMemMb = mem; }); }
                  })
                },
                (mem: number): string => `w_mem_${mem}`
              )
            }
            .layoutWeight(1)
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)
        }
      }
      .width('100%')
      .padding(this.isCompact() ? Spacing.MD : Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)

      Column({ space: Spacing.MD }) {
        Text('图形渲染与高刷引擎')
          .fontSize(FontSize.BODY_MD)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_secondary'))

        if (this.isCompact()) {
          Column({ space: Spacing.SM }) {
            Text('显卡渲染')
              .fontSize(FontSize.BODY_MD)
              .fontColor($r('sys.color.font_primary'))
            Flex({
              wrap: FlexWrap.Wrap,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
            }) {
              SettingsOptionPill({
                label: 'Vulkan（推荐）',
                active: this.draftGpuMode === 'vulkan',
                onTap: () => { this.animateOption(() => { this.draftGpuMode = 'vulkan'; }); }
              })
              SettingsOptionPill({
                label: 'OpenGL ES',
                active: this.draftGpuMode === 'gles',
                onTap: () => { this.animateOption(() => { this.draftGpuMode = 'gles'; }); }
              })
              SettingsOptionPill({
                label: 'CPU 软渲',
                active: this.draftGpuMode === 'swiftshader',
                onTap: () => { this.animateOption(() => { this.draftGpuMode = 'swiftshader'; }); }
              })
            }
            .width('100%')
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)

          Column({ space: Spacing.SM }) {
            Text('屏幕帧率')
              .fontSize(FontSize.BODY_MD)
              .fontColor($r('sys.color.font_primary'))
            Flex({
              wrap: FlexWrap.Wrap,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
            }) {
              ForEach(
                REFRESH_RATES,
                (hz: number) => {
                  SettingsOptionPill({
                    label: `${hz} Hz`,
                    active: this.draftRefreshRate === hz,
                    onTap: () => { this.animateOption(() => { this.draftRefreshRate = hz; }); }
                  })
                },
                (hz: number): string => `c_hz_${hz}`
              )
            }
            .width('100%')
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)
        } else {
          Row({ space: Spacing.MD }) {
            Text('显卡渲染')
              .fontSize(FontSize.BODY_MD)
              .fontColor($r('sys.color.font_primary'))
              .width(64)
            Flex({
              wrap: FlexWrap.Wrap,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
            }) {
              SettingsOptionPill({
                label: 'Vulkan（推荐）',
                active: this.draftGpuMode === 'vulkan',
                onTap: () => { this.animateOption(() => { this.draftGpuMode = 'vulkan'; }); }
              })
              SettingsOptionPill({
                label: 'OpenGL ES',
                active: this.draftGpuMode === 'gles',
                onTap: () => { this.animateOption(() => { this.draftGpuMode = 'gles'; }); }
              })
              SettingsOptionPill({
                label: 'CPU 软渲',
                active: this.draftGpuMode === 'swiftshader',
                onTap: () => { this.animateOption(() => { this.draftGpuMode = 'swiftshader'; }); }
              })
            }
            .layoutWeight(1)
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)

          Row({ space: Spacing.MD }) {
            Text('屏幕帧率')
              .fontSize(FontSize.BODY_MD)
              .fontColor($r('sys.color.font_primary'))
              .width(64)
            Flex({
              wrap: FlexWrap.Wrap,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
            }) {
              ForEach(
                REFRESH_RATES,
                (hz: number) => {
                  SettingsOptionPill({
                    label: `${hz} Hz`,
                    active: this.draftRefreshRate === hz,
                    onTap: () => { this.animateOption(() => { this.draftRefreshRate = hz; }); }
                  })
                },
                (hz: number): string => String(hz)
              )
            }
            .layoutWeight(1)
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)
        }

        Text('Vulkan 模式启用原生硬件图形加速，支持流畅高帧率画面输出')
          .fontSize(FontSize.MICRO)
          .fontColor($r('sys.color.font_tertiary'))
      }
      .width('100%')
      .padding(this.isCompact() ? Spacing.MD : Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)

      // 32-bit App Compatibility Acceleration Panel
      Column({ space: Spacing.MD }) {
        Row({ space: Spacing.SM }) {
          Text('32 位应用加速引擎')
            .fontSize(FontSize.BODY_MD)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('sys.color.font_secondary'))
            .layoutWeight(1)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })

          Text(this.formatTranslatorBadge())
            .fontSize(FontSize.MICRO)
            .fontWeight(FontWeight.Medium)
            .fontColor(
              this.draftArm32TranslatorMode === 'qemu'
                ? $r('sys.color.font_secondary')
                : (this.translatorInfo && this.translatorInfo.installed
                  ? $r('sys.color.confirm')
                  : $r('sys.color.font_emphasize'))
            )
            .padding({ left: Spacing.SM, right: Spacing.SM, top: 3, bottom: 3 })
            .borderRadius(Radius.BADGE)
            .backgroundColor(
              this.draftArm32TranslatorMode === 'qemu'
                ? $r('sys.color.comp_background_tertiary')
                : (this.translatorInfo && this.translatorInfo.installed
                  ? '#1F64BB5C'
                  : $r('sys.color.comp_emphasize_tertiary'))
            )
            .flexShrink(0)
        }
        .width('100%')
        .alignItems(VerticalAlign.Center)

        // Current engine status box
        Column({ space: Spacing.XS }) {
          if (this.translatorInfo && this.translatorInfo.installed) {
            Text(
              '高速加速引擎已安装' +
              (this.translatorInfo.version.length > 0 ? ` (${this.translatorInfo.version})` : '') +
              ` · ${(this.translatorInfo.sizeBytes / (1024 * 1024)).toFixed(2)} MB`
            )
              .fontSize(FontSize.CAPTION)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_primary'))
            Text('已通过完整性校验，所有 32/64 位设备均可自动调用')
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_tertiary'))
          } else {
            Text('当前使用内置通用兼容引擎运行 32 位应用')
              .fontSize(FontSize.CAPTION)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_primary'))
            Text('在线获取或导入外部高速加速引擎后，32 位游戏与应用的启动速度及帧率可显著提升')
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_tertiary'))
          }

          if (this.instance && this.instance.baseImageId !== 'redroid14_3264') {
            Text('提示：当前设备为纯 64 位版本；加速引擎对所有 32/64 位兼容版设备通用生效')
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_emphasize'))
          }
        }
        .width('100%')
        .padding(Spacing.MD)
        .borderRadius(Radius.MD)
        .backgroundColor($r('sys.color.background_secondary'))
        .alignItems(HorizontalAlign.Start)

        // 1. Engine Mode Selector
        Column({ space: Spacing.SM }) {
          Text('加速策略')
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_secondary'))

          Flex({
            wrap: FlexWrap.Wrap,
            space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
          }) {
            SettingsOptionPill({
              label: '自动（优先高速引擎）',
              active: this.draftArm32TranslatorMode === 'auto',
              onTap: () => { this.animateOption(() => { this.draftArm32TranslatorMode = 'auto'; }); }
            })
            SettingsOptionPill({
              label: '内置通用引擎',
              active: this.draftArm32TranslatorMode === 'qemu',
              onTap: () => { this.animateOption(() => { this.draftArm32TranslatorMode = 'qemu'; }); }
            })
          }
          .width('100%')
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        Divider().color($r('sys.color.comp_divider')).opacity(0.35)

        // 2 & 3. Online Fetch + Local Import + Reset
        Column({ space: Spacing.SM }) {
          Text('在线获取加速组件（约 4 MB）')
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_secondary'))

          Flex({
            wrap: FlexWrap.Wrap,
            space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
          }) {
            ForEach(
              TANGO_OTA_PRESETS,
              (preset: TangoOtaPreset) => {
                SettingsOptionPill({
                  label: preset.label,
                  active: this.otaPresetId === preset.id,
                  onTap: () => {
                    if (!this.otaFetching) {
                      this.animateOption(() => { this.otaPresetId = preset.id; });
                    }
                  }
                })
              },
              (preset: TangoOtaPreset): string => `ota_${preset.id}`
            )
          }
          .width('100%')

          if (this.otaFetching) {
            Column({ space: Spacing.XS }) {
              Row({ space: Spacing.SM }) {
                Text(this.otaStatusText)
                  .fontSize(FontSize.MICRO)
                  .fontColor($r('sys.color.font_emphasize'))
                  .layoutWeight(1)
                  .maxLines(2)
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
                Text(`${this.otaFetchedMb.toFixed(2)} MB`)
                  .fontSize(FontSize.MICRO)
                  .fontColor($r('sys.color.font_secondary'))
                  .flexShrink(0)
              }
              .width('100%')

              Progress({ value: this.otaProgressPct, total: 100, type: ProgressType.Linear })
                .width('100%')
                .height(6)
                .color($r('sys.color.brand'))
            }
            .width('100%')
            .padding(Spacing.SM)
            .borderRadius(Radius.SM)
            .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
          } else if (this.otaStatusText.length > 0) {
            Text(this.otaStatusText)
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_secondary'))
              .width('100%')
          }

          Flex({
            wrap: FlexWrap.Wrap,
            space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
          }) {
            if (this.otaFetching) {
              Button('取消获取', { type: ButtonType.Capsule })
                .height(ControlSize.BTN_SM)
                .padding({ left: Spacing.LG, right: Spacing.LG })
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.warning'))
                .backgroundColor('#1AE84026')
                .onClick(() => {
                  tangoOtaFetcher.cancel();
                })
            } else {
              Button({ type: ButtonType.Capsule }) {
                Row({ space: Spacing.XS + 2 }) {
                  SymbolGlyph($r('sys.symbol.cloud_and_arrow_down'))
                    .fontSize(IconSize.SM)
                    .fontColor([$r('sys.color.icon_on_primary')])
                  Text(this.translatorInfo && this.translatorInfo.installed ? '重新在线获取' : '一键在线获取（约 4 MB）')
                    .fontSize(FontSize.CAPTION)
                    .fontWeight(FontWeight.Medium)
                    .fontColor($r('sys.color.font_on_primary'))
                    .maxLines(1)
                }
              }
              .height(ControlSize.BTN_SM)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .backgroundColor($r('sys.color.brand'))
              .enabled(!this.translatorBusy)
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .onClick(() => {
                this.startOtaFetch();
              })
            }

            Button({ type: ButtonType.Capsule }) {
              Row({ space: Spacing.XS + 2 }) {
                SymbolGlyph($r('sys.symbol.folder'))
                  .fontSize(IconSize.SM)
                  .fontColor([$r('sys.color.icon_primary')])
                Text(this.translatorBusy ? '处理中...' : '从本地文件导入')
                  .fontSize(FontSize.CAPTION)
                  .fontColor($r('sys.color.font_primary'))
                  .maxLines(1)
              }
            }
            .height(ControlSize.BTN_SM)
            .padding({ left: Spacing.MD, right: Spacing.MD })
            .backgroundColor($r('sys.color.comp_background_tertiary'))
            .enabled(!this.translatorBusy && !this.otaFetching)
            .opacity(!this.translatorBusy && !this.otaFetching ? 1.0 : 0.45)
            .hoverEffect(HoverEffect.Highlight)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
            .onClick(() => {
              this.pickAndImportTranslator();
            })

            if (this.translatorInfo && this.translatorInfo.installed) {
              Button({ type: ButtonType.Capsule }) {
                Row({ space: Spacing.XS }) {
                  SymbolGlyph($r('sys.symbol.trash'))
                    .fontSize(IconSize.XS)
                    .fontColor([$r('sys.color.warning')])
                  Text('恢复内置引擎')
                    .fontSize(FontSize.CAPTION)
                    .fontColor($r('sys.color.warning'))
                    .maxLines(1)
                }
              }
              .height(ControlSize.BTN_SM)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .backgroundColor('#1AE84026')
              .enabled(!this.translatorBusy && !this.otaFetching)
              .opacity(!this.translatorBusy && !this.otaFetching ? 1.0 : 0.45)
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .onClick(() => {
                this.removeExternalTranslator();
              })
            }
          }
          .width('100%')
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        Text('支持在线获取或从本地导入扩展加速包；移除后将自动恢复使用内置通用引擎（重启设备后生效）。')
          .fontSize(FontSize.MICRO)
          .fontColor($r('sys.color.font_tertiary'))
          .lineHeight(17)
      }
      .width('100%')
      .padding(this.isCompact() ? Spacing.MD : Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)
    }
    .width('100%')
  }

  @Builder
  private displayTabBody() {
    Column({ space: Spacing.MD }) {
      // Read-only Global Run Mode status (Fusion Mode is globally bound to at most 1 device in App Settings)
      Column({ space: Spacing.SM }) {
        Row({ space: Spacing.SM }) {
          Text('运行模式')
            .fontSize(FontSize.BODY_MD)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('sys.color.font_secondary'))
            .layoutWeight(1)
          Text(formatRunModeLabel(this.draftRunMode))
            .fontSize(FontSize.CAPTION)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.draftRunMode === 'multiwindow' ? $r('sys.color.font_emphasize') : $r('sys.color.font_primary'))
            .padding({ left: Spacing.MD, right: Spacing.MD, top: 3, bottom: 3 })
            .borderRadius(Radius.CAPSULE)
            .backgroundColor(this.draftRunMode === 'multiwindow'
              ? $r('sys.color.comp_emphasize_tertiary')
              : $r('sys.color.comp_background_tertiary'))
        }
        .width('100%')

        Text(
          this.draftRunMode === 'multiwindow'
            ? '当前设备已绑定为「融合模式」，启动后后台静默运行并自动切到应用列表，点击应用即开独立窗口。如需更换绑定设备，请停止后在「应用设置」中调整。'
            : '当前设备以「传统模式」运行完整安卓桌面。如需将本设备切换为「融合模式」（全局限 1 台），请前往「应用设置」指定。'
        )
          .fontSize(FontSize.MICRO)
          .fontColor($r('sys.color.font_tertiary'))
          .lineHeight(17)

        if (this.draftRunMode !== 'multiwindow') {
          Divider().color($r('sys.color.comp_divider')).opacity(0.35)

          Column({ space: Spacing.XS }) {
            Text('画面显示方式')
              .fontSize(FontSize.BODY_MD)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_primary'))
            Text('「独立单窗口」单独开窗显示；「嵌入管理器」直接显示在多开墙网格中，适合游戏同屏多开')
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_tertiary'))
              .lineHeight(16)
            Flex({
              wrap: FlexWrap.Wrap,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
            }) {
              SettingsOptionPill({
                label: '独立单窗口',
                active: this.draftDisplayHost !== 'embedded',
                onTap: () => { this.animateOption(() => { this.draftDisplayHost = 'standalone'; }); }
              })
              SettingsOptionPill({
                label: '嵌入管理器（多开墙）',
                active: this.draftDisplayHost === 'embedded',
                onTap: () => { this.animateOption(() => { this.draftDisplayHost = 'embedded'; }); }
              })
            }
            .width('100%')
            .margin({ top: Spacing.XS })
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)

          Divider().color($r('sys.color.comp_divider')).opacity(0.35)

          SettingsToggleRow({
            title: '全屏跟随系统方向',
            desc: '进入全屏后自动跟随本机横竖屏切换同步旋转安卓画面',
            checked: this.draftFullscreenFollowOrientation,
            onToggle: (v: boolean) => { this.draftFullscreenFollowOrientation = v; }
          })
        }
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)

      Column({ space: Spacing.MD }) {
        Row({ space: Spacing.SM }) {
          Text(requiresSameAspectResolution() ? '分辨率预设（同屏比例自适应）' : '分辨率预设')
            .fontSize(FontSize.BODY_MD)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('sys.color.font_secondary'))
            .layoutWeight(1)

          if (requiresSameAspectResolution()) {
            Row({ space: Spacing.XS }) {
              SettingsOptionPill({
                label: '竖屏',
                active: !this.aspectLandscape,
                onTap: () => { this.animateOption(() => { this.aspectLandscape = false; }); }
              })
              SettingsOptionPill({
                label: '横屏',
                active: this.aspectLandscape,
                onTap: () => { this.animateOption(() => { this.aspectLandscape = true; }); }
              })
            }
          }
        }
        .width('100%')

        if (requiresSameAspectResolution()) {
          Flex({
            wrap: FlexWrap.Wrap,
            space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
          }) {
            ForEach(
              this.getSameAspectPresets(),
              (item: AspectResolutionPreset) => {
                Button({ type: ButtonType.Normal }) {
                  Row({ space: Spacing.XS }) {
                    if (item.locked) {
                      SymbolGlyph($r('sys.symbol.lock'))
                        .fontSize(IconSize.XS)
                        .fontColor([$r('sys.color.icon_tertiary')])
                    }
                    Text(item.label)
                      .fontSize(FontSize.CAPTION)
                      .fontWeight(this.draftResKey === item.key ? FontWeight.Medium : FontWeight.Normal)
                      .fontColor(
                        item.locked
                          ? $r('sys.color.font_tertiary')
                          : (this.draftResKey === item.key ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
                      )
                      .maxLines(1)
                  }
                }
                .height(ControlSize.BTN_SM)
                .padding({ left: Spacing.MD, right: Spacing.MD })
                .borderRadius(Radius.CAPSULE)
                .backgroundColor(this.draftResKey === item.key ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
                .opacity(item.locked ? 0.55 : 1.0)
                .onClick(() => {
                  if (item.locked) {
                    this.onToast('原生分辨率仅面向旗舰性能机型开放，建议选择高清或标准均衡档位');
                    return;
                  }
                  this.animateOption(() => {
                    this.draftResKey = item.key;
                    this.draftWidth = item.w;
                    this.draftHeight = item.h;
                    this.draftDpi = computeDpiForSize(item.w, item.h);
                    this.draftDeviceType = item.w > item.h ? 'tablet' : 'phone';
                  });
                })
              },
              (item: AspectResolutionPreset): string => `ar_${item.key}_${item.locked ? 1 : 0}_${this.aspectLandscape ? 1 : 0}`
            )
          }
          .width('100%')

          Text('移动及平板全屏形态自动匹配本机屏幕比例以避免黑边；100% 原生分辨率仅在旗舰性能设备上解锁。')
            .fontSize(FontSize.MICRO)
            .fontColor($r('sys.color.font_tertiary'))
            .lineHeight(16)
        } else {
          Flex({
            wrap: FlexWrap.Wrap,
            space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
          }) {
            ForEach(
              RESOLUTION_PRESETS,
              (item: ResolutionPresetItem) => {
                SettingsOptionPill({
                  label: item.label,
                  active: this.draftResKey === item.key,
                  onTap: () => {
                    this.animateOption(() => {
                      this.draftResKey = item.key;
                      this.draftWidth = item.w;
                      this.draftHeight = item.h;
                      this.draftDpi = computeDpiForSize(item.w, item.h);
                      this.draftDeviceType = item.w > item.h ? 'tablet' : 'phone';
                    });
                  }
                })
              },
              (item: ResolutionPresetItem): string => item.key
            )
          }
          .width('100%')
        }
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)

      Column({ space: Spacing.MD }) {
        Text('像素密度（DPI）')
          .fontSize(FontSize.BODY_MD)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_secondary'))
        Flex({
          wrap: FlexWrap.Wrap,
          space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
        }) {
          SettingsOptionPill({
            label: '240 DPI',
            active: this.draftDpi === 240,
            onTap: () => { this.animateOption(() => { this.draftDpi = 240; }); }
          })
          SettingsOptionPill({
            label: '280 DPI',
            active: this.draftDpi === 280,
            onTap: () => { this.animateOption(() => { this.draftDpi = 280; }); }
          })
          SettingsOptionPill({
            label: '320 DPI',
            active: this.draftDpi === 320,
            onTap: () => { this.animateOption(() => { this.draftDpi = 320; }); }
          })
          SettingsOptionPill({
            label: '420 DPI',
            active: this.draftDpi === 420,
            onTap: () => { this.animateOption(() => { this.draftDpi = 420; }); }
          })
        }
        .width('100%')
        Text(`当前画布：${this.draftWidth} × ${this.draftHeight} · ${this.draftDpi} DPI`)
          .fontSize(FontSize.MICRO)
          .fontColor($r('sys.color.font_tertiary'))
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)
    }
    .width('100%')
  }

  @Builder
  private audioTabBody() {
    Column({ space: Spacing.MD }) {
      Column() {
        SettingsToggleRow({
          title: '启用设备音频输出',
          desc: '将设备声音流畅输出至本机扬声器或已连接的音频设备',
          checked: this.draftEnableAudio,
          onToggle: (v: boolean) => { this.draftEnableAudio = v; }
        })
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })

      Column({ space: Spacing.SM }) {
        Text('音频状态')
          .fontSize(FontSize.BODY_MD)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_secondary'))
        Text('输出规格：48kHz 立体声 · 低延迟播放')
          .fontSize(FontSize.CAPTION)
          .fontColor($r('sys.color.font_primary'))
        Text(this.diagStatus && this.diagStatus.audioActive ? '当前音频状态：播放中' : '当前音频状态：待机就绪')
          .fontSize(FontSize.MICRO)
          .fontColor($r('sys.color.font_tertiary'))
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)
    }
    .width('100%')
  }

  private isDiskTierAllowed(gb: number): boolean {
    const usedGb: number = this.diskUsageMb / 1024.0;
    // System occupies ~2 GB; keep at least 0.5 GB free headroom above actual userdata usage.
    const usableDataGb: number = gb - 2.0;
    return usedGb <= 0.1 || usableDataGb >= usedGb + 0.5;
  }

  @Builder
  private diskTabBody() {
    Column({ space: Spacing.MD }) {
      Column({ space: Spacing.MD }) {
        if (this.isCompact()) {
          Column({ space: Spacing.XS }) {
            Row({ space: Spacing.SM }) {
              Text('磁盘空间占用')
                .fontSize(FontSize.BODY_LG)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_primary'))
                .layoutWeight(1)
              Text(this.loadingDisk && !this.diskMeasured
                ? `计算中... / ${this.draftDiskLimitGb} GB`
                : `${formatDiskSize(this.diskUsageMb)} / ${this.draftDiskLimitGb} GB`)
                .fontSize(FontSize.TITLE_SM)
                .fontWeight(FontWeight.Bold)
                .fontColor($r('sys.color.font_emphasize'))
                .flexShrink(0)
            }
            .width('100%')
            Text(`独立存储空间 · 可用上限约 ${Math.max(1, this.draftDiskLimitGb - 2)} GB`)
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_tertiary'))
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)
        } else {
          Row({ space: Spacing.MD }) {
            Column({ space: Spacing.XS }) {
              Text('磁盘空间占用')
                .fontSize(FontSize.BODY_LG)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_primary'))
              Text('独立存储空间（与其他设备完全隔离）')
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_tertiary'))
            }
            .alignItems(HorizontalAlign.Start)
            .layoutWeight(1)

            Column({ space: 2 }) {
              Text(this.loadingDisk && !this.diskMeasured
                ? `计算中... / ${this.draftDiskLimitGb} GB`
                : `${formatDiskSize(this.diskUsageMb)} / ${this.draftDiskLimitGb} GB`)
                .fontSize(FontSize.TITLE_MD)
                .fontWeight(FontWeight.Bold)
                .fontColor($r('sys.color.font_emphasize'))
              Text(`虚拟可用上限约 ${Math.max(1, this.draftDiskLimitGb - 2)} GB`)
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_tertiary'))
            }
            .alignItems(HorizontalAlign.End)
            .flexShrink(0)
          }
          .width('100%')
        }

        Divider().color($r('sys.color.comp_divider')).opacity(0.35)

        Column({ space: Spacing.SM }) {
          Row({ space: Spacing.SM }) {
            Text('存储空间容量')
              .fontSize(FontSize.BODY_MD)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_primary'))
            Text('支持无损扩容')
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_emphasize'))
              .padding({ left: Spacing.SM, right: Spacing.SM, top: 2, bottom: 2 })
              .borderRadius(Radius.BADGE)
              .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)

          Flex({
            wrap: FlexWrap.Wrap,
            space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
          }) {
            ForEach(DISK_SIZE_OPTIONS_GB, (gb: number) => {
              Button({ type: ButtonType.Normal }) {
                Text(`${gb} GB`)
                  .fontSize(FontSize.CAPTION)
                  .fontWeight(this.draftDiskLimitGb === gb ? FontWeight.Medium : FontWeight.Normal)
                  .fontColor(this.draftDiskLimitGb === gb ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
                  .maxLines(1)
              }
              .height(ControlSize.BTN_SM)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .borderRadius(Radius.CAPSULE)
              .backgroundColor(
                this.draftDiskLimitGb === gb
                  ? $r('sys.color.brand')
                  : $r('sys.color.comp_background_tertiary')
              )
              .opacity(this.isDiskTierAllowed(gb) ? 1.0 : 0.45)
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .onClick(() => {
                if (!this.isDiskTierAllowed(gb)) {
                  const needGb: number = Math.ceil(this.diskUsageMb / 1024.0 + 2.5);
                  this.onToast(`当前已用 ${formatDiskSize(this.diskUsageMb)}，请选择 ${needGb} GB 以上容量`);
                  return;
                }
                this.animateOption(() => {
                  this.draftDiskLimitGb = gb;
                });
              })
            }, (gb: number) => `disk_tier_${gb}`)
          }
          .width('100%')

          Text('无损调整目录式虚拟卷上限，保留全部应用与数据，不格式化存储（重启设备生效）。8 GB 中系统约占 2 GB，可用约 6 GB；日常推荐 32 GB / 64 GB。')
            .fontSize(FontSize.MICRO)
            .fontColor($r('sys.color.font_tertiary'))
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        Divider().color($r('sys.color.comp_divider')).opacity(0.35)

        Row({ space: Spacing.MD }) {
          Column({ space: Spacing.XS }) {
            Text('磁盘缓存清理')
              .fontSize(FontSize.BODY_MD)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_primary'))
            Text(this.isInstanceRunning
              ? '设备运行中，请先停止该设备后再执行磁盘清理'
              : '安全清理应用缓存、崩溃日志与 ANR 临时文件，保留已安装应用与账号数据')
              .fontSize(FontSize.MICRO)
              .fontColor(this.isInstanceRunning ? $r('sys.color.warning') : $r('sys.color.font_tertiary'))
          }
          .alignItems(HorizontalAlign.Start)
          .layoutWeight(1)

          Button(this.cleaningDisk ? '清理中...' : '立即清理', { type: ButtonType.Capsule })
            .height(ControlSize.BTN_SM)
            .padding({ left: Spacing.MD, right: Spacing.MD })
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_on_primary'))
            .backgroundColor($r('sys.color.brand'))
            .flexShrink(0)
            .enabled(!this.cleaningDisk && !this.isInstanceRunning)
            .opacity(this.isInstanceRunning ? 0.45 : 1.0)
            .hoverEffect(HoverEffect.Highlight)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
            .onClick(async () => {
              if (!this.instance) return;
              if (this.isInstanceRunning) {
                this.onToast('请先停止该设备后再执行磁盘清理');
                return;
              }
              this.cleaningDisk = true;
              try {
                const freed: number = await native.cleanInstanceCacheAsync(this.filesDir, this.instance.dataSubdir);
                if (freed < 0) {
                  this.onToast('请先停止该设备后再执行磁盘清理');
                  return;
                }
                this.onToast(`磁盘清理完成，释放 ${freed.toFixed(1)} MB`);
                await this.refreshDiskUsageAsync();
              } catch (e) {
                this.onToast(`清理失败：${String(e)}`);
              } finally {
                this.cleaningDisk = false;
              }
            })
        }
        .width('100%')
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })

      Column({ space: Spacing.SM }) {
        Text('文件互通目录')
          .fontSize(FontSize.BODY_MD)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_secondary'))
        Row({ space: Spacing.SM }) {
          Text(this.shareDir)
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_primary'))
            .layoutWeight(1)
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
          Button('检查目录', { type: ButtonType.Capsule })
            .height(ControlSize.BTN_SM)
            .padding({ left: Spacing.MD, right: Spacing.MD })
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_primary'))
            .backgroundColor($r('sys.color.comp_background_tertiary'))
            .hoverEffect(HoverEffect.Highlight)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
            .onClick(() => {
              const ok: boolean = native.ensureDir(this.shareDir);
              this.onToast(ok ? `共享目录已就绪：${this.shareDir}` : '创建共享目录失败');
            })
        }
        .width('100%')
        Text('放入此目录的文件可在虚拟设备的「下载」共享目录中直接访问')
          .fontSize(FontSize.MICRO)
          .fontColor($r('sys.color.font_tertiary'))
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)

      Column() {
        SettingsToggleRow({
          title: '精简磁盘缓存模式',
          desc: '限制系统临时缓存增长，适合多实例长期保存',
          checked: this.draftCompactDisk,
          onToggle: (v: boolean) => { this.draftCompactDisk = v; }
        })
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
    }
    .width('100%')
  }

  @Builder
  private networkTabBody() {
    Column({ space: Spacing.MD }) {
      Column({ space: Spacing.SM }) {
        Text('网络连接')
          .fontSize(FontSize.BODY_MD)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_secondary'))
        Row({ space: Spacing.SM }) {
          SymbolGlyph($r('sys.symbol.wifi'))
            .fontSize(IconSize.SM)
            .fontColor([$r('sys.color.confirm')])
          Text('共享本机网络（自动连接）')
            .fontSize(FontSize.BODY_MD)
            .fontColor($r('sys.color.font_primary'))
            .layoutWeight(1)
        }
        .width('100%')
        .alignItems(VerticalAlign.Top)
        Text('自动跟随当前设备的 WLAN、移动网络或有线网络连接，无需手动配置')
          .fontSize(FontSize.MICRO)
          .fontColor($r('sys.color.font_tertiary'))
      }
      .width('100%')
      .padding(this.isCompact() ? Spacing.MD : Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)

      Column({ space: Spacing.MD }) {
        Text('ADB 调试端口')
          .fontSize(FontSize.BODY_MD)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_secondary'))
        Flex({
          wrap: FlexWrap.Wrap,
          space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
        }) {
          SettingsOptionPill({
            label: '5555（默认）',
            active: this.draftAdbPort === 5555,
            onTap: () => { this.animateOption(() => { this.draftAdbPort = 5555; }); }
          })
          SettingsOptionPill({
            label: '5557',
            active: this.draftAdbPort === 5557,
            onTap: () => { this.animateOption(() => { this.draftAdbPort = 5557; }); }
          })
          SettingsOptionPill({
            label: '5559',
            active: this.draftAdbPort === 5559,
            onTap: () => { this.animateOption(() => { this.draftAdbPort = 5559; }); }
          })
          SettingsOptionPill({
            label: '16384',
            active: this.draftAdbPort === 16384,
            onTap: () => { this.animateOption(() => { this.draftAdbPort = 16384; }); }
          })
        }
        .width('100%')
        Text(`连接命令：adb connect 127.0.0.1:${this.draftAdbPort}`)
          .fontSize(FontSize.CAPTION)
          .fontColor($r('sys.color.font_emphasize'))
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)
    }
    .width('100%')
  }

  @Builder
  private modelTabBody() {
    Column({ space: Spacing.MD }) {
      Column({ space: Spacing.MD }) {
        Text('常用机型预设')
          .fontSize(FontSize.BODY_MD)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_secondary'))

        Flex({
          wrap: FlexWrap.Wrap,
          space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
        }) {
          ForEach(
            DEVICE_MODEL_PRESETS,
            (preset: DeviceModelPreset) => {
              SettingsOptionPill({
                label: preset.label,
                active: this.draftBrand === preset.brand && this.draftModel === preset.model,
                onTap: () => {
                  this.animateOption(() => {
                    this.draftBrand = preset.brand;
                    this.draftModel = preset.model;
                  });
                }
              })
            },
            (preset: DeviceModelPreset): string => preset.label
          )
        }
        .width('100%')
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)

      Column({ space: Spacing.MD }) {
        Text('自定义设备型号')
          .fontSize(FontSize.BODY_MD)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_secondary'))

        Row({ space: Spacing.MD }) {
          Text('品牌')
            .fontSize(FontSize.BODY_MD)
            .fontColor($r('sys.color.font_primary'))
            .width(48)
          TextInput({ placeholder: '留空使用默认，例如 Xiaomi / Google', text: this.draftBrand })
            .layoutWeight(1)
            .height(ControlSize.INPUT_H)
            .fontSize(FontSize.BODY_MD)
            .fontColor($r('sys.color.font_primary'))
            .backgroundColor($r('sys.color.background_secondary'))
            .borderRadius(Radius.MD)
            .onChange((v: string) => { this.draftBrand = v; })
        }
        .width('100%')

        Row({ space: Spacing.MD }) {
          Text('型号')
            .fontSize(FontSize.BODY_MD)
            .fontColor($r('sys.color.font_primary'))
            .width(48)
          TextInput({ placeholder: '留空使用默认，例如 Pixel 8 Pro', text: this.draftModel })
            .layoutWeight(1)
            .height(ControlSize.INPUT_H)
            .fontSize(FontSize.BODY_MD)
            .fontColor($r('sys.color.font_primary'))
            .backgroundColor($r('sys.color.background_secondary'))
            .borderRadius(Radius.MD)
            .onChange((v: string) => { this.draftModel = v; })
        }
        .width('100%')
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      .alignItems(HorizontalAlign.Start)
    }
    .width('100%')
  }

  @Builder
  private shortcutsTabBody() {
    Column({ space: Spacing.SM }) {
      Text('常用键鼠操作与快捷键')
        .fontSize(FontSize.BODY_MD)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('sys.color.font_secondary'))
        .margin({ bottom: Spacing.XS })

      ForEach(
        SHORTCUT_ITEMS,
        (row: ShortcutRow) => {
          if (this.isCompact()) {
            Column({ space: Spacing.XS }) {
              Text(row.action)
                .fontSize(FontSize.BODY_MD)
                .fontColor($r('sys.color.font_primary'))
              Text(row.keys)
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.font_emphasize'))
                .padding({ left: Spacing.SM, right: Spacing.SM, top: 3, bottom: 3 })
                .borderRadius(Radius.SM)
                .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
            }
            .width('100%')
            .alignItems(HorizontalAlign.Start)
            .padding({ left: Spacing.MD, right: Spacing.MD, top: Spacing.SM + 2, bottom: Spacing.SM + 2 })
            .borderRadius(Radius.MD)
            .backgroundColor($r('sys.color.comp_background_primary'))
            .border({ width: 0.6, color: $r('sys.color.comp_divider') })
          } else {
            Row({ space: Spacing.MD }) {
              Text(row.action)
                .fontSize(FontSize.BODY_MD)
                .fontColor($r('sys.color.font_primary'))
                .layoutWeight(1)
              Text(row.keys)
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.font_emphasize'))
                .padding({ left: Spacing.MD, right: Spacing.MD, top: Spacing.XS, bottom: Spacing.XS })
                .borderRadius(Radius.SM)
                .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
            }
            .width('100%')
            .padding({ left: Spacing.LG, right: Spacing.LG, top: Spacing.MD, bottom: Spacing.MD })
            .borderRadius(Radius.MD)
            .backgroundColor($r('sys.color.comp_background_primary'))
            .border({ width: 0.6, color: $r('sys.color.comp_divider') })
          }
        },
        (row: ShortcutRow): string => `${row.action}_${this.isCompact() ? 'c' : 'w'}`
      )
    }
    .width('100%')
    .alignItems(HorizontalAlign.Start)
  }

  @Builder
  private otherTabBody() {
    Column({ space: Spacing.MD }) {
      Column({ space: Spacing.SM }) {
        Column({ space: Spacing.SM }) {
          Row({ space: Spacing.SM }) {
            Text('Google 服务框架（GMS / microG）')
              .fontSize(FontSize.BODY_LG)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_primary'))
              .layoutWeight(1)
          }
          .width('100%')

          Flex({
            wrap: FlexWrap.Wrap,
            space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
          }) {
            SettingsOptionPill({
              label: '关闭（纯净）',
              active: this.draftGmsMode === 'none',
              onTap: () => {
                this.animateOption(() => {
                  this.draftGmsMode = 'none';
                  this.draftEnableGms = false;
                });
              }
            })
            SettingsOptionPill({
              label: this.diagStatus && this.diagStatus.microgAvailable ? '轻量 microG' : '轻量 microG（未下载）',
              active: this.draftGmsMode === 'microg',
              onTap: () => {
                this.animateOption(() => {
                  this.draftGmsMode = 'microg';
                  this.draftEnableGms = true;
                });
                this.refreshLightState();
              }
            })
            SettingsOptionPill({
              label: this.diagStatus && this.diagStatus.gmsAvailable ? '完整 GMS（Play 商店）' : '完整 GMS（未下载）',
              active: this.draftGmsMode === 'full',
              onTap: () => {
                this.animateOption(() => {
                  this.draftGmsMode = 'full';
                  this.draftEnableGms = true;
                });
                this.refreshLightState();
                this.refreshGsfBackups();
              }
            })
          }
          .width('100%')

          Text(this.draftGmsMode === 'full'
            ? (this.diagStatus && this.diagStatus.gmsAvailable
              ? '启用完整 Google 服务框架与 Play 商店（独立隔离，重启设备后生效）'
              : '尚未下载完整 Google 服务扩展包，可在「新建设备」中一键下载')
            : (this.draftGmsMode === 'microg'
              ? (this.diagStatus && this.diagStatus.microgAvailable
                ? '轻量开源兼容服务，内存占用更低且无需设备注册（重启设备后生效）'
                : '尚未下载轻量兼容服务扩展包，可在「新建设备」中一键下载')
              : '关闭 Google 服务框架，保持最低内存与后台耗电（重启设备后生效）'))
            .fontSize(FontSize.MICRO)
            .fontColor($r('sys.color.font_tertiary'))
            .width('100%')
        }
        .width('100%')
        .alignItems(HorizontalAlign.Start)

        if (this.draftGmsMode === 'full') {
          Column({ space: Spacing.SM }) {
            Row({ space: Spacing.SM }) {
              Text('Play 保护机制官方认证（GSF 设备 ID）')
                .fontSize(FontSize.BODY_MD)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_primary'))
                .layoutWeight(1)
              Button('刷新', { type: ButtonType.Normal })
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.font_emphasize'))
                .backgroundColor(Color.Transparent)
                .height(26)
                .padding({ left: Spacing.SM, right: Spacing.SM })
                .onClick(() => {
                  this.refreshLightState();
                  this.refreshGsfBackups();
                  this.onToast(this.gsfAndroidId.length > 0 ? '已刷新 GSF 设备 ID' : '尚未检测到 GSF 设备 ID');
                })
            }
            .width('100%')
            .alignItems(VerticalAlign.Center)

            Text(this.gsfAndroidId.length > 0
              ? this.gsfAndroidId
              : '尚未生成（开启 GMS 启动设备联网约 1 分钟后点击刷新，或直接导入已备份的认证 ID）')
              .fontSize(FontSize.BODY_MD)
              .fontColor(this.gsfAndroidId.length > 0
                ? $r('sys.color.font_primary')
                : $r('sys.color.font_tertiary'))
              .copyOption(CopyOptions.LocalDevice)
              .width('100%')
              .padding({ left: Spacing.MD, right: Spacing.MD, top: Spacing.SM, bottom: Spacing.SM })
              .borderRadius(Radius.SM)
              .backgroundColor($r('sys.color.comp_background_secondary'))

            Flex({
              wrap: FlexWrap.Wrap,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
            }) {
              Button('一键官方认证向导', { type: ButtonType.Normal })
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.font_on_primary'))
                .backgroundColor($r('sys.color.brand'))
                .borderRadius(Radius.SM)
                .height(30)
                .padding({ left: Spacing.MD, right: Spacing.MD })
                .onClick(() => {
                  this.onOpenGmsRegister();
                })

              Button('复制 GSF ID', { type: ButtonType.Normal })
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.font_primary'))
                .backgroundColor($r('sys.color.comp_background_secondary'))
                .borderRadius(Radius.SM)
                .height(30)
                .padding({ left: Spacing.MD, right: Spacing.MD })
                .enabled(this.gsfAndroidId.length > 0)
                .opacity(this.gsfAndroidId.length > 0 ? 1.0 : 0.45)
                .onClick(() => {
                  if (this.gsfAndroidId.length > 0) {
                    this.copyToHostClipboard(
                      this.gsfAndroidId,
                      '已复制 GSF ID，可在官方认证页粘贴注册'
                    );
                  }
                })

              Button(this.gsfBusy ? '处理中...' : '备份认证 ID', { type: ButtonType.Normal })
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.font_primary'))
                .backgroundColor($r('sys.color.comp_background_secondary'))
                .borderRadius(Radius.SM)
                .height(30)
                .padding({ left: Spacing.MD, right: Spacing.MD })
                .enabled(!this.gsfBusy && this.gsfAndroidId.length > 0)
                .opacity(!this.gsfBusy && this.gsfAndroidId.length > 0 ? 1.0 : 0.45)
                .onClick(() => {
                  this.exportGsfIdentity();
                })

              Button('从文件导入 ID', { type: ButtonType.Normal })
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.font_primary'))
                .backgroundColor($r('sys.color.comp_background_secondary'))
                .borderRadius(Radius.SM)
                .height(30)
                .padding({ left: Spacing.MD, right: Spacing.MD })
                .enabled(!this.gsfBusy && !this.isInstanceRunning)
                .opacity(!this.gsfBusy && !this.isInstanceRunning ? 1.0 : 0.45)
                .onClick(() => {
                  this.pickAndImportGsfIdentity();
                })

              if (this.isInstanceRunning) {
                Button('刷新 Play 缓存', { type: ButtonType.Normal })
                  .fontSize(FontSize.CAPTION)
                  .fontColor($r('sys.color.font_primary'))
                  .backgroundColor($r('sys.color.comp_background_secondary'))
                  .borderRadius(Radius.SM)
                  .height(30)
                  .padding({ left: Spacing.MD, right: Spacing.MD })
                  .onClick(() => {
                    this.onResetGmsCache();
                  })
              }
            }
            .width('100%')

            if (this.gsfBackups.length > 0) {
              Column({ space: Spacing.XS }) {
                Row({ space: Spacing.SM }) {
                  Text(`本地已备份的认证 ID（${this.gsfBackups.length}）`)
                    .fontSize(FontSize.MICRO)
                    .fontWeight(FontWeight.Medium)
                    .fontColor($r('sys.color.font_secondary'))
                    .layoutWeight(1)
                  if (this.isInstanceRunning) {
                    Text('停止设备后可一键导入')
                      .fontSize(FontSize.MICRO)
                      .fontColor($r('sys.color.warning'))
                  }
                }
                .width('100%')

                ForEach(this.gsfBackups, (fn: string) => {
                  Row({ space: Spacing.SM }) {
                    Text(this.formatGsfBackupLabel(fn))
                      .fontSize(FontSize.CAPTION)
                      .fontColor($r('sys.color.font_primary'))
                      .layoutWeight(1)
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })

                    Button('导入', { type: ButtonType.Normal })
                      .fontSize(FontSize.MICRO)
                      .fontColor($r('sys.color.font_on_primary'))
                      .backgroundColor($r('sys.color.brand'))
                      .borderRadius(Radius.SM)
                      .height(24)
                      .padding({ left: Spacing.SM, right: Spacing.SM })
                      .enabled(!this.gsfBusy && !this.isInstanceRunning)
                      .opacity(!this.gsfBusy && !this.isInstanceRunning ? 1.0 : 0.4)
                      .onClick(() => {
                        this.importGsfIdentityFromPath(`${this.backupDir}/${fn}`, false);
                      })

                    Button('删除', { type: ButtonType.Normal })
                      .fontSize(FontSize.MICRO)
                      .fontColor($r('sys.color.warning'))
                      .backgroundColor($r('sys.color.comp_background_secondary'))
                      .borderRadius(Radius.SM)
                      .height(24)
                      .padding({ left: Spacing.SM, right: Spacing.SM })
                      .enabled(!this.gsfBusy)
                      .onClick(() => {
                        this.deleteGsfBackupFile(fn);
                      })
                  }
                  .width('100%')
                  .padding({ left: Spacing.SM, right: Spacing.SM, top: Spacing.XS, bottom: Spacing.XS })
                  .borderRadius(Radius.SM)
                  .backgroundColor($r('sys.color.comp_background_secondary'))
                  .alignItems(VerticalAlign.Center)
                }, (fn: string) => `gsf_bak_${fn}`)
              }
              .width('100%')
              .padding({ top: Spacing.XS })
            }

            Text('支持将已通过官方认证的 GSF 身份（Android ID 及配对密钥）完整备份为 .tar.gz 并在新设备或重装后一键恢复；备份仅限本人恢复自有设备，请勿多台设备并发共用同一 ID。')
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_tertiary'))
              .lineHeight(17)
              .width('100%')
          }
          .width('100%')
          .padding(Spacing.MD)
          .borderRadius(Radius.MD)
          .backgroundColor($r('sys.color.comp_background_tertiary'))
        }
        Divider().color($r('sys.color.comp_divider')).opacity(0.35)
        SettingsToggleRow({
          title: '开启 ADB Root 权限',
          desc: '允许通过 ADB 调试工具获取高级调试权限',
          checked: this.draftEnableRoot,
          onToggle: (v: boolean) => { this.draftEnableRoot = v; }
        })
        Divider().color($r('sys.color.comp_divider')).opacity(0.35)
        SettingsToggleRow({
          title: '启用共享应用库（单次安装多设备共用）',
          desc: '自动共享公共应用资源，每台设备仍拥有完全独立的账号与存档数据（重启生效）',
          checked: this.draftUseSharedApps,
          onToggle: (v: boolean) => { this.draftUseSharedApps = v; }
        })
        if (isSystemFreeformWindow()) {
          Divider().color($r('sys.color.comp_divider')).opacity(0.35)
          Column({ space: Spacing.SM }) {
            Text('关闭设备窗口 (×) 行为')
              .fontSize(FontSize.BODY_MD)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_primary'))
            Text('单独配置点击该设备窗口右上角「×」时的默认动作，保存后实时生效')
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_tertiary'))
            Flex({
              wrap: FlexWrap.Wrap,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
            }) {
              SettingsOptionPill({
                label: '关闭窗口保留设备运行',
                active: this.draftCloseAction === 'background',
                onTap: () => { this.animateOption(() => { this.draftCloseAction = 'background'; }); }
              })
              SettingsOptionPill({
                label: '关闭窗口并停止设备',
                active: this.draftCloseAction === 'stop',
                onTap: () => { this.animateOption(() => { this.draftCloseAction = 'stop'; }); }
              })
              SettingsOptionPill({
                label: '每次关闭时询问',
                active: this.draftCloseAction === 'ask',
                onTap: () => { this.animateOption(() => { this.draftCloseAction = 'ask'; }); }
              })
            }
            .width('100%')
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)
        }
        Divider().color($r('sys.color.comp_divider')).opacity(0.35)
        SettingsToggleRow({
          title: '后台保活运行',
          desc: '切换至后台时保持设备与消息推送持续在线',
          checked: this.draftKeepAlive,
          onToggle: (v: boolean) => { this.draftKeepAlive = v; }
        })
        Divider().color($r('sys.color.comp_divider')).opacity(0.35)
        SettingsToggleRow({
          title: '运行时自动连接游戏手柄',
          desc: '检测到系统已连接的游戏手柄时自动启用手柄控制',
          checked: this.draftAutoGamepad,
          onToggle: (v: boolean) => { this.draftAutoGamepad = v; }
        })
        Divider().color($r('sys.color.comp_divider')).opacity(0.35)
        SettingsToggleRow({
          title: '设备运行时防止休眠',
          desc: '适合挂机下载或长时间使用场景',
          checked: this.draftPreventSleep,
          onToggle: (v: boolean) => { this.draftPreventSleep = v; }
        })
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
    }
    .width('100%')
  }

  @Builder
  private diagTabBody() {
    Column({ space: Spacing.MD }) {
      Row() {
        Text('设备运行状态')
          .fontSize(FontSize.BODY_LG)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_primary'))
        Blank()
        Button('刷新状态', { type: ButtonType.Capsule })
          .height(ControlSize.BTN_SM)
          .padding({ left: Spacing.MD, right: Spacing.MD })
          .fontSize(FontSize.CAPTION)
          .fontColor($r('sys.color.font_emphasize'))
          .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
          .hoverEffect(HoverEffect.Highlight)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
          .onClick(() => {
            this.refreshFullDiagAsync();
          })
      }
      .width('100%')

      Column({ space: Spacing.XS }) {
        SettingsDiagRow({
          label: '运行状态',
          textVal: this.isInstanceRunning ? '运行中' : '未开机',
          compact: this.isCompact()
        })
        Divider().color($r('sys.color.comp_divider')).opacity(0.3)
        SettingsDiagRow({
          label: '运行模式',
          textVal: formatRunModeLabel(this.draftRunMode),
          compact: this.isCompact()
        })
        Divider().color($r('sys.color.comp_divider')).opacity(0.3)
        SettingsDiagRow({
          label: '图形加速',
          textVal: formatGpuModeLabel(this.draftGpuMode) + (this.draftGpuMode === 'vulkan' ? '（硬件加速）' : ''),
          compact: this.isCompact()
        })
        Divider().color($r('sys.color.comp_divider')).opacity(0.3)
        SettingsDiagRow({
          label: '32 位加速',
          textVal: this.formatTranslatorBadge(),
          compact: this.isCompact()
        })
        Divider().color($r('sys.color.comp_divider')).opacity(0.3)
        SettingsDiagRow({
          label: '显示规格',
          textVal: this.diagStatus && this.diagStatus.running
            ? `${this.diagStatus.width}×${this.diagStatus.height} @ ${this.diagStatus.fps}/${this.diagStatus.refreshRate}Hz`
            : `${this.draftWidth}×${this.draftHeight} · ${this.draftRefreshRate}Hz`,
          compact: this.isCompact()
        })
        Divider().color($r('sys.color.comp_divider')).opacity(0.3)
        SettingsDiagRow({
          label: '计算资源',
          textVal: this.diagStatus && this.diagStatus.running
            ? `${this.draftCpuCores} 核 · CPU ${Math.round(this.diagStatus.cpuPercent)}% · 内存 ${this.diagStatus.memMb} MB / 上限 ${formatMbToGb(this.diagStatus.memLimitMb)}`
            : `${this.draftCpuCores} 核 · 内存上限 ${formatMbToGb(this.draftMemMb)}`,
          compact: this.isCompact()
        })
        Divider().color($r('sys.color.comp_divider')).opacity(0.3)
        SettingsDiagRow({
          label: '系统服务',
          textVal: this.diagStatus && this.diagStatus.wmAgentReady ? '已就绪' : (this.isInstanceRunning ? '启动中' : '待机'),
          compact: this.isCompact()
        })
        Divider().color($r('sys.color.comp_divider')).opacity(0.3)
        SettingsDiagRow({
          label: '存储空间',
          textVal: this.loadingDisk && !this.diskMeasured
            ? `计算中... / ${this.draftDiskLimitGb} GB`
            : `${formatDiskSize(this.diskUsageMb)} / ${this.draftDiskLimitGb} GB`,
          compact: this.isCompact()
        })
      }
      .width('100%')
      .padding(Spacing.LG)
      .borderRadius(Radius.CARD)
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: 0.6, color: $r('sys.color.comp_divider') })
    }
    .width('100%')
  }

  @Builder
  private tabBodyRouter() {
    Column() {
      if (this.activeTab === 'perf') {
        Column() { this.perfTabBody() }.width('100%').transition(Motion.tabContentTransition())
      } else if (this.activeTab === 'display') {
        Column() { this.displayTabBody() }.width('100%').transition(Motion.tabContentTransition())
      } else if (this.activeTab === 'audio') {
        Column() { this.audioTabBody() }.width('100%').transition(Motion.tabContentTransition())
      } else if (this.activeTab === 'disk') {
        Column() { this.diskTabBody() }.width('100%').transition(Motion.tabContentTransition())
      } else if (this.activeTab === 'network') {
        Column() { this.networkTabBody() }.width('100%').transition(Motion.tabContentTransition())
      } else if (this.activeTab === 'model') {
        Column() { this.modelTabBody() }.width('100%').transition(Motion.tabContentTransition())
      } else if (this.activeTab === 'shortcuts') {
        Column() { this.shortcutsTabBody() }.width('100%').transition(Motion.tabContentTransition())
      } else if (this.activeTab === 'other') {
        Column() { this.otherTabBody() }.width('100%').transition(Motion.tabContentTransition())
      } else {
        Column() { this.diagTabBody() }.width('100%').transition(Motion.tabContentTransition())
      }
    }
    .width('100%')
    .alignItems(HorizontalAlign.Start)
  }

  build() {
    Column({ space: 0 }) {
      // Custom Top Header Bar with dynamic Reset / Save buttons (no bottom footer bar)
      Row({ space: Spacing.SM }) {
        Column({ space: 2 }) {
          Text('设备设置')
            .fontSize(this.isCompact() ? FontSize.TITLE_MD : FontSize.TITLE_LG)
            .fontWeight(FontWeight.Bold)
            .fontColor($r('sys.color.font_primary'))
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
          Text(this.instance ? `${this.instance.name} (#${this.instance.index})` : '')
            .fontSize(FontSize.MICRO)
            .fontColor($r('sys.color.font_tertiary'))
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        Row({ space: Spacing.SM }) {
          if (this.hasUnsavedChanges() || this.isModifiedFromDefault()) {
            Button(this.containerWidthVp > 0 && this.containerWidthVp < 380 ? '默认' : '恢复默认', { type: ButtonType.Capsule })
              .height(ControlSize.BTN_SM)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.font_secondary'))
              .backgroundColor($r('sys.color.comp_background_tertiary'))
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .transition(Motion.pillPopTransition())
              .onClick(() => {
                this.resetToDefaults();
              })
          }

          if (this.hasUnsavedChanges()) {
            Button('保存', { type: ButtonType.Capsule })
              .height(ControlSize.BTN_SM)
              .padding({ left: Spacing.LG, right: Spacing.LG })
              .fontSize(FontSize.CAPTION)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_on_primary'))
              .backgroundColor($r('sys.color.brand'))
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .transition(Motion.pillPopTransition())
              .onClick(() => {
                this.handleSave();
              })
          }

          if (!this.embeddedTab) {
            Button({ type: ButtonType.Circle }) {
              SymbolGlyph($r('sys.symbol.xmark'))
                .fontSize(IconSize.SM)
                .fontColor([$r('sys.color.icon_primary')])
            }
            .width(ControlSize.BTN_SM)
            .height(ControlSize.BTN_SM)
            .backgroundColor($r('sys.color.comp_background_tertiary'))
            .hoverEffect(HoverEffect.Highlight)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
            .onClick(() => {
              this.onCancel();
            })
          }
        }
        .alignItems(VerticalAlign.Center)
        .flexShrink(0)
      }
      .width('100%')
      .padding({
        left: this.isCompact() ? Spacing.LG : Spacing.XXL,
        right: this.isCompact() ? Spacing.LG : Spacing.XXL,
        top: this.embeddedTab ? Spacing.MD : Spacing.LG,
        bottom: Spacing.MD
      })
      .alignItems(VerticalAlign.Center)

      Divider().color($r('sys.color.comp_divider')).opacity(0.35)

      if (this.isCompact()) {
        // Mobile / Narrow Foldable Layout: Top Horizontally Scrollable Pill Bar + Full-Width Content
        Scroll() {
          Row({ space: Spacing.SM }) {
            ForEach(
              this.mainTabs,
              (tab: SettingsNavTab, idx: number) => {
                Button({ type: ButtonType.Capsule }) {
                  Row({ space: Spacing.XS + 2 }) {
                    SymbolGlyph(tab.icon)
                      .fontSize(IconSize.SM)
                      .fontColor([
                        this.activeTab === tab.key
                          ? $r('sys.color.icon_on_primary')
                          : $r('sys.color.icon_secondary')
                      ])
                    Text(tab.label)
                      .fontSize(FontSize.CAPTION)
                      .fontWeight(this.activeTab === tab.key ? FontWeight.Medium : FontWeight.Normal)
                      .fontColor(
                        this.activeTab === tab.key
                          ? $r('sys.color.font_on_primary')
                          : $r('sys.color.font_primary')
                      )
                      .maxLines(1)
                  }
                }
                .height(ControlSize.BTN_SM)
                .padding({ left: Spacing.MD, right: Spacing.MD })
                .backgroundColor(
                  this.activeTab === tab.key
                    ? $r('sys.color.brand')
                    : $r('sys.color.comp_background_tertiary')
                )
                .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
                .onClick(() => { this.switchTab(tab.key, idx); })
              },
              (tab: SettingsNavTab): string => tab.key
            )

            Button({ type: ButtonType.Capsule }) {
              Row({ space: Spacing.XS + 2 }) {
                SymbolGlyph($r('sys.symbol.wrench_and_screwdriver'))
                  .fontSize(IconSize.SM)
                  .fontColor([
                    this.activeTab === 'diag'
                      ? $r('sys.color.icon_on_primary')
                      : $r('sys.color.icon_secondary')
                  ])
                Text('诊断')
                  .fontSize(FontSize.CAPTION)
                  .fontWeight(this.activeTab === 'diag' ? FontWeight.Medium : FontWeight.Normal)
                  .fontColor(
                    this.activeTab === 'diag'
                      ? $r('sys.color.font_on_primary')
                      : $r('sys.color.font_primary')
                  )
                  .maxLines(1)
              }
            }
            .height(ControlSize.BTN_SM)
            .padding({ left: Spacing.MD, right: Spacing.MD })
            .backgroundColor(
              this.activeTab === 'diag'
                ? $r('sys.color.brand')
                : $r('sys.color.comp_background_tertiary')
            )
            .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
            .onClick(() => { this.switchTab('diag', -1); })
          }
          .padding({ left: Spacing.LG, right: Spacing.LG, top: Spacing.SM + 2, bottom: Spacing.SM + 2 })
        }
        .width('100%')
        .scrollable(ScrollDirection.Horizontal)
        .scrollBar(BarState.Off)

        Divider().color($r('sys.color.comp_divider')).opacity(0.3)

        Scroll() {
          Column() {
            this.tabBodyRouter()
          }
          .width('100%')
          .padding({ left: Spacing.LG, right: Spacing.LG, top: Spacing.MD, bottom: Spacing.XXL + Spacing.LG })
        }
        .width('100%')
        .layoutWeight(1)
        .align(Alignment.TopStart)
        .scrollBar(BarState.Auto)
        .scrollBarWidth(3)
        .scrollBarColor($r('sys.color.comp_divider'))
      } else {
        // Tablet / PC Split-Pane Layout (24vp left/right baseline alignment)
        Row({ space: 0 }) {
          Column({ space: 0 }) {
            Stack({ alignContent: Alignment.TopStart }) {
              if (this.activeMainTabIndex >= 0) {
                Column()
                  .width('100%')
                  .height(NAV_ITEM_H)
                  .borderRadius(Radius.MD)
                  .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
                  .translate({ y: this.activeMainTabIndex * (NAV_ITEM_H + NAV_ITEM_GAP) })
                  .animation({ duration: Motion.DUR_SHORT, curve: Motion.SPRING_SNAPPY })
              }

              Column({ space: NAV_ITEM_GAP }) {
                ForEach(
                  this.mainTabs,
                  (tab: SettingsNavTab, idx: number) => {
                    Row({ space: Spacing.MD }) {
                      SymbolGlyph(tab.icon)
                        .fontSize(IconSize.SM)
                        .fontColor([
                          this.activeTab === tab.key
                            ? $r('sys.color.icon_emphasize')
                            : $r('sys.color.icon_secondary')
                        ])
                      Text(tab.label)
                        .fontSize(FontSize.BODY_MD)
                        .fontWeight(this.activeTab === tab.key ? FontWeight.Medium : FontWeight.Normal)
                        .fontColor(
                          this.activeTab === tab.key
                            ? $r('sys.color.font_emphasize')
                            : $r('sys.color.font_primary')
                        )
                    }
                    .width('100%')
                    .height(NAV_ITEM_H)
                    .padding({ left: Spacing.SM, right: Spacing.MD })
                    .borderRadius(Radius.MD)
                    .hoverEffect(HoverEffect.Highlight)
                    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
                    .onClick(() => {
                      this.switchTab(tab.key, idx);
                    })
                  },
                  (tab: SettingsNavTab): string => tab.key
                )
              }
              .width('100%')
            }
            .width('100%')

            Blank()

            Divider().color($r('sys.color.comp_divider')).opacity(0.35).margin({ top: Spacing.SM, bottom: Spacing.SM })

            Row({ space: Spacing.MD }) {
              SymbolGlyph($r('sys.symbol.wrench_and_screwdriver'))
                .fontSize(IconSize.SM)
                .fontColor([
                  this.activeTab === 'diag'
                    ? $r('sys.color.icon_emphasize')
                    : $r('sys.color.icon_secondary')
                ])
              Text('设备诊断')
                .fontSize(FontSize.BODY_MD)
                .fontWeight(this.activeTab === 'diag' ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(
                  this.activeTab === 'diag'
                    ? $r('sys.color.font_emphasize')
                    : $r('sys.color.font_primary')
                )
            }
            .width('100%')
            .height(NAV_ITEM_H)
            .padding({ left: Spacing.SM, right: Spacing.MD })
            .borderRadius(Radius.MD)
            .backgroundColor(
              this.activeTab === 'diag'
                ? $r('sys.color.comp_emphasize_tertiary')
                : Color.Transparent
            )
            .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
            .hoverEffect(HoverEffect.Highlight)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
            .onClick(() => {
              this.switchTab('diag', -1);
            })
          }
          .width(172)
          .height('100%')
          .padding({ left: Spacing.LG, right: Spacing.MD, top: Spacing.LG, bottom: Spacing.LG })
          .border({ width: { right: 0.6 }, color: $r('sys.color.comp_divider') })

          // Right Content Area: Strictly Top-Aligned + Subtle 3vp Scrollbar + 24vp Right Baseline
          Scroll() {
            Column() {
              this.tabBodyRouter()
            }
            .width('100%')
            .padding({ left: Spacing.XL, right: Spacing.XXL, top: Spacing.LG, bottom: Spacing.XXL + Spacing.LG })
          }
          .layoutWeight(1)
          .height('100%')
          .align(Alignment.TopStart)
          .scrollBar(BarState.Auto)
          .scrollBarWidth(3)
          .scrollBarColor($r('sys.color.comp_divider'))
        }
        .width('100%')
        .layoutWeight(1)
      }
    }
    .width('100%')
    .height('100%')
    .onAreaChange((_oldVal: Area, newVal: Area) => {
      const w: number = Number(newVal.width);
      if (w > 0) {
        this.containerWidthVp = w;
      }
    })
  }
}
