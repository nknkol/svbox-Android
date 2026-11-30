import { EmbeddedUIExtensionAbility, UIExtensionContentSession, Want } from '@kit.AbilityKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import native, { RuntimeStatus } from 'libentry.so';

const TAG: string = 'SvboxEmbedEmu';

/**
 * Isolated EmbeddedUIExtensionAbility used by Tablet Integrated Workbench (Plan A)
 * when System Freeform is OFF. Each registered slot (EmuEmbedSlot0..3) runs in its
 * own static process (:embed0..:embed3) so multiple Android instances run concurrently
 * with independent graphics contexts while rendering directly inside the manager's tab stage.
 */
export default class EmbeddedEmulatorAbility extends EmbeddedUIExtensionAbility {
  private localStorage: LocalStorage = new LocalStorage();

  onSessionCreate(want: Want, session: UIExtensionContentSession): void {
    const params = want.parameters;
    const resKey: string = params && typeof params['resolutionKey'] === 'string'
      ? (params['resolutionKey'] as string) : '';
    const instName: string = params && typeof params['instanceName'] === 'string'
      ? (params['instanceName'] as string) : 'Android 14';
    const instId: string = params && typeof params['instanceId'] === 'string'
      ? (params['instanceId'] as string) : 'inst_0';

    hilog.info(0x0000, TAG, 'onSessionCreate inst=%{public}s res=%{public}s', instId, resKey);
    this.localStorage.setOrCreate<boolean>('emuEmbedded', true);
    this.localStorage.setOrCreate<number>('decorRightAvoidVp', 0);
    if (resKey.length > 0) {
      this.localStorage.setOrCreate<string>('emuResKey', resKey);
    }
    this.localStorage.setOrCreate<string>('emuInstanceName', instName);
    this.localStorage.setOrCreate<string>('emuInstanceId', instId);
    this.localStorage.setOrCreate<string>('sandboxTempDir', this.context.tempDir);
    this.localStorage.setOrCreate<string>('sandboxFilesDir', this.context.filesDir);

    try {
      session.loadContent('pages/EmulatorWindowPage', this.localStorage);
    } catch (e) {
      hilog.error(0x0000, TAG, 'session.loadContent failed: %{public}s', String(e));
    }
  }

  onForeground(): void {
    try {
      native.setDisplayVisible(0, true);
      native.notifyWindowActive(0, true);
    } catch (_e) {
    }
  }

  onBackground(): void {
    try {
      native.notifyWindowActive(0, false);
      native.setDisplayVisible(0, false);
    } catch (_e) {
    }
  }

  onSessionDestroy(_session: UIExtensionContentSession): void {
    hilog.info(0x0000, TAG, 'onSessionDestroy');
    try {
      native.setDisplayVisible(0, false);
      const st: RuntimeStatus = native.getStatus(false);
      if (st.running) {
        native.fastKillContainer();
      }
    } catch (_e) {
    }
  }

  onDestroy(): void {
    hilog.info(0x0000, TAG, 'onDestroy');
    try {
      const st: RuntimeStatus = native.getStatus(false);
      if (st.running) {
        native.fastKillContainer();
      }
    } catch (_e) {
    }
  }
}
