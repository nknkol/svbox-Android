import { common, Want } from '@kit.AbilityKit';
import { fileIo, picker } from '@kit.CoreFileKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { LengthUnit } from '@kit.ArkUI';
import native, { HostCapabilityInfo, RuntimeStatus } from 'libentry.so';
import {
  AndroidAppItem,
  AppWindowPref,
  appWindowPrefs,
  computeShortcutId,
  findPresetByKey,
  getCachedIconsDir,
  loadCachedAppList,
  ResolutionPresetItem,
  saveCachedAppList
} from '../common/AppWindowPrefs';
import {
  pinAndroidAppToDesktop,
  queryPinnedShortcutIds,
  removeAndroidAppShortcut,
  ShortcutOpResult
} from '../common/DesktopShortcut';
import {
  ControlSize,
  FontSize,
  IconSize,
  Motion,
  Radius,
  Spacing
} from '../common/DesignTokens';
import { arrangeOpenWindows } from '../common/WindowHelper';
import {
  dispatchSystemBarEvent,
  pollSharedWmEvents,
  registerCrossAppLaunchHandler
} from '../common/InputBridgeHelper';
import {
  checkLaunchMemoryBudget,
  formatMbToGb,
  formatPerfTierLabel,
  getDeviceFormLabel,
  getHostCapability,
  getMaxConcurrentSlots,
  isFoldableExpanded,
  isMobileDevice,
  isPcDevice,
  isSystemFreeformWindow,
  isTabletDevice,
  MemoryBudgetCheckResult,
  RunningMemSummary,
  supportsConcurrentRunning,
  supportsMultiInstance,
  useIntegratedWorkbench
} from '../common/DeviceProfile';
import {
  CreateInstanceOptions,
  defaultGlobalSettings,
  DeviceInstance,
  formatGpuModeLabel,
  formatRunModeLabel,
  GlobalSettings,
  instanceManager
} from '../model/InstanceModel';
import { CreateInstanceSheet } from '../components/CreateInstanceDialog';
import { DeviceSettingsSheet } from '../components/DeviceSettingsDialog';
import { GmsRegisterSheet } from '../components/GmsRegisterDialog';
import { RenameDialog } from '../components/RenameDialog';
import { BackupRestoreSheet } from '../components/BackupRestoreDialog';
import { GlobalSettingsSheet } from '../components/GlobalSettingsDialog';
import { RunningInstanceBrief, SharedAppPoolDialog } from '../components/SharedAppPoolDialog';
import { FirmwareManagerSheet } from '../components/FirmwareManagerDialog';
import { MultiOpenWallView } from '../components/MultiOpenWallView';
import { imageManager } from '../common/ImageManager';
import { daemonClient, DaemonRuntimeStatus } from '../common/DaemonClient';
import { backgroundKeepAlive } from '../common/BackgroundKeepAlive';
import { notificationBridge } from '../common/NotificationBridge';

const TAG: string = 'SvboxMain';
const NAV_RAIL_ITEM_H: number = 58;
const NAV_RAIL_ITEM_GAP: number = 8;

interface ListAppsReply {
  ok?: boolean;
  apps?: AndroidAppItem[];
  bootCompleted?: boolean;
}

interface EmbedWorkbenchSlot {
  slotIdx: number;
  abilityName: string;
  instanceId: string;
  name: string;
  resKey: string;
}

@Entry
@Component
struct Index {
  @StorageLink('mainDecorRightAvoidVp') decorRightAvoidVp: number = 148;
  @StorageLink('androidApps') appList: AndroidAppItem[] = [];
  @StorageProp('safeTopVp') safeTopVp: number = 0;
  @StorageProp('safeBottomVp') safeBottomVp: number = 0;
  @StorageProp('windowStatusType') windowStatusType: number = 0;
  @StorageProp('foldStatus') foldStatus: number = 0;
  @StorageProp('winHeightVp') winHeightVp: number = 800;
  @StorageProp('wallInstanceIds') wallInstanceIds: string[] = [];
  @StorageProp('standaloneInstanceIds') standaloneInstanceIds: string[] = [];
  @StorageProp('requestedNavSeq') @Watch('onRequestedNavSeq') requestedNavSeq: number = 0;
  @StorageProp('requestedWallStartSeq') @Watch('onRequestedWallStartSeq') requestedWallStartSeq: number = 0;

  // Navigation & View Mode
  @State private activeNav: string = 'devices'; // 'devices' | 'wall' | 'apps' | 'settings'
  @State private daemonStatuses: DaemonRuntimeStatus[] = [];
  @State private mobileSettingsSubTab: string = 'global'; // 'global' | 'device'
  @State private instances: DeviceInstance[] = [];
  @State private globalSettings: GlobalSettings = defaultGlobalSettings();
  @State private sortBy: string = 'index';      // 'index' | 'time' | 'name'
  @State private viewMode: string = 'card';     // 'card' | 'compact'

  // Integrated Workbench State (Tablet Plan A EmbeddedComponent + Foldable Expanded XComponent)
  @State private hostCap: HostCapabilityInfo | undefined = undefined;
  @State private embedSlots: EmbedWorkbenchSlot[] = [];
  @State private activeWorkbenchTab: string = 'manager'; // 'manager' | <instanceId>
  @State private workbenchFullscreen: boolean = false;
  @State private foldStageW: number = 560;
  @State private foldStageH: number = 700;

  // Responsive Breakpoint ('sm' < 600vp Phone, 'md' 600..839vp Foldable/Tablet, 'lg' >= 840vp PC)
  @State private winWidthVp: number = 1040;
  @State private bp: string = 'lg';

  // Hover & Batch State
  @State private hoveredInstId: string = '';
  @State private hoveredAppPkg: string = '';
  @State private batchMode: boolean = false;
  @State private selectedIds: string[] = [];

  // Half-Modal Sheet Visibility & Context
  @State private showCreateSheet: boolean = false;
  @State private showDeviceSettingsSheet: boolean = false;
  @State private showGmsRegisterSheet: boolean = false;
  @State private showBackupSheet: boolean = false;
  @State private showGlobalSettingsSheet: boolean = false;
  @State private editingInstance: DeviceInstance | undefined = undefined;

  // Live Runtime State
  @State private running: boolean = false;
  @State private paused: boolean = false;
  @State private wmAgentReady: boolean = false;
  @State private installingApk: boolean = false;
  @State private activeInstanceId: string = 'inst_0';
  @State private refreshRate: number = 120;
  @State private fps: number = 0;
  @State private cpuPercent: number = 0;
  @State private memMb: number = 0;
  @State private hostMemMb: number = 0;
  @State private gfxMemMb: number = 0;
  @State private memLimitMb: number = 4096;
  @State private activeProcs: number = 0;
  @State private gpuRenderer: string = '';
  @State private statusText: string = '就绪';
  @State private cloningBusy: boolean = false;
  @State private stoppingBusy: boolean = false;
  @State private runningInstances: RunningInstanceBrief[] = [];
  @State private showSharedPoolSheet: boolean = false;
  @State private showFirmwareSheet: boolean = false;
  @State private fwHighlightId: string = '';
  @State private fwPromptDeviceName: string = '';
  @State private fwEpoch: number = 0;

  // Integrated Apps Center State
  @State private iconsDir: string = '';
  @State private loadingApps: boolean = false;
  @State private searchQuery: string = '';
  @State private appFilter: string = 'all';
  @State private pinnedIds: string[] = [];
  @State private prefEpoch: number = 0;

  // Lightweight Rename Dialog Controller
  private renameDialogCtrl: CustomDialogController | null = null;

  private pollTimer: number = -1;
  private lastLaunchSeq: number = 0;
  private appsFetchedOnce: boolean = false;
  private pendingAppsRefresh: boolean = false;
  private pendingAppsForceIcons: boolean = false;
  private lastAppsRefreshMs: number = 0;
  private appsRetryTimer: number = -1;
  private svboxPath: string = '/storage/Users/currentUser/Workspace/svbox/build/svbox';
  private androidDir: string = '/storage/Users/currentUser/Workspace/svbox-Android';

  private runAnimated(curve: ICurve, duration: number, fn: () => void): void {
    try {
      this.getUIContext().animateTo({ duration: duration, curve: curve }, fn);
    } catch (_e) {
      fn();
    }
  }

  private showToast(msg: string): void {
    try {
      const dur: number = msg.length > 36 ? 4500 : 2400;
      this.getUIContext().getPromptAction().showToast({ message: msg, duration: dur });
    } catch (_e) {
    }
  }

  private getSandboxTempDir(): string {
    const dir: string | undefined = AppStorage.get<string>('sandboxTempDir');
    return dir && dir.length > 0 ? dir : '/data/storage/el2/base/haps/entry/temp';
  }

  private getSandboxFilesDir(): string {
    const dir: string | undefined = AppStorage.get<string>('sandboxFilesDir');
    return dir && dir.length > 0 ? dir : '/data/storage/el2/base/haps/entry/files';
  }

  private reloadInstances(animated: boolean = false): void {
    const filesDir: string = this.getSandboxFilesDir();
    const nextList: DeviceInstance[] = instanceManager.getSorted(filesDir, this.sortBy);
    if (animated) {
      this.runAnimated(Motion.SPRING_SMOOTH, Motion.DUR_MEDIUM, () => {
        this.instances = nextList;
      });
    } else {
      this.instances = nextList;
    }
  }

  private getInstanceById(id: string): DeviceInstance | undefined {
    for (let i: number = 0; i < this.instances.length; i++) {
      if (this.instances[i].id === id) return this.instances[i];
    }
    return undefined;
  }

  private findRunningInstance(id: string): RunningInstanceBrief | undefined {
    for (let i: number = 0; i < this.runningInstances.length; i++) {
      if (this.runningInstances[i].instanceId === id && this.runningInstances[i].running) {
        return this.runningInstances[i];
      }
    }
    return undefined;
  }

  private findEmbedSlot(id: string): EmbedWorkbenchSlot | undefined {
    for (let i: number = 0; i < this.embedSlots.length; i++) {
      if (this.embedSlots[i].instanceId === id) {
        return this.embedSlots[i];
      }
    }
    return undefined;
  }

  private isInstanceRunning(inst: DeviceInstance): boolean {
    if (this.findRunningInstance(inst.id) !== undefined) {
      return true;
    }
    if (this.findEmbedSlot(inst.id) !== undefined) {
      return true;
    }
    return this.running && this.activeInstanceId === inst.id;
  }

  private getRunningInstanceIds(): string[] {
    const ids: string[] = [];
    for (let i: number = 0; i < this.instances.length; i++) {
      if (this.isInstanceRunning(this.instances[i])) {
        ids.push(this.instances[i].id);
      }
    }
    return ids;
  }

  private getRunningInstanceCount(): number {
    return this.getRunningInstanceIds().length;
  }

  private buildRunningMemSummaries(): RunningMemSummary[] {
    const out: RunningMemSummary[] = [];
    const seen: Set<string> = new Set<string>();
    for (let i: number = 0; i < this.runningInstances.length; i++) {
      const r: RunningInstanceBrief = this.runningInstances[i];
      if (!r.running) continue;
      seen.add(r.instanceId);
      const inst: DeviceInstance | undefined = this.getInstanceById(r.instanceId);
      const cfgMb: number = (r.configuredMemMb && r.configuredMemMb > 0)
        ? r.configuredMemMb
        : (inst ? inst.memLimitMb : 2048);
      out.push({ instanceId: r.instanceId, running: true, configuredMemMb: cfgMb });
    }
    for (let i: number = 0; i < this.embedSlots.length; i++) {
      const sl: EmbedWorkbenchSlot = this.embedSlots[i];
      if (seen.has(sl.instanceId)) continue;
      seen.add(sl.instanceId);
      const inst: DeviceInstance | undefined = this.getInstanceById(sl.instanceId);
      out.push({ instanceId: sl.instanceId, running: true, configuredMemMb: inst ? inst.memLimitMb : 2048 });
    }
    if (this.running && this.activeInstanceId.length > 0 && !seen.has(this.activeInstanceId)) {
      const inst: DeviceInstance | undefined = this.getInstanceById(this.activeInstanceId);
      out.push({ instanceId: this.activeInstanceId, running: true, configuredMemMb: inst ? inst.memLimitMb : this.memLimitMb });
    }
    return out;
  }

  private checkBudgetBeforeStart(inst: DeviceInstance): boolean {
    if (supportsConcurrentRunning()) {
      this.refreshRunningInstances();
    }
    const cap: HostCapabilityInfo = getHostCapability(this.getSandboxFilesDir());
    this.hostCap = cap;
    const runningList: RunningMemSummary[] = this.buildRunningMemSummaries();
    const res: MemoryBudgetCheckResult = checkLaunchMemoryBudget(runningList, inst.memLimitMb, cap);
    if (!res.allowed) {
      this.getUIContext().showAlertDialog({
        title: '无法启动新设备',
        message: res.reason,
        confirm: { value: '我知道了', action: () => {} }
      });
      return false;
    }
    return true;
  }

  private openEmbeddedWorkbenchSlot(inst: DeviceInstance): void {
    const existing: EmbedWorkbenchSlot | undefined = this.findEmbedSlot(inst.id);
    if (existing) {
      this.runAnimated(Motion.SPRING_SNAPPY, Motion.DUR_SHORT, () => {
        this.activeWorkbenchTab = inst.id;
      });
      return;
    }
    let freeIdx: number = -1;
    for (let idx: number = 0; idx < 4; idx++) {
      let used: boolean = false;
      for (let j: number = 0; j < this.embedSlots.length; j++) {
        if (this.embedSlots[j].slotIdx === idx) {
          used = true;
          break;
        }
      }
      if (!used) {
        freeIdx = idx;
        break;
      }
    }
    if (freeIdx < 0) {
      this.openEmulatorWindow(inst);
      return;
    }
    const next: EmbedWorkbenchSlot[] = this.embedSlots.slice();
    next.push({
      slotIdx: freeIdx,
      abilityName: `EmuEmbedSlot${freeIdx}`,
      instanceId: inst.id,
      name: inst.name,
      resKey: inst.resolutionKey,
    });
    this.runAnimated(Motion.SPRING_SMOOTH, Motion.DUR_SHORT, () => {
      this.embedSlots = next;
      this.activeWorkbenchTab = inst.id;
    });
  }

  private closeEmbeddedWorkbenchSlot(instId: string): void {
    const next: EmbedWorkbenchSlot[] = [];
    for (let i: number = 0; i < this.embedSlots.length; i++) {
      if (this.embedSlots[i].instanceId !== instId) {
        next.push(this.embedSlots[i]);
      }
    }
    this.runAnimated(Motion.SPRING_SMOOTH, Motion.DUR_SHORT, () => {
      this.embedSlots = next;
      if (this.activeWorkbenchTab === instId) {
        this.activeWorkbenchTab = next.length > 0 ? next[0].instanceId : 'manager';
        if (this.activeWorkbenchTab === 'manager') {
          this.workbenchFullscreen = false;
        }
      }
    });
  }

  private handleEmbeddedSlotError(slot: EmbedWorkbenchSlot): void {
    hilog.warn(0x0000, TAG, 'EmbeddedComponent slot %{public}s failed, falling back to EmulatorWindowAbility', slot.abilityName);
    this.closeEmbeddedWorkbenchSlot(slot.instanceId);
    const inst: DeviceInstance | undefined = this.getInstanceById(slot.instanceId);
    if (inst) {
      this.openEmulatorWindow(inst);
    }
  }

  private onRequestedNavSeq(): void {
    const req: string | undefined = AppStorage.get<string>('requestedNav');
    if (req === 'wall' || req === 'apps' || req === 'devices') {
      this.switchNavAnimated(req);
    }
  }

  private handleRequestedWallStart(): void {
    const raw: string | undefined = AppStorage.get<string>('requestedWallStart');
    if (!raw || raw.length === 0) return;
    AppStorage.setOrCreate<string>('requestedWallStart', '');
    if (raw === 'all') {
      this.batchStartMultiOpenWall();
      return;
    }
    const ids: string[] = raw.split(',');
    for (let i: number = 0; i < ids.length; i++) {
      const id: string = ids[i].trim();
      if (id.length === 0) continue;
      const target: DeviceInstance | undefined = this.getInstanceById(id);
      if (target) {
        setTimeout(() => {
          this.startIntoMultiOpenWall(target);
        }, i * 600);
      }
    }
  }

  private onRequestedWallStartSeq(): void {
    this.handleRequestedWallStart();
  }

  private getFusionInstance(): DeviceInstance | undefined {
    const fid: string = this.globalSettings.fusionDeviceId;
    if (fid && fid.length > 0) {
      return this.getInstanceById(fid);
    }
    return undefined;
  }

  private refreshRunningInstances(): void {
    try {
      const list: DaemonRuntimeStatus[] = daemonClient.listRunning();
      this.daemonStatuses = list;
      const mapped: RunningInstanceBrief[] = [];
      for (let i: number = 0; i < list.length; i++) {
        const d: DaemonRuntimeStatus = list[i];
        const inst: DeviceInstance | undefined = this.getInstanceById(d.instanceId);
        const brief: RunningInstanceBrief = {
          instanceId: d.instanceId,
          hostPid: d.pid,
          running: d.running,
          paused: d.paused,
          wmAgentReady: d.wmAgentReady,
          fps: d.fps,
          adbPort: inst ? inst.adbPort : 5555,
          memMb: d.containerRssMb,
          configuredMemMb: inst ? inst.memLimitMb : 2048,
          cpuPct: d.appCpu,
          activeProcs: d.activeProcs,
          statusText: d.status,
        };
        mapped.push(brief);
      }
      this.runningInstances = mapped;
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      backgroundKeepAlive.syncKeepAlive(ctx, mapped.length);
    } catch (_e) {
    }
  }

  private isSelected(id: string): boolean {
    return this.selectedIds.indexOf(id) >= 0;
  }

  private toggleSelection(id: string): void {
    const idx: number = this.selectedIds.indexOf(id);
    if (idx >= 0) {
      const next: string[] = [];
      for (let i: number = 0; i < this.selectedIds.length; i++) {
        if (this.selectedIds[i] !== id) next.push(this.selectedIds[i]);
      }
      this.selectedIds = next;
    } else {
      const next: string[] = this.selectedIds.slice();
      next.push(id);
      this.selectedIds = next;
    }
  }

  private toggleSelectAll(): void {
    if (this.selectedIds.length === this.instances.length) {
      this.selectedIds = [];
    } else {
      const all: string[] = [];
      for (let i: number = 0; i < this.instances.length; i++) {
        all.push(this.instances[i].id);
      }
      this.selectedIds = all;
    }
  }

  aboutToAppear(): void {
    const filesDir: string = this.getSandboxFilesDir();
    const gs: GlobalSettings = instanceManager.getGlobalSettings(filesDir);
    this.globalSettings = gs;
    this.sortBy = gs.sortBy;
    this.viewMode = gs.viewMode;
    this.hostCap = getHostCapability(filesDir);
    this.reloadInstances(false);

    this.iconsDir = native.getIconsDir();
    this.lastLaunchSeq = AppStorage.get<number>('launchSeq') ?? 0;
    this.refreshPinnedShortcuts();

    const reqInstId: string | undefined = AppStorage.get<string>('requestedInstanceId');
    const primary: DeviceInstance | undefined =
      (reqInstId && reqInstId.length > 0 ? this.getInstanceById(reqInstId) : undefined) ??
      this.getInstanceById('inst_0') ?? this.instances[0];
    if (reqInstId && reqInstId.length > 0) {
      AppStorage.setOrCreate<string>('requestedInstanceId', '');
    }
    this.loadOfflineAppsForInstance(primary);
    if (primary) {
      let dirty: boolean = false;
      const rawGpu: string | undefined = AppStorage.get<string>('gpuMode');
      if (rawGpu === 'swiftshader' || rawGpu === 'gles' || rawGpu === 'vulkan') {
        primary.gpuMode = rawGpu;
        dirty = true;
      }
      const rawRes: string | undefined = AppStorage.get<string>('resolution');
      if (rawRes && rawRes.length > 0) {
        const p: ResolutionPresetItem = findPresetByKey(rawRes);
        primary.resolutionKey = p.key;
        primary.width = p.w;
        primary.height = p.h;
        dirty = true;
      }
      const rawHz: number | undefined = AppStorage.get<number>('refreshRate');
      if (rawHz === 60 || rawHz === 90 || rawHz === 120) {
        primary.refreshRate = rawHz;
        dirty = true;
      }
      const reqUi: string | undefined = AppStorage.get<string>('requestedUiMode');
      if (reqUi === 'emulator' || reqUi === 'multiwindow') {
        primary.runMode = reqUi;
        AppStorage.setOrCreate<string>('requestedUiMode', '');
        dirty = true;
      }
      const reqHost: string | undefined = AppStorage.get<string>('requestedDisplayHost');
      if (reqHost === 'embedded' || reqHost === 'standalone') {
        primary.displayHost = reqHost;
        AppStorage.setOrCreate<string>('requestedDisplayHost', '');
        dirty = true;
      }
      const reqRoot: string | undefined = AppStorage.get<string>('requestedEnableRoot');
      if (reqRoot === 'true' || reqRoot === 'false') {
        primary.enableRoot = (reqRoot === 'true');
        AppStorage.setOrCreate<string>('requestedEnableRoot', '');
        dirty = true;
      }
      const reqSyscall: string | undefined = AppStorage.get<string>('requestedSyscallMode');
      if (reqSyscall === 'adaptive' || reqSyscall === 'pure_seccomp' ||
          reqSyscall === 'hybrid' || reqSyscall === 'inline') {
        primary.syscallMode = reqSyscall;
        AppStorage.setOrCreate<string>('requestedSyscallMode', '');
        dirty = true;
      }
      const reqDiskGb: number | undefined = AppStorage.get<number>('requestedDiskLimitGb');
      if (reqDiskGb === 8 || reqDiskGb === 16 || reqDiskGb === 32 || reqDiskGb === 64 || reqDiskGb === 128) {
        primary.diskLimitGb = reqDiskGb;
        AppStorage.setOrCreate<number>('requestedDiskLimitGb', 0);
        dirty = true;
      }
      const reqMemMb: number | undefined = AppStorage.get<number>('requestedMemLimitMb');
      if (reqMemMb && reqMemMb >= 1024 && reqMemMb <= 32768) {
        primary.memLimitMb = reqMemMb;
        AppStorage.setOrCreate<number>('requestedMemLimitMb', 0);
        dirty = true;
      }
      const reqGms: string | undefined = AppStorage.get<string>('requestedEnableGms');
      if (reqGms === 'true' || reqGms === 'false') {
        primary.enableGms = (reqGms === 'true');
        AppStorage.setOrCreate<string>('requestedEnableGms', '');
        dirty = true;
      }
      if (dirty) {
        instanceManager.updateInstance(filesDir, primary);
        this.reloadInstances(false);
      }
      AppStorage.setOrCreate<number>('refreshRate', primary.refreshRate);

      notificationBridge.setEnabled(this.globalSettings.bridgeNotifications !== false);

      // On mobile phone (not tablet), land on devices list unless offline apps exist and fusion mode is bound
      if (!supportsConcurrentRunning() && !AppStorage.get<string>('autoStart') && this.appList.length > 0 && this.globalSettings.fusionDeviceId.length > 0) {
        this.activeNav = 'apps';
      }

      const initNav: string | undefined = AppStorage.get<string>('requestedNav');
      if (initNav === 'wall' || initNav === 'apps' || initNav === 'devices') {
        this.activeNav = initNav;
        AppStorage.setOrCreate<string>('requestedNav', '');
      }

      const initWall: string | undefined = AppStorage.get<string>('requestedWallStart');
      const autoStart: string | undefined = AppStorage.get<string>('autoStart');
      if (initWall && initWall.length > 0) {
        setTimeout(() => {
          this.handleRequestedWallStart();
        }, 260);
      } else if (autoStart === 'bootanim' || autoStart === 'full') {
        setTimeout(() => {
          this.startDeviceInstance(primary, autoStart);
        }, 260);
      } else if (this.globalSettings.autoStartFusionOnLaunch && this.globalSettings.fusionDeviceId.length > 0) {
        const fusionTarget: DeviceInstance | undefined = this.getFusionInstance();
        if (fusionTarget && this.isInstanceFirmwareReady(fusionTarget)) {
          setTimeout(() => {
            if (!daemonClient.isRunning(fusionTarget.id)) {
              this.startDeviceInstance(fusionTarget, 'full');
            }
          }, 320);
        }
      } else if (this.globalSettings.autoBootDefault) {
        setTimeout(() => {
          if (!daemonClient.isRunning(primary.id)) {
            this.startDeviceInstance(primary, 'full');
          }
        }, 320);
      }
    }

    registerCrossAppLaunchHandler((pkg: string, comp: string, label: string, taskId: number): void => {
      this.openAndroidAppWindow(pkg, comp, label, taskId);
    });

    this.pollTimer = setInterval(() => {
      this.pollRuntime();
    }, 500);
  }

  aboutToDisappear(): void {
    if (this.pollTimer !== -1) {
      clearInterval(this.pollTimer);
      this.pollTimer = -1;
    }
    if (this.appsRetryTimer !== -1) {
      clearTimeout(this.appsRetryTimer);
      this.appsRetryTimer = -1;
    }
  }

  private pollRuntime(): void {
    try {
      const seq: number = AppStorage.get<number>('launchSeq') ?? 0;
      if (seq > this.lastLaunchSeq) {
        this.lastLaunchSeq = seq;
        const reqInstId: string | undefined = AppStorage.get<string>('requestedInstanceId');
        if (reqInstId && reqInstId.length > 0) {
          AppStorage.setOrCreate<string>('requestedInstanceId', '');
        }
        const target: DeviceInstance | undefined =
          (reqInstId && reqInstId.length > 0 ? this.getInstanceById(reqInstId) : undefined) ??
          this.getInstanceById(this.activeInstanceId) ?? this.instances[0];
        if (target) {
          const reqUi2: string | undefined = AppStorage.get<string>('requestedUiMode');
          if (reqUi2 === 'emulator' || reqUi2 === 'multiwindow') {
            target.runMode = reqUi2;
            AppStorage.setOrCreate<string>('requestedUiMode', '');
          }
          const reqHost2: string | undefined = AppStorage.get<string>('requestedDisplayHost');
          if (reqHost2 === 'embedded' || reqHost2 === 'standalone') {
            target.displayHost = reqHost2;
            AppStorage.setOrCreate<string>('requestedDisplayHost', '');
          }
          const reqGpu: string | undefined = AppStorage.get<string>('gpuMode');
          if (reqGpu === 'swiftshader' || reqGpu === 'gles' || reqGpu === 'vulkan') {
            target.gpuMode = reqGpu;
            AppStorage.setOrCreate<string>('gpuMode', '');
          }
          const reqRes: string | undefined = AppStorage.get<string>('resolution');
          if (reqRes && reqRes.length > 0) {
            const p: ResolutionPresetItem = findPresetByKey(reqRes);
            target.resolutionKey = p.key;
            target.width = p.w;
            target.height = p.h;
            AppStorage.setOrCreate<string>('resolution', '');
          }
          const reqHz: number | undefined = AppStorage.get<number>('requestedRefreshRate');
          if (reqHz === 60 || reqHz === 90 || reqHz === 120) {
            target.refreshRate = reqHz;
            AppStorage.setOrCreate<number>('requestedRefreshRate', 0);
          }
          const reqSyscall: string | undefined = AppStorage.get<string>('requestedSyscallMode');
          if (reqSyscall === 'adaptive' || reqSyscall === 'pure_seccomp' ||
              reqSyscall === 'hybrid' || reqSyscall === 'inline') {
            target.syscallMode = reqSyscall;
            AppStorage.setOrCreate<string>('requestedSyscallMode', '');
          }
          const reqDiskGb: number | undefined = AppStorage.get<number>('requestedDiskLimitGb');
          if (reqDiskGb === 8 || reqDiskGb === 16 || reqDiskGb === 32 || reqDiskGb === 64 || reqDiskGb === 128) {
            target.diskLimitGb = reqDiskGb;
            AppStorage.setOrCreate<number>('requestedDiskLimitGb', 0);
          }
          const reqMemMb: number | undefined = AppStorage.get<number>('requestedMemLimitMb');
          if (reqMemMb && reqMemMb >= 1024 && reqMemMb <= 32768) {
            target.memLimitMb = reqMemMb;
            AppStorage.setOrCreate<number>('requestedMemLimitMb', 0);
          }
          const reqGms: string | undefined = AppStorage.get<string>('requestedEnableGms');
          if (reqGms === 'true' || reqGms === 'false') {
            target.enableGms = (reqGms === 'true');
            AppStorage.setOrCreate<string>('requestedEnableGms', '');
          }
          instanceManager.updateInstance(this.getSandboxFilesDir(), target);
          this.reloadInstances(false);

          const mode: string | undefined = AppStorage.get<string>('autoStart');
          if (mode === 'bootanim' || mode === 'full') {
            this.startDeviceInstance(target, mode);
          } else if (mode === 'restart') {
            this.running = false;
            native.stopContainerAsync().then(() => {
              this.startDeviceInstance(target, 'full');
            }).catch(() => {
              this.startDeviceInstance(target, 'full');
            });
          }
        }
      }

      const reqUi: string | undefined = AppStorage.get<string>('requestedUiMode');
      if (reqUi === 'emulator') {
        AppStorage.setOrCreate<string>('requestedUiMode', '');
        const act: DeviceInstance | undefined = this.getInstanceById(this.activeInstanceId) ?? this.instances[0];
        if (act) this.openEmulatorWindow(act);
      } else if (reqUi === 'multiwindow') {
        AppStorage.setOrCreate<string>('requestedUiMode', '');
      }

      const entryFg: boolean = AppStorage.get<boolean>('entryForeground') ?? true;
      this.refreshRunningInstances();

      // Track primary/fusion daemon status for top telemetry bar, Apps page, and Notification Bridge
      const fusionId: string = this.globalSettings.fusionDeviceId;
      const focusId: string = (fusionId && fusionId.length > 0 && daemonClient.isRunning(fusionId))
        ? fusionId
        : (this.daemonStatuses.length > 0 ? this.daemonStatuses[0].instanceId : (fusionId.length > 0 ? fusionId : this.activeInstanceId));
      const st: DaemonRuntimeStatus = daemonClient.getStatus(focusId, entryFg);
      const runningChanged: boolean = st.running !== this.running;
      if (runningChanged) {
        this.runAnimated(Motion.SPRING_SMOOTH, Motion.DUR_SHORT, () => {
          this.running = st.running;
          this.paused = st.paused;
          this.wmAgentReady = st.wmAgentReady;
        });
      } else {
        this.running = st.running;
        this.paused = st.paused;
        this.wmAgentReady = st.wmAgentReady;
      }
      this.fps = st.fps;
      if (st.running && st.instanceId.length > 0) {
        this.activeInstanceId = st.instanceId;
      }
      if (st.running && (st.refreshRate === 30 || st.refreshRate === 45 || st.refreshRate === 60 ||
           st.refreshRate === 90 || st.refreshRate === 120)) {
        this.refreshRate = st.refreshRate;
        AppStorage.setOrCreate<number>('refreshRate', this.refreshRate);
      }
      this.cpuPercent = st.systemCpu;
      this.memMb = st.containerRssMb;
      this.hostMemMb = st.hostRssMb;
      this.gfxMemMb = st.graphicsMemMb;
      this.activeProcs = st.activeProcs;
      this.gpuRenderer = st.gpuRenderer;
      this.statusText = st.running ? st.status : (this.daemonStatuses.length > 0 ? `${this.daemonStatuses.length} 台设备运行中` : '就绪');

      if (fusionId.length > 0 && daemonClient.isRunning(fusionId)) {
        const fSt: DaemonRuntimeStatus = (focusId === fusionId) ? st : daemonClient.getStatus(fusionId, false);
        if (fSt.wmAgentReady && !this.appsFetchedOnce) {
          this.appsFetchedOnce = true;
          this.refreshApps(true);
        }
        if (fSt.wmAgentReady) {
          this.drainFusionWmEvents(fusionId);
        }
      } else if (st.wmAgentReady) {
        if (!this.appsFetchedOnce) {
          this.appsFetchedOnce = true;
          this.refreshApps(true);
        }
        const evId: string = st.instanceId.length > 0 ? st.instanceId : this.resolveAppsDaemonId();
        if (evId.length > 0 && daemonClient.isRunning(evId)) {
          this.drainFusionWmEvents(evId);
        }
      }
      if (this.daemonStatuses.length === 0) {
        this.appsFetchedOnce = false;
        this.pendingAppsRefresh = false;
        if (this.appsRetryTimer !== -1) {
          clearTimeout(this.appsRetryTimer);
          this.appsRetryTimer = -1;
        }
      }
    } catch (_e) {
    }
  }

  private loadOfflineAppsForInstance(inst: DeviceInstance | undefined): void {
    const filesDir: string = this.getSandboxFilesDir();
    const subdir: string = inst ? inst.dataSubdir : 'userdata14';
    const cachedDir: string = getCachedIconsDir(filesDir, subdir);
    if (this.iconsDir.length === 0) {
      this.iconsDir = cachedDir;
    }
    const cached: AndroidAppItem[] = loadCachedAppList(filesDir, subdir);
    if (cached.length > 0) {
      this.appList = cached;
      AppStorage.setOrCreate<AndroidAppItem[]>('androidApps', cached);
    }
  }

  private resolveAppsDaemonId(): string {
    const fid: string = this.globalSettings.fusionDeviceId;
    if (fid && fid.length > 0 && daemonClient.isRunning(fid)) {
      return fid;
    }
    if (daemonClient.isRunning(this.activeInstanceId)) {
      return this.activeInstanceId;
    }
    if (this.daemonStatuses.length > 0) {
      return this.daemonStatuses[0].instanceId;
    }
    return fid && fid.length > 0 ? fid : 'inst_0';
  }

  private isSameAppList(a: AndroidAppItem[], b: AndroidAppItem[]): boolean {
    if (a.length !== b.length) return false;
    for (let i: number = 0; i < a.length; i++) {
      const x: AndroidAppItem = a[i];
      const y: AndroidAppItem = b[i];
      if (x.packageName !== y.packageName ||
          x.component !== y.component ||
          x.label !== y.label ||
          x.iconFile !== y.iconFile ||
          x.isSystem !== y.isSystem) {
        return false;
      }
    }
    return true;
  }

  private scheduleAppsRetry(delayMs: number, forceIcons: boolean): void {
    if (this.appsRetryTimer !== -1) {
      clearTimeout(this.appsRetryTimer);
    }
    this.appsRetryTimer = setTimeout(() => {
      this.appsRetryTimer = -1;
      this.refreshApps(forceIcons);
    }, delayMs);
  }

  private async refreshApps(forceExtractIcons: boolean): Promise<void> {
    const targetId: string = this.resolveAppsDaemonId();
    const dSt: DaemonRuntimeStatus = daemonClient.getStatus(targetId, false);
    if (!dSt.wmAgentReady) return;
    if (this.loadingApps) {
      this.pendingAppsRefresh = true;
      if (forceExtractIcons) {
        this.pendingAppsForceIcons = true;
      }
      return;
    }
    this.loadingApps = true;
    try {
      const filesDir: string = this.getSandboxFilesDir();
      const targetInst: DeviceInstance | undefined =
        this.getInstanceById(targetId) ?? this.getInstanceById('inst_0') ?? this.instances[0];
      const runtimeIcons: string = native.daemonGetIconsDir(targetId);
      const nextIconsDir: string = runtimeIcons.length > 0
        ? runtimeIcons
        : getCachedIconsDir(filesDir, targetInst ? targetInst.dataSubdir : 'userdata14');
      if (nextIconsDir !== this.iconsDir) {
        this.iconsDir = nextIconsDir;
      }
      const raw: string = await native.daemonWmRpcAsync(targetId, forceExtractIcons ? 'LIST_APPS 1' : 'LIST_APPS 0');
      const rep: ListAppsReply = JSON.parse(raw) as ListAppsReply;
      if (rep.ok && rep.apps) {
        // Protect populated cache/grid from transient Direct-Boot partial responses
        // (e.g. only Settings visible before User 0 finishes unlocking).
        if (rep.apps.length <= 1 && this.appList.length > 2 && rep.bootCompleted === false) {
          hilog.warn(0x0000, TAG, 'Ignoring transient Direct-Boot app list (len=%{public}d, cached=%{public}d); retrying',
            rep.apps.length, this.appList.length);
          this.scheduleAppsRetry(1500, true);
          return;
        }
        this.lastAppsRefreshMs = Date.now();
        if (!this.isSameAppList(this.appList, rep.apps)) {
          this.appList = rep.apps;
          AppStorage.setOrCreate<AndroidAppItem[]>('androidApps', rep.apps);
          saveCachedAppList(filesDir, targetInst ? targetInst.dataSubdir : 'userdata14', rep.apps);
        } else if (forceExtractIcons) {
          saveCachedAppList(filesDir, targetInst ? targetInst.dataSubdir : 'userdata14', rep.apps);
        }
        if (rep.bootCompleted === false && rep.apps.length <= 2) {
          this.scheduleAppsRetry(1500, true);
        }
      }
    } catch (err) {
      hilog.warn(0x0000, TAG, 'refreshApps error: %{public}s', String(err));
    } finally {
      this.loadingApps = false;
      if (this.pendingAppsRefresh) {
        const nextForce: boolean = this.pendingAppsForceIcons;
        this.pendingAppsRefresh = false;
        this.pendingAppsForceIcons = false;
        this.refreshApps(nextForce);
      }
    }
  }

  private async pickAndInstallOfflineApk(): Promise<void> {
    if (this.installingApk) return;
    const targetId: string = this.resolveAppsDaemonId();
    if (!daemonClient.isRunning(targetId)) {
      this.showToast('请先启动目标 Android 设备，再安装本地 APK');
      return;
    }
    const activeInst: DeviceInstance | undefined =
      this.getInstanceById(targetId) ?? this.getInstanceById('inst_0') ?? this.instances[0];
    const filesDir: string = this.getSandboxFilesDir();
    const subdir: string = activeInst ? activeInst.dataSubdir : 'userdata14';

    try {
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(ctx);
      const opts: picker.DocumentSelectOptions = new picker.DocumentSelectOptions();
      opts.maxSelectNumber = 1;
      opts.fileSuffixFilters = ['Android 安装包|.apk'];
      const uris: string[] = await docPicker.select(opts);
      if (!uris || uris.length === 0 || !uris[0]) {
        return;
      }
      const srcUri: string = uris[0];
      this.installingApk = true;
      this.showToast('正在拷贝并安装本地 APK...');

      const tmpDir: string = `${filesDir}/${subdir}/data/local/tmp`;
      try {
        fileIo.mkdirSync(tmpDir, true);
      } catch (_mk) {
      }
      const stageName: string = `_offline_${Date.now()}.apk`;
      const hostStagePath: string = `${tmpDir}/${stageName}`;
      const guestStagePath: string = `/data/local/tmp/${stageName}`;

      const inFile: fileIo.File = fileIo.openSync(srcUri, fileIo.OpenMode.READ_ONLY);
      const outFile: fileIo.File = fileIo.openSync(
        hostStagePath,
        fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC | fileIo.OpenMode.WRITE_ONLY
      );
      try {
        const chunk: ArrayBuffer = new ArrayBuffer(256 * 1024);
        let nread: number = fileIo.readSync(inFile.fd, chunk);
        while (nread > 0) {
          fileIo.writeSync(outFile.fd, chunk, { length: nread });
          nread = fileIo.readSync(inFile.fd, chunk);
        }
      } finally {
        fileIo.closeSync(outFile);
        fileIo.closeSync(inFile);
      }

      const res: string = await native.daemonInstallApkAsync(targetId, guestStagePath);
      if (res === 'OK') {
        this.showToast('离线 APK 安装成功，正在刷新应用列表...');
        await this.refreshApps(true);
      } else {
        this.showToast(`安装失败：${res}`);
      }
    } catch (err) {
      hilog.error(0x0000, TAG, 'pickAndInstallOfflineApk error: %{public}s', String(err));
      this.showToast(`离线安装异常：${String(err)}`);
    } finally {
      this.installingApk = false;
    }
  }

  private async refreshPinnedShortcuts(): Promise<void> {
    try {
      this.pinnedIds = await queryPinnedShortcutIds();
    } catch (_e) {
    }
  }

  private drainFusionWmEvents(fusionId: string): void {
    try {
      const raw: string = native.daemonPollWmEvents(fusionId);
      if (!raw || raw.length <= 2) return;
      const arr: Record<string, Object>[] = JSON.parse(raw) as Record<string, Object>[];
      if (!Array.isArray(arr)) return;
      for (let i: number = 0; i < arr.length; i++) {
        const ev: Record<string, Object> = arr[i];
        const kind: string = String(ev['event'] ?? '');
        if (kind === 'NOTIFICATION_POSTED') {
          notificationBridge.onAndroidNotificationPosted(
            fusionId,
            String(ev['key'] ?? ''),
            String(ev['pkg'] ?? ''),
            String(ev['appName'] ?? ''),
            String(ev['title'] ?? ''),
            String(ev['text'] ?? '')
          );
        } else if (kind === 'NOTIFICATION_REMOVED') {
          notificationBridge.onAndroidNotificationRemoved(String(ev['key'] ?? ''));
        } else if (kind === 'SYSTEM_BAR_CHANGED') {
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
        } else if (kind === 'APPS_CHANGED') {
          this.refreshApps(true);
        } else if (kind === 'CROSS_APP_LAUNCH') {
          const pkg: string = String(ev['packageName'] ?? ev['pkg'] ?? '');
          const comp: string = String(ev['component'] ?? ev['comp'] ?? '');
          const label: string = String(ev['label'] ?? pkg);
          const tid: number = Number(ev['taskId'] ?? -1);
          if (pkg.length > 0) {
            this.openAndroidAppWindow(pkg, comp, label, tid);
          }
        }
      }
    } catch (_e) {
    }
  }

  private drainWmEvents(): void {
    pollSharedWmEvents();
  }

  private sleepMs(ms: number): Promise<void> {
    return new Promise<void>((resolve: () => void): void => {
      setTimeout((): void => { resolve(); }, ms);
    });
  }

  private async openAndroidAppWindow(pkg: string, comp: string, label: string, moveTaskId: number): Promise<void> {
    try {
      // Fusion Mode ('融合模式'): if cold-starting, boot the Fusion daemon FIRST while staying
      // on the Apps page, then open the native-like AppWindowAbility once ready (no streaming wait screen!).
      const fusionId: string = this.globalSettings.fusionDeviceId;
      const fusionTarget: DeviceInstance | undefined =
        (fusionId.length > 0 ? this.getInstanceById(fusionId) : undefined) ??
        this.getInstanceById(this.activeInstanceId) ?? this.getInstanceById('inst_0') ?? this.instances[0];
      const targetId: string = fusionTarget ? fusionTarget.id : 'inst_0';
      if (fusionTarget && !daemonClient.isRunning(fusionTarget.id)) {
        if (!this.isInstanceFirmwareReady(fusionTarget)) {
          this.openFirmwareSheet(fusionTarget.baseImageId, fusionTarget.name);
          return;
        }
        if (!this.checkBudgetBeforeStart(fusionTarget)) {
          return;
        }
        this.activeInstanceId = fusionTarget.id;
        AppStorage.setOrCreate<number>('refreshRate', fusionTarget.refreshRate);
        instanceManager.markLastRun(this.getSandboxFilesDir(), fusionTarget.id);
        if (this.globalSettings.bridgeNotifications !== false) {
          const ctxPerm: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
          notificationBridge.ensurePermission(ctxPerm);
        }
        this.statusText = `正在准备启动「${label.length > 0 ? label : pkg}」...`;
        this.showToast(`正在准备启动「${label.length > 0 ? label : pkg}」，完成后自动打开`);
        await daemonClient.startForInstance(
          fusionTarget,
          this.getSandboxTempDir(),
          this.svboxPath,
          this.androidDir,
          'full'
        );
        this.refreshRunningInstances();
      }
      // Wait for Fusion daemon's wmAgentReady BEFORE opening AppWindowAbility
      if (daemonClient.isRunning(targetId) && !daemonClient.getStatus(targetId, false).wmAgentReady) {
        this.statusText = `正在准备启动「${label.length > 0 ? label : pkg}」...`;
        for (let step: number = 0; step < 140; step++) {
          if (!daemonClient.isRunning(targetId)) {
            this.showToast('设备已停止，取消打开应用');
            return;
          }
          if (daemonClient.getStatus(targetId, false).wmAgentReady) {
            break;
          }
          await this.sleepMs(250);
        }
      }
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const want: Want = {
        bundleName: 'org.svbox.android',
        abilityName: 'AppWindowAbility',
        parameters: {
          'instanceId': targetId,
          'androidPkg': pkg,
          'androidComp': comp,
          'androidLabel': label.length > 0 ? label : pkg,
          'moveTaskId': String(moveTaskId),
        },
      };
      await ctx.startAbility(want);
    } catch (err) {
      hilog.error(0x0000, TAG, 'openAndroidAppWindow failed: %{public}s', String(err));
      this.showToast(`打开应用失败：${String(err)}`);
    }
  }

  private async openEmulatorWindow(inst: DeviceInstance): Promise<void> {
    try {
      daemonClient.addToStandalone(inst.id);
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const want: Want = {
        bundleName: 'org.svbox.android',
        abilityName: 'EmulatorWindowAbility',
        parameters: {
          'resolutionKey': inst.resolutionKey,
          'instanceName': inst.name,
          'instanceId': inst.id,
        },
      };
      await ctx.startAbility(want);
    } catch (err) {
      hilog.error(0x0000, TAG, 'openEmulatorWindow failed: %{public}s', String(err));
      this.showToast(`打开设备窗口失败：${String(err)}`);
    }
  }

  private openDeviceViewport(inst: DeviceInstance): void {
    if (inst.runMode === 'multiwindow') {
      this.switchNavAnimated('apps');
      return;
    }
    if (daemonClient.isInWall(inst.id) || inst.displayHost === 'embedded') {
      daemonClient.addToWall(inst.id);
      this.switchNavAnimated('wall');
      return;
    }
    this.openEmulatorWindow(inst);
  }

  private startIntoMultiOpenWall(inst: DeviceInstance): void {
    if (!this.isInstanceRunning(inst) && !this.isInstanceFirmwareReady(inst)) {
      this.openFirmwareSheet(inst.baseImageId, inst.name);
      return;
    }
    if (!daemonClient.isRunning(inst.id)) {
      if (!this.checkBudgetBeforeStart(inst)) return;
      const wallPreset: ResolutionPresetItem = findPresetByKey(this.globalSettings.wallResolutionKey || '960x540');
      this.activeInstanceId = inst.id;
      instanceManager.markLastRun(this.getSandboxFilesDir(), inst.id);
      daemonClient.addToWall(inst.id);
      this.switchNavAnimated('wall');
      this.showToast(`正在多开墙启动「${inst.name}」(${wallPreset.w}×${wallPreset.h})`);
      daemonClient.startForInstance(
        inst,
        this.getSandboxTempDir(),
        this.svboxPath,
        this.androidDir,
        'full',
        wallPreset.w,
        wallPreset.h
      ).then(() => {
        this.refreshRunningInstances();
      }).catch((e: Error) => {
        this.showToast(`启动失败：${String(e)}`);
      });
    } else {
      const wallPreset: ResolutionPresetItem = findPresetByKey(this.globalSettings.wallResolutionKey || '960x540');
      try {
        native.daemonRunGuestCmdAsync(inst.id, `wm size ${wallPreset.w}x${wallPreset.h}`, '').catch(() => {});
      } catch (_w) {
      }
      daemonClient.addToWall(inst.id);
      this.switchNavAnimated('wall');
      this.showToast(`已将「${inst.name}」载入多开墙 (${wallPreset.w}×${wallPreset.h})`);
    }
  }

  private batchStartMultiOpenWall(): void {
    const cands: DeviceInstance[] = this.instances.filter((x: DeviceInstance) => x.runMode !== 'multiwindow');
    if (cands.length === 0) return;
    const intervalMs: number = Math.max(1, this.globalSettings.batchStartIntervalSec) * 1000;
    for (let i: number = 0; i < cands.length; i++) {
      const target: DeviceInstance = cands[i];
      setTimeout(() => {
        this.startIntoMultiOpenWall(target);
      }, i * intervalMs);
    }
  }

  private isInstanceFirmwareReady(inst: DeviceInstance): boolean {
    if (this.fwEpoch < 0) return false;
    return imageManager.isBaseImageInstalledSync(inst.baseImageId, this.getSandboxFilesDir(), this.androidDir);
  }

  private openFirmwareSheet(highlightId: string, promptDeviceName: string): void {
    this.fwHighlightId = highlightId;
    this.fwPromptDeviceName = promptDeviceName;
    this.showFirmwareSheet = true;
  }

  private startDeviceInstance(inst: DeviceInstance, bootMode: string): void {
    // 0. Ensure required Android system firmware is installed before booting
    if (!this.isInstanceRunning(inst) && !this.isInstanceFirmwareReady(inst)) {
      this.openFirmwareSheet(inst.baseImageId, inst.name);
      return;
    }

    // 1. If already running, route cleanly to Apps (Fusion) / Multi-Open Wall / Standalone Window
    if (daemonClient.isRunning(inst.id)) {
      this.activeInstanceId = inst.id;
      if (inst.runMode === 'multiwindow') {
        this.switchNavAnimated('apps');
        this.showToast(`融合模式「${inst.name}」已在后台运行`);
      } else {
        this.openDeviceViewport(inst);
      }
      return;
    }

    // 2. Single-container mobile platforms (Phone / Foldable) require stopping existing container first
    if (!supportsConcurrentRunning() && this.daemonStatuses.length > 0) {
      const runningId: string = this.daemonStatuses[0].instanceId;
      const runningInst: DeviceInstance | undefined = this.getInstanceById(runningId);
      const curName: string = runningInst ? runningInst.name : '当前设备';
      this.getUIContext().showAlertDialog({
        title: '切换运行设备',
        message: `「${curName}」正在运行中。停止当前设备并启动「${inst.name}」吗？`,
        primaryButton: { value: '取消', action: () => {} },
        secondaryButton: {
          value: '切换并启动',
          action: () => {
            this.appsFetchedOnce = false;
            this.statusText = '正在停止当前设备...';
            daemonClient.stopInstance(runningId).then(() => {
              this.refreshRunningInstances();
              this.launchDecoupledDaemon(inst, bootMode);
            }).catch(() => {
              this.launchDecoupledDaemon(inst, bootMode);
            });
          }
        }
      });
      return;
    }

    if (!this.checkBudgetBeforeStart(inst)) {
      return;
    }
    this.launchDecoupledDaemon(inst, bootMode);
  }

  private launchDecoupledDaemon(inst: DeviceInstance, bootMode: string): void {
    this.activeInstanceId = inst.id;
    AppStorage.setOrCreate<number>('refreshRate', inst.refreshRate);
    instanceManager.markLastRun(this.getSandboxFilesDir(), inst.id);

    // A. Fusion Mode ('融合模式'): headless background boot, NEVER opens desktop, switches straight to Apps list!
    if (inst.runMode === 'multiwindow') {
      if (this.globalSettings.bridgeNotifications !== false) {
        const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
        notificationBridge.ensurePermission(ctx);
      }
      this.switchNavAnimated('apps');
      this.statusText = `正在后台启动融合模式「${inst.name}」...`;
      this.showToast(`正在后台启动融合模式「${inst.name}」，已切换至应用列表`);
      daemonClient.startForInstance(
        inst,
        this.getSandboxTempDir(),
        this.svboxPath,
        this.androidDir,
        bootMode
      ).then(() => {
        this.refreshRunningInstances();
      }).catch((e: Error) => {
        this.showToast(`启动融合模式失败：${String(e)}`);
      });
      return;
    }

    // B. Traditional Mode ('传统模式') — Embedded in Manager Multi-Open Wall (uniform resolution & ratio!)
    if (inst.displayHost === 'embedded' && supportsConcurrentRunning()) {
      this.startIntoMultiOpenWall(inst);
      return;
    }

    // C. Traditional Mode ('传统模式') — Standalone Window (decoupled Viewer)
    this.showToast(isSystemFreeformWindow()
      ? `正在独立窗口中启动「${inst.name}」`
      : `正在启动「${inst.name}」`);
    daemonClient.startForInstance(
      inst,
      this.getSandboxTempDir(),
      this.svboxPath,
      this.androidDir,
      bootMode
    ).then(() => {
      this.refreshRunningInstances();
    }).catch((e: Error) => {
      this.showToast(`启动失败：${String(e)}`);
    });
    this.openEmulatorWindow(inst);
  }

  private async stopInstanceById(inst: DeviceInstance): Promise<void> {
    if (!daemonClient.isRunning(inst.id)) {
      return;
    }
    this.showToast(`正在停止「${inst.name}」...`);
    try {
      await daemonClient.stopInstance(inst.id);
      if (inst.id === this.globalSettings.fusionDeviceId) {
        this.appsFetchedOnce = false;
        notificationBridge.clearAll();
      }
      this.refreshRunningInstances();
      this.showToast(`已停止「${inst.name}」`);
    } catch (e) {
      this.showToast(`停止「${inst.name}」失败：${String(e)}`);
    }
  }

  private async stopAllRunningInstances(): Promise<void> {
    const list: DaemonRuntimeStatus[] = daemonClient.listRunning();
    for (let i: number = 0; i < list.length; i++) {
      try {
        await daemonClient.stopInstance(list[i].instanceId);
      } catch (_e) {
      }
    }
    this.appsFetchedOnce = false;
    notificationBridge.clearAll();
    this.refreshRunningInstances();
    this.showToast('已停止全部运行中的设备');
  }

  private batchStartSelected(): void {
    const ids: string[] = this.selectedIds.slice();
    if (ids.length === 0) return;
    if (!supportsConcurrentRunning()) {
      const first: DeviceInstance | undefined = this.getInstanceById(ids[0]);
      if (first) this.startDeviceInstance(first, 'full');
      return;
    }
    const intervalMs: number = Math.max(1, this.globalSettings.batchStartIntervalSec) * 1000;
    this.showToast(`正在按 ${Math.round(intervalMs / 1000)} 秒间隔批量启动 ${ids.length} 台设备...`);
    for (let i: number = 0; i < ids.length; i++) {
      const targetId: string = ids[i];
      setTimeout(() => {
        const target: DeviceInstance | undefined = this.getInstanceById(targetId);
        if (target) {
          this.startDeviceInstance(target, 'full');
        }
      }, i * intervalMs);
    }
  }

  private async batchStopSelected(): Promise<void> {
    const ids: string[] = this.selectedIds.slice();
    let stopped: number = 0;
    for (let i: number = 0; i < ids.length; i++) {
      const target: DeviceInstance | undefined = this.getInstanceById(ids[i]);
      if (target && this.isInstanceRunning(target)) {
        await this.stopInstanceById(target);
        stopped += 1;
      }
    }
    if (stopped === 0) {
      await this.stopAllRunningInstances();
    }
  }

  private async stopActiveInstance(): Promise<void> {
    if (this.stoppingBusy) {
      return;
    }
    this.stoppingBusy = true;
    this.statusText = '正在停止设备...';
    try {
      this.statusText = await native.stopContainerAsync();
      this.runAnimated(Motion.SPRING_SMOOTH, Motion.DUR_SHORT, () => {
        this.running = false;
        this.paused = false;
        this.wmAgentReady = false;
      });
      this.appsFetchedOnce = false;
      const activeInst: DeviceInstance | undefined =
        this.getInstanceById(this.activeInstanceId) ?? this.getInstanceById('inst_0') ?? this.instances[0];
      this.loadOfflineAppsForInstance(activeInst);
      this.showToast('设备已关闭');
    } catch (e) {
      this.showToast(`停止失败：${String(e)}`);
    } finally {
      this.stoppingBusy = false;
    }
  }

  // --- Half-Modal Sheet Openers ---
  private openCreateSheet(): void {
    this.showCreateSheet = true;
  }

  private openDeviceSettingsSheet(inst: DeviceInstance): void {
    this.editingInstance = inst;
    if (this.bp === 'sm') {
      this.mobileSettingsSubTab = 'device';
      this.switchNavAnimated('settings');
    } else {
      this.showDeviceSettingsSheet = true;
    }
  }

  private openBackupSheet(inst: DeviceInstance): void {
    this.editingInstance = inst;
    this.showBackupSheet = true;
  }

  private openGlobalSettingsSheet(): void {
    if (this.bp === 'sm') {
      this.mobileSettingsSubTab = 'global';
      this.switchNavAnimated('settings');
    } else {
      this.showGlobalSettingsSheet = true;
    }
  }

  private openRenameDialog(inst: DeviceInstance): void {
    this.renameDialogCtrl = new CustomDialogController({
      builder: RenameDialog({
        initialName: inst.name,
        onConfirm: (newName: string) => {
          instanceManager.renameInstance(this.getSandboxFilesDir(), inst.id, newName);
          this.reloadInstances(true);
          this.showToast(`已重命名为「${newName}」`);
        }
      }),
      alignment: DialogAlignment.Center,
      autoCancel: true,
      customStyle: true
    });
    this.renameDialogCtrl.open();
  }

  private async cloneDeviceInstance(inst: DeviceInstance): Promise<void> {
    if (this.cloningBusy) return;
    this.cloningBusy = true;
    this.showToast(`正在复制「${inst.name}」的数据分区...`);
    const filesDir: string = this.getSandboxFilesDir();
    const copy: DeviceInstance = instanceManager.addClonedInstance(filesDir, inst);
    try {
      const ok: boolean = await native.cloneInstanceAsync(filesDir, inst.dataSubdir, copy.dataSubdir);
      this.reloadInstances(true);
      this.showToast(ok ? `已复制生成「${copy.name}」` : `已创建「${copy.name}」（空数据）`);
    } catch (e) {
      this.reloadInstances(true);
      this.showToast(`复制完成但有警告：${String(e)}`);
    } finally {
      this.cloningBusy = false;
    }
  }

  private async cleanDeviceDisk(inst: DeviceInstance): Promise<void> {
    if (this.isInstanceRunning(inst)) {
      this.showToast('请先停止该设备后再执行磁盘清理');
      return;
    }
    this.showToast(`正在清理「${inst.name}」缓存...`);
    try {
      const freed: number = await native.cleanInstanceCacheAsync(this.getSandboxFilesDir(), inst.dataSubdir);
      if (freed < 0) {
        this.showToast('请先停止该设备后再执行磁盘清理');
        return;
      }
      this.showToast(`「${inst.name}」清理完成，释放 ${freed.toFixed(1)} MB`);
    } catch (e) {
      this.showToast(`清理失败：${String(e)}`);
    }
  }

  private confirmDeleteDevice(inst: DeviceInstance): void {
    if (this.instances.length <= 1) {
      this.showToast('至少需要保留一台设备');
      return;
    }
    if (this.isInstanceRunning(inst)) {
      this.showToast('请先停止该设备再删除');
      return;
    }
    this.getUIContext().showAlertDialog({
      title: '删除设备确认',
      message: `确定要删除「${inst.name}」及其独立数据目录吗？此操作不可恢复。`,
      primaryButton: { value: '取消', action: () => {} },
      secondaryButton: {
        value: '确认删除',
        action: () => {
          const filesDir: string = this.getSandboxFilesDir();
          native.deleteInstanceData(filesDir, inst.dataSubdir);
          instanceManager.deleteInstance(filesDir, inst.id);
          this.reloadInstances(true);
          this.showToast(`已删除「${inst.name}」`);
        }
      }
    });
  }

  private async handleArrangeWindows(): Promise<void> {
    const count: number = await arrangeOpenWindows(this.globalSettings.windowArrangeMode);
    if (count > 0) {
      this.showToast(`已排列 ${count} 个活跃窗口`);
    } else {
      this.showToast('当前没有已打开的模拟器或应用窗口');
    }
  }

  private updateSort(nextSort: string): void {
    if (this.sortBy === nextSort) return;
    this.sortBy = nextSort;
    this.globalSettings.sortBy = nextSort;
    instanceManager.saveGlobalSettings(this.getSandboxFilesDir(), this.globalSettings);
    this.reloadInstances(true);
  }

  private updateViewMode(nextMode: string): void {
    if (this.viewMode === nextMode) return;
    this.runAnimated(Motion.SPRING_SMOOTH, Motion.DUR_SHORT, () => {
      this.viewMode = nextMode;
    });
    this.globalSettings.viewMode = nextMode;
    instanceManager.saveGlobalSettings(this.getSandboxFilesDir(), this.globalSettings);
  }

  private setBatchModeAnimated(enabled: boolean): void {
    this.runAnimated(Motion.SPRING_SNAPPY, Motion.DUR_SHORT, () => {
      this.batchMode = enabled;
      if (!enabled) {
        this.selectedIds = [];
      }
    });
  }

  private switchNavAnimated(nextNav: string): void {
    if (this.activeNav === nextNav) return;
    this.runAnimated(Motion.SPRING_SNAPPY, Motion.DUR_MEDIUM, () => {
      this.activeNav = nextNav;
    });
    if (nextNav === 'apps' && this.wmAgentReady &&
        (this.appList.length === 0 || (Date.now() - this.lastAppsRefreshMs) > 3000)) {
      this.refreshApps(false);
    }
  }

  // --- Batch Actions ---
  private async batchCleanSelected(): Promise<void> {
    if (this.selectedIds.length === 0) {
      this.showToast('请先勾选设备');
      return;
    }
    let totalFreed: number = 0;
    let cleanedCount: number = 0;
    let skippedRunning: number = 0;
    const filesDir: string = this.getSandboxFilesDir();
    this.showToast('正在批量清理缓存...');
    for (let i: number = 0; i < this.selectedIds.length; i++) {
      const inst: DeviceInstance | undefined = this.getInstanceById(this.selectedIds[i]);
      if (!inst) continue;
      if (this.isInstanceRunning(inst)) {
        skippedRunning++;
        continue;
      }
      const freed: number = await native.cleanInstanceCacheAsync(filesDir, inst.dataSubdir);
      if (freed >= 0) {
        totalFreed += freed;
        cleanedCount++;
      }
    }
    if (cleanedCount === 0 && skippedRunning > 0) {
      this.showToast('所选设备正在运行，请先停止后再执行磁盘清理');
    } else if (skippedRunning > 0) {
      this.showToast(`已清理 ${cleanedCount} 台设备（释放 ${totalFreed.toFixed(1)} MB），已跳过 ${skippedRunning} 台运行中设备`);
    } else {
      this.showToast(`已批量清理 ${cleanedCount} 台设备，共释放 ${totalFreed.toFixed(1)} MB`);
    }
  }

  private batchDeleteSelected(): void {
    if (this.selectedIds.length === 0) {
      this.showToast('请先勾选设备');
      return;
    }
    const deletable: DeviceInstance[] = [];
    for (let i: number = 0; i < this.selectedIds.length; i++) {
      const inst: DeviceInstance | undefined = this.getInstanceById(this.selectedIds[i]);
      if (inst && !this.isInstanceRunning(inst) && inst.id !== 'inst_0') {
        deletable.push(inst);
      }
    }
    if (deletable.length === 0) {
      this.showToast('没有可删除的设备（默认设备与运行中设备受保护）');
      return;
    }
    this.getUIContext().showAlertDialog({
      title: '批量删除设备',
      message: `将永久删除 ${deletable.length} 台非运行设备及其隔离数据，是否继续？`,
      primaryButton: { value: '取消', action: () => {} },
      secondaryButton: {
        value: '确认删除',
        action: () => {
          const filesDir: string = this.getSandboxFilesDir();
          for (let i: number = 0; i < deletable.length; i++) {
            native.deleteInstanceData(filesDir, deletable[i].dataSubdir);
            instanceManager.deleteInstance(filesDir, deletable[i].id);
          }
          this.setBatchModeAnimated(false);
          this.reloadInstances(true);
          this.showToast(`已删除 ${deletable.length} 台设备`);
        }
      }
    });
  }

  // --- Integrated Apps Helpers ---
  private getFilteredApps(): AndroidAppItem[] {
    const q: string = this.searchQuery.trim().toLowerCase();
    const out: AndroidAppItem[] = [];
    for (let i: number = 0; i < this.appList.length; i++) {
      const a: AndroidAppItem = this.appList[i];
      if (this.appFilter === 'user' && a.isSystem) continue;
      if (this.appFilter === 'system' && !a.isSystem) continue;
      if (q.length > 0) {
        const hay: string = `${a.label} ${a.packageName}`.toLowerCase();
        if (hay.indexOf(q) < 0) continue;
      }
      out.push(a);
    }
    return out;
  }

  private isAppPinned(pkg: string): boolean {
    return this.pinnedIds.indexOf(computeShortcutId(pkg)) >= 0;
  }

  private getEffectiveModeLabel(app: AndroidAppItem): string {
    const pref: AppWindowPref = appWindowPrefs.getPref(
      this.getSandboxFilesDir(), app.packageName, app, this.refreshRate
    );
    if (pref.mode === 'adaptive') return '支持·自由';
    if (pref.mode === 'fixed_landscape') return '兼容·横';
    return '兼容·竖';
  }

  private getAppPref(app: AndroidAppItem): AppWindowPref {
    return appWindowPrefs.getPref(this.getSandboxFilesDir(), app.packageName, app, this.refreshRate);
  }

  private setAppWindowMode(app: AndroidAppItem, nextMode: string): void {
    const dir: string = this.getSandboxFilesDir();
    const cur: AppWindowPref = this.getAppPref(app);
    const nextPreset: string = nextMode === 'fixed_landscape' ? '1280x720' : '720x1280';
    const nextW: number = nextMode === 'fixed_landscape' ? 1480 : 860;
    const nextH: number = nextMode === 'fixed_landscape' ? 940 : 1380;
    appWindowPrefs.savePref(dir, app.packageName, {
      mode: nextMode,
      presetKey: nextPreset,
      refreshRate: cur.refreshRate,
      winW: nextW,
      winH: nextH,
    });
    this.prefEpoch += 1;
    this.showToast(`「${app.label}」窗口模式已切换`);
  }

  private setAppRefreshRate(app: AndroidAppItem, hz: number): void {
    const dir: string = this.getSandboxFilesDir();
    const cur: AppWindowPref = this.getAppPref(app);
    appWindowPrefs.savePref(dir, app.packageName, {
      mode: cur.mode,
      presetKey: cur.presetKey,
      refreshRate: hz,
      winW: cur.winW,
      winH: cur.winH,
    });
    this.prefEpoch += 1;
    this.showToast(`「${app.label}」刷新率已设为 ${hz}Hz`);
  }

  @Builder
  private appCardSettingsMenuBuilder(app: AndroidAppItem) {
    Menu() {
      MenuItem({ content: this.getAppPref(app).mode === 'adaptive' ? '✓ 自由适配尺寸' : '自由适配尺寸' })
        .onClick(() => { this.setAppWindowMode(app, 'adaptive'); })
      MenuItem({ content: this.getAppPref(app).mode === 'fixed_portrait' ? '✓ 兼容竖屏 (9:16)' : '兼容竖屏 (9:16)' })
        .onClick(() => { this.setAppWindowMode(app, 'fixed_portrait'); })
      MenuItem({ content: this.getAppPref(app).mode === 'fixed_landscape' ? '✓ 兼容横屏 (16:9)' : '兼容横屏 (16:9)' })
        .onClick(() => { this.setAppWindowMode(app, 'fixed_landscape'); })
      MenuItem({ content: this.getAppPref(app).refreshRate === 120 ? '✓ 120Hz 高刷（低延迟）' : '120Hz 高刷（低延迟）' })
        .onClick(() => { this.setAppRefreshRate(app, 120); })
      MenuItem({ content: this.getAppPref(app).refreshRate === 90 ? '✓ 90Hz 均衡' : '90Hz 均衡' })
        .onClick(() => { this.setAppRefreshRate(app, 90); })
      MenuItem({ content: this.getAppPref(app).refreshRate === 60 ? '✓ 60Hz 省电' : '60Hz 省电' })
        .onClick(() => { this.setAppRefreshRate(app, 60); })
    }
  }

  private cycleAppWindowPref(app: AndroidAppItem): void {
    const dir: string = this.getSandboxFilesDir();
    const cur: AppWindowPref = appWindowPrefs.getPref(dir, app.packageName, app, this.refreshRate);
    let nextMode: string = 'adaptive';
    let nextPreset: string = cur.presetKey;
    let nextW: number = cur.winW;
    let nextH: number = cur.winH;
    if (cur.mode === 'adaptive') {
      nextMode = 'fixed_portrait';
      nextPreset = '720x1280';
      nextW = 860;
      nextH = 1380;
    } else if (cur.mode === 'fixed_portrait') {
      nextMode = 'fixed_landscape';
      nextPreset = '1280x720';
      nextW = 1480;
      nextH = 940;
    } else {
      nextMode = 'adaptive';
    }
    appWindowPrefs.savePref(dir, app.packageName, {
      mode: nextMode,
      presetKey: nextPreset,
      refreshRate: cur.refreshRate,
      winW: nextW,
      winH: nextH,
    });
    this.prefEpoch += 1;
    const lbl: string = nextMode === 'adaptive' ? '自由窗口' : (nextMode === 'fixed_landscape' ? '固定横屏' : '固定竖屏');
    this.showToast(`${app.label}：已设为${lbl}`);
  }

  private async toggleDesktopShortcut(app: AndroidAppItem): Promise<void> {
    const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
    if (this.isAppPinned(app.packageName)) {
      const r: ShortcutOpResult = await removeAndroidAppShortcut(ctx, app.packageName);
      this.showToast(r.message);
      this.refreshPinnedShortcuts();
      return;
    }
    const iconPath: string = this.iconsDir.length > 0 && app.iconFile.length > 0
      ? `${this.iconsDir}/${app.iconFile}` : '';
    const r: ShortcutOpResult = await pinAndroidAppToDesktop(ctx, app, iconPath);
    this.showToast(r.message);
    this.refreshPinnedShortcuts();
  }

  private getAppsColumnsTemplate(): string {
    if (this.bp === 'sm') return '1fr 1fr';
    if (this.bp === 'md') return '1fr 1fr 1fr 1fr';
    if (this.winWidthVp >= 1220) return '1fr 1fr 1fr 1fr 1fr 1fr';
    return '1fr 1fr 1fr 1fr 1fr';
  }

  private computeSheetWidth(preferred: number): Dimension {
    if (this.bp === 'sm') return '100%';
    return Math.max(360, Math.min(preferred, Math.floor(this.winWidthVp - 40)));
  }

  private computeSheetHeight(preferred: number): Dimension | SheetSize {
    if (this.bp === 'sm') return SheetSize.LARGE;
    const availH: number = this.winHeightVp > 320 ? this.winHeightVp : 800;
    return Math.max(440, Math.min(preferred, Math.floor(availH * 0.86)));
  }

  private computeSheetType(): SheetType {
    return this.bp === 'sm' ? SheetType.BOTTOM : SheetType.CENTER;
  }

  private updateBreakpoint(wVp: number): void {
    if (wVp <= 0) return;
    this.winWidthVp = wVp;
    const nextBp: string = wVp < 600 ? 'sm' : (wVp < 840 ? 'md' : 'lg');
    if (nextBp !== this.bp) {
      this.runAnimated(Motion.SPRING_SMOOTH, Motion.DUR_SHORT, () => {
        this.bp = nextBp;
        if (nextBp !== 'sm' && this.activeNav === 'settings') {
          this.activeNav = 'devices';
        }
      });
    }
  }

  private saveEditedInstance(updated: DeviceInstance, closeSheet: boolean): void {
    const prevDiskGb: number = this.editingInstance ? this.editingInstance.diskLimitGb : updated.diskLimitGb;
    const prevGmsMode: string = this.editingInstance ? this.editingInstance.gmsMode : 'none';
    const prevTransMode: string = this.editingInstance ? this.editingInstance.arm32TranslatorMode : 'auto';
    if (closeSheet) {
      this.showDeviceSettingsSheet = false;
    }
    this.editingInstance = updated;
    instanceManager.updateInstance(this.getSandboxFilesDir(), updated);
    this.reloadInstances(true);
    const runningNow: boolean = this.isInstanceRunning(updated);
    if (runningNow) {
      try {
        native.setRefreshRate(updated.refreshRate);
        native.setResourceConfig(updated.profile, '', updated.memLimitMb, updated.diskLimitGb, updated.cpuCores);
        native.setArm32TranslatorMode(updated.arm32TranslatorMode || 'auto');
      } catch (_e) {
      }
    }
    if (runningNow && updated.diskLimitGb !== prevDiskGb) {
      this.showToast(`已保存存储容量（${updated.diskLimitGb} GB），重启设备后无损生效`);
    } else if (runningNow && updated.arm32TranslatorMode !== prevTransMode) {
      this.showToast('已保存 32 位兼容策略，重启设备后生效');
    } else if (prevGmsMode !== 'full' && updated.gmsMode === 'full') {
      this.showToast('已启用完整 Google 服务：启动设备后可在「设置 → 其他」完成认证');
    } else if (prevGmsMode !== 'microg' && updated.gmsMode === 'microg') {
      this.showToast('已切换为轻量兼容服务（重启设备生效）');
    } else {
      this.showToast(`已保存「${updated.name}」设置`);
    }
  }

  // --- Half-Modal Sheet Builders ---
  @Builder
  private createSheetBuilder() {
    CreateInstanceSheet({
      filesDir: this.getSandboxFilesDir(),
      androidDir: this.androidDir,
      compactLayout: this.bp === 'sm',
      onConfirm: (opts: CreateInstanceOptions) => {
        this.showCreateSheet = false;
        const created: DeviceInstance[] = instanceManager.createInstances(this.getSandboxFilesDir(), opts);
        this.reloadInstances(true);
        if (opts.baseImageId === 'aosp14_play') {
          this.showToast(`已创建 ${created.length} 台设备（Play 镜像适配中，当前使用标准版启动）`);
        } else {
          this.showToast(`已成功创建 ${created.length} 台新设备`);
        }
      },
      onCancel: () => {
        this.showCreateSheet = false;
      },
      onToast: (msg: string) => {
        this.showToast(msg);
      }
    })
  }

  @Builder
  private deviceSettingsSheetBuilder() {
    DeviceSettingsSheet({
      instance: this.editingInstance,
      filesDir: this.getSandboxFilesDir(),
      backupDir: this.globalSettings.backupDir,
      isInstanceRunning: this.editingInstance ? this.isInstanceRunning(this.editingInstance) : false,
      compactLayout: this.winWidthVp < 680,
      embeddedTab: false,
      onSave: (updated: DeviceInstance) => {
        this.saveEditedInstance(updated, true);
      },
      onCancel: () => {
        this.showDeviceSettingsSheet = false;
      },
      onToast: (msg: string) => {
        this.showToast(msg);
      },
      onOpenGmsRegister: () => {
        this.showDeviceSettingsSheet = false;
        setTimeout(() => {
          this.showGmsRegisterSheet = true;
        }, 220);
      },
      onResetGmsCache: () => {
        this.refreshGmsPlayCacheAndRestart(this.editingInstance, false);
      }
    })
  }

  private async refreshGmsPlayCacheAndRestart(inst: DeviceInstance | undefined, restartAfter: boolean): Promise<void> {
    if (!this.running) {
      this.showToast('容器未运行，请先启动设备');
      return;
    }
    this.showToast('正在清理 Google Play 商店与服务缓存（保留 GSF ID）...');
    try {
      const res: string = await native.resetGmsPlayCacheAsync();
      if (res !== 'OK') {
        this.showToast(`刷新失败：${res}`);
        return;
      }
      this.showGmsRegisterSheet = false;
      if (restartAfter && inst) {
        this.showToast('已刷新 Play 服务缓存，正在重启 Android 设备以生效...');
        this.running = false;
        this.wmAgentReady = false;
        await native.stopContainerAsync();
        this.startDeviceInstance(inst, 'full');
      } else {
        this.showToast('已清理 Play 服务旧认证缓存，请重启设备后重新打开 Play 商店');
      }
    } catch (err) {
      this.showToast(`刷新异常：${String(err)}`);
    }
  }

  @Builder
  private firmwareSheetBuilder() {
    FirmwareManagerSheet({
      filesDir: this.getSandboxFilesDir(),
      androidDir: this.androidDir,
      highlightItemId: this.fwHighlightId,
      promptDeviceName: this.fwPromptDeviceName,
      onClose: () => {
        this.showFirmwareSheet = false;
      },
      onToast: (msg: string) => {
        this.showToast(msg);
      },
      onFirmwareChanged: () => {
        this.fwEpoch += 1;
      }
    })
  }

  @Builder
  private sharedPoolSheetBuilder() {
    SharedAppPoolDialog({
      filesDir: this.getSandboxFilesDir(),
      tempDir: this.getSandboxTempDir(),
      instances: this.instances,
      onClose: () => {
        this.showSharedPoolSheet = false;
      },
      onToast: (msg: string) => {
        this.showToast(msg);
      },
    })
  }

  @Builder
  private gmsRegisterSheetBuilder() {
    GmsRegisterSheet({
      instance: this.editingInstance,
      filesDir: this.getSandboxFilesDir(),
      isInstanceRunning: this.editingInstance ? this.isInstanceRunning(this.editingInstance) : false,
      compactLayout: this.winWidthVp < 760,
      onClose: () => {
        this.showGmsRegisterSheet = false;
      },
      onRefreshAndRestart: async (): Promise<void> => {
        await this.refreshGmsPlayCacheAndRestart(this.editingInstance, true);
      },
      onToast: (msg: string) => {
        this.showToast(msg);
      }
    })
  }

  @Builder
  private backupSheetBuilder() {
    BackupRestoreSheet({
      instance: this.editingInstance,
      filesDir: this.getSandboxFilesDir(),
      backupDir: this.globalSettings.backupDir,
      isInstanceRunning: this.editingInstance ? this.isInstanceRunning(this.editingInstance) : false,
      onFinished: (msg: string) => {
        this.showToast(msg);
      },
      onClose: () => {
        this.showBackupSheet = false;
      }
    })
  }

  @Builder
  private globalSettingsSheetBuilder() {
    GlobalSettingsSheet({
      initialSettings: this.globalSettings,
      filesDir: this.getSandboxFilesDir(),
      instances: this.instances,
      runningInstanceIds: this.getRunningInstanceIds(),
      compactLayout: this.bp === 'sm',
      embeddedTab: false,
      onSave: (next: GlobalSettings) => {
        this.showGlobalSettingsSheet = false;
        this.globalSettings = next;
        notificationBridge.setEnabled(next.bridgeNotifications !== false);
        instanceManager.saveGlobalSettings(this.getSandboxFilesDir(), next);
        this.reloadInstances(true);
        this.showToast('全局设置已保存');
      },
      onCancel: () => {
        this.showGlobalSettingsSheet = false;
      },
      onToast: (msg: string) => {
        this.showToast(msg);
      }
    })
  }

  private getMobileSettingsTargetInstance(): DeviceInstance | undefined {
    if (this.editingInstance) {
      const fresh: DeviceInstance | undefined = this.getInstanceById(this.editingInstance.id);
      if (fresh) return fresh;
    }
    return this.getInstanceById(this.activeInstanceId) ?? this.getInstanceById('inst_0') ?? this.instances[0];
  }

  @Builder
  private mobileSettingsWorkspace() {
    Column({ space: 0 }) {
      // Compact segmented switcher between Global Emulator Settings and Active Device Settings
      Row({ space: Spacing.SM }) {
        Row({ space: Spacing.XS }) {
          Button('通用设置', { type: ButtonType.Normal })
            .layoutWeight(1)
            .height(32)
            .borderRadius(16)
            .fontSize(FontSize.CAPTION)
            .fontWeight(this.mobileSettingsSubTab === 'global' ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.mobileSettingsSubTab === 'global' ? $r('sys.color.font_on_primary') : $r('sys.color.font_secondary'))
            .backgroundColor(this.mobileSettingsSubTab === 'global' ? $r('sys.color.brand') : Color.Transparent)
            .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
            .onClick(() => {
              this.runAnimated(Motion.SPRING_SNAPPY, Motion.DUR_SHORT, () => {
                this.mobileSettingsSubTab = 'global';
              });
            })

          Button('设备设置', { type: ButtonType.Normal })
            .layoutWeight(1)
            .height(32)
            .borderRadius(16)
            .fontSize(FontSize.CAPTION)
            .fontWeight(this.mobileSettingsSubTab === 'device' ? FontWeight.Medium : FontWeight.Normal)
            .fontColor(this.mobileSettingsSubTab === 'device' ? $r('sys.color.font_on_primary') : $r('sys.color.font_secondary'))
            .backgroundColor(this.mobileSettingsSubTab === 'device' ? $r('sys.color.brand') : Color.Transparent)
            .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
            .onClick(() => {
              if (!this.editingInstance) {
                this.editingInstance = this.getMobileSettingsTargetInstance();
              }
              this.runAnimated(Motion.SPRING_SNAPPY, Motion.DUR_SHORT, () => {
                this.mobileSettingsSubTab = 'device';
              });
            })
        }
        .width('100%')
        .padding(3)
        .borderRadius(Radius.CAPSULE)
        .backgroundColor($r('sys.color.comp_background_primary'))
        .border({ width: 0.6, color: $r('sys.color.comp_divider') })
      }
      .width('100%')
      .padding({ left: Spacing.LG, right: Spacing.LG, top: Spacing.MD, bottom: Spacing.XS })

      if (this.mobileSettingsSubTab === 'device' && this.getMobileSettingsTargetInstance()) {
        Column() {
          DeviceSettingsSheet({
            instance: this.getMobileSettingsTargetInstance(),
            filesDir: this.getSandboxFilesDir(),
            backupDir: this.globalSettings.backupDir,
            isInstanceRunning: this.getMobileSettingsTargetInstance()
              ? this.isInstanceRunning(this.getMobileSettingsTargetInstance() as DeviceInstance)
              : false,
            compactLayout: true,
            embeddedTab: true,
            onSave: (updated: DeviceInstance) => {
              this.saveEditedInstance(updated, false);
            },
            onCancel: () => {
              this.switchNavAnimated('devices');
            },
            onToast: (msg: string) => {
              this.showToast(msg);
            },
            onOpenGmsRegister: () => {
              this.editingInstance = this.getMobileSettingsTargetInstance();
              this.showGmsRegisterSheet = true;
            },
            onResetGmsCache: () => {
              this.refreshGmsPlayCacheAndRestart(this.getMobileSettingsTargetInstance(), false);
            }
          })
        }
        .width('100%')
        .layoutWeight(1)
        .transition(Motion.tabContentTransition())
      } else {
        Column() {
          GlobalSettingsSheet({
            initialSettings: this.globalSettings,
            filesDir: this.getSandboxFilesDir(),
            instances: this.instances,
            runningInstanceIds: this.getRunningInstanceIds(),
            compactLayout: true,
            embeddedTab: true,
            onSave: (next: GlobalSettings) => {
              this.globalSettings = next;
              instanceManager.saveGlobalSettings(this.getSandboxFilesDir(), next);
              this.reloadInstances(true);
              this.showToast('全局设置已保存');
            },
            onCancel: () => {
              this.switchNavAnimated('devices');
            },
            onToast: (msg: string) => {
              this.showToast(msg);
            }
          })
        }
        .width('100%')
        .layoutWeight(1)
        .transition(Motion.tabContentTransition())
      }
    }
    .width('100%')
    .height('100%')
  }

  // --- Menus ---
  @Builder
  private sortMenuBuilder() {
    Menu() {
      MenuItem({ content: '按编号排序' })
        .selected(this.sortBy === 'index')
        .onClick(() => { this.updateSort('index'); })
      MenuItem({ content: '按创建时间排序' })
        .selected(this.sortBy === 'time')
        .onClick(() => { this.updateSort('time'); })
      MenuItem({ content: '按名称排序' })
        .selected(this.sortBy === 'name')
        .onClick(() => { this.updateSort('name'); })
    }
  }

  @Builder
  private batchMoreMenuBuilder() {
    Menu() {
      MenuItem({ content: '批量清理缓存' })
        .onClick(() => { this.batchCleanSelected(); })
      MenuItem({ content: '批量删除所选设备' })
        .onClick(() => { this.batchDeleteSelected(); })
    }
  }

  @Builder
  private deviceMoreMenuBuilder(inst: DeviceInstance) {
    Menu() {
      MenuItem({ content: '设备设置' })
        .onClick(() => { this.openDeviceSettingsSheet(inst); })
      if (inst.runMode === 'multiwindow') {
        MenuItem({ content: '打开应用列表' })
          .onClick(() => {
            if (!this.isInstanceRunning(inst)) {
              this.startDeviceInstance(inst, 'full');
            } else {
              this.switchNavAnimated('apps');
            }
          })
        MenuItem({ content: '打开设备桌面（独立窗口）' })
          .onClick(() => {
            if (!this.isInstanceRunning(inst)) {
              this.startDeviceInstance(inst, 'full');
            }
            this.openEmulatorWindow(inst);
          })
      } else {
        if (supportsConcurrentRunning()) {
          MenuItem({ content: '加入多开墙（嵌入管理器）' })
            .onClick(() => { this.startIntoMultiOpenWall(inst); })
        }
        MenuItem({ content: '在独立窗口打开' })
          .onClick(() => {
            if (!this.isInstanceRunning(inst)) {
              if (!this.isInstanceFirmwareReady(inst)) {
                this.openFirmwareSheet(inst.baseImageId, inst.name);
                return;
              }
              if (!this.checkBudgetBeforeStart(inst)) return;
              daemonClient.startForInstance(inst, this.getSandboxTempDir(), this.svboxPath, this.androidDir, 'full')
                .then(() => { this.refreshRunningInstances(); })
                .catch(() => {});
            }
            this.openEmulatorWindow(inst);
          })
      }
      MenuItem({ content: '磁盘清理' })
        .enabled(!this.isInstanceRunning(inst))
        .onClick(() => { this.cleanDeviceDisk(inst); })
      MenuItem({ content: '重命名' })
        .onClick(() => { this.openRenameDialog(inst); })
      if (supportsMultiInstance()) {
        MenuItem({ content: '复制设备' })
          .onClick(() => { this.cloneDeviceInstance(inst); })
      }
      MenuItem({ content: '备份与还原' })
        .onClick(() => { this.openBackupSheet(inst); })
      if (supportsMultiInstance()) {
        MenuItem({ content: '删除设备' })
          .enabled(inst.id !== 'inst_0' && !this.isInstanceRunning(inst))
          .onClick(() => { this.confirmDeleteDevice(inst); })
      }
    }
  }

  private getNavBadgeCount(key: string): number {
    if (key === 'apps') return this.appList.length;
    if (key === 'wall') return this.wallInstanceIds.length;
    return 0;
  }

  // --- Left Navigation Rail Item ---
  @Builder
  private navRailItem(key: string, label: string, iconRes: Resource, _badgeCount: number) {
    Column({ space: Spacing.XS }) {
      Stack({ alignContent: Alignment.TopEnd }) {
        Stack({ alignContent: Alignment.Center }) {
          SymbolGlyph(iconRes)
            .fontSize(IconSize.MD)
            .fontColor([
              this.activeNav === key
                ? $r('sys.color.icon_emphasize')
                : $r('sys.color.icon_secondary')
            ])
        }
        .width(44)
        .height(32)

        if (this.getNavBadgeCount(key) > 0) {
          Text(`${this.getNavBadgeCount(key)}`)
            .fontSize(FontSize.BADGE)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('sys.color.font_on_primary'))
            .padding({ left: Spacing.XS + 1, right: Spacing.XS + 1, top: 1, bottom: 1 })
            .borderRadius(Radius.SM)
            .backgroundColor($r('sys.color.brand'))
            .offset({ x: 4, y: -2 })
        }
      }

      Text(label)
        .fontSize(FontSize.MICRO)
        .fontWeight(this.activeNav === key ? FontWeight.Medium : FontWeight.Normal)
        .fontColor(
          this.activeNav === key
            ? $r('sys.color.font_emphasize')
            : $r('sys.color.font_secondary')
        )
    }
    .width('100%')
    .height(NAV_RAIL_ITEM_H)
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
    .borderRadius(Radius.MD)
    .hoverEffect(HoverEffect.Highlight)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
    .onClick(() => {
      this.switchNavAnimated(key);
    })
  }

  @Builder
  private specChip(label: string) {
    Text(label)
      .fontSize(FontSize.MICRO)
      .fontColor($r('sys.color.font_secondary'))
      .padding({ left: Spacing.SM, right: Spacing.SM, top: Spacing.XS, bottom: Spacing.XS })
      .borderRadius(Radius.BADGE)
      .backgroundColor($r('sys.color.background_secondary'))
  }

  @Builder
  private deviceMobileCard(inst: DeviceInstance) {
    Column({ space: Spacing.SM + 2 }) {
      // Top row: icon + full readable device name/status + more menu (never squeezed by action buttons)
      Row({ space: Spacing.MD }) {
        if (this.batchMode) {
          Checkbox()
            .select(this.isSelected(inst.id))
            .selectedColor($r('sys.color.brand'))
            .width(20)
            .height(20)
            .transition(Motion.checkboxSlideTransition())
            .onChange(() => {
              this.toggleSelection(inst.id);
            })
        }

        // Compact Mobile Thumbnail (44 x 44 vp)
        Stack({ alignContent: Alignment.Center }) {
          Column()
            .width(44)
            .height(44)
            .borderRadius(Radius.MD)
            .linearGradient({
              angle: 135,
              colors: this.isInstanceRunning(inst)
                ? [['#0A59F7', 0.0], ['#38BDF8', 1.0]]
                : [['#2B3242', 0.0], ['#1B202C', 1.0]]
            })
          SymbolGlyph(inst.deviceType === 'tablet' ? $r('sys.symbol.pad_fill') : $r('sys.symbol.phone_1'))
            .fontSize(IconSize.SM + 2)
            .fontColor([this.isInstanceRunning(inst) ? '#FFFFFF' : '#CBD5E1'])
        }
        .flexShrink(0)
        .onClick(() => {
          if (this.isInstanceRunning(inst)) {
            this.openDeviceViewport(inst);
          }
        })

        Column({ space: Spacing.XS }) {
          Row({ space: Spacing.XS + 2 }) {
            Text(`#${inst.index}`)
              .fontSize(FontSize.MICRO)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_secondary'))
              .flexShrink(0)
            Text(inst.name)
              .fontSize(FontSize.BODY_LG)
              .fontWeight(FontWeight.Bold)
              .fontColor($r('sys.color.font_primary'))
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
              .layoutWeight(1)
          }
          .width('100%')

          Row({ space: Spacing.SM }) {
            Row({ space: Spacing.XS }) {
              Circle({ width: 6, height: 6 })
                .fill(
                  this.isInstanceRunning(inst)
                    ? (this.paused ? $r('sys.color.alert') : $r('sys.color.confirm'))
                    : $r('sys.color.font_fourth')
                )
              Text(
                this.isInstanceRunning(inst)
                  ? (this.paused ? '已暂停' : (this.wmAgentReady ? '运行中' : '启动中'))
                  : '未开机'
              )
                .fontSize(FontSize.MICRO)
                .fontColor(
                  this.isInstanceRunning(inst)
                    ? (this.paused ? $r('sys.color.alert') : $r('sys.color.confirm'))
                    : $r('sys.color.font_tertiary')
                )
            }

            Text(formatRunModeLabel(inst.runMode))
              .fontSize(FontSize.BADGE)
              .fontWeight(FontWeight.Medium)
              .fontColor(inst.runMode === 'multiwindow' ? $r('sys.color.font_emphasize') : $r('sys.color.font_secondary'))
              .padding({ left: Spacing.SM - 2, right: Spacing.SM - 2, top: 2, bottom: 2 })
              .borderRadius(Radius.BADGE)
              .backgroundColor(inst.runMode === 'multiwindow' ? $r('sys.color.comp_emphasize_tertiary') : $r('sys.color.background_secondary'))

            if (!this.isInstanceRunning(inst) && !this.isInstanceFirmwareReady(inst)) {
              Text('未下固件')
                .fontSize(FontSize.BADGE)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.alert'))
                .padding({ left: Spacing.SM - 2, right: Spacing.SM - 2, top: 2, bottom: 2 })
                .borderRadius(Radius.BADGE)
                .backgroundColor('#1FED6F21')
            }
          }
        }
        .layoutWeight(1)
        .alignItems(HorizontalAlign.Start)

        Button({ type: ButtonType.Circle }) {
          SymbolGlyph($r('sys.symbol.dot_grid_1x2'))
            .fontSize(IconSize.SM)
            .fontColor([$r('sys.color.icon_secondary')])
        }
        .width(ControlSize.BTN_SM)
        .height(ControlSize.BTN_SM)
        .flexShrink(0)
        .backgroundColor($r('sys.color.comp_background_tertiary'))
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
        .bindMenu(this.deviceMoreMenuBuilder(inst))
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)

      if (this.viewMode === 'card') {
        Flex({
          wrap: FlexWrap.Wrap,
          space: { main: { value: Spacing.SM - 2, unit: LengthUnit.VP }, cross: { value: Spacing.XS + 2, unit: LengthUnit.VP } }
        }) {
          this.specChip(inst.androidVersion)
          this.specChip(`${inst.cpuCores} 核`)
          this.specChip(`${Math.round(inst.memLimitMb / 1024)} GB`)
          this.specChip(formatGpuModeLabel(inst.gpuMode))
          this.specChip(`${inst.refreshRate}Hz`)
          this.specChip(`${inst.width}×${inst.height}`)
        }
        .width('100%')
      }

      // Bottom action row: spacious, un-squeezed mobile action pills
      Row({ space: Spacing.SM }) {
        if (this.isInstanceRunning(inst)) {
          Button({ type: ButtonType.Capsule }) {
            Row({ space: Spacing.XS + 2 }) {
              SymbolGlyph(inst.runMode === 'emulator' ? $r('sys.symbol.display') : $r('sys.symbol.square_grid_2x2'))
                .fontSize(IconSize.SM)
                .fontColor([$r('sys.color.icon_on_primary')])
              Text(inst.runMode === 'emulator' ? '进入画面' : '应用中心')
                .fontSize(FontSize.CAPTION)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_on_primary'))
                .maxLines(1)
            }
          }
          .layoutWeight(1)
          .height(ControlSize.BTN_SM)
          .backgroundColor($r('sys.color.brand'))
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => {
            if (inst.runMode === 'emulator') {
              this.openDeviceViewport(inst);
            } else {
              this.switchNavAnimated('apps');
            }
          })

          Button({ type: ButtonType.Capsule }) {
            Row({ space: Spacing.XS }) {
              SymbolGlyph($r('sys.symbol.gearshape'))
                .fontSize(IconSize.SM)
                .fontColor([$r('sys.color.icon_primary')])
              Text('设置')
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.font_primary'))
                .maxLines(1)
            }
          }
          .height(ControlSize.BTN_SM)
          .padding({ left: Spacing.MD, right: Spacing.MD })
          .backgroundColor($r('sys.color.comp_background_tertiary'))
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => {
            this.openDeviceSettingsSheet(inst);
          })

          Button({ type: ButtonType.Circle }) {
            SymbolGlyph($r('sys.symbol.power'))
              .fontSize(IconSize.SM)
              .fontColor([$r('sys.color.warning')])
          }
          .width(ControlSize.BTN_SM)
          .height(ControlSize.BTN_SM)
          .flexShrink(0)
          .backgroundColor('#1AE84026')
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
          .onClick(() => {
            this.stopInstanceById(inst);
          })
        } else {
          Button({ type: ButtonType.Capsule }) {
            Row({ space: Spacing.XS + 2 }) {
              SymbolGlyph(this.isInstanceFirmwareReady(inst) ? $r('sys.symbol.play_fill') : $r('sys.symbol.cloud_and_arrow_down'))
                .fontSize(IconSize.SM)
                .fontColor([$r('sys.color.icon_on_primary')])
              Text(this.isInstanceFirmwareReady(inst) ? '启动设备' : '下载系统固件')
                .fontSize(FontSize.CAPTION)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_on_primary'))
                .maxLines(1)
            }
          }
          .layoutWeight(1)
          .height(ControlSize.BTN_SM)
          .backgroundColor($r('sys.color.brand'))
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => {
            this.startDeviceInstance(inst, 'full');
          })

          Button({ type: ButtonType.Capsule }) {
            Row({ space: Spacing.XS }) {
              SymbolGlyph($r('sys.symbol.gearshape'))
                .fontSize(IconSize.SM)
                .fontColor([$r('sys.color.icon_primary')])
              Text('设置')
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.font_primary'))
                .maxLines(1)
            }
          }
          .height(ControlSize.BTN_SM)
          .padding({ left: Spacing.MD, right: Spacing.MD })
          .backgroundColor($r('sys.color.comp_background_tertiary'))
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => {
            this.openDeviceSettingsSheet(inst);
          })
        }
      }
      .width('100%')
      .alignItems(VerticalAlign.Center)
    }
    .width('100%')
    .padding(Spacing.MD)
    .borderRadius(Radius.CARD)
    .backgroundColor($r('sys.color.comp_background_primary'))
    .border({
      width: this.isInstanceRunning(inst) ? 1.2 : (this.hoveredInstId === inst.id ? 1.0 : 0.6),
      color: this.isInstanceRunning(inst) || this.hoveredInstId === inst.id
        ? $r('sys.color.brand')
        : $r('sys.color.comp_divider')
    })
    .shadow(this.hoveredInstId === inst.id ? ShadowStyle.OUTER_DEFAULT_SM : ShadowStyle.OUTER_DEFAULT_XS)
    .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
    .onHover((isHover: boolean) => {
      this.hoveredInstId = isHover ? inst.id : (this.hoveredInstId === inst.id ? '' : this.hoveredInstId);
    })
  }

  @Builder
  private deviceCardRow(inst: DeviceInstance) {
    Row({ space: Spacing.LG }) {
      if (this.batchMode) {
        Checkbox()
          .select(this.isSelected(inst.id))
          .selectedColor($r('sys.color.brand'))
          .width(20)
          .height(20)
          .transition(Motion.checkboxSlideTransition())
          .onChange(() => {
            this.toggleSelection(inst.id);
          })
      }

      // Preview Thumbnail (adapts slightly between md Tablet and lg PC)
      Stack({ alignContent: Alignment.TopStart }) {
        Column() {
          SymbolGlyph(inst.deviceType === 'tablet' ? $r('sys.symbol.pad_fill') : $r('sys.symbol.phone_1'))
            .fontSize(IconSize.LG)
            .fontColor([
              this.isInstanceRunning(inst) ? '#FFFFFF' : '#CBD5E1'
            ])
        }
        .width('100%')
        .height('100%')
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
        .borderRadius(Radius.MD)
        .linearGradient({
          angle: 135,
          colors: this.isInstanceRunning(inst)
            ? [['#0A59F7', 0.0], ['#38BDF8', 1.0]]
            : [['#2B3242', 0.0], ['#1B202C', 1.0]]
        })

        Text(`# ${inst.index}`)
          .fontSize(FontSize.BADGE)
          .fontWeight(FontWeight.Medium)
          .fontColor('#FFFFFF')
          .padding({ left: Spacing.SM - 2, right: Spacing.SM - 2, top: 2, bottom: 2 })
          .borderRadius(Radius.BADGE)
          .backgroundColor('#66000000')
          .margin({ left: Spacing.SM - 2, top: Spacing.SM - 2 })

        Row({ space: Spacing.XS }) {
          Circle({ width: 6, height: 6 })
            .fill(
              this.isInstanceRunning(inst)
                ? (this.paused ? '#F59E0B' : '#4ADE80')
                : '#94A3B8'
            )
          Text(
            this.isInstanceRunning(inst)
              ? (this.paused ? '已暂停' : (this.wmAgentReady ? '运行中' : '启动中'))
              : '未开机'
          )
            .fontSize(FontSize.BADGE)
            .fontColor('#FFFFFF')
        }
        .padding({ left: Spacing.SM - 2, right: Spacing.SM, top: 2, bottom: 2 })
        .borderRadius(Radius.BADGE)
        .backgroundColor('#7A000000')
        .position({ x: 6, y: this.bp === 'md' ? 44 : 52 })
      }
      .width(this.bp === 'md' ? 104 : 128)
      .height(this.bp === 'md' ? 68 : 76)
      .flexShrink(0)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .onClick(() => {
        if (this.isInstanceRunning(inst)) {
          this.openEmulatorWindow(inst);
        }
      })

      // Middle: Title + Wrapping Spec Chips + Telemetry
      Column({ space: Spacing.SM }) {
        Row({ space: Spacing.SM }) {
          Text(inst.name)
            .fontSize(FontSize.TITLE_SM)
            .fontWeight(FontWeight.Bold)
            .fontColor($r('sys.color.font_primary'))
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .constraintSize({ maxWidth: this.bp === 'md' ? 180 : 280 })

          if (this.isInstanceRunning(inst)) {
            Row({ space: Spacing.XS }) {
              Circle({ width: 6, height: 6 })
                .fill(this.paused ? $r('sys.color.alert') : $r('sys.color.confirm'))
              Text(this.paused ? '已暂停' : (this.wmAgentReady ? '运行中' : '启动中'))
                .fontSize(FontSize.MICRO)
                .fontWeight(FontWeight.Medium)
                .fontColor(this.paused ? $r('sys.color.alert') : $r('sys.color.confirm'))
            }
            .padding({ left: Spacing.SM, right: Spacing.SM, top: 2, bottom: 2 })
            .borderRadius(Radius.MD)
            .backgroundColor(this.paused ? '#1FED6F21' : '#1F64BB5C')
            .transition(Motion.pillPopTransition())
          }

          Text(formatRunModeLabel(inst.runMode))
            .fontSize(FontSize.BADGE)
            .fontWeight(FontWeight.Medium)
            .fontColor(inst.runMode === 'multiwindow' ? $r('sys.color.font_emphasize') : $r('sys.color.font_secondary'))
            .padding({ left: Spacing.SM, right: Spacing.SM, top: 2, bottom: 2 })
            .borderRadius(Radius.BADGE)
            .backgroundColor(inst.runMode === 'multiwindow' ? $r('sys.color.comp_emphasize_tertiary') : $r('sys.color.background_secondary'))

          if (!this.isInstanceRunning(inst) && !this.isInstanceFirmwareReady(inst)) {
            Text('未下固件')
              .fontSize(FontSize.BADGE)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.alert'))
              .padding({ left: Spacing.SM, right: Spacing.SM, top: 2, bottom: 2 })
              .borderRadius(Radius.BADGE)
              .backgroundColor('#1FED6F21')
          }
        }
        .alignItems(VerticalAlign.Center)

        Flex({
          wrap: FlexWrap.Wrap,
          space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.XS, unit: LengthUnit.VP } }
        }) {
          this.specChip(inst.androidVersion)
          this.specChip(`${inst.cpuCores} 核`)
          this.specChip(formatMbToGb(inst.memLimitMb))
          this.specChip(formatGpuModeLabel(inst.gpuMode))
          this.specChip(`${inst.refreshRate}Hz`)
        }
        .width('100%')

        Text(
          `${inst.width}×${inst.height} · ${inst.dpi} DPI` +
          (this.isInstanceRunning(inst)
            ? ` · ${this.fps} FPS · 内存 ${this.memMb} MB`
            : (inst.useSharedApps ? ' · 独立空间 · 已启用共享应用' : ' · 独立存储空间'))
        )
          .fontSize(FontSize.CAPTION)
          .fontColor($r('sys.color.font_tertiary'))
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
      }
      .layoutWeight(1)
      .alignItems(HorizontalAlign.Start)

      // Right: Unified Circular Actions
      Row({ space: Spacing.SM }) {
        if (this.isInstanceRunning(inst)) {
          if (this.bp === 'lg') {
            Button({ type: ButtonType.Capsule }) {
              Row({ space: Spacing.XS + 2 }) {
                SymbolGlyph(inst.runMode === 'emulator' ? $r('sys.symbol.display') : $r('sys.symbol.square_grid_2x2'))
                  .fontSize(IconSize.SM)
                  .fontColor([$r('sys.color.icon_on_primary')])
                Text(inst.runMode === 'emulator' ? '进入画面' : '应用中心')
                  .fontSize(FontSize.CAPTION)
                  .fontWeight(FontWeight.Medium)
                  .fontColor($r('sys.color.font_on_primary'))
              }
            }
            .height(ControlSize.BTN_MD)
            .padding({ left: Spacing.LG, right: Spacing.LG })
            .backgroundColor($r('sys.color.brand'))
            .hoverEffect(HoverEffect.Highlight)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
            .onClick(() => {
              if (inst.runMode === 'emulator') {
                this.openDeviceViewport(inst);
              } else {
                this.switchNavAnimated('apps');
              }
            })
          } else {
            Button({ type: ButtonType.Circle }) {
              SymbolGlyph(inst.runMode === 'emulator' ? $r('sys.symbol.display') : $r('sys.symbol.square_grid_2x2'))
                .fontSize(IconSize.SM)
                .fontColor([$r('sys.color.icon_on_primary')])
            }
            .width(ControlSize.BTN_MD)
            .height(ControlSize.BTN_MD)
            .backgroundColor($r('sys.color.brand'))
            .hoverEffect(HoverEffect.Highlight)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
            .onClick(() => {
              if (inst.runMode === 'emulator') {
                this.openDeviceViewport(inst);
              } else {
                this.switchNavAnimated('apps');
              }
            })
          }

          Button({ type: ButtonType.Circle }) {
            SymbolGlyph($r('sys.symbol.clean_fill'))
              .fontSize(IconSize.SM)
              .fontColor([$r('sys.color.brand')])
          }
          .width(ControlSize.BTN_MD)
          .height(ControlSize.BTN_MD)
          .backgroundColor($r('sys.color.comp_background_tertiary'))
          .hoverEffect(HoverEffect.Highlight)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
          .onClick(() => {
            native.trimMemory();
            this.showToast('正在释放闲置缓存内存...');
          })

          Button({ type: ButtonType.Circle }) {
            SymbolGlyph(this.paused ? $r('sys.symbol.play_fill') : $r('sys.symbol.pause_fill'))
              .fontSize(IconSize.SM)
              .fontColor([this.paused ? $r('sys.color.confirm') : $r('sys.color.alert')])
          }
          .width(ControlSize.BTN_MD)
          .height(ControlSize.BTN_MD)
          .backgroundColor($r('sys.color.comp_background_tertiary'))
          .hoverEffect(HoverEffect.Highlight)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
          .onClick(() => {
            this.statusText = native.setPaused(!this.paused);
          })

          Button({ type: ButtonType.Circle }) {
            SymbolGlyph($r('sys.symbol.power'))
              .fontSize(IconSize.SM)
              .fontColor([$r('sys.color.warning')])
          }
          .width(ControlSize.BTN_MD)
          .height(ControlSize.BTN_MD)
          .backgroundColor('#1AE84026')
          .hoverEffect(HoverEffect.Highlight)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
          .onClick(() => {
            this.stopInstanceById(inst);
          })
        } else {
          Button({ type: ButtonType.Circle }) {
            SymbolGlyph($r('sys.symbol.play_fill'))
              .fontSize(IconSize.MD)
              .fontColor([$r('sys.color.icon_on_primary')])
          }
          .width(ControlSize.BTN_LG)
          .height(ControlSize.BTN_LG)
          .backgroundColor($r('sys.color.brand'))
          .hoverEffect(HoverEffect.Highlight)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
          .onClick(() => {
            this.startDeviceInstance(inst, 'full');
          })
        }

        Button({ type: ButtonType.Circle }) {
          SymbolGlyph($r('sys.symbol.dot_grid_1x2'))
            .fontSize(IconSize.SM)
            .fontColor([$r('sys.color.icon_secondary')])
        }
        .width(ControlSize.BTN_MD)
        .height(ControlSize.BTN_MD)
        .backgroundColor($r('sys.color.comp_background_tertiary'))
        .hoverEffect(HoverEffect.Highlight)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
        .bindMenu(this.deviceMoreMenuBuilder(inst))
      }
      .alignItems(VerticalAlign.Center)
    }
    .width('100%')
    .padding(Spacing.LG)
    .borderRadius(Radius.CARD)
    .backgroundColor($r('sys.color.comp_background_primary'))
    .border({
      width: this.isInstanceRunning(inst) ? 1.2 : (this.hoveredInstId === inst.id ? 1.0 : 0.6),
      color: this.isInstanceRunning(inst) || this.hoveredInstId === inst.id
        ? $r('sys.color.brand')
        : $r('sys.color.comp_divider')
    })
    .shadow(this.hoveredInstId === inst.id ? ShadowStyle.OUTER_DEFAULT_SM : ShadowStyle.OUTER_DEFAULT_XS)
    .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
    .onHover((isHover: boolean) => {
      this.hoveredInstId = isHover ? inst.id : (this.hoveredInstId === inst.id ? '' : this.hoveredInstId);
    })
  }

  @Builder
  private deviceCompactRow(inst: DeviceInstance) {
    Row({ space: Spacing.MD }) {
      if (this.batchMode) {
        Checkbox()
          .select(this.isSelected(inst.id))
          .selectedColor($r('sys.color.brand'))
          .width(18)
          .height(18)
          .transition(Motion.checkboxSlideTransition())
          .onChange(() => {
            this.toggleSelection(inst.id);
          })
      }

      Text(`#${inst.index}`)
        .fontSize(FontSize.CAPTION)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('sys.color.font_secondary'))
        .width(28)

      Circle({ width: 8, height: 8 })
        .fill(this.isInstanceRunning(inst) ? $r('sys.color.confirm') : $r('sys.color.font_fourth'))

      Text(inst.name)
        .fontSize(FontSize.BODY_LG)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('sys.color.font_primary'))
        .layoutWeight(1)
        .maxLines(1)
        .textOverflow({ overflow: TextOverflow.Ellipsis })

      Text(`${inst.androidVersion} · ${inst.cpuCores}核 ${formatMbToGb(inst.memLimitMb)} · ${formatGpuModeLabel(inst.gpuMode)} · ${inst.refreshRate}Hz`)
        .fontSize(FontSize.CAPTION)
        .fontColor($r('sys.color.font_tertiary'))

      if (this.isInstanceRunning(inst)) {
        Button('打开', { type: ButtonType.Capsule })
          .height(ControlSize.BTN_SM)
          .padding({ left: Spacing.MD, right: Spacing.MD })
          .fontSize(FontSize.CAPTION)
          .fontColor($r('sys.color.font_on_primary'))
          .backgroundColor($r('sys.color.brand'))
          .hoverEffect(HoverEffect.Highlight)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
          .onClick(() => { this.openDeviceViewport(inst); })

        Button({ type: ButtonType.Circle }) {
          SymbolGlyph($r('sys.symbol.power'))
            .fontSize(IconSize.SM)
            .fontColor([$r('sys.color.warning')])
        }
        .width(ControlSize.BTN_SM)
        .height(ControlSize.BTN_SM)
        .backgroundColor('#1AE84026')
        .hoverEffect(HoverEffect.Highlight)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
        .onClick(() => { this.stopInstanceById(inst); })
      } else {
        Button({ type: ButtonType.Circle }) {
          SymbolGlyph($r('sys.symbol.play_fill'))
            .fontSize(IconSize.SM)
            .fontColor([$r('sys.color.icon_on_primary')])
        }
        .width(ControlSize.BTN_SM)
        .height(ControlSize.BTN_SM)
        .backgroundColor($r('sys.color.brand'))
        .hoverEffect(HoverEffect.Highlight)
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
        .onClick(() => { this.startDeviceInstance(inst, 'full'); })
      }

      Button({ type: ButtonType.Circle }) {
        SymbolGlyph($r('sys.symbol.dot_grid_1x2'))
          .fontSize(IconSize.SM)
          .fontColor([$r('sys.color.icon_secondary')])
      }
      .width(ControlSize.BTN_SM)
      .height(ControlSize.BTN_SM)
      .backgroundColor($r('sys.color.comp_background_tertiary'))
      .hoverEffect(HoverEffect.Highlight)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
      .bindMenu(this.deviceMoreMenuBuilder(inst))
    }
    .width('100%')
    .height(56)
    .padding({ left: Spacing.LG, right: Spacing.MD })
    .borderRadius(Radius.MD)
    .backgroundColor($r('sys.color.comp_background_primary'))
    .border({
      width: this.isInstanceRunning(inst) || this.hoveredInstId === inst.id ? 1.0 : 0.6,
      color: this.isInstanceRunning(inst) || this.hoveredInstId === inst.id
        ? $r('sys.color.brand')
        : $r('sys.color.comp_divider')
    })
    .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
    .onHover((isHover: boolean) => {
      this.hoveredInstId = isHover ? inst.id : (this.hoveredInstId === inst.id ? '' : this.hoveredInstId);
    })
  }

  @Builder
  private devicesWorkspace() {
    Column({ space: this.bp === 'sm' ? Spacing.MD : Spacing.LG }) {
      // Responsive Action Toolbar (Normal Mode <-> Batch Mode)
      if (!this.batchMode) {
        Flex({
          wrap: FlexWrap.Wrap,
          justifyContent: FlexAlign.SpaceBetween,
          alignItems: ItemAlign.Center,
          space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
        }) {
          Row({ space: Spacing.SM }) {
            if (supportsMultiInstance()) {
              Button({ type: ButtonType.Capsule }) {
                Row({ space: Spacing.XS + 2 }) {
                  SymbolGlyph($r('sys.symbol.plus'))
                    .fontSize(IconSize.SM)
                    .fontColor([$r('sys.color.icon_on_primary')])
                  Text(this.bp === 'sm' ? '新建' : '新建设备')
                    .fontSize(FontSize.BODY_MD)
                    .fontWeight(FontWeight.Medium)
                    .fontColor($r('sys.color.font_on_primary'))
                }
              }
              .height(ControlSize.BTN_MD)
              .padding({ left: Spacing.MD, right: Spacing.LG })
              .backgroundColor($r('sys.color.brand'))
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .onClick(() => {
                this.openCreateSheet();
              })

              Button({ type: ButtonType.Capsule }) {
                Row({ space: Spacing.XS + 2 }) {
                  SymbolGlyph($r('sys.symbol.checkmark_square'))
                    .fontSize(IconSize.SM)
                    .fontColor([$r('sys.color.icon_primary')])
                  Text(this.bp === 'sm' ? '批量' : '批量操作')
                    .fontSize(FontSize.BODY_MD)
                    .fontColor($r('sys.color.font_primary'))
                }
              }
              .height(ControlSize.BTN_MD)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .backgroundColor($r('sys.color.comp_background_primary'))
              .border({ width: 0.6, color: $r('sys.color.comp_divider') })
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .onClick(() => {
                this.setBatchModeAnimated(true);
              })

              Button({ type: ButtonType.Capsule }) {
                Row({ space: Spacing.XS + 2 }) {
                  SymbolGlyph($r('sys.symbol.square_grid_2x2'))
                    .fontSize(IconSize.SM)
                    .fontColor([$r('sys.color.icon_emphasize')])
                  Text(this.bp === 'sm' ? '共享库' : '共享应用库')
                    .fontSize(FontSize.BODY_MD)
                    .fontColor($r('sys.color.font_primary'))
                }
              }
              .height(ControlSize.BTN_MD)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .backgroundColor($r('sys.color.comp_background_primary'))
              .border({ width: 0.6, color: $r('sys.color.comp_divider') })
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .onClick(() => {
                this.showSharedPoolSheet = true;
              })
              .bindSheet($$this.showSharedPoolSheet, this.sharedPoolSheetBuilder(), {
                preferType: this.computeSheetType(),
                width: this.computeSheetWidth(760),
                height: this.computeSheetHeight(620),
                blurStyle: BlurStyle.COMPONENT_ULTRA_THICK,
                dragBar: false,
                showClose: false,
                shadow: ShadowStyle.OUTER_DEFAULT_LG
              })

              Button({ type: ButtonType.Capsule }) {
                Row({ space: Spacing.XS + 2 }) {
                  SymbolGlyph($r('sys.symbol.cloud_and_arrow_down'))
                    .fontSize(IconSize.SM)
                    .fontColor([$r('sys.color.icon_emphasize')])
                  Text(this.bp === 'sm' ? '固件' : '系统固件')
                    .fontSize(FontSize.BODY_MD)
                    .fontColor($r('sys.color.font_primary'))
                }
              }
              .height(ControlSize.BTN_MD)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .backgroundColor($r('sys.color.comp_background_primary'))
              .border({ width: 0.6, color: $r('sys.color.comp_divider') })
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .onClick(() => {
                this.openFirmwareSheet('', '');
              })
              .bindSheet($$this.showFirmwareSheet, this.firmwareSheetBuilder(), {
                preferType: this.computeSheetType(),
                width: this.computeSheetWidth(640),
                height: this.computeSheetHeight(560),
                blurStyle: BlurStyle.COMPONENT_ULTRA_THICK,
                dragBar: false,
                showClose: false,
                shadow: ShadowStyle.OUTER_DEFAULT_LG
              })

              if (this.getRunningInstanceCount() > 1) {
                Button({ type: ButtonType.Capsule }) {
                  Row({ space: Spacing.XS + 2 }) {
                    SymbolGlyph($r('sys.symbol.power'))
                      .fontSize(IconSize.SM)
                      .fontColor([$r('sys.color.warning')])
                    Text(`全部停止 (${this.getRunningInstanceCount()})`)
                      .fontSize(FontSize.BODY_MD)
                      .fontColor($r('sys.color.warning'))
                  }
                }
                .height(ControlSize.BTN_MD)
                .padding({ left: Spacing.MD, right: Spacing.MD })
                .backgroundColor('#1AE84026')
                .hoverEffect(HoverEffect.Highlight)
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
                .onClick(() => {
                  this.stopAllRunningInstances();
                })
              }
            }

            if (isSystemFreeformWindow() && this.getRunningInstanceCount() >= 2) {
              Button({ type: ButtonType.Capsule }) {
                Row({ space: Spacing.XS + 2 }) {
                  SymbolGlyph($r('sys.symbol.rectangle_split_2x1'))
                    .fontSize(IconSize.SM)
                    .fontColor([$r('sys.color.icon_primary')])
                  Text('排列窗口')
                    .fontSize(FontSize.BODY_MD)
                    .fontColor($r('sys.color.font_primary'))
                }
              }
              .height(ControlSize.BTN_MD)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .backgroundColor($r('sys.color.comp_background_primary'))
              .border({ width: 0.6, color: $r('sys.color.comp_divider') })
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .onClick(() => {
                this.handleArrangeWindows();
              })
            }
          }

          Row({ space: Spacing.SM }) {
            Button({ type: ButtonType.Capsule }) {
              Row({ space: Spacing.XS + 2 }) {
                SymbolGlyph($r('sys.symbol.sort'))
                  .fontSize(IconSize.SM)
                  .fontColor([$r('sys.color.icon_secondary')])
                Text(this.sortBy === 'time' ? '按时间' : (this.sortBy === 'name' ? '按名称' : '按编号'))
                  .fontSize(FontSize.CAPTION)
                  .fontColor($r('sys.color.font_secondary'))
                SymbolGlyph($r('sys.symbol.chevron_down'))
                  .fontSize(IconSize.XS)
                  .fontColor([$r('sys.color.icon_tertiary')])
              }
            }
            .height(ControlSize.BTN_MD)
            .padding({ left: Spacing.MD, right: Spacing.MD })
            .backgroundColor($r('sys.color.comp_background_primary'))
            .border({ width: 0.6, color: $r('sys.color.comp_divider') })
            .hoverEffect(HoverEffect.Highlight)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
            .bindMenu(this.sortMenuBuilder())

            Stack({ alignContent: Alignment.Start }) {
              Column()
                .width(34)
                .height(28)
                .borderRadius(14)
                .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
                .translate({ x: this.viewMode === 'card' ? 0 : 36 })
                .animation({ duration: Motion.DUR_SHORT, curve: Motion.SPRING_SNAPPY })

              Row({ space: 2 }) {
                Button({ type: ButtonType.Normal }) {
                  SymbolGlyph($r('sys.symbol.rectangle_grid_1x2'))
                    .fontSize(IconSize.SM)
                    .fontColor([
                      this.viewMode === 'card'
                        ? $r('sys.color.icon_emphasize')
                        : $r('sys.color.icon_secondary')
                    ])
                }
                .width(34)
                .height(28)
                .padding(0)
                .borderRadius(14)
                .backgroundColor(Color.Transparent)
                .onClick(() => { this.updateViewMode('card'); })

                Button({ type: ButtonType.Normal }) {
                  SymbolGlyph($r('sys.symbol.list_bullet'))
                    .fontSize(IconSize.SM)
                    .fontColor([
                      this.viewMode === 'compact'
                        ? $r('sys.color.icon_emphasize')
                        : $r('sys.color.icon_secondary')
                    ])
                }
                .width(34)
                .height(28)
                .padding(0)
                .borderRadius(14)
                .backgroundColor(Color.Transparent)
                .onClick(() => { this.updateViewMode('compact'); })
              }
            }
            .padding(3)
            .borderRadius(Radius.CAPSULE)
            .backgroundColor($r('sys.color.comp_background_primary'))
            .border({ width: 0.6, color: $r('sys.color.comp_divider') })
          }
        }
        .width('100%')
        .transition(Motion.toolbarSwapTransition())
      } else {
        Flex({
          wrap: FlexWrap.Wrap,
          justifyContent: FlexAlign.SpaceBetween,
          alignItems: ItemAlign.Center,
          space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
        }) {
          Row({ space: Spacing.SM }) {
            Row({ space: Spacing.XS + 2 }) {
              Checkbox()
                .select(this.selectedIds.length > 0 && this.selectedIds.length === this.instances.length)
                .selectedColor($r('sys.color.brand'))
                .width(18)
                .height(18)
                .onChange(() => {
                  this.toggleSelectAll();
                })
              Text(`全选 (${this.selectedIds.length}/${this.instances.length})`)
                .fontSize(FontSize.BODY_MD)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_primary'))
            }
            .onClick(() => { this.toggleSelectAll(); })

            Button('启动', { type: ButtonType.Capsule })
              .height(ControlSize.BTN_SM)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.font_on_primary'))
              .backgroundColor($r('sys.color.brand'))
              .enabled(this.selectedIds.length > 0)
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .onClick(() => {
                this.batchStartSelected();
              })

            Button('关闭', { type: ButtonType.Capsule })
              .height(ControlSize.BTN_SM)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.font_primary'))
              .backgroundColor($r('sys.color.comp_background_primary'))
              .border({ width: 0.6, color: $r('sys.color.comp_divider') })
              .enabled(this.getRunningInstanceCount() > 0)
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .onClick(() => { this.batchStopSelected(); })

            Button({ type: ButtonType.Capsule }) {
              Row({ space: Spacing.XS }) {
                Text('更多')
                  .fontSize(FontSize.CAPTION)
                  .fontColor($r('sys.color.font_primary'))
                SymbolGlyph($r('sys.symbol.chevron_down'))
                  .fontSize(IconSize.XS)
                  .fontColor([$r('sys.color.icon_secondary')])
              }
            }
            .height(ControlSize.BTN_SM)
            .padding({ left: Spacing.MD, right: Spacing.SM + 2 })
            .backgroundColor($r('sys.color.comp_background_primary'))
            .border({ width: 0.6, color: $r('sys.color.comp_divider') })
            .hoverEffect(HoverEffect.Highlight)
            .bindMenu(this.batchMoreMenuBuilder())
          }

          Button('取消批量', { type: ButtonType.Capsule })
            .height(ControlSize.BTN_SM)
            .padding({ left: Spacing.MD, right: Spacing.MD })
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_emphasize'))
            .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
            .hoverEffect(HoverEffect.Highlight)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
            .onClick(() => {
              this.setBatchModeAnimated(false);
            })
        }
        .width('100%')
        .padding({ left: Spacing.MD, right: Spacing.MD, top: Spacing.SM, bottom: Spacing.SM })
        .borderRadius(Radius.CARD)
        .backgroundColor($r('sys.color.comp_background_primary'))
        .border({ width: 0.6, color: $r('sys.color.comp_divider') })
        .transition(Motion.toolbarSwapTransition())
      }

      // Instance List / Adaptive 2-Column Grid (Huawei Pad Multi-Device Grid Guidelines)
      if (this.winWidthVp >= 960 && this.viewMode === 'card' && this.instances.length >= 2) {
        Grid() {
          ForEach(
            this.instances,
            (inst: DeviceInstance) => {
              GridItem() {
                this.deviceMobileCard(inst)
              }
              .transition(Motion.cardTransition())
            },
            (inst: DeviceInstance): string =>
              `g_${inst.id}_${inst.name}_${inst.runMode}_${inst.gpuMode}_${inst.refreshRate}_${inst.cpuCores}_${inst.memLimitMb}_${this.isInstanceRunning(inst) ? 1 : 0}_${this.paused ? 1 : 0}_${this.batchMode ? 1 : 0}_${this.selectedIds.length}_${this.bp}_${this.fwEpoch}`
          )
        }
        .columnsTemplate('1fr 1fr')
        .columnsGap(Spacing.MD)
        .rowsGap(Spacing.MD)
        .width('100%')
        .layoutWeight(1)
        .padding({ top: Spacing.XS, bottom: Spacing.MD })
        .scrollBar(BarState.Auto)
        .scrollBarWidth(3)
        .scrollBarColor($r('sys.color.comp_divider'))
      } else {
        List({ space: this.viewMode === 'card' ? Spacing.MD : Spacing.SM }) {
          ForEach(
            this.instances,
            (inst: DeviceInstance) => {
              ListItem() {
                if (this.bp === 'sm') {
                  this.deviceMobileCard(inst)
                } else if (this.viewMode === 'card') {
                  this.deviceCardRow(inst)
                } else {
                  this.deviceCompactRow(inst)
                }
              }
              .transition(Motion.cardTransition())
            },
            (inst: DeviceInstance): string =>
              `${inst.id}_${inst.name}_${inst.runMode}_${inst.gpuMode}_${inst.refreshRate}_${inst.cpuCores}_${inst.memLimitMb}_${this.isInstanceRunning(inst) ? 1 : 0}_${this.paused ? 1 : 0}_${this.batchMode ? 1 : 0}_${this.selectedIds.length}_${this.viewMode}_${this.bp}_${this.fwEpoch}`
          )
        }
        .width('100%')
        .layoutWeight(1)
        .padding({ top: Spacing.XS, bottom: Spacing.MD })
        .scrollBar(BarState.Auto)
        .scrollBarWidth(3)
        .scrollBarColor($r('sys.color.comp_divider'))
      }
    }
    .width('100%')
    .height('100%')
    .padding({
      left: this.bp === 'sm' ? Spacing.LG : Spacing.XL,
      right: this.bp === 'sm' ? Spacing.LG : Spacing.XL,
      top: Spacing.LG,
      bottom: Spacing.SM
    })
  }

  @Builder
  private appsWorkspace() {
    Column({ space: this.bp === 'sm' ? Spacing.MD : Spacing.LG }) {
      Flex({
        wrap: FlexWrap.Wrap,
        alignItems: ItemAlign.Center,
        space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
      }) {
        Row({ space: Spacing.SM }) {
          SymbolGlyph($r('sys.symbol.magnifyingglass'))
            .fontSize(IconSize.SM)
            .fontColor([$r('sys.color.icon_tertiary')])
          TextInput({ placeholder: this.bp === 'sm' ? '搜索应用...' : '搜索已安装的 Android 应用名称或包名...', text: this.searchQuery })
            .layoutWeight(1)
            .height(ControlSize.INPUT_H)
            .fontSize(FontSize.BODY_MD)
            .fontColor($r('sys.color.font_primary'))
            .placeholderColor($r('sys.color.font_tertiary'))
            .backgroundColor(Color.Transparent)
            .padding({ left: 0, right: 0 })
            .onChange((val: string) => {
              this.searchQuery = val;
            })
        }
        .width(this.bp === 'sm' ? '100%' : undefined)
        .flexGrow(this.bp === 'sm' ? 0 : 1)
        .constraintSize({ minWidth: 200 })
        .height(ControlSize.BTN_MD)
        .padding({ left: Spacing.LG, right: Spacing.MD })
        .borderRadius(Radius.CAPSULE)
        .backgroundColor($r('sys.color.comp_background_primary'))
        .border({ width: 0.6, color: $r('sys.color.comp_divider') })
        .alignItems(VerticalAlign.Center)

        Row({ space: Spacing.SM }) {
          Row({ space: Spacing.XS }) {
            Button('全部', { type: ButtonType.Normal })
              .height(28)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .borderRadius(14)
              .fontSize(FontSize.CAPTION)
              .fontColor(this.appFilter === 'all' ? $r('sys.color.font_on_primary') : $r('sys.color.font_secondary'))
              .backgroundColor(this.appFilter === 'all' ? $r('sys.color.brand') : Color.Transparent)
              .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
              .onClick(() => {
                this.runAnimated(Motion.SPRING_SNAPPY, Motion.DUR_SHORT, () => { this.appFilter = 'all'; });
              })
            Button('第三方', { type: ButtonType.Normal })
              .height(28)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .borderRadius(14)
              .fontSize(FontSize.CAPTION)
              .fontColor(this.appFilter === 'user' ? $r('sys.color.font_on_primary') : $r('sys.color.font_secondary'))
              .backgroundColor(this.appFilter === 'user' ? $r('sys.color.brand') : Color.Transparent)
              .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
              .onClick(() => {
                this.runAnimated(Motion.SPRING_SNAPPY, Motion.DUR_SHORT, () => { this.appFilter = 'user'; });
              })
            Button('系统', { type: ButtonType.Normal })
              .height(28)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .borderRadius(14)
              .fontSize(FontSize.CAPTION)
              .fontColor(this.appFilter === 'system' ? $r('sys.color.font_on_primary') : $r('sys.color.font_secondary'))
              .backgroundColor(this.appFilter === 'system' ? $r('sys.color.brand') : Color.Transparent)
              .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
              .onClick(() => {
                this.runAnimated(Motion.SPRING_SNAPPY, Motion.DUR_SHORT, () => { this.appFilter = 'system'; });
              })
          }
          .padding(3)
          .borderRadius(Radius.CAPSULE)
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: 0.6, color: $r('sys.color.comp_divider') })

          Button({ type: ButtonType.Capsule }) {
            Row({ space: Spacing.XS + 2 }) {
              SymbolGlyph($r('sys.symbol.plus_square'))
                .fontSize(IconSize.SM)
                .fontColor([this.running ? $r('sys.color.icon_emphasize') : $r('sys.color.icon_tertiary')])
              if (this.bp !== 'sm') {
                Text(this.installingApk ? '安装中...' : '安装 APK')
                  .fontSize(FontSize.CAPTION)
                  .fontColor(this.running ? $r('sys.color.font_emphasize') : $r('sys.color.font_tertiary'))
              }
            }
          }
          .height(ControlSize.BTN_MD)
          .padding({ left: Spacing.MD, right: Spacing.MD })
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: 0.6, color: $r('sys.color.comp_divider') })
          .enabled(this.running && !this.installingApk)
          .opacity(this.running ? 1.0 : 0.55)
          .hoverEffect(HoverEffect.Highlight)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
          .onClick(() => {
            this.pickAndInstallOfflineApk();
          })

          Button({ type: ButtonType.Capsule }) {
            Row({ space: Spacing.XS + 2 }) {
              SymbolGlyph($r('sys.symbol.arrow_clockwise'))
                .fontSize(IconSize.SM)
                .fontColor([$r('sys.color.icon_primary')])
              if (this.bp !== 'sm') {
                Text('刷新')
                  .fontSize(FontSize.CAPTION)
                  .fontColor($r('sys.color.font_primary'))
              }
            }
          }
          .height(ControlSize.BTN_MD)
          .padding({ left: Spacing.MD, right: Spacing.MD })
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: 0.6, color: $r('sys.color.comp_divider') })
          .enabled(this.wmAgentReady && !this.loadingApps)
          .hoverEffect(HoverEffect.Highlight)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
          .onClick(() => {
            this.refreshApps(true);
          })
        }
      }
      .width('100%')

      if (!this.wmAgentReady && this.appList.length > 0) {
        Row({ space: Spacing.SM }) {
          if (this.running) {
            LoadingProgress()
              .width(16)
              .height(16)
              .color($r('sys.color.brand'))
            Text('Android 14 正在启动，即将同步最新应用列表...')
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.font_emphasize'))
          } else {
            SymbolGlyph($r('sys.symbol.info_circle'))
              .fontSize(IconSize.SM)
              .fontColor([$r('sys.color.icon_emphasize')])
            Text('离线应用列表（融合模式）：点击任意应用图标即可自动启动融合设备并在独立原生窗口中运行')
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.font_emphasize'))
              .layoutWeight(1)
          }
        }
        .width('100%')
        .padding({ left: Spacing.MD, right: Spacing.MD, top: Spacing.SM, bottom: Spacing.SM })
        .borderRadius(Radius.MD)
        .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
      }

      if (!this.wmAgentReady && this.appList.length === 0) {
        Column({ space: Spacing.MD }) {
          if (this.running) {
            LoadingProgress()
              .width(ControlSize.BTN_MD)
              .height(ControlSize.BTN_MD)
              .color($r('sys.color.brand'))
            Text('Android 14 正在启动，应用列表即将自动同步...')
              .fontSize(FontSize.BODY_LG)
              .fontColor($r('sys.color.font_secondary'))
          } else {
            SymbolGlyph($r('sys.symbol.square_grid_2x2'))
              .fontSize(IconSize.XL)
              .fontColor([$r('sys.color.icon_tertiary')])
            Text('尚未缓存离线应用列表')
              .fontSize(FontSize.TITLE_SM)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_primary'))
            Text('首次启动设备完成应用同步后，关机状态下也可直接在此点击应用自动开机并打开独立窗口')
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.font_tertiary'))
            Button('返回设备列表启动', { type: ButtonType.Capsule })
              .height(ControlSize.BTN_MD)
              .padding({ left: Spacing.XL, right: Spacing.XL })
              .fontSize(FontSize.BODY_MD)
              .fontColor($r('sys.color.font_on_primary'))
              .backgroundColor($r('sys.color.brand'))
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
              .onClick(() => { this.switchNavAnimated('devices'); })
          }
        }
        .width('100%')
        .layoutWeight(1)
        .justifyContent(FlexAlign.Center)
      } else if (this.getFilteredApps().length === 0) {
        Column({ space: Spacing.SM }) {
          Text(this.loadingApps ? '正在同步应用与图标...' : '没有找到匹配的 Android 应用')
            .fontSize(FontSize.BODY_LG)
            .fontColor($r('sys.color.font_secondary'))
        }
        .width('100%')
        .layoutWeight(1)
        .justifyContent(FlexAlign.Center)
      } else {
        Grid() {
          ForEach(
            this.getFilteredApps(),
            (app: AndroidAppItem) => {
              GridItem() {
                Column({ space: Spacing.MD }) {
                  Column({ space: Spacing.SM }) {
                    if (this.iconsDir.length > 0 && app.iconFile.length > 0) {
                      Image(`file://${this.iconsDir}/${app.iconFile}`)
                        .width(56)
                        .height(56)
                        .borderRadius(Radius.MD + 2)
                        .objectFit(ImageFit.Contain)
                    } else {
                      Row() {
                        Text(app.label.length > 0 ? app.label.substring(0, 1).toUpperCase() : 'A')
                          .fontSize(IconSize.LG)
                          .fontWeight(FontWeight.Bold)
                          .fontColor($r('sys.color.font_on_primary'))
                      }
                      .width(56)
                      .height(56)
                      .borderRadius(Radius.MD + 2)
                      .backgroundColor($r('sys.color.brand'))
                      .justifyContent(FlexAlign.Center)
                      .alignItems(VerticalAlign.Center)
                    }

                    Text(app.label)
                      .fontSize(FontSize.BODY_MD)
                      .fontWeight(FontWeight.Medium)
                      .fontColor($r('sys.color.font_primary'))
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                      .textAlign(TextAlign.Center)
                      .width('100%')
                  }
                  .width('100%')
                  .alignItems(HorizontalAlign.Center)
                  .onClick(() => {
                    this.openAndroidAppWindow(app.packageName, app.component, app.label, -1);
                  })

                  Row({ space: Spacing.SM }) {
                    Button({ type: ButtonType.Normal }) {
                      Row({ space: Spacing.XS }) {
                        SymbolGlyph($r('sys.symbol.screen_rotation'))
                          .fontSize(IconSize.XS)
                          .fontColor([$r('sys.color.icon_secondary')])
                        Text(this.getEffectiveModeLabel(app))
                          .fontSize(FontSize.BADGE)
                          .fontColor($r('sys.color.font_secondary'))
                      }
                    }
                    .height(ControlSize.BTN_XS)
                    .padding({ left: Spacing.SM, right: Spacing.SM })
                    .borderRadius(Radius.MD)
                    .backgroundColor($r('sys.color.background_secondary'))
                    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
                    .bindMenu(this.appCardSettingsMenuBuilder(app))

                    Button({ type: ButtonType.Normal }) {
                      Row({ space: Spacing.XS }) {
                        SymbolGlyph(this.isAppPinned(app.packageName) ? $r('sys.symbol.pin_fill') : $r('sys.symbol.pin'))
                          .fontSize(IconSize.XS)
                          .fontColor([
                            this.isAppPinned(app.packageName)
                              ? $r('sys.color.confirm')
                              : $r('sys.color.icon_emphasize')
                          ])
                        Text(this.isAppPinned(app.packageName) ? '已加桌' : '加桌')
                          .fontSize(FontSize.BADGE)
                          .fontColor(
                            this.isAppPinned(app.packageName)
                              ? $r('sys.color.confirm')
                              : $r('sys.color.font_emphasize')
                          )
                      }
                    }
                    .height(ControlSize.BTN_XS)
                    .padding({ left: Spacing.SM, right: Spacing.SM })
                    .borderRadius(Radius.MD)
                    .backgroundColor(
                      this.isAppPinned(app.packageName)
                        ? '#1F64BB5C'
                        : $r('sys.color.comp_emphasize_tertiary')
                    )
                    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
                    .onClick(() => { this.toggleDesktopShortcut(app); })
                  }
                  .justifyContent(FlexAlign.Center)
                }
                .width('100%')
                .padding({ left: Spacing.MD, right: Spacing.MD, top: Spacing.LG, bottom: Spacing.MD })
                .borderRadius(Radius.CARD)
                .backgroundColor($r('sys.color.comp_background_primary'))
                .border({
                  width: this.hoveredAppPkg === app.packageName ? 1.0 : 0.6,
                  color: this.hoveredAppPkg === app.packageName
                    ? $r('sys.color.brand')
                    : $r('sys.color.comp_divider')
                })
                .shadow(this.hoveredAppPkg === app.packageName ? ShadowStyle.OUTER_DEFAULT_SM : ShadowStyle.OUTER_DEFAULT_XS)
                .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
                .onHover((isHover: boolean) => {
                  this.hoveredAppPkg = isHover ? app.packageName : (this.hoveredAppPkg === app.packageName ? '' : this.hoveredAppPkg);
                })
              }
            },
            (app: AndroidAppItem): string => `${app.packageName}_${app.label}_${app.iconFile}_${this.prefEpoch}_${this.isAppPinned(app.packageName) ? '1' : '0'}`
          )
        }
        .columnsTemplate(this.getAppsColumnsTemplate())
        .columnsGap(Spacing.MD)
        .rowsGap(Spacing.MD)
        .padding({ top: Spacing.XS, bottom: Spacing.MD })
        .scrollBar(BarState.Auto)
        .scrollBarWidth(3)
        .scrollBarColor($r('sys.color.comp_divider'))
        .width('100%')
        .layoutWeight(1)
      }
    }
    .width('100%')
    .height('100%')
    .padding({
      left: this.bp === 'sm' ? Spacing.LG : Spacing.XL,
      right: this.bp === 'sm' ? Spacing.LG : Spacing.XL,
      top: Spacing.LG,
      bottom: Spacing.SM
    })
  }

  @Builder
  private mobileBottomTabItem(key: string, label: string, iconRes: Resource, badgeCount: number, onTap: () => void) {
    Column({ space: 2 }) {
      Stack({ alignContent: Alignment.TopEnd }) {
        SymbolGlyph(iconRes)
          .fontSize(IconSize.MD)
          .fontColor([
            this.activeNav === key
              ? $r('sys.color.icon_emphasize')
              : $r('sys.color.icon_secondary')
          ])
        if (this.getNavBadgeCount(key) > 0) {
          Text(`${this.getNavBadgeCount(key)}`)
            .fontSize(9)
            .fontColor($r('sys.color.font_on_primary'))
            .padding({ left: 4, right: 4, top: 1, bottom: 1 })
            .borderRadius(7)
            .backgroundColor($r('sys.color.brand'))
            .offset({ x: 8, y: -4 })
        }
      }
      Text(label)
        .fontSize(FontSize.BADGE)
        .fontWeight(this.activeNav === key ? FontWeight.Medium : FontWeight.Normal)
        .fontColor(
          this.activeNav === key
            ? $r('sys.color.font_emphasize')
            : $r('sys.color.font_secondary')
        )
    }
    .layoutWeight(1)
    .height('100%')
    .justifyContent(FlexAlign.Center)
    .alignItems(HorizontalAlign.Center)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
    .onClick(onTap)
  }

  private hasWorkbenchSessions(): boolean {
    if (!useIntegratedWorkbench()) {
      return false;
    }
    if (this.embedSlots.length > 0) {
      return true;
    }
    if (isFoldableExpanded() && this.running) {
      const act: DeviceInstance | undefined = this.getInstanceById(this.activeInstanceId);
      if (act && act.runMode === 'emulator') {
        return true;
      }
    }
    return false;
  }

  private isViewingWorkbenchDevice(): boolean {
    if (!this.hasWorkbenchSessions()) {
      return false;
    }
    return this.activeWorkbenchTab !== 'manager';
  }

  private computeFoldFitW(): number {
    const inst: DeviceInstance | undefined = this.getInstanceById(this.activeInstanceId);
    const dw: number = inst ? inst.width : 720;
    const dh: number = inst ? inst.height : 1280;
    const aspect: number = dw / Math.max(1, dh);
    const sw: number = Math.max(120, this.foldStageW);
    const sh: number = Math.max(120, this.foldStageH);
    return (sw / sh > aspect) ? (sh * aspect) : sw;
  }

  private computeFoldFitH(): number {
    const inst: DeviceInstance | undefined = this.getInstanceById(this.activeInstanceId);
    const dw: number = inst ? inst.width : 720;
    const dh: number = inst ? inst.height : 1280;
    const aspect: number = dw / Math.max(1, dh);
    const sw: number = Math.max(120, this.foldStageW);
    const sh: number = Math.max(120, this.foldStageH);
    return (sw / sh > aspect) ? sh : (sw / aspect);
  }

  @Builder
  private workbenchTabStrip() {
    Row({ space: Spacing.SM }) {
      Button({ type: ButtonType.Capsule }) {
        Row({ space: Spacing.XS + 2 }) {
          SymbolGlyph($r('sys.symbol.display'))
            .fontSize(IconSize.XS)
            .fontColor([this.activeWorkbenchTab === 'manager' ? $r('sys.color.icon_on_primary') : $r('sys.color.icon_secondary')])
          Text('设备管理')
            .fontSize(FontSize.CAPTION)
            .fontWeight(FontWeight.Medium)
            .fontColor(this.activeWorkbenchTab === 'manager' ? $r('sys.color.font_on_primary') : $r('sys.color.font_secondary'))
        }
      }
      .height(30)
      .padding({ left: Spacing.MD, right: Spacing.MD })
      .backgroundColor(this.activeWorkbenchTab === 'manager' ? $r('sys.color.brand') : $r('sys.color.background_secondary'))
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
      .onClick(() => {
        this.runAnimated(Motion.SPRING_SNAPPY, Motion.DUR_SHORT, () => {
          this.activeWorkbenchTab = 'manager';
          this.workbenchFullscreen = false;
        });
      })

      Scroll() {
        Row({ space: Spacing.SM }) {
          ForEach(
            this.embedSlots,
            (slot: EmbedWorkbenchSlot) => {
              Row({ space: Spacing.XS + 2 }) {
                Circle({ width: 6, height: 6 })
                  .fill($r('sys.color.confirm'))
                Text(slot.name)
                  .fontSize(FontSize.CAPTION)
                  .fontWeight(this.activeWorkbenchTab === slot.instanceId ? FontWeight.Medium : FontWeight.Normal)
                  .fontColor(this.activeWorkbenchTab === slot.instanceId ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
                  .maxLines(1)
                  .constraintSize({ maxWidth: 140 })
                  .textOverflow({ overflow: TextOverflow.Ellipsis })
                SymbolGlyph($r('sys.symbol.xmark'))
                  .fontSize(12)
                  .fontColor([this.activeWorkbenchTab === slot.instanceId ? $r('sys.color.icon_on_primary') : $r('sys.color.icon_tertiary')])
                  .onClick(() => {
                    const inst: DeviceInstance | undefined = this.getInstanceById(slot.instanceId);
                    if (inst) {
                      this.stopInstanceById(inst);
                    } else {
                      this.closeEmbeddedWorkbenchSlot(slot.instanceId);
                    }
                  })
              }
              .height(30)
              .padding({ left: Spacing.MD, right: Spacing.SM + 2 })
              .borderRadius(15)
              .backgroundColor(this.activeWorkbenchTab === slot.instanceId ? $r('sys.color.brand') : $r('sys.color.background_secondary'))
              .alignItems(VerticalAlign.Center)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
              .onClick(() => {
                this.runAnimated(Motion.SPRING_SNAPPY, Motion.DUR_SHORT, () => {
                  this.activeWorkbenchTab = slot.instanceId;
                });
              })
            },
            (slot: EmbedWorkbenchSlot): string => `wb_${slot.slotIdx}_${slot.instanceId}_${this.activeWorkbenchTab === slot.instanceId ? 1 : 0}`
          )

          if (isFoldableExpanded() && this.running && this.embedSlots.length === 0) {
            Row({ space: Spacing.XS + 2 }) {
              Circle({ width: 6, height: 6 })
                .fill($r('sys.color.confirm'))
              Text(this.getInstanceById(this.activeInstanceId)?.name ?? '运行中设备')
                .fontSize(FontSize.CAPTION)
                .fontWeight(this.activeWorkbenchTab === this.activeInstanceId ? FontWeight.Medium : FontWeight.Normal)
                .fontColor(this.activeWorkbenchTab === this.activeInstanceId ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
                .maxLines(1)
            }
            .height(30)
            .padding({ left: Spacing.MD, right: Spacing.MD })
            .borderRadius(15)
            .backgroundColor(this.activeWorkbenchTab === this.activeInstanceId ? $r('sys.color.brand') : $r('sys.color.background_secondary'))
            .alignItems(VerticalAlign.Center)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
            .onClick(() => {
              native.setDisplayVisible(0, true);
              this.runAnimated(Motion.SPRING_SNAPPY, Motion.DUR_SHORT, () => {
                this.activeWorkbenchTab = this.activeInstanceId;
              });
            })
          }
        }
      }
      .scrollable(ScrollDirection.Horizontal)
      .scrollBar(BarState.Off)
      .layoutWeight(1)

      if (this.isViewingWorkbenchDevice()) {
        Button({ type: ButtonType.Capsule }) {
          Row({ space: Spacing.XS }) {
            SymbolGlyph($r('sys.symbol.arrow_up_left_and_arrow_down_right'))
              .fontSize(IconSize.XS)
              .fontColor([$r('sys.color.icon_emphasize')])
            Text('全屏')
              .fontSize(FontSize.CAPTION)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_emphasize'))
          }
        }
        .height(30)
        .padding({ left: Spacing.MD, right: Spacing.MD })
        .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
        .onClick(() => {
          this.runAnimated(Motion.SPRING_SMOOTH, Motion.DUR_SHORT, () => {
            this.workbenchFullscreen = true;
          });
        })
      }
    }
    .width('100%')
    .height(42)
    .padding({ left: Spacing.LG, right: Spacing.LG })
    .backgroundColor($r('sys.color.comp_background_primary'))
    .border({ width: { bottom: 0.6 }, color: $r('sys.color.comp_divider') })
    .alignItems(VerticalAlign.Center)
  }

  @Builder
  private workbenchLiveStage() {
    Stack({ alignContent: Alignment.TopEnd }) {
      // Tablet Plan A: Isolated EmbeddedUIExtensionAbility live slots (kept mounted across tab switches)
      ForEach(
        this.embedSlots,
        (slot: EmbedWorkbenchSlot) => {
          Stack() {
            EmbeddedComponent(
              {
                bundleName: 'org.svbox.android',
                abilityName: slot.abilityName,
                parameters: {
                  'instanceId': slot.instanceId,
                  'instanceName': slot.name,
                  'resolutionKey': slot.resKey,
                }
              },
              EmbeddedType.EMBEDDED_UI_EXTENSION
            )
              .width('100%')
              .height('100%')
              .onTerminated(() => {
                this.closeEmbeddedWorkbenchSlot(slot.instanceId);
              })
              .onError(() => {
                this.handleEmbeddedSlotError(slot);
              })
          }
          .width('100%')
          .height('100%')
          .visibility(this.activeWorkbenchTab === slot.instanceId ? Visibility.Visible : Visibility.None)
        },
        (slot: EmbedWorkbenchSlot): string => `embed_${slot.slotIdx}_${slot.instanceId}`
      )

      // Foldable Expanded: Direct in-process live viewport (shares graphics context with Fusion Mode)
      if (isFoldableExpanded() && this.running && this.embedSlots.length === 0 &&
          this.activeWorkbenchTab === this.activeInstanceId) {
        Column({ space: 0 }) {
          Stack({ alignContent: Alignment.Center }) {
            XComponent({
              id: 'svbox_display_0',
              type: XComponentType.SURFACE,
              libraryname: 'entry'
            })
              .width(this.computeFoldFitW())
              .height(this.computeFoldFitH())
              .backgroundColor('#000000')
          }
          .width('100%')
          .layoutWeight(1)
          .backgroundColor('#0D0F14')
          .onAreaChange((_oldVal: Area, newVal: Area) => {
            const w: number = Number(newVal.width);
            const h: number = Number(newVal.height);
            if (w > 100 && h > 100) {
              this.foldStageW = w;
              this.foldStageH = h;
            }
          })

          if (!this.workbenchFullscreen) {
            Row({ space: Spacing.XL }) {
              Button({ type: ButtonType.Circle }) {
                SymbolGlyph($r('sys.symbol.chevron_left'))
                  .fontSize(IconSize.SM)
                  .fontColor([$r('sys.color.icon_primary')])
              }
              .width(ControlSize.BTN_SM)
              .height(ControlSize.BTN_SM)
              .backgroundColor($r('sys.color.comp_background_tertiary'))
              .onClick(() => { native.sendNavKey('back'); })

              Button({ type: ButtonType.Circle }) {
                SymbolGlyph($r('sys.symbol.house'))
                  .fontSize(IconSize.SM)
                  .fontColor([$r('sys.color.icon_primary')])
              }
              .width(ControlSize.BTN_SM)
              .height(ControlSize.BTN_SM)
              .backgroundColor($r('sys.color.comp_background_tertiary'))
              .onClick(() => { native.sendNavKey('home'); })

              Button({ type: ButtonType.Circle }) {
                SymbolGlyph($r('sys.symbol.rectangle_on_rectangle'))
                  .fontSize(IconSize.SM)
                  .fontColor([$r('sys.color.icon_primary')])
              }
              .width(ControlSize.BTN_SM)
              .height(ControlSize.BTN_SM)
              .backgroundColor($r('sys.color.comp_background_tertiary'))
              .onClick(() => { native.sendNavKey('recents'); })
            }
            .width('100%')
            .height(44)
            .justifyContent(FlexAlign.Center)
            .backgroundColor($r('sys.color.comp_background_primary'))
            .border({ width: { top: 0.6 }, color: $r('sys.color.comp_divider') })
          }
        }
        .width('100%')
        .height('100%')
      }

      // Floating Exit Fullscreen Pill when maximized
      if (this.workbenchFullscreen) {
        Button({ type: ButtonType.Capsule }) {
          Row({ space: Spacing.XS }) {
            SymbolGlyph($r('sys.symbol.arrow_down_right_and_arrow_up_left'))
              .fontSize(IconSize.XS)
              .fontColor(['#FFFFFF'])
            Text('退出全屏')
              .fontSize(FontSize.CAPTION)
              .fontWeight(FontWeight.Medium)
              .fontColor('#FFFFFF')
          }
        }
        .height(32)
        .padding({ left: Spacing.MD, right: Spacing.MD })
        .backgroundColor('#B3181C24')
        .margin({ top: this.safeTopVp + Spacing.SM, right: Spacing.MD })
        .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.94 })
        .onClick(() => {
          this.runAnimated(Motion.SPRING_SMOOTH, Motion.DUR_SHORT, () => {
            this.workbenchFullscreen = false;
          });
        })
      }
    }
    .width('100%')
    .height('100%')
    .visibility(this.isViewingWorkbenchDevice() ? Visibility.Visible : Visibility.None)
  }

  build() {
    Column({ space: 0 }) {
      // 1. Integrated HarmonyOS Title Bar (hidden during Workbench Fullscreen Maximize)
      // Anchor for Global Settings Half-Modal Sheet
      if (!this.workbenchFullscreen) {
        Row({ space: Spacing.SM }) {
          Row({ space: Spacing.SM }) {
            Stack({ alignContent: Alignment.Center }) {
              Column()
                .width(28)
                .height(28)
                .borderRadius(Radius.SM)
                .backgroundColor($r('sys.color.brand'))
              SymbolGlyph($r('sys.symbol.pad_fill'))
                .fontSize(IconSize.SM)
                .fontColor([$r('sys.color.icon_on_primary')])
            }
            Text('Android 空间')
              .fontSize(FontSize.TITLE_SM)
              .fontWeight(FontWeight.Bold)
              .fontColor($r('sys.color.font_primary'))
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })

            if (this.bp !== 'sm') {
              Text(getDeviceFormLabel())
                .fontSize(FontSize.BADGE)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_emphasize'))
                .padding({ left: Spacing.SM, right: Spacing.SM, top: 2, bottom: 2 })
                .borderRadius(Radius.BADGE)
                .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
            }
          }
          .alignItems(VerticalAlign.Center)
          .layoutWeight(1)

          if (this.running && this.bp === 'lg') {
            Row({ space: Spacing.SM }) {
              Circle({ width: 7, height: 7 })
                .fill(this.paused ? $r('sys.color.alert') : $r('sys.color.confirm'))
              Text(`${this.refreshRate}Hz · CPU ${Math.round(this.cpuPercent)}% · 内存 ${this.memMb} MB`)
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_secondary'))
            }
            .padding({ left: Spacing.MD, right: Spacing.MD, top: Spacing.XS + 1, bottom: Spacing.XS + 1 })
            .borderRadius(Radius.MD)
            .backgroundColor($r('sys.color.background_secondary'))
            .transition(Motion.pillPopTransition())
          }
        }
        .width('100%')
        .height(ControlSize.TITLE_BAR_H + (isSystemFreeformWindow() ? 0 : this.safeTopVp))
        .padding({
          top: isSystemFreeformWindow() ? 0 : this.safeTopVp,
          left: Spacing.LG,
          right: isSystemFreeformWindow() ? Math.max(152, this.decorRightAvoidVp) : Spacing.LG
        })
        .backgroundColor($r('sys.color.comp_background_primary'))
        .border({ width: { bottom: 0.6 }, color: $r('sys.color.comp_divider') })
        .alignItems(VerticalAlign.Center)
        .bindSheet($$this.showGlobalSettingsSheet, this.globalSettingsSheetBuilder(), {
          preferType: this.computeSheetType(),
          width: this.computeSheetWidth(580),
          height: this.computeSheetHeight(560),
          blurStyle: BlurStyle.COMPONENT_ULTRA_THICK,
          dragBar: false,
          showClose: false,
          shadow: ShadowStyle.OUTER_DEFAULT_LG
        })
      }

      // 1b. Integrated Workbench Tab Strip (Tablet Fullscreen Plan A & Foldable Expanded)
      if (!this.workbenchFullscreen && this.hasWorkbenchSessions()) {
        this.workbenchTabStrip()
      }

      // 2. Main Responsive Workspace (Left Rail on md/lg, Full Width on sm)
      // Anchor for Create Instance Half-Modal Sheet (permanent across all breakpoints)
      Row({ space: 0 }) {
        if (this.bp !== 'sm' && !this.workbenchFullscreen) {
          Column({ space: 0 }) {
            Stack({ alignContent: Alignment.TopStart }) {
              Column()
                .width('100%')
                .height(NAV_RAIL_ITEM_H)
                .borderRadius(Radius.MD)
                .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
                .translate({
                  y: (this.activeNav === 'devices'
                    ? 0
                    : (this.activeNav === 'wall' ? 1 : (supportsConcurrentRunning() ? 2 : 1))) *
                    (NAV_RAIL_ITEM_H + NAV_RAIL_ITEM_GAP)
                })
                .animation({ duration: Motion.DUR_SHORT, curve: Motion.SPRING_SNAPPY })

              Column({ space: NAV_RAIL_ITEM_GAP }) {
                this.navRailItem('devices', '设备', $r('sys.symbol.display'), 0)
                if (supportsConcurrentRunning()) {
                  this.navRailItem('wall', '多开墙', $r('sys.symbol.rectangle_on_rectangle'), this.wallInstanceIds.length)
                }
                this.navRailItem('apps', '应用', $r('sys.symbol.square_grid_2x2'), this.appList.length)
              }
              .width('100%')
            }
            .width('100%')

            Blank()

            Column({ space: Spacing.XS }) {
              Button({ type: ButtonType.Circle }) {
                SymbolGlyph($r('sys.symbol.gearshape'))
                  .fontSize(IconSize.MD)
                  .fontColor([$r('sys.color.icon_secondary')])
              }
              .width(ControlSize.BTN_LG)
              .height(ControlSize.BTN_LG)
              .backgroundColor(Color.Transparent)
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
              .onClick(() => {
                this.openGlobalSettingsSheet();
              })

              Text('设置')
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_tertiary'))
            }
            .alignItems(HorizontalAlign.Center)
            .padding({ bottom: Spacing.XS })
          }
          .width(this.bp === 'md' ? 72 : ControlSize.NAV_RAIL_W)
          .height('100%')
          .padding({ left: Spacing.SM, right: Spacing.SM, top: Spacing.LG, bottom: Spacing.MD })
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: { right: 0.6 }, color: $r('sys.color.comp_divider') })
        }

        // Right Workspace Canvas + Persistent Integrated Workbench Live Stage
        // Anchor for Device Settings Half-Modal Sheet
        Stack() {
          Stack() {
            if (this.activeNav === 'devices') {
              Column() {
                this.devicesWorkspace()
              }
              .width('100%')
              .height('100%')
              .transition(Motion.pageSwitchTransition())
            } else if (this.activeNav === 'wall') {
              Column() {
                MultiOpenWallView({
                  instances: this.instances,
                  wallInstanceIds: this.wallInstanceIds,
                  runningStatuses: this.daemonStatuses,
                  wallResolutionKey: this.globalSettings.wallResolutionKey,
                  wallColumns: this.globalSettings.wallColumns,
                  compactLayout: this.bp === 'sm',
                  onStartIntoWall: (inst: DeviceInstance) => {
                    this.startIntoMultiOpenWall(inst);
                  },
                  onBatchStartWall: () => {
                    this.batchStartMultiOpenWall();
                  },
                  onPopOutStandalone: (inst: DeviceInstance) => {
                    this.workbenchFullscreen = false;
                    daemonClient.removeFromWall(inst.id);
                    try {
                      native.daemonRunGuestCmdAsync(inst.id, 'wm size reset', '').catch(() => {});
                    } catch (_w) {
                    }
                    this.openEmulatorWindow(inst);
                  },
                  onHideToBackground: (inst: DeviceInstance) => {
                    this.workbenchFullscreen = false;
                    daemonClient.removeFromWall(inst.id);
                    native.daemonSetDisplayVisible(inst.id, 0, false);
                    this.showToast(`「${inst.name}」已转入后台继续运行`);
                  },
                  onStopInstance: (inst: DeviceInstance) => {
                    this.workbenchFullscreen = false;
                    this.stopInstanceById(inst);
                  },
                  onChangeWallRes: (rk: string) => {
                    const next: GlobalSettings = instanceManager.getGlobalSettings(this.getSandboxFilesDir());
                    next.wallResolutionKey = rk;
                    instanceManager.saveGlobalSettings(this.getSandboxFilesDir(), next);
                    this.globalSettings = next;
                    const wp: ResolutionPresetItem = findPresetByKey(rk);
                    for (let i: number = 0; i < this.wallInstanceIds.length; i++) {
                      const wid: string = this.wallInstanceIds[i];
                      if (daemonClient.isRunning(wid)) {
                        try {
                          native.daemonRunGuestCmdAsync(wid, `wm size ${wp.w}x${wp.h}`, '').catch(() => {});
                        } catch (_w) {
                        }
                      }
                    }
                    this.showToast(`多开墙统一分辨率已设为 ${wp.w}×${wp.h}`);
                  },
                  onChangeWallCols: (cols: number) => {
                    const next: GlobalSettings = instanceManager.getGlobalSettings(this.getSandboxFilesDir());
                    next.wallColumns = cols;
                    instanceManager.saveGlobalSettings(this.getSandboxFilesDir(), next);
                    this.globalSettings = next;
                  },
                  onFocusChange: (id: string) => {
                    this.workbenchFullscreen = id.length > 0;
                  },
                })
              }
              .width('100%')
              .height('100%')
              .transition(Motion.pageSwitchTransition())
            } else if (this.activeNav === 'apps') {
              Column() {
                this.appsWorkspace()
              }
              .width('100%')
              .height('100%')
              .transition(Motion.pageSwitchTransition())
            } else {
              Column() {
                this.mobileSettingsWorkspace()
              }
              .width('100%')
              .height('100%')
              .transition(Motion.pageSwitchTransition())
            }
          }
          .width('100%')
          .height('100%')
          .visibility(this.isViewingWorkbenchDevice() ? Visibility.None : Visibility.Visible)

          if (this.hasWorkbenchSessions()) {
            this.workbenchLiveStage()
          }
        }
        .layoutWeight(1)
        .height('100%')
        .backgroundColor($r('sys.color.background_secondary'))
        .bindSheet($$this.showDeviceSettingsSheet, this.deviceSettingsSheetBuilder(), {
          preferType: this.computeSheetType(),
          width: this.computeSheetWidth(780),
          height: this.computeSheetHeight(620),
          blurStyle: BlurStyle.COMPONENT_ULTRA_THICK,
          dragBar: false,
          showClose: false,
          shadow: ShadowStyle.OUTER_DEFAULT_LG
        })
      }
      .width('100%')
      .layoutWeight(1)
      .bindSheet($$this.showCreateSheet, this.createSheetBuilder(), {
        preferType: this.computeSheetType(),
        width: this.computeSheetWidth(680),
        height: this.computeSheetHeight(640),
        blurStyle: BlurStyle.COMPONENT_ULTRA_THICK,
        dragBar: this.bp === 'sm',
        showClose: true,
        title: { title: '新建 Android 设备', subtitle: '选择系统版本与配置方案，每台设备拥有独立存储空间' },
        shadow: ShadowStyle.OUTER_DEFAULT_LG
      })

      // 3. Bottom Bar: HarmonyOS Mobile Bottom Navigation (sm) OR Status Footer (md/lg)
      // Anchor for Backup & Restore Half-Modal Sheet
      if (!this.workbenchFullscreen) {
        if (this.bp === 'sm') {
          Row() {
            this.mobileBottomTabItem('devices', '设备', $r('sys.symbol.display'), 0, () => {
              this.switchNavAnimated('devices');
            })
            this.mobileBottomTabItem('apps', '应用', $r('sys.symbol.square_grid_2x2'), this.appList.length, () => {
              this.switchNavAnimated('apps');
            })
            this.mobileBottomTabItem('settings', '设置', $r('sys.symbol.gearshape'), 0, () => {
              this.switchNavAnimated('settings');
            })
          }
          .width('100%')
          .height(56 + this.safeBottomVp)
          .padding({ bottom: this.safeBottomVp })
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: { top: 0.6 }, color: $r('sys.color.comp_divider') })
          .bindSheet($$this.showBackupSheet, this.backupSheetBuilder(), {
            preferType: SheetType.BOTTOM,
            width: '100%',
            height: SheetSize.LARGE,
            blurStyle: BlurStyle.COMPONENT_ULTRA_THICK,
            dragBar: true,
            showClose: true,
            title: {
              title: '备份与还原',
              subtitle: this.editingInstance ? `${this.editingInstance.name} (#${this.editingInstance.index})` : ''
            },
            shadow: ShadowStyle.OUTER_DEFAULT_LG
          })
        } else {
          Row({ space: Spacing.MD }) {
            Text(`共 ${this.instances.length} 台设备 · ${this.getRunningInstanceCount() > 0 ? `${this.getRunningInstanceCount()} 台运行中` : '全部已停止'}`)
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_secondary'))

            if (this.cloningBusy) {
              Row({ space: Spacing.XS + 2 }) {
                LoadingProgress().width(14).height(14).color($r('sys.color.brand'))
                Text('正在复制设备数据...')
                  .fontSize(FontSize.MICRO)
                  .fontColor($r('sys.color.font_emphasize'))
              }
              .transition(Motion.pillPopTransition())
            } else if (this.statusText.length > 0) {
              Text(`· ${this.statusText === 'Idle' ? '就绪' : this.statusText}`)
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_tertiary'))
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
                .layoutWeight(1)
            } else {
              Blank()
            }

            if (this.bp === 'lg' && this.hostCap) {
              Text(`${formatPerfTierLabel(this.hostCap.perfTier)} · 可同时运行 ${getMaxConcurrentSlots(this.hostCap)} 台 · 安全配额 ${formatMbToGb(this.hostCap.safeMemBudgetMb)}`)
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_tertiary'))
                .maxLines(1)
            }
          }
          .width('100%')
          .height(ControlSize.FOOTER_BAR_H + this.safeBottomVp)
          .padding({ left: Spacing.LG, right: Spacing.LG, bottom: this.safeBottomVp })
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: { top: 0.6 }, color: $r('sys.color.comp_divider') })
          .alignItems(VerticalAlign.Center)
          .bindSheet($$this.showBackupSheet, this.backupSheetBuilder(), {
            preferType: SheetType.CENTER,
            width: this.computeSheetWidth(540),
            height: this.computeSheetHeight(520),
            blurStyle: BlurStyle.COMPONENT_ULTRA_THICK,
            dragBar: false,
            showClose: true,
            title: {
              title: '备份与还原',
              subtitle: this.editingInstance ? `${this.editingInstance.name} (#${this.editingInstance.index})` : ''
            },
            shadow: ShadowStyle.OUTER_DEFAULT_LG
          })
        }
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor($r('sys.color.background_secondary'))
    .onAreaChange((_oldVal: Area, newVal: Area) => {
      this.updateBreakpoint(Number(newVal.width));
    })
    .bindSheet($$this.showGmsRegisterSheet, this.gmsRegisterSheetBuilder(), {
      preferType: this.computeSheetType(),
      width: this.computeSheetWidth(900),
      height: this.computeSheetHeight(680),
      blurStyle: BlurStyle.COMPONENT_ULTRA_THICK,
      dragBar: false,
      showClose: false,
      shadow: ShadowStyle.OUTER_DEFAULT_LG
    })
  }
}
