import { AbilityConstant, Configuration, ConfigurationConstant, UIAbility, Want } from '@kit.AbilityKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { KeyboardAvoidMode, promptAction, window } from '@kit.ArkUI';
import native, { RuntimeStatus } from 'libentry.so';
import { findPresetByKey, InstanceConfig, instanceConfigStore, ResolutionPresetItem } from '../common/AppWindowPrefs';
import { getDeviceFormFactor, isPcDevice, supportsConcurrentRunning } from '../common/DeviceProfile';
import {
  applyImmersiveDecor,
  registerSlotWindow,
  snapWindowToStageAspect,
  unregisterSlotWindow,
  updateDecorButtonTheme
} from '../common/WindowHelper';
import { hostImeManager } from '../common/HostImeController';
import { DeviceInstance, instanceManager, normalizeCloseAction } from '../model/InstanceModel';

const TAG: string = 'SvboxEmuWin';
const EMU_TOP_BAR_VP: number = 40;

export default class EmulatorWindowAbility extends UIAbility {
  private localStorage: LocalStorage = new LocalStorage();
  private mainWindow: window.Window | undefined = undefined;
  private initialPresetW: number = 720;
  private initialPresetH: number = 1280;
  private closePromptBusy: boolean = false;
  private allowCloseDirectly: boolean = false;

  private getCurrentInstanceId(): string {
    const id: string | undefined = this.localStorage.get<string>('emuInstanceId');
    return id && id.length > 0 ? id : 'inst_0';
  }

  private resolveCloseAction(): string {
    try {
      const inst: DeviceInstance | undefined = instanceManager.getFreshById(
        this.context.filesDir,
        this.getCurrentInstanceId()
      );
      if (inst) {
        return normalizeCloseAction(inst.closeAction);
      }
    } catch (_e) {
    }
    return 'stop';
  }

  private async handleWindowWillClose(win: window.Window): Promise<boolean> {
    if (this.allowCloseDirectly || !supportsConcurrentRunning()) {
      return false;
    }
    let st: RuntimeStatus | undefined = undefined;
    try {
      st = native.getStatus(false);
    } catch (_e) {
    }
    if (!st || !st.running || native.isStopRequestedByCtrl()) {
      return false;
    }

    const action: string = this.resolveCloseAction();
    if (action === 'background') {
      try {
        native.setDisplayVisible(0, false);
        await win.minimize();
      } catch (_e) {
      }
      return true;
    }
    if (action === 'stop') {
      this.allowCloseDirectly = true;
      try {
        await native.stopContainerAsync();
      } catch (_e) {
        try {
          native.fastKillContainer();
        } catch (_e2) {
        }
      }
      return false;
    }

    // action === 'ask'
    if (this.closePromptBusy) {
      return true;
    }
    this.closePromptBusy = true;
    try {
      const title: string = this.localStorage.get<string>('emuInstanceName') ?? '当前设备';
      const resp: promptAction.ShowDialogSuccessResponse = await win.getUIContext().getPromptAction().showDialog({
        title: `关闭「${title}」`,
        message: '选择关闭窗口后的行为（可在设备设置中修改此设备的默认关闭动作）',
        buttons: [
          { text: '后台挂机', color: '#0A59F7' },
          { text: '停止设备', color: '#E84026' },
          { text: '取消', color: '#666666' },
        ],
      });
      if (resp.index === 0) {
        try {
          native.setDisplayVisible(0, false);
          await win.minimize();
        } catch (_e) {
        }
        return true;
      }
      if (resp.index === 1) {
        this.allowCloseDirectly = true;
        try {
          await native.stopContainerAsync();
        } catch (_e) {
          try {
            native.fastKillContainer();
          } catch (_e2) {
          }
        }
        return false;
      }
      return true;
    } catch (_e) {
      return true;
    } finally {
      this.closePromptBusy = false;
    }
  }

  private applyWant(want: Want): void {
    const params = want.parameters;
    const resKey: string = params && typeof params['resolutionKey'] === 'string'
      ? (params['resolutionKey'] as string) : '';
    const instName: string = params && typeof params['instanceName'] === 'string'
      ? (params['instanceName'] as string) : '';
    const instId: string = params && typeof params['instanceId'] === 'string'
      ? (params['instanceId'] as string) : '';
    if (resKey.length > 0) {
      this.localStorage.setOrCreate<string>('emuResKey', resKey);
    }
    if (instName.length > 0) {
      this.localStorage.setOrCreate<string>('emuInstanceName', instName);
    }
    if (instId.length > 0) {
      this.localStorage.setOrCreate<string>('emuInstanceId', instId);
    }
    this.localStorage.setOrCreate<string>('sandboxTempDir', this.context.tempDir);
    this.localStorage.setOrCreate<string>('sandboxFilesDir', this.context.filesDir);
  }

  private updateWindowMetrics(win: window.Window): void {
    try {
      const ws: window.WindowStatusType = win.getWindowStatus();
      this.localStorage.setOrCreate<number>('emuWinStatus', ws);
    } catch (_e) {
    }
    try {
      const uiCtx = win.getUIContext();
      const sysArea: window.AvoidArea = win.getWindowAvoidArea(window.AvoidAreaType.TYPE_SYSTEM);
      const navArea: window.AvoidArea = win.getWindowAvoidArea(window.AvoidAreaType.TYPE_NAVIGATION_INDICATOR);
      const topVp: number = uiCtx.px2vp(sysArea.topRect.height);
      const bottomVp: number = uiCtx.px2vp(Math.max(sysArea.bottomRect.height, navArea.bottomRect.height));
      this.localStorage.setOrCreate<number>('safeTopVp', topVp > 0 ? Math.ceil(topVp) : 0);
      this.localStorage.setOrCreate<number>('safeBottomVp', bottomVp > 0 ? Math.ceil(bottomVp) : 0);
    } catch (_e) {
    }
  }

  private isWindowFreeform(): boolean {
    if (isPcDevice()) return true;
    const ws: number | undefined = this.localStorage.get<number>('emuWinStatus');
    return ws === window.WindowStatusType.FLOATING || ws === window.WindowStatusType.MAXIMIZE;
  }

  private async lockEmulatorAspect(win: window.Window, dispW: number, dispH: number, resizeNow: boolean): Promise<void> {
    if (getDeviceFormFactor() === 'phone' || !this.isWindowFreeform()) return;
    const isLand: boolean = dispW > dispH;
    const targetW: number | undefined = resizeNow ? (isLand ? 1480 : 760) : undefined;
    await snapWindowToStageAspect(win, dispW, dispH, EMU_TOP_BAR_VP, undefined, targetW);
  }

  onConfigurationUpdate(newConfig: Configuration): void {
    const isDark: boolean = newConfig.colorMode === ConfigurationConstant.ColorMode.COLOR_MODE_DARK;
    updateDecorButtonTheme(this.mainWindow, isDark);
  }

  onCreate(want: Want, _launchParam: AbilityConstant.LaunchParam): void {
    hilog.info(0x0000, TAG, 'EmulatorWindowAbility onCreate');
    this.applyWant(want);
  }

  onNewWant(want: Want, _launchParam: AbilityConstant.LaunchParam): void {
    hilog.info(0x0000, TAG, 'EmulatorWindowAbility onNewWant');
    this.applyWant(want);
    try {
      if (this.mainWindow) {
        this.mainWindow.showWindow().catch(() => {});
      }
      native.setDisplayVisible(0, true);
      native.notifyWindowActive(0, true);
      hostImeManager.setWindowActive(0, true);
      if (native.isWmAgentReady()) {
        native.wmRpcAsync('FOCUS_DISPLAY 0');
      }
    } catch (_e) {
    }
  }

  onForeground(): void {
    try {
      native.notifyWindowActive(0, true);
      hostImeManager.setWindowActive(0, true);
      if (native.isWmAgentReady()) {
        native.wmRpcAsync('FOCUS_DISPLAY 0');
      }
    } catch (_e) {
    }
  }

  onBackground(): void {
    try {
      hostImeManager.setWindowActive(0, false);
      native.notifyWindowActive(0, false);
      native.setDisplayVisible(0, false);
    } catch (_e) {
    }
  }

  onWindowStageCreate(windowStage: window.WindowStage): void {
    try {
      const win: window.Window = windowStage.getMainWindowSync();
      this.mainWindow = win;
      registerSlotWindow(0, win);
      hostImeManager.registerWindow(0, win, EMU_TOP_BAR_VP);

      const cfg: InstanceConfig = instanceConfigStore.get(this.context.filesDir);
      const reqKey: string = this.localStorage.get<string>('emuResKey') ?? cfg.resolutionKey;
      const preset: ResolutionPresetItem = findPresetByKey(reqKey);
      this.initialPresetW = preset.w;
      this.initialPresetH = preset.h;
      const isDarkInit: boolean = this.context.config.colorMode === ConfigurationConstant.ColorMode.COLOR_MODE_DARK;
      if (!isPcDevice()) {
        win.setWindowLayoutFullScreen(true).catch(() => {});
      }
      applyImmersiveDecor(win, EMU_TOP_BAR_VP, isDarkInit);

      const props: window.WindowProperties = win.getWindowProperties();
      this.localStorage.setOrCreate<number>('winPxW', props.windowRect.width);
      this.localStorage.setOrCreate<number>('winPxH', props.windowRect.height);
      this.localStorage.setOrCreate<number>('decorRightAvoidVp', 124);
      win.on('windowSizeChange', (sz: window.Size) => {
        this.localStorage.setOrCreate<number>('winPxW', sz.width);
        this.localStorage.setOrCreate<number>('winPxH', sz.height);
      });
      win.on('windowEvent', (ev: window.WindowEventType) => {
        if (ev === window.WindowEventType.WINDOW_ACTIVE) {
          try {
            native.notifyWindowActive(0, true);
          } catch (_e) {
          }
          hostImeManager.setWindowActive(0, true);
        } else if (ev === window.WindowEventType.WINDOW_INACTIVE) {
          try {
            native.notifyWindowActive(0, false);
          } catch (_e) {
          }
          hostImeManager.setWindowActive(0, false);
        }
      });
      try {
        win.on('windowWillClose', (): Promise<boolean> => {
          return this.handleWindowWillClose(win);
        });
      } catch (wErr) {
        hilog.warn(0x0000, TAG, 'windowWillClose registration skipped: %{public}s', String(wErr));
      }
    } catch (err) {
      hilog.error(0x0000, TAG, 'windowStage setup error: %{public}s', String(err));
    }

    windowStage.loadContent('pages/EmulatorWindowPage', this.localStorage, (err) => {
      if (err.code) {
        hilog.error(0x0000, TAG, 'Failed to load EmulatorWindowPage: %{public}s', JSON.stringify(err));
        return;
      }
      if (!this.mainWindow) return;
      try {
        this.mainWindow.getUIContext().setKeyboardAvoidMode(KeyboardAvoidMode.RESIZE);
      } catch (_e) {
      }
      const isDark: boolean = this.context.config.colorMode === ConfigurationConstant.ColorMode.COLOR_MODE_DARK;
      const rightAvoid: number = applyImmersiveDecor(this.mainWindow, EMU_TOP_BAR_VP, isDark);
      this.localStorage.setOrCreate<number>('decorRightAvoidVp', rightAvoid);
      this.updateWindowMetrics(this.mainWindow);
      try {
        this.mainWindow.on('avoidAreaChange', () => {
          if (this.mainWindow) this.updateWindowMetrics(this.mainWindow);
        });
      } catch (_e) {
      }
      try {
        this.mainWindow.on('windowStatusChange', (ws: window.WindowStatusType) => {
          this.localStorage.setOrCreate<number>('emuWinStatus', ws);
          if (this.mainWindow) this.updateWindowMetrics(this.mainWindow);
        });
      } catch (_e) {
      }
      // Re-apply aspect lock with exact UIContext vp2px(40) once content is loaded (freeform only)
      this.lockEmulatorAspect(this.mainWindow, this.initialPresetW, this.initialPresetH, true);
      const title: string = this.localStorage.get<string>('emuInstanceName') ?? 'Android 14 · 默认设备';
      try {
        this.mainWindow.setWindowTitle(title);
        this.context.setMissionLabel(title);
      } catch (_e) {
      }
    });
  }

  onDestroy(): void {
    hilog.info(0x0000, TAG, 'EmulatorWindowAbility onDestroy');
    hostImeManager.unregisterWindow(0);
    unregisterSlotWindow(0);
    try {
      native.setDisplayVisible(0, false);
      if (supportsConcurrentRunning()) {
        const st: RuntimeStatus = native.getStatus(false);
        if (st.running) {
          native.fastKillContainer();
        }
      }
    } catch (_e) {
    }
  }
}
