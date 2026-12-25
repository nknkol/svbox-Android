import { common, wantAgent } from '@kit.AbilityKit';
import { backgroundTaskManager } from '@kit.BackgroundTasksKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { isPcDevice } from './DeviceProfile';
import { getAppBundleName } from './UserDirHelper';

const TAG: string = 'SvboxBgKeepAlive';

class BackgroundKeepAliveService {
  private active: boolean = false;
  private busy: boolean = false;
  private activeMode: number = -1;
  private downloadRefCount: number = 0;
  private lastRunningCount: number = 0;

  async syncKeepAlive(ctx: common.UIAbilityContext | undefined, runningCount: number): Promise<void> {
    this.lastRunningCount = runningCount;
    await this.reconcile(ctx);
  }

  async setDownloadActive(ctx: common.UIAbilityContext | undefined, active: boolean): Promise<void> {
    if (active) {
      this.downloadRefCount += 1;
    } else if (this.downloadRefCount > 0) {
      this.downloadRefCount -= 1;
    }
    await this.reconcile(ctx);
  }

  private async reconcile(ctx: common.UIAbilityContext | undefined): Promise<void> {
    if (!ctx || this.busy) return;
    const needAlive: boolean = this.lastRunningCount > 0 || this.downloadRefCount > 0;
    const desiredMode: backgroundTaskManager.BackgroundMode = this.lastRunningCount > 0
      ? (isPcDevice()
        ? backgroundTaskManager.BackgroundMode.TASK_KEEPING
        : backgroundTaskManager.BackgroundMode.AUDIO_PLAYBACK)
      : backgroundTaskManager.BackgroundMode.DATA_TRANSFER;

    if (needAlive && (!this.active || this.activeMode !== desiredMode)) {
      this.busy = true;
      try {
        const wantInfo: wantAgent.WantAgentInfo = {
          wants: [{
            bundleName: getAppBundleName(),
            abilityName: 'EntryAbility',
          }],
          actionType: wantAgent.OperationType.START_ABILITY,
          requestCode: 1001,
          actionFlags: [wantAgent.WantAgentFlags.UPDATE_PRESENT_FLAG],
        };
        const agent = await wantAgent.getWantAgent(wantInfo);
        await backgroundTaskManager.startBackgroundRunning(ctx, desiredMode, agent);
        this.active = true;
        this.activeMode = desiredMode;
        hilog.info(0x0000, TAG, 'startBackgroundRunning OK (mode=%{public}d, running=%{public}d, dl=%{public}d)',
          desiredMode, this.lastRunningCount, this.downloadRefCount);
      } catch (err) {
        hilog.warn(0x0000, TAG, 'startBackgroundRunning skipped: %{public}s', String(err));
      } finally {
        this.busy = false;
      }
    } else if (!needAlive && this.active) {
      this.busy = true;
      try {
        await backgroundTaskManager.stopBackgroundRunning(ctx);
        this.active = false;
        this.activeMode = -1;
        hilog.info(0x0000, TAG, 'stopBackgroundRunning OK');
      } catch (err) {
        hilog.warn(0x0000, TAG, 'stopBackgroundRunning warn: %{public}s', String(err));
      } finally {
        this.busy = false;
      }
    }
  }

  isActive(): boolean {
    return this.active;
  }
}

export const backgroundKeepAlive: BackgroundKeepAliveService = new BackgroundKeepAliveService();
