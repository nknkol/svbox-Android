import { common, contextConstant, StartOptions, Want } from '@kit.AbilityKit';
import { BusinessError, emitter } from '@kit.BasicServicesKit';
import { display, window } from '@kit.ArkUI';
import { image } from '@kit.ImageKit';
import { statusBarManager } from '@kit.DeskTopExtensionKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import native from 'libentry.so';
import { AndroidAppItem, loadCachedAppList } from './AppWindowPrefs';
import { daemonClient, DaemonRuntimeStatus } from './DaemonClient';
import { getAppLang, tr } from './I18n';
import { TrayBridge, TrayCommand, TrayDeviceItem, TrayQuickAppItem, TraySnapshot } from './TrayBridge';
import { DeviceInstance, GlobalSettings, instanceManager } from '../model/InstanceModel';

const TAG: string = 'SvboxTray';
const PANEL_ABILITY: string = 'TrayPanelAbility';
const PANEL_INIT_HEIGHT: number = 240;
const TRAY_ICON_VP: number = 24;
const TICK_MS: number = 150;
const STATE_WRITE_ACTIVE_MS: number = 1800;
const STATE_WRITE_IDLE_MS: number = 5000;
const HEIGHT_MIN_INTERVAL_MS: number = 220;

const MENU_OPEN: string = 'open_main';
const MENU_STOP_ALL: string = 'stop_all';
const MENU_SETTINGS: string = 'open_settings';

export class StatusBarTray {
  private static inst: StatusBarTray | null = null;

  private context: common.UIAbilityContext | null = null;
  private registered: boolean = false;
  private supported: boolean = false;
  private tickTimer: number = -1;

  private iconOn: statusBarManager.StatusBarIcon | null = null;
  private iconOff: statusBarManager.StatusBarIcon | null = null;
  private iconKey: string = '';
  private menuKey: string = '';
  private hoverText: string = '';
  private lastWriteAt: number = 0;
  private lastSnapKey: string = '';
  private appliedHeight: number = PANEL_INIT_HEIGHT;
  private heightAt: number = 0;

  private readonly menuClickCb: (event: emitter.EventData) => void = (event: emitter.EventData): void => {
    this.handleMenuClick(event);
  };

  private constructor() {}

  static instance(): StatusBarTray {
    if (StatusBarTray.inst === null) {
      StatusBarTray.inst = new StatusBarTray();
    }
    return StatusBarTray.inst;
  }

  isRegistered(): boolean {
    return this.registered;
  }

  async ensureRegistered(context: common.UIAbilityContext): Promise<void> {
    if (this.registered) return;
    this.context = context;
    try {
      this.supported = await statusBarManager.isStatusBarCapabilitySupported(context);
    } catch (_e) {
      this.supported = false;
    }
    if (!this.supported) {
      hilog.info(0x0000, TAG, 'StatusBar capability unsupported on this device; PC tray disabled');
      return;
    }
    try {
      try {
        statusBarManager.removeFromStatusBar(context);
      } catch (_r) {
      }
      this.iconOff = await this.loadIcons(false);
      this.iconOn = await this.loadIcons(true);
      this.iconKey = 'off';
      const lang: string = getAppLang();
      const title: string = tr('SVBox 模拟器', 'SVBox Emulator', lang);
      const hover: string = tr('SVBox 模拟器 · 空闲', 'SVBox Emulator · Idle', lang);
      const item: statusBarManager.StatusBarItem = {
        icons: this.iconOff,
        quickOperation: {
          abilityName: PANEL_ABILITY,
          moduleName: 'entry',
          title: title,
          height: PANEL_INIT_HEIGHT,
        },
        statusBarGroupMenu: this.buildMenus(false, lang),
        hoverTips: hover,
      };
      statusBarManager.addToStatusBar(context, item);
      statusBarManager.on('rightMenuClick', this.menuClickCb);
      this.registered = true;
      TrayBridge.writePanelHeight(context.filesDir, PANEL_INIT_HEIGHT);
      this.menuKey = `off|${lang}`;
      this.hoverText = hover;
      this.writeSnapshotNow(true);
      this.startTick();
      hilog.info(0x0000, TAG, 'PC system tray registered');
    } catch (e) {
      const err: BusinessError = e as BusinessError;
      hilog.warn(0x0000, TAG, 'addToStatusBar failed: code=%{public}d msg=%{public}s',
        err.code ?? -1, err.message ?? String(e));
    }
  }

  remove(): void {
    this.stopTick();
    if (this.context === null || !this.registered) return;
    try {
      statusBarManager.off('rightMenuClick', this.menuClickCb);
      statusBarManager.removeFromStatusBar(this.context);
    } catch (e) {
      hilog.warn(0x0000, TAG, 'removeFromStatusBar failed: %{public}s', String(e));
    } finally {
      this.registered = false;
    }
  }

  openMainWindow(openNav?: string, openSettings: boolean = false): void {
    if (this.context === null) return;
    const ctx: common.UIAbilityContext = this.context;
    if (openNav && openNav.length > 0) {
      AppStorage.setOrCreate<string>('requestedNav', openNav);
      AppStorage.setOrCreate<number>('requestedNavSeq', (AppStorage.get<number>('requestedNavSeq') ?? 0) + 1);
    }
    const triggerSettings = (): void => {
      if (openSettings) {
        setTimeout((): void => {
          AppStorage.setOrCreate<number>(
            'openGlobalSettingsSeq',
            (AppStorage.get<number>('openGlobalSettingsSeq') ?? 0) + 1
          );
        }, 80);
      }
    };
    const want: Want = {
      bundleName: ctx.abilityInfo.bundleName,
      moduleName: 'entry',
      abilityName: 'EntryAbility',
      parameters: openNav ? { 'openNav': openNav, 'fromTray': true } : { 'fromTray': true },
    };
    // showAbility() is the official counterpart to hideAbility() when minimized to tray.
    // Afterwards also raise via startAbility(want) (without ATTACH_TO_STATUS_BAR_ITEM)
    // in case the window was already visible behind other desktop windows.
    ctx.showAbility().then((): void => {
      hilog.info(0x0000, TAG, 'Main window restored via showAbility()');
      ctx.startAbility(want).catch(() => {});
      triggerSettings();
    }).catch((e: BusinessError): void => {
      hilog.warn(0x0000, TAG, 'showAbility failed: code=%{public}d msg=%{public}s, trying startAbility',
        e.code ?? -1, e.message ?? String(e));
      ctx.startAbility(want).then((): void => {
        triggerSettings();
      }).catch((e2: BusinessError): void => {
        hilog.warn(0x0000, TAG, 'startAbility fallback failed: code=%{public}d msg=%{public}s',
          e2.code ?? -1, e2.message ?? String(e2));
        const win: window.Window | undefined = AppStorage.get<window.Window>('mainWindowRef');
        if (win) {
          win.showWindow().then((): void => {
            triggerSettings();
          }).catch(() => {});
        }
      });
    });
  }

  quitApplication(): void {
    hilog.warn(0x0000, TAG, 'Quit requested from PC system tray');
    AppStorage.setOrCreate<boolean>('trayQuitting', true);
    const ctx: common.UIAbilityContext | null = this.context;
    this.remove();
    try {
      native.daemonFastKillAll();
      native.fastKillContainer();
    } catch (_e) {
    }
    if (ctx !== null) {
      ctx.terminateSelf().catch(() => {});
      setTimeout((): void => {
        try {
          ctx.getApplicationContext().killAllProcesses(true).catch(() => {});
        } catch (_e) {
        }
      }, 120);
    }
  }

  private startTick(): void {
    if (this.tickTimer >= 0) return;
    this.tickTimer = setInterval((): void => {
      this.tick();
    }, TICK_MS);
  }

  private stopTick(): void {
    if (this.tickTimer >= 0) {
      clearInterval(this.tickTimer);
      this.tickTimer = -1;
    }
  }

  private tick(): void {
    if (this.context === null) return;
    const filesDir: string = this.context.filesDir;

    // 1. Consume command written by TrayPanel
    const cmd: TrayCommand | undefined = TrayBridge.takeCommand(filesDir);
    if (cmd !== undefined) {
      this.execCommand(cmd);
    }

    // 2. Sync dynamic panel height (throttled)
    const now: number = Date.now();
    if (now - this.heightAt >= HEIGHT_MIN_INTERVAL_MS) {
      const wantH: number = TrayBridge.readPanelHeight(filesDir);
      if (wantH >= 150 && wantH !== this.appliedHeight) {
        this.heightAt = now;
        try {
          statusBarManager.updateQuickOperationHeight(this.context, wantH);
          this.appliedHeight = wantH;
        } catch (_e) {
        }
      }
    }

    // 3. Periodically refresh snapshot + tray icon/hover/menu
    this.writeSnapshotNow(false);
  }

  private writeSnapshotNow(force: boolean): void {
    if (this.context === null) return;
    const filesDir: string = this.context.filesDir;
    const now: number = Date.now();
    const lang: string = getAppLang();

    let runningList: DaemonRuntimeStatus[] = [];
    try {
      runningList = daemonClient.listRunning();
    } catch (_e) {
    }
    const runMap: Map<string, DaemonRuntimeStatus> = new Map<string, DaemonRuntimeStatus>();
    let totalCpu: number = 0;
    let totalMem: number = 0;
    for (let i: number = 0; i < runningList.length; i++) {
      const r: DaemonRuntimeStatus = runningList[i];
      runMap.set(r.instanceId, r);
      totalCpu += Math.max(0, Math.round(r.appCpu));
      totalMem += Math.max(0, Math.round(r.containerRssMb));
    }

    const instances: DeviceInstance[] = instanceManager.getAll(filesDir);
    const gs: GlobalSettings = instanceManager.getGlobalSettings(filesDir);
    const devItems: TrayDeviceItem[] = [];
    let fusionRunning: boolean = false;
    let fusionSubdir: string = 'userdata14';

    for (let i: number = 0; i < instances.length && devItems.length < 6; i++) {
      const inst: DeviceInstance = instances[i];
      const runInfo: DaemonRuntimeStatus | undefined = runMap.get(inst.id);
      const isRun: boolean = runInfo !== undefined && runInfo.running;
      if (inst.id === gs.fusionDeviceId || inst.runMode === 'multiwindow') {
        fusionRunning = isRun;
        fusionSubdir = inst.dataSubdir;
      }
      devItems.push({
        id: inst.id,
        name: inst.name,
        runMode: inst.runMode,
        running: isRun,
        paused: runInfo ? runInfo.paused : false,
        wmReady: runInfo ? runInfo.wmAgentReady : false,
        fps: runInfo ? Math.round(runInfo.fps) : 0,
        memMb: runInfo ? Math.round(runInfo.containerRssMb) : 0,
      });
    }

    const quickApps: TrayQuickAppItem[] = [];
    if (fusionRunning) {
      const cached: AndroidAppItem[] = loadCachedAppList(filesDir, fusionSubdir);
      // Prefer 3rd-party apps first
      for (let i: number = 0; i < cached.length && quickApps.length < 6; i++) {
        if (!cached[i].isSystem) {
          quickApps.push({ pkg: cached[i].packageName, label: cached[i].label || cached[i].packageName });
        }
      }
      for (let i: number = 0; i < cached.length && quickApps.length < 6; i++) {
        if (cached[i].isSystem) {
          quickApps.push({ pkg: cached[i].packageName, label: cached[i].label || cached[i].packageName });
        }
      }
    }

    const runningCount: number = runningList.length;
    const anyRunning: boolean = runningCount > 0;
    this.syncIcon(anyRunning);
    this.syncMenu(anyRunning, lang);
    this.syncHover(runningCount, totalMem, lang);

    const key: string = `${lang}|${runningCount}|${devItems.map((d: TrayDeviceItem): string =>
      `${d.id}:${d.running ? 1 : 0}:${d.paused ? 1 : 0}:${d.wmReady ? 1 : 0}`
    ).join(',')}|${quickApps.length}`;
    const minInterval: number = anyRunning ? STATE_WRITE_ACTIVE_MS : STATE_WRITE_IDLE_MS;
    if (!force && key === this.lastSnapKey && now - this.lastWriteAt < minInterval) {
      return;
    }

    const snap: TraySnapshot = new TraySnapshot();
    snap.updatedAt = now;
    snap.lang = lang;
    snap.runningCount = runningCount;
    snap.totalCpuPct = Math.min(100, totalCpu);
    snap.totalMemMb = totalMem;
    snap.devices = devItems;
    snap.quickApps = quickApps;
    this.lastSnapKey = key;
    this.lastWriteAt = now;
    TrayBridge.writeState(filesDir, snap);
  }

  private execCommand(cmd: TrayCommand): void {
    if (this.context === null) return;
    hilog.info(0x0000, TAG, 'Tray cmd=%{public}s target=%{public}s', cmd.cmd, cmd.targetId);
    if (cmd.cmd === 'open_main') {
      this.openMainWindow();
      return;
    }
    if (cmd.cmd === 'open_settings') {
      this.openMainWindow('devices', true);
      return;
    }
    if (cmd.cmd === 'quit') {
      this.quitApplication();
      return;
    }
    if (cmd.cmd === 'stop_all') {
      this.stopAllRunning();
      return;
    }
    if (cmd.cmd === 'stop_device' && cmd.targetId.length > 0) {
      daemonClient.stopInstance(cmd.targetId).then(() => {
        this.writeSnapshotNow(true);
      }).catch(() => {});
      return;
    }
    if (cmd.cmd === 'toggle_pause' && cmd.targetId.length > 0) {
      const wantPaused: boolean = cmd.extra === '1';
      native.daemonSetPausedAsync(cmd.targetId, wantPaused).then(() => {
        this.writeSnapshotNow(true);
      }).catch(() => {});
      return;
    }
    if (cmd.cmd === 'start_device' && cmd.targetId.length > 0) {
      const inst: DeviceInstance | undefined = instanceManager.getById(this.context.filesDir, cmd.targetId);
      if (inst) {
        daemonClient.startForInstance(inst, this.context.tempDir, '', '', 'full').then(() => {
          this.writeSnapshotNow(true);
        }).catch(() => {});
      }
      return;
    }
    if (cmd.cmd === 'open_device' && cmd.targetId.length > 0) {
      const inst: DeviceInstance | undefined = instanceManager.getById(this.context.filesDir, cmd.targetId);
      if (!inst) return;
      if (inst.runMode === 'multiwindow') {
        this.openMainWindow('apps');
        return;
      }
      const want: Want = {
        bundleName: this.context.abilityInfo.bundleName,
        moduleName: 'entry',
        abilityName: 'EmulatorWindowAbility',
        parameters: {
          'instanceId': inst.id,
          'instanceName': inst.name,
          'resolutionKey': inst.resolutionKey,
        },
      };
      this.context.startAbility(want).catch((e: BusinessError): void => {
        hilog.warn(0x0000, TAG, 'open_device startAbility failed: code=%{public}d msg=%{public}s',
          e.code ?? -1, e.message ?? String(e));
        this.openMainWindow('devices');
      });
      return;
    }
    if (cmd.cmd === 'open_app' && cmd.targetId.length > 0) {
      const gs: GlobalSettings = instanceManager.getGlobalSettings(this.context.filesDir);
      const targetInstId: string = gs.fusionDeviceId && gs.fusionDeviceId.length > 0 ? gs.fusionDeviceId : 'inst_0';
      const want: Want = {
        bundleName: this.context.abilityInfo.bundleName,
        moduleName: 'entry',
        abilityName: 'AppWindowAbility',
        parameters: {
          'instanceId': targetInstId,
          'androidPkg': cmd.targetId,
          'androidLabel': cmd.extra.length > 0 ? cmd.extra : cmd.targetId,
        },
      };
      this.context.startAbility(want).catch((e: BusinessError): void => {
        hilog.warn(0x0000, TAG, 'open_app startAbility failed: code=%{public}d msg=%{public}s',
          e.code ?? -1, e.message ?? String(e));
      });
    }
  }

  private stopAllRunning(): void {
    const running: DaemonRuntimeStatus[] = daemonClient.listRunning();
    for (let i: number = 0; i < running.length; i++) {
      daemonClient.stopInstance(running[i].instanceId).catch(() => {});
    }
    setTimeout(() => {
      this.writeSnapshotNow(true);
    }, 300);
  }

  private syncIcon(active: boolean): void {
    if (this.context === null) return;
    const nextKey: string = active ? 'on' : 'off';
    if (nextKey === this.iconKey) return;
    const icons: statusBarManager.StatusBarIcon | null = active ? this.iconOn : this.iconOff;
    if (icons === null) return;
    try {
      statusBarManager.updateStatusBarIcon(this.context, icons);
      this.iconKey = nextKey;
    } catch (_e) {
    }
  }

  private syncHover(runningCount: number, totalMemMb: number, lang: string): void {
    if (this.context === null) return;
    const text: string = runningCount > 0
      ? tr(`SVBox 模拟器 · ${runningCount} 台运行中 (${totalMemMb} MB)`,
           `SVBox Emulator · ${runningCount} running (${totalMemMb} MB)`, lang)
      : tr('SVBox 模拟器 · 空闲', 'SVBox Emulator · Idle', lang);
    if (text === this.hoverText) return;
    const clipped: string = text.length > 100 ? text.substring(0, 100) : text;
    statusBarManager.updateStatusBarHoverTips(this.context, clipped).then((): void => {
      this.hoverText = clipped;
    }).catch(() => {});
  }

  private syncMenu(active: boolean, lang: string): void {
    if (this.context === null) return;
    const key: string = `${active ? 'on' : 'off'}|${lang}`;
    if (key === this.menuKey) return;
    try {
      statusBarManager.updateStatusBarMenu(this.context, this.buildMenus(active, lang));
      this.menuKey = key;
    } catch (_e) {
    }
  }

  private buildMenus(active: boolean, lang: string): statusBarManager.StatusBarGroupMenu[] {
    const openItem: statusBarManager.StatusBarMenuItem = {
      title: tr('打开 SVBox 模拟器', 'Open SVBox Emulator', lang),
      menuCode: MENU_OPEN,
      menuAction: { abilityName: 'EntryAbility', notifyOnly: true },
    };
    const settingsItem: statusBarManager.StatusBarMenuItem = {
      title: tr('全局设置', 'Settings', lang),
      menuCode: MENU_SETTINGS,
      menuAction: { abilityName: 'EntryAbility', notifyOnly: true },
    };
    if (active) {
      const stopAllItem: statusBarManager.StatusBarMenuItem = {
        title: tr('停止全部设备', 'Stop All Devices', lang),
        menuCode: MENU_STOP_ALL,
        menuAction: { abilityName: 'EntryAbility', notifyOnly: true },
      };
      return [[openItem], [stopAllItem, settingsItem]];
    }
    return [[openItem, settingsItem]];
  }

  private handleMenuClick(event: emitter.EventData): void {
    const match: RegExpExecArray | null = /"menuCode"\s*:\s*"([^"]+)"/.exec(JSON.stringify(event));
    const code: string = match && match.length > 1 ? match[1] : '';
    if (code === MENU_OPEN) {
      this.openMainWindow();
    } else if (code === MENU_SETTINGS) {
      this.openMainWindow('devices', true);
    } else if (code === MENU_STOP_ALL) {
      this.stopAllRunning();
    }
  }

  private static densityPixels(): number {
    try {
      return display.getDefaultDisplaySync().densityPixels;
    } catch (_e) {
      return 2;
    }
  }

  private async loadIcons(active: boolean): Promise<statusBarManager.StatusBarIcon> {
    const ctx: common.UIAbilityContext = this.context as common.UIAbilityContext;
    const blackRes: Resource = active ? $r('app.media.tray_on_black') : $r('app.media.tray_off_black');
    const whiteRes: Resource = active ? $r('app.media.tray_on_white') : $r('app.media.tray_off_white');
    const side: number = Math.round(TRAY_ICON_VP * StatusBarTray.densityPixels());
    const options: image.DecodingOptions = { desiredSize: { width: side, height: side } };
    const blackBuf: Uint8Array = ctx.resourceManager.getMediaContentSync(blackRes.id, 120);
    const whiteBuf: Uint8Array = ctx.resourceManager.getMediaContentSync(whiteRes.id, 120);
    const blackSrc: image.ImageSource = image.createImageSource(blackBuf.buffer as ArrayBuffer);
    const whiteSrc: image.ImageSource = image.createImageSource(whiteBuf.buffer as ArrayBuffer);
    const blackMap: image.PixelMap = await blackSrc.createPixelMap(options);
    const whiteMap: image.PixelMap = await whiteSrc.createPixelMap(options);
    return { white: whiteMap, black: blackMap };
  }
}
