import { UIExtensionContentSession, Want } from '@kit.AbilityKit';
import { StatusBarViewExtensionAbility } from '@kit.DeskTopExtensionKit';
import { hilog } from '@kit.PerformanceAnalysisKit';

const TAG: string = 'SvboxTrayAbility';

export default class TrayPanelAbility extends StatusBarViewExtensionAbility {
  onSessionCreate(_want: Want, session: UIExtensionContentSession): void {
    try {
      const storage: LocalStorage = new LocalStorage();
      storage.setOrCreate<string>('trayFilesDir', this.context.filesDir);
      session.loadContent('pages/TrayPanel', storage);
    } catch (e) {
      hilog.error(0x0000, TAG, 'TrayPanel loadContent failed: %{public}s', String(e));
    }
  }
}
