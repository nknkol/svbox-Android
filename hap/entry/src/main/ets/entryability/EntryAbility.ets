import { AbilityConstant, Configuration, ConfigurationConstant, UIAbility, Want } from '@kit.AbilityKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { display, window } from '@kit.ArkUI';
import native from 'libentry.so';
import { applyImmersiveDecor, updateDecorButtonTheme } from '../common/WindowHelper';
import { isPcDevice } from '../common/DeviceProfile';
import { initAppLang } from '../common/I18n';
import { StatusBarTray } from '../common/StatusBarTray';
import {
  activatePersistedFolders,
  isPermissionGranted,
  requestClipboardPermission,
  requestMediaHardwarePermissions,
  requestPublicDirPermissions
} from '../common/UserDirHelper';
import { setHostClipboardForeground } from '../common/InputBridgeHelper';
import {
  handleIncomingHarmonyShare,
  registerActiveBridgeContext,
  registerPrimaryBridgeContext
} from '../common/ShareAndSafBridge';
import { GlobalSettings, instanceManager } from '../model/InstanceModel';

const TAG = 'SvboxAndroid';

export default class EntryAbility extends UIAbility {
  private mainWindow: window.Window | undefined = undefined;

  private updateAvoidArea(win: window.Window): void {
    try {
      const uiCtx = win.getUIContext();
      const sysArea: window.AvoidArea = win.getWindowAvoidArea(window.AvoidAreaType.TYPE_SYSTEM);
      const navArea: window.AvoidArea = win.getWindowAvoidArea(window.AvoidAreaType.TYPE_NAVIGATION_INDICATOR);
      const topVp: number = uiCtx.px2vp(sysArea.topRect.height);
      const bottomVp: number = uiCtx.px2vp(Math.max(sysArea.bottomRect.height, navArea.bottomRect.height));
      AppStorage.setOrCreate<number>('safeTopVp', topVp > 0 ? Math.ceil(topVp) : 0);
      AppStorage.setOrCreate<number>('safeBottomVp', bottomVp > 0 ? Math.ceil(bottomVp) : 0);
    } catch (_e) {
    }
  }

  private updateWindowMetrics(win: window.Window): void {
    try {
      const props: window.WindowProperties = win.getWindowProperties();
      const uiCtx = win.getUIContext();
      const wVp: number = uiCtx.px2vp(props.windowRect.width);
      const hVp: number = uiCtx.px2vp(props.windowRect.height);
      if (wVp > 0) AppStorage.setOrCreate<number>('winWidthVp', Math.round(wVp));
      if (hVp > 0) AppStorage.setOrCreate<number>('winHeightVp', Math.round(hVp));
    } catch (_e) {
    }
  }

  private updateDisplayMetrics(): void {
    try {
      const defDisp: display.Display = display.getDefaultDisplaySync();
      if (defDisp.width > 0 && defDisp.height > 0) {
        AppStorage.setOrCreate<number>('nativeScreenW', defDisp.width);
        AppStorage.setOrCreate<number>('nativeScreenH', defDisp.height);
      }
      if (display.isFoldable()) {
        const st: display.FoldStatus = display.getFoldStatus();
        AppStorage.setOrCreate<number>('foldStatus', st);
      }
    } catch (_e) {
    }
  }

  private applyWant(want: Want, _isNewWant: boolean): void {
    if (want && want.action === 'ohos.want.action.sendData') {
      handleIncomingHarmonyShare(this.context, this.context.filesDir, want).catch(() => {});
      return;
    }
    const rawOpenNav: Object | undefined = want.parameters ? want.parameters['openNav'] : undefined;
    if (typeof rawOpenNav === 'string' && (rawOpenNav === 'wall' || rawOpenNav === 'apps' || rawOpenNav === 'devices')) {
      AppStorage.setOrCreate<string>('requestedNav', rawOpenNav);
      AppStorage.setOrCreate<number>('requestedNavSeq', (AppStorage.get<number>('requestedNavSeq') ?? 0) + 1);
    }
  }

  onCreate(want: Want, _launchParam: AbilityConstant.LaunchParam): void {
    hilog.info(0x0000, TAG, 'EntryAbility onCreate');
    registerPrimaryBridgeContext(this.context);
    try {
      native.setSandboxFiles(this.context.filesDir);
    } catch (_e) {
    }
    AppStorage.setOrCreate<string>('sandboxTempDir', this.context.tempDir);
    AppStorage.setOrCreate<string>('sandboxFilesDir', this.context.filesDir);
    AppStorage.setOrCreate<number>('launchSeq', 0);
    AppStorage.setOrCreate<number>('safeTopVp', 0);
    AppStorage.setOrCreate<number>('safeBottomVp', 0);
    AppStorage.setOrCreate<number>('windowStatusType', window.WindowStatusType.UNDEFINED);
    AppStorage.setOrCreate<number>('foldStatus', display.FoldStatus.FOLD_STATUS_UNKNOWN);
    this.updateDisplayMetrics();
    try {
      if (display.isFoldable()) {
        display.on('foldStatusChange', (st: display.FoldStatus) => {
          AppStorage.setOrCreate<number>('foldStatus', st);
          this.updateDisplayMetrics();
        });
      }
    } catch (_e) {
    }
    const isDark: boolean = this.context.config.colorMode === ConfigurationConstant.ColorMode.COLOR_MODE_DARK;
    AppStorage.setOrCreate<boolean>('isDarkMode', isDark);
    try {
      const gs: GlobalSettings = instanceManager.getGlobalSettings(this.context.filesDir);
      initAppLang(gs.language);
    } catch (_e) {
      initAppLang('auto');
    }
    try {
      const reaped: number = native.reapOrphans(this.context.filesDir);
      if (reaped > 0) {
        hilog.warn(0x0000, TAG, 'EntryAbility onCreate: reaped %{public}d orphan container processes', reaped);
      }
    } catch (_e) {
    }
    this.applyWant(want, false);
  }

  onConfigurationUpdate(newConfig: Configuration): void {
    const isDark: boolean = newConfig.colorMode === ConfigurationConstant.ColorMode.COLOR_MODE_DARK;
    AppStorage.setOrCreate<boolean>('isDarkMode', isDark);
    updateDecorButtonTheme(this.mainWindow, isDark);
    try {
      const gs: GlobalSettings = instanceManager.getGlobalSettings(this.context.filesDir);
      initAppLang(gs.language);
    } catch (_e) {
    }
  }

  onNewWant(want: Want, _launchParam: AbilityConstant.LaunchParam): void {
    hilog.info(0x0000, TAG, 'EntryAbility onNewWant');
    this.applyWant(want, true);
  }

  onForeground(): void {
    registerActiveBridgeContext(this.context);
    AppStorage.setOrCreate<boolean>('entryForeground', true);
    setHostClipboardForeground(true);
  }

  onBackground(): void {
    AppStorage.setOrCreate<boolean>('entryForeground', false);
    setHostClipboardForeground(false);
  }

  onDestroy(): void {
    hilog.warn(0x0000, TAG, 'EntryAbility onDestroy -> removing tray & fast-killing all container daemons cleanly');
    StatusBarTray.instance().remove();
    try {
      native.daemonFastKillAll();
      native.fastKillContainer();
    } catch (_e) {
    }
    try {
      this.context.getApplicationContext().killAllProcesses(true).catch(() => {});
    } catch (_e) {
    }
  }

  onWindowStageCreate(windowStage: window.WindowStage): void {
    try {
      this.mainWindow = windowStage.getMainWindowSync();
      AppStorage.setOrCreate<window.Window>('mainWindowRef', this.mainWindow);
      this.mainWindow.on('windowEvent', (ev: window.WindowEventType) => {
        if (ev === window.WindowEventType.WINDOW_ACTIVE) {
          AppStorage.setOrCreate<boolean>('entryForeground', true);
        } else if (ev === window.WindowEventType.WINDOW_INACTIVE) {
          AppStorage.setOrCreate<boolean>('entryForeground', false);
        }
      });
    } catch (e) {
      hilog.error(0x0000, TAG, 'getMainWindowSync failed: %{public}s', String(e));
    }
    try {
      windowStage.on('windowStageClose', (): boolean => {
        const quitting: boolean = AppStorage.get<boolean>('trayQuitting') === true;
        if (quitting || !StatusBarTray.instance().isRegistered()) {
          return false;
        }
        try {
          const gs: GlobalSettings = instanceManager.getGlobalSettings(this.context.filesDir);
          if (gs.minimizeToTrayOnClose === false) {
            return false;
          }
        } catch (_e) {
        }
        this.context.hideAbility().catch(() => {});
        return true;
      });
    } catch (e) {
      hilog.warn(0x0000, TAG, 'windowStageClose hook skipped: %{public}s', String(e));
    }
    windowStage.loadContent('pages/Index', (err) => {
      if (err.code) {
        hilog.error(0x0000, TAG, 'Failed to load Index: %{public}s', JSON.stringify(err));
        return;
      }
      if (isPcDevice()) {
        StatusBarTray.instance().ensureRegistered(this.context).catch(() => {});
      }
      requestPublicDirPermissions(this.context)
        .catch(() => false)
        .finally(() => {
          const reqMedia = (): void => {
            requestMediaHardwarePermissions(this.context).catch(() => false);
          };
          if (!isPermissionGranted('ohos.permission.READ_PASTEBOARD')) {
            requestClipboardPermission(this.context, false).catch(() => false).finally(reqMedia);
          } else {
            reqMedia();
          }
        });
      try {
        const gs: GlobalSettings = instanceManager.getGlobalSettings(this.context.filesDir);
        if (gs.customMounts && gs.customMounts.length > 0) {
          activatePersistedFolders(gs.customMounts).catch(() => {});
        }
      } catch (_e) {
      }
      if (this.mainWindow) {
        if (!isPcDevice()) {
          this.mainWindow.setWindowLayoutFullScreen(true).catch(() => {});
        }
        const isDark: boolean = this.context.config.colorMode === ConfigurationConstant.ColorMode.COLOR_MODE_DARK;
        const rightAvoid: number = applyImmersiveDecor(this.mainWindow, 48, isDark);
        AppStorage.setOrCreate<number>('mainDecorRightAvoidVp', rightAvoid);
        this.updateAvoidArea(this.mainWindow);
        this.updateWindowMetrics(this.mainWindow);
        try {
          const ws: window.WindowStatusType = this.mainWindow.getWindowStatus();
          AppStorage.setOrCreate<number>('windowStatusType', ws);
        } catch (_e) {
        }
        try {
          this.mainWindow.on('avoidAreaChange', () => {
            if (this.mainWindow) {
              this.updateAvoidArea(this.mainWindow);
            }
          });
        } catch (_e) {
        }
        try {
          this.mainWindow.on('windowStatusChange', (ws: window.WindowStatusType) => {
            AppStorage.setOrCreate<number>('windowStatusType', ws);
            if (this.mainWindow) {
              this.updateAvoidArea(this.mainWindow);
              this.updateWindowMetrics(this.mainWindow);
            }
          });
        } catch (_e) {
        }
        try {
          this.mainWindow.on('windowSizeChange', () => {
            if (this.mainWindow) {
              this.updateWindowMetrics(this.mainWindow);
              this.updateAvoidArea(this.mainWindow);
            }
          });
        } catch (_e) {
        }
      }
    });
  }
}
