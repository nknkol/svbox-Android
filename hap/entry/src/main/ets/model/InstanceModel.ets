import { fileIo } from '@kit.CoreFileKit';
import { buffer } from '@kit.ArkTS';
import {
  computeDpiForSize,
  findPresetByKey,
  InstanceConfig,
  instanceConfigStore,
  ResolutionPresetItem
} from '../common/AppWindowPrefs';

export interface DeviceModelPreset {
  label: string;
  brand: string;
  model: string;
}

export const DEVICE_MODEL_PRESETS: DeviceModelPreset[] = [
  { label: '默认（系统自动识别）', brand: '', model: '' },
  { label: 'Pixel 8 Pro', brand: 'Google', model: 'Pixel 8 Pro' },
  { label: 'Xiaomi 14 Pro', brand: 'Xiaomi', model: '23116PN5BC' },
  { label: 'OnePlus 12', brand: 'OnePlus', model: 'PJD110' },
  { label: 'Galaxy S24 Ultra', brand: 'samsung', model: 'SM-S9280' },
  { label: 'ROG Phone 8', brand: 'asus', model: 'ASUS_AI2401' },
];

export const DISK_SIZE_OPTIONS_GB: number[] = [8, 16, 32, 64, 128];

export function normalizeDiskLimitGb(gb: number | undefined): number {
  if (gb === 8 || gb === 16 || gb === 32 || gb === 64 || gb === 128) {
    return gb;
  }
  return 64;
}

export function normalizeBaseImageId(id: string | undefined): string {
  if (id === 'aosp14_play' || id === 'redroid14_3264' || id === 'redroid14') {
    return id;
  }
  return 'redroid14';
}

export function formatBaseImageLabel(id: string): string {
  if (id === 'redroid14_3264') return 'Redroid 14 (32/64位)';
  if (id === 'aosp14_play') return 'Android 14 官方 Play (64位)';
  return 'Redroid 14 (纯64位)';
}

export function normalizeGmsMode(mode: string | undefined, legacyEnableGms?: boolean): string {
  if (mode === 'none' || mode === 'microg' || mode === 'full') {
    return mode;
  }
  return legacyEnableGms === true ? 'full' : 'none';
}

export function formatGmsModeLabel(mode: string): string {
  if (mode === 'full') return '完整 GMS';
  if (mode === 'microg') return '轻量 microG';
  return '未启用';
}

export interface DeviceInstance {
  id: string;
  index: number;
  name: string;
  deviceType: string;      // 'phone' | 'tablet'
  androidVersion: string;  // 'Android 14'
  baseImageId: string;     // 'redroid14' | 'aosp14_play'
  dataSubdir: string;      // 'userdata14' for #0, 'instances/inst_xxx' for others
  runMode: string;         // 'emulator' | 'multiwindow'
  resolutionKey: string;
  width: number;
  height: number;
  dpi: number;
  refreshRate: number;     // 60 | 90 | 120
  gpuMode: string;         // 'vulkan' | 'gles' | 'swiftshader'
  syscallMode: string;     // 'adaptive' | 'pure_seccomp' | 'hybrid'
  arm32TranslatorMode: string; // 'auto' | 'qemu'
  profile: string;         // 'Performance' | 'Balanced' | 'Eco'
  cpuCores: number;        // 1 | 2 | 4 | 6 | 8
  memLimitMb: number;      // 1024 | 1536 | 2048 | 3072 | 4096 | 6144 | 8192
  diskLimitGb: number;     // 8 | 16 | 32 | 64 | 128
  scenario: string;        // 'normal' | 'multiopen' | 'extreme' | 'performance'
  compactDisk: boolean;
  enableAudio: boolean;
  enableRoot: boolean;
  enableGms: boolean;
  gmsMode: string;         // 'none' | 'microg' | 'full'
  useSharedApps: boolean;  // true: mount shared_apps_layer read-only
  closeAction: string;     // 'stop' | 'background' | 'ask'
  keepAlive: boolean;
  preventSleep: boolean;
  autoGamepad: boolean;
  deviceBrand: string;
  deviceModel: string;
  adbPort: number;
  createdAt: number;
  lastRunAt: number;
}

export interface CreateInstanceOptions {
  deviceType: string;      // 'phone' | 'tablet'
  androidVersion: string;  // 'Android 14'
  baseImageId?: string;    // 'redroid14' | 'aosp14_play'
  gmsMode?: string;        // 'none' | 'microg' | 'full'
  count: number;           // 1..5
  scenario: string;        // 'normal' | 'extreme' | 'performance'
  compactDisk: boolean;
  namePrefix: string;
  gpuMode: string;
  refreshRate: number;
  runMode: string;
  diskLimitGb?: number;
}

export interface GlobalSettings {
  autoBootDefault: boolean;
  batchStartIntervalSec: number;
  windowArrangeMode: string; // 'grid' | 'cascade'
  backupDir: string;
  sortBy: string;            // 'index' | 'time' | 'name'
  viewMode: string;          // 'card' | 'compact'
}

interface PersistedStateV2 {
  version: number;
  nextIndex: number;
  instances: DeviceInstance[];
  globalSettings: GlobalSettings;
}

export function defaultGlobalSettings(): GlobalSettings {
  return {
    autoBootDefault: false,
    batchStartIntervalSec: 3,
    windowArrangeMode: 'grid',
    backupDir: '/storage/Users/currentUser/Download/svbox-backups',
    sortBy: 'index',
    viewMode: 'card',
  };
}

export function normalizeCloseAction(action: string | undefined): string {
  if (action === 'background' || action === 'stop' || action === 'ask') {
    return action;
  }
  return 'stop';
}

export function formatCloseActionLabel(action: string | undefined): string {
  const norm: string = normalizeCloseAction(action);
  if (norm === 'background') return '最小化到后台挂机';
  if (norm === 'ask') return '每次关闭时询问';
  return '直接停止设备';
}

export function normalizeRefreshRate(hz: number | undefined): number {
  if (hz === 30 || hz === 45 || hz === 60 || hz === 90 || hz === 120) {
    return hz;
  }
  return 60;
}

export function cloneInstanceRecord(src: DeviceInstance): DeviceInstance {
  const resolvedGmsMode: string = normalizeGmsMode(src.gmsMode, src.enableGms);
  return {
    id: src.id,
    index: src.index,
    name: src.name,
    deviceType: src.deviceType,
    androidVersion: src.androidVersion,
    baseImageId: normalizeBaseImageId(src.baseImageId),
    dataSubdir: src.dataSubdir,
    runMode: src.runMode,
    resolutionKey: src.resolutionKey,
    width: src.width,
    height: src.height,
    dpi: src.dpi,
    refreshRate: normalizeRefreshRate(src.refreshRate),
    gpuMode: src.gpuMode,
    syscallMode: normalizeSyscallMode(src.syscallMode),
    arm32TranslatorMode: normalizeArm32TranslatorMode(src.arm32TranslatorMode),
    profile: src.profile,
    cpuCores: src.cpuCores,
    memLimitMb: src.memLimitMb,
    diskLimitGb: normalizeDiskLimitGb(src.diskLimitGb),
    scenario: src.scenario,
    compactDisk: src.compactDisk,
    enableAudio: src.enableAudio,
    enableRoot: src.enableRoot,
    enableGms: resolvedGmsMode !== 'none',
    gmsMode: resolvedGmsMode,
    useSharedApps: src.useSharedApps !== false,
    closeAction: normalizeCloseAction(src.closeAction),
    keepAlive: src.keepAlive,
    preventSleep: src.preventSleep,
    autoGamepad: src.autoGamepad,
    deviceBrand: src.deviceBrand,
    deviceModel: src.deviceModel,
    adbPort: src.adbPort,
    createdAt: src.createdAt,
    lastRunAt: src.lastRunAt,
  };
}

export function profileToCpuCores(profile: string): number {
  if (profile === 'Performance') return 8;
  if (profile === 'Eco') return 2;
  return 4;
}

export function cpuCoresToProfile(cores: number): string {
  if (cores >= 6) return 'Performance';
  if (cores <= 2) return 'Eco';
  return 'Balanced';
}

export function formatGpuModeLabel(gpuMode: string): string {
  if (gpuMode === 'vulkan') return 'Vulkan';
  if (gpuMode === 'gles') return 'OpenGL ES';
  return 'CPU 软渲';
}

export function normalizeSyscallMode(mode: string | undefined): string {
  if (mode === 'pure_seccomp' || mode === 'hybrid' || mode === 'adaptive' || mode === 'inline') {
    return mode;
  }
  return 'adaptive';
}

export function formatSyscallModeLabel(mode: string): string {
  if (mode === 'pure_seccomp') return '纯净模式';
  if (mode === 'hybrid') return '混合模式';
  if (mode === 'inline') return '原版内联';
  return '自适应';
}

export function normalizeArm32TranslatorMode(mode: string | undefined): string {
  if (mode === 'qemu' || mode === 'auto') {
    return mode;
  }
  return 'auto';
}

export function formatArm32TranslatorModeLabel(mode: string): string {
  return mode === 'qemu' ? '强制内置 QEMU' : '自动（优先外部翻译器）';
}

export function formatDiskSize(mb: number): string {
  if (mb <= 0.05) return '未初始化';
  if (mb >= 1024) {
    return `${(mb / 1024).toFixed(2)} GB`;
  }
  return `${mb.toFixed(1)} MB`;
}

class InstanceManagerStore {
  private loaded: boolean = false;
  private filePath: string = '';
  private nextIndex: number = 1;
  private instances: DeviceInstance[] = [];
  private settings: GlobalSettings = defaultGlobalSettings();

  private createDefaultPrimary(filesDir: string): DeviceInstance {
    const legacy: InstanceConfig = instanceConfigStore.get(filesDir);
    const preset: ResolutionPresetItem = findPresetByKey(legacy.resolutionKey);
    const isTablet: boolean = preset.w > preset.h;
    const now: number = Date.now();
    return {
      id: 'inst_0',
      index: 0,
      name: 'Android 14 · 默认设备',
      deviceType: isTablet ? 'tablet' : 'phone',
      androidVersion: 'Android 14',
      baseImageId: 'redroid14',
      dataSubdir: 'userdata14',
      runMode: legacy.runMode === 'emulator' ? 'emulator' : 'multiwindow',
      resolutionKey: preset.key,
      width: preset.w,
      height: preset.h,
      dpi: computeDpiForSize(preset.w, preset.h),
      refreshRate: normalizeRefreshRate(legacy.refreshRate),
      gpuMode: legacy.gpuMode,
      syscallMode: 'adaptive',
      arm32TranslatorMode: 'auto',
      profile: legacy.profile,
      cpuCores: profileToCpuCores(legacy.profile),
      memLimitMb: 4096,
      diskLimitGb: 64,
      scenario: 'normal',
      compactDisk: false,
      enableAudio: true,
      enableRoot: true,
      enableGms: false,
      gmsMode: 'none',
      useSharedApps: true,
      closeAction: 'stop',
      keepAlive: true,
      preventSleep: false,
      autoGamepad: true,
      deviceBrand: '',
      deviceModel: '',
      adbPort: 5555,
      createdAt: now,
      lastRunAt: 0,
    };
  }

  private ensureLoaded(filesDir: string): void {
    if (this.loaded && this.filePath.length > 0) return;
    if (filesDir.length === 0) return;
    this.filePath = `${filesDir}/instances_v2.json`;
    this.loaded = true;
    try {
      if (fileIo.accessSync(this.filePath)) {
        const stat: fileIo.Stat = fileIo.statSync(this.filePath);
        if (stat.size > 0 && stat.size < 2 * 1024 * 1024) {
          const f: fileIo.File = fileIo.openSync(this.filePath, fileIo.OpenMode.READ_ONLY);
          const ab: ArrayBuffer = new ArrayBuffer(stat.size);
          fileIo.readSync(f.fd, ab);
          fileIo.closeSync(f);
          const parsed: PersistedStateV2 = JSON.parse(buffer.from(ab).toString('utf-8')) as PersistedStateV2;
          if (parsed && Array.isArray(parsed.instances) && parsed.instances.length > 0) {
            this.instances = parsed.instances.map((item: DeviceInstance): DeviceInstance => cloneInstanceRecord(item));
            this.nextIndex = parsed.nextIndex > 0 ? parsed.nextIndex : parsed.instances.length;
            if (parsed.globalSettings) {
              const def: GlobalSettings = defaultGlobalSettings();
              this.settings = {
                autoBootDefault: parsed.globalSettings.autoBootDefault ?? def.autoBootDefault,
                batchStartIntervalSec: parsed.globalSettings.batchStartIntervalSec ?? def.batchStartIntervalSec,
                windowArrangeMode: parsed.globalSettings.windowArrangeMode ?? def.windowArrangeMode,
                backupDir: parsed.globalSettings.backupDir ?? def.backupDir,
                sortBy: parsed.globalSettings.sortBy ?? def.sortBy,
                viewMode: parsed.globalSettings.viewMode ?? def.viewMode,
              };
            }
            return;
          }
        }
      }
    } catch (_e) {
    }
    this.instances = [this.createDefaultPrimary(filesDir)];
    this.nextIndex = 1;
    this.settings = defaultGlobalSettings();
    this.persist();
  }

  private persist(): void {
    if (this.filePath.length === 0) return;
    try {
      const payload: PersistedStateV2 = {
        version: 2,
        nextIndex: this.nextIndex,
        instances: this.instances,
        globalSettings: this.settings,
      };
      const f: fileIo.File = fileIo.openSync(
        this.filePath,
        fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC | fileIo.OpenMode.WRITE_ONLY
      );
      fileIo.writeSync(f.fd, JSON.stringify(payload));
      fileIo.closeSync(f);
    } catch (_e) {
    }
  }

  public getAll(filesDir: string): DeviceInstance[] {
    this.ensureLoaded(filesDir);
    const out: DeviceInstance[] = [];
    for (let i: number = 0; i < this.instances.length; i++) {
      out.push(cloneInstanceRecord(this.instances[i]));
    }
    return out;
  }

  public getSorted(filesDir: string, sortBy: string): DeviceInstance[] {
    const list: DeviceInstance[] = this.getAll(filesDir);
    list.sort((a: DeviceInstance, b: DeviceInstance): number => {
      if (sortBy === 'name') {
        return a.name.localeCompare(b.name);
      }
      if (sortBy === 'time') {
        return b.createdAt - a.createdAt;
      }
      return a.index - b.index;
    });
    return list;
  }

  public reloadFromDisk(filesDir: string): void {
    this.loaded = false;
    this.ensureLoaded(filesDir);
  }

  public getFreshById(filesDir: string, id: string): DeviceInstance | undefined {
    this.reloadFromDisk(filesDir);
    return this.getById(filesDir, id);
  }

  private allocateAdbPort(): number {
    let port: number = 5555;
    for (let attempt: number = 0; attempt < 200; attempt++) {
      let used: boolean = false;
      for (let i: number = 0; i < this.instances.length; i++) {
        if (this.instances[i].adbPort === port) {
          used = true;
          break;
        }
      }
      if (!used) return port;
      port += 1;
    }
    return 5555 + this.instances.length;
  }

  public getById(filesDir: string, id: string): DeviceInstance | undefined {
    this.ensureLoaded(filesDir);
    for (let i: number = 0; i < this.instances.length; i++) {
      if (this.instances[i].id === id) {
        return cloneInstanceRecord(this.instances[i]);
      }
    }
    return undefined;
  }

  public createInstances(filesDir: string, opts: CreateInstanceOptions): DeviceInstance[] {
    this.ensureLoaded(filesDir);
    const created: DeviceInstance[] = [];
    const total: number = Math.max(1, Math.min(5, opts.count));
    const isTablet: boolean = opts.deviceType === 'tablet';
    const isLowSpec: boolean = opts.scenario === 'extreme' || opts.scenario === 'multiopen';
    const resKey: string = isLowSpec
      ? (isTablet ? '960x540' : '540x960')
      : (isTablet ? '1600x900' : '720x1280');
    const w: number = isLowSpec ? (isTablet ? 960 : 540) : (isTablet ? 1600 : 720);
    const h: number = isLowSpec ? (isTablet ? 540 : 960) : (isTablet ? 900 : 1280);
    const dpi: number = isLowSpec ? 240 : (isTablet ? 280 : 320);
    let profile: string = 'Balanced';
    let cpuCores: number = 4;
    let memMb: number = 4096;
    let hz: number = normalizeRefreshRate(opts.refreshRate);
    if (opts.scenario === 'extreme') {
      profile = 'Eco';
      cpuCores = 1;
      memMb = 1536;
      hz = 30;
    } else if (opts.scenario === 'multiopen') {
      profile = 'Eco';
      cpuCores = 2;
      memMb = 2048;
      hz = 30;
    } else if (opts.scenario === 'performance') {
      profile = 'Performance';
      cpuCores = 8;
      memMb = 6144;
    }
    const baseName: string = opts.namePrefix.trim().length > 0
      ? opts.namePrefix.trim()
      : (isTablet ? 'Android 14 · 平板设备' : 'Android 14 · 手机设备');

    const baseImageId: string = normalizeBaseImageId(opts.baseImageId);
    const resolvedGmsMode: string = normalizeGmsMode(opts.gmsMode, false);

    for (let i: number = 0; i < total; i++) {
      const idx: number = this.nextIndex;
      this.nextIndex += 1;
      const now: number = Date.now() + i;
      const id: string = `inst_${now}_${idx}`;
      const inst: DeviceInstance = {
        id: id,
        index: idx,
        name: total > 1 ? `${baseName} #${idx}` : `${baseName} ${idx}`,
        deviceType: opts.deviceType,
        androidVersion: opts.androidVersion,
        baseImageId: baseImageId,
        dataSubdir: `instances/${id}`,
        runMode: opts.runMode,
        resolutionKey: resKey,
        width: w,
        height: h,
        dpi: dpi,
        refreshRate: hz,
        gpuMode: opts.gpuMode,
        syscallMode: 'adaptive',
        arm32TranslatorMode: 'auto',
        profile: profile,
        cpuCores: cpuCores,
        memLimitMb: memMb,
        diskLimitGb: normalizeDiskLimitGb(opts.diskLimitGb),
        scenario: opts.scenario,
        compactDisk: opts.compactDisk,
        enableAudio: true,
        enableRoot: true,
        enableGms: resolvedGmsMode !== 'none',
        gmsMode: resolvedGmsMode,
        useSharedApps: true,
        closeAction: 'stop',
        keepAlive: true,
        preventSleep: false,
        autoGamepad: true,
        deviceBrand: '',
        deviceModel: '',
        adbPort: this.allocateAdbPort(),
        createdAt: now,
        lastRunAt: 0,
      };
      this.instances.push(inst);
      created.push(cloneInstanceRecord(inst));
    }
    this.persist();
    return created;
  }

  public addClonedInstance(filesDir: string, src: DeviceInstance): DeviceInstance {
    this.ensureLoaded(filesDir);
    const idx: number = this.nextIndex;
    this.nextIndex += 1;
    const now: number = Date.now();
    const id: string = `inst_${now}_${idx}`;
    const copy: DeviceInstance = cloneInstanceRecord(src);
    copy.id = id;
    copy.index = idx;
    copy.name = `${src.name} 副本`;
    copy.dataSubdir = `instances/${id}`;
    copy.adbPort = this.allocateAdbPort();
    copy.createdAt = now;
    copy.lastRunAt = 0;
    this.instances.push(copy);
    this.persist();
    return cloneInstanceRecord(copy);
  }

  public updateInstance(filesDir: string, updated: DeviceInstance): void {
    this.ensureLoaded(filesDir);
    for (let i: number = 0; i < this.instances.length; i++) {
      if (this.instances[i].id === updated.id) {
        this.instances[i] = cloneInstanceRecord(updated);
        if (updated.id === 'inst_0') {
          instanceConfigStore.save(filesDir, {
            runMode: updated.runMode,
            resolutionKey: updated.resolutionKey,
            refreshRate: updated.refreshRate,
            gpuMode: updated.gpuMode,
            profile: updated.profile,
          });
        }
        this.persist();
        return;
      }
    }
  }

  public renameInstance(filesDir: string, id: string, newName: string): void {
    const trimmed: string = newName.trim();
    if (trimmed.length === 0) return;
    this.ensureLoaded(filesDir);
    for (let i: number = 0; i < this.instances.length; i++) {
      if (this.instances[i].id === id) {
        this.instances[i].name = trimmed.substring(0, 40);
        this.persist();
        return;
      }
    }
  }

  public markLastRun(filesDir: string, id: string): void {
    this.ensureLoaded(filesDir);
    for (let i: number = 0; i < this.instances.length; i++) {
      if (this.instances[i].id === id) {
        this.instances[i].lastRunAt = Date.now();
        this.persist();
        return;
      }
    }
  }

  public deleteInstance(filesDir: string, id: string): boolean {
    this.ensureLoaded(filesDir);
    if (this.instances.length <= 1) {
      return false;
    }
    const next: DeviceInstance[] = [];
    let removed: boolean = false;
    for (let i: number = 0; i < this.instances.length; i++) {
      if (this.instances[i].id === id) {
        removed = true;
      } else {
        next.push(this.instances[i]);
      }
    }
    if (removed) {
      this.instances = next;
      this.persist();
    }
    return removed;
  }

  public getGlobalSettings(filesDir: string): GlobalSettings {
    this.ensureLoaded(filesDir);
    return {
      autoBootDefault: this.settings.autoBootDefault,
      batchStartIntervalSec: this.settings.batchStartIntervalSec,
      windowArrangeMode: this.settings.windowArrangeMode,
      backupDir: this.settings.backupDir,
      sortBy: this.settings.sortBy,
      viewMode: this.settings.viewMode,
    };
  }

  public saveGlobalSettings(filesDir: string, next: GlobalSettings): void {
    this.ensureLoaded(filesDir);
    this.settings = {
      autoBootDefault: next.autoBootDefault,
      batchStartIntervalSec: next.batchStartIntervalSec,
      windowArrangeMode: next.windowArrangeMode,
      backupDir: next.backupDir,
      sortBy: next.sortBy,
      viewMode: next.viewMode,
    };
    this.persist();
  }
}

export const instanceManager: InstanceManagerStore = new InstanceManagerStore();
