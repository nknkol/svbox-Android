import { common } from '@kit.AbilityKit';
import { fileIo } from '@kit.CoreFileKit';
import native from 'libentry.so';
import {
  ControlSize,
  FontSize,
  IconSize,
  Motion,
  Radius,
  Spacing
} from '../common/DesignTokens';
import { getAppLang, tr } from '../common/I18n';
import {
  exportFileViaPicker,
  importFileViaPicker,
  resolveBestBackupDir
} from '../common/UserDirHelper';
import { DeviceInstance } from '../model/InstanceModel';

@Component
export struct BackupRestoreSheet {
  instance: DeviceInstance | undefined = undefined;
  filesDir: string = '';
  backupDir: string = '';
  isInstanceRunning: boolean = false;
  onFinished: (msg: string) => void = (): void => {};
  onClose: () => void = (): void => {};

  @StorageProp('appLang') appLang: string = getAppLang();
  @State private resolvedDir: string = '';
  @State private compressBackup: boolean = true;
  @State private busy: boolean = false;
  @State private busyText: string = '';
  @State private backupFiles: string[] = [];
  @State private selectedBackup: string = '';

  aboutToAppear(): void {
    this.resolvedDir = resolveBestBackupDir(this.filesDir, this.backupDir);
    native.ensureDir(this.resolvedDir);
    this.refreshBackups();
  }

  private getEffectiveDir(): string {
    if (this.resolvedDir.length > 0) return this.resolvedDir;
    this.resolvedDir = resolveBestBackupDir(this.filesDir, this.backupDir);
    return this.resolvedDir;
  }

  private refreshBackups(): void {
    try {
      const dir: string = this.getEffectiveDir();
      this.backupFiles = native.listBackupFiles(dir);
      if (this.backupFiles.length > 0 && this.selectedBackup.length === 0) {
        this.selectedBackup = this.backupFiles[0];
      }
    } catch (_e) {
      this.backupFiles = [];
    }
  }

  private async runBackup(): Promise<void> {
    if (!this.instance || this.busy) return;
    this.busy = true;
    this.busyText = tr('正在打包备份设备数据，请稍候...', 'Creating device backup, please wait...', this.appLang);
    const d: Date = new Date();
    const stamp: string = `${d.getFullYear()}${String(d.getMonth() + 1).padStart(2, '0')}${String(d.getDate()).padStart(2, '0')}_${String(d.getHours()).padStart(2, '0')}${String(d.getMinutes()).padStart(2, '0')}${String(d.getSeconds()).padStart(2, '0')}`;
    const ext: string = this.compressBackup ? 'tar.gz' : 'tar';
    const safeName: string = `svbox_inst${this.instance.index}_${stamp}.${ext}`;
    const outPath: string = `${this.getEffectiveDir()}/${safeName}`;
    try {
      const res: string = await native.backupInstanceAsync(
        this.filesDir,
        this.instance.dataSubdir,
        outPath,
        this.compressBackup
      );
      if (res.startsWith('OK:')) {
        this.refreshBackups();
        this.onFinished(tr(`备份完成：${safeName}`, `Backup complete: ${safeName}`, this.appLang));
      } else {
        this.onFinished(tr(`备份失败：${res}`, `Backup failed: ${res}`, this.appLang));
      }
    } catch (e) {
      this.onFinished(tr(`备份异常：${String(e)}`, `Backup error: ${String(e)}`, this.appLang));
    } finally {
      this.busy = false;
      this.busyText = '';
    }
  }

  private async runExportBackup(): Promise<void> {
    if (!this.instance || this.busy) return;
    const ctx: common.UIAbilityContext | undefined = this.getUIContext().getHostContext() as common.UIAbilityContext | undefined;
    if (!ctx) return;
    this.busy = true;
    this.busyText = tr('正在打包备份用于导出...', 'Preparing backup archive for export...', this.appLang);
    const d: Date = new Date();
    const stamp: string = `${d.getFullYear()}${String(d.getMonth() + 1).padStart(2, '0')}${String(d.getDate()).padStart(2, '0')}_${String(d.getHours()).padStart(2, '0')}${String(d.getMinutes()).padStart(2, '0')}${String(d.getSeconds()).padStart(2, '0')}`;
    const ext: string = this.compressBackup ? 'tar.gz' : 'tar';
    const safeName: string = `svbox_inst${this.instance.index}_${stamp}.${ext}`;
    const stagingPath: string = `${this.filesDir}/tmp_export_${safeName}`;
    try {
      const res: string = await native.backupInstanceAsync(
        this.filesDir,
        this.instance.dataSubdir,
        stagingPath,
        this.compressBackup
      );
      if (!res.startsWith('OK:')) {
        this.onFinished(tr(`备份失败：${res}`, `Backup failed: ${res}`, this.appLang));
        return;
      }
      this.busyText = tr('请选择导出保存位置...', 'Choose export destination...', this.appLang);
      const saved: boolean = await exportFileViaPicker(ctx, stagingPath, safeName);
      if (saved) {
        this.onFinished(tr(`已导出备份：${safeName}`, `Exported backup: ${safeName}`, this.appLang));
      }
    } catch (e) {
      this.onFinished(tr(`导出异常：${String(e)}`, `Export error: ${String(e)}`, this.appLang));
    } finally {
      try {
        fileIo.unlinkSync(stagingPath);
      } catch (_e) {
      }
      this.busy = false;
      this.busyText = '';
    }
  }

  private async runRestore(): Promise<void> {
    if (!this.instance || this.busy || this.selectedBackup.length === 0) return;
    if (this.isInstanceRunning) {
      this.onFinished(tr('请先关闭该设备后再执行还原', 'Please stop this device before restoring', this.appLang));
      return;
    }
    this.busy = true;
    this.busyText = tr(
      `正在从 ${this.selectedBackup} 还原数据...`,
      `Restoring data from ${this.selectedBackup}...`,
      this.appLang
    );
    const inPath: string = `${this.getEffectiveDir()}/${this.selectedBackup}`;
    try {
      const res: string = await native.restoreInstanceAsync(
        this.filesDir,
        this.instance.dataSubdir,
        inPath
      );
      if (res === 'OK') {
        this.onFinished(tr(`已成功还原：${this.selectedBackup}`, `Restored: ${this.selectedBackup}`, this.appLang));
        this.onClose();
      } else {
        this.onFinished(tr(`还原失败：${res}`, `Restore failed: ${res}`, this.appLang));
      }
    } catch (e) {
      this.onFinished(tr(`还原异常：${String(e)}`, `Restore error: ${String(e)}`, this.appLang));
    } finally {
      this.busy = false;
      this.busyText = '';
    }
  }

  private async runImportRestore(): Promise<void> {
    if (!this.instance || this.busy) return;
    if (this.isInstanceRunning) {
      this.onFinished(tr('请先关闭该设备后再执行还原', 'Please stop this device before restoring', this.appLang));
      return;
    }
    const ctx: common.UIAbilityContext | undefined = this.getUIContext().getHostContext() as common.UIAbilityContext | undefined;
    if (!ctx) return;
    this.busy = true;
    this.busyText = tr('请选择备份文件 (.tar / .tar.gz)...', 'Select a backup file (.tar / .tar.gz)...', this.appLang);
    const tmpPath: string = `${this.filesDir}/tmp_import_backup.tar.gz`;
    try {
      const chosenName: string = await importFileViaPicker(ctx, tmpPath, ['.tar.gz', '.tar', '.tgz']);
      if (chosenName.length === 0) {
        return;
      }
      this.busyText = tr(`正在从 ${chosenName} 还原数据...`, `Restoring from ${chosenName}...`, this.appLang);
      const res: string = await native.restoreInstanceAsync(
        this.filesDir,
        this.instance.dataSubdir,
        tmpPath
      );
      if (res === 'OK') {
        this.onFinished(tr(`已成功还原：${chosenName}`, `Restored: ${chosenName}`, this.appLang));
        this.onClose();
      } else {
        this.onFinished(tr(`还原失败：${res}`, `Restore failed: ${res}`, this.appLang));
      }
    } catch (e) {
      this.onFinished(tr(`导入还原异常：${String(e)}`, `Import restore error: ${String(e)}`, this.appLang));
    } finally {
      try {
        fileIo.unlinkSync(tmpPath);
      } catch (_e) {
      }
      this.busy = false;
      this.busyText = '';
    }
  }

  build() {
    Scroll() {
      Column({ space: Spacing.MD }) {
        // Backup Card
        Column({ space: Spacing.MD }) {
          Row({ space: Spacing.MD }) {
            Column({ space: Spacing.XS }) {
              Text(tr('备份设备数据', 'Backup Device Data', this.appLang))
                .fontSize(FontSize.TITLE_SM)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_primary'))
              Text(tr(`备份路径：${this.resolvedDir}`, `Backup folder: ${this.resolvedDir}`, this.appLang))
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_tertiary'))
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
            }
            .layoutWeight(1)
            .alignItems(HorizontalAlign.Start)

            Row({ space: Spacing.SM }) {
              Button(tr('导出到文件...', 'Export...', this.appLang), { type: ButtonType.Capsule })
                .height(ControlSize.BTN_MD)
                .padding({ left: Spacing.MD, right: Spacing.MD })
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.font_primary'))
                .backgroundColor($r('sys.color.comp_background_tertiary'))
                .enabled(!this.busy)
                .hoverEffect(HoverEffect.Highlight)
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
                .onClick(() => {
                  this.runExportBackup();
                })

              Button(tr('立即备份', 'Backup Now', this.appLang), { type: ButtonType.Capsule })
                .height(ControlSize.BTN_MD)
                .padding({ left: Spacing.LG, right: Spacing.LG })
                .fontSize(FontSize.BODY_MD)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_on_primary'))
                .backgroundColor($r('sys.color.brand'))
                .enabled(!this.busy)
                .hoverEffect(HoverEffect.Highlight)
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
                .onClick(() => {
                  this.runBackup();
                })
            }
          }
          .width('100%')

          Row({ space: Spacing.SM }) {
            Checkbox()
              .select(this.compressBackup)
              .selectedColor($r('sys.color.brand'))
              .width(18)
              .height(18)
              .onChange((checked: boolean) => {
                this.compressBackup = checked;
              })
            Text(tr('压缩备份文件（节省空间）', 'Compress backup (saves storage)', this.appLang))
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.font_secondary'))
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)
        }
        .width('100%')
        .padding(Spacing.LG)
        .borderRadius(Radius.CARD)
        .backgroundColor($r('sys.color.comp_background_primary'))
        .border({ width: 0.6, color: $r('sys.color.comp_divider') })

        // Restore Card
        Column({ space: Spacing.MD }) {
          Row({ space: Spacing.MD }) {
            Column({ space: Spacing.XS }) {
              Text(tr('从已有备份还原', 'Restore from Backup', this.appLang))
                .fontSize(FontSize.TITLE_SM)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_primary'))
              Text(this.isInstanceRunning
                ? tr('设备正在运行中，请先停止后再还原', 'Device is running — stop it first before restoring', this.appLang)
                : tr('还原将覆盖当前设备的全部应用与数据', 'Restoring will overwrite all apps and data on this device', this.appLang))
                .fontSize(FontSize.MICRO)
                .fontColor(this.isInstanceRunning ? $r('sys.color.alert') : $r('sys.color.font_tertiary'))
            }
            .alignItems(HorizontalAlign.Start)
            .layoutWeight(1)

            Button(tr('刷新列表', 'Refresh', this.appLang), { type: ButtonType.Capsule })
              .height(ControlSize.BTN_SM)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.font_primary'))
              .backgroundColor($r('sys.color.comp_background_tertiary'))
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .onClick(() => {
                this.refreshBackups();
              })
          }
          .width('100%')

          if (this.backupFiles.length === 0) {
            Column({ space: Spacing.SM }) {
              SymbolGlyph($r('sys.symbol.archivebox'))
                .fontSize(IconSize.LG)
                .fontColor([$r('sys.color.icon_tertiary')])
              Text(tr('暂无历史备份文件', 'No backup files found', this.appLang))
                .fontSize(FontSize.BODY_MD)
                .fontColor($r('sys.color.font_tertiary'))
            }
            .width('100%')
            .height(124)
            .justifyContent(FlexAlign.Center)
          } else {
            List({ space: Spacing.SM }) {
              ForEach(
                this.backupFiles,
                (fname: string) => {
                  ListItem() {
                    Row({ space: Spacing.MD }) {
                      SymbolGlyph($r('sys.symbol.archivebox'))
                        .fontSize(IconSize.SM)
                        .fontColor([
                          this.selectedBackup === fname
                            ? $r('sys.color.icon_emphasize')
                            : $r('sys.color.icon_secondary')
                        ])
                      Text(fname)
                        .fontSize(FontSize.BODY_MD)
                        .fontColor(
                          this.selectedBackup === fname
                            ? $r('sys.color.font_emphasize')
                            : $r('sys.color.font_primary')
                        )
                        .layoutWeight(1)
                        .maxLines(1)
                        .textOverflow({ overflow: TextOverflow.Ellipsis })
                      if (this.selectedBackup === fname) {
                        SymbolGlyph($r('sys.symbol.checkmark'))
                          .fontSize(IconSize.SM)
                          .fontColor([$r('sys.color.icon_emphasize')])
                          .transition(Motion.pillPopTransition())
                      }
                    }
                    .width('100%')
                    .padding({ left: Spacing.MD, right: Spacing.MD, top: Spacing.SM, bottom: Spacing.SM })
                    .borderRadius(Radius.MD)
                    .backgroundColor(
                      this.selectedBackup === fname
                        ? $r('sys.color.comp_emphasize_tertiary')
                        : $r('sys.color.background_secondary')
                    )
                    .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
                    .hoverEffect(HoverEffect.Highlight)
                    .onClick(() => {
                      this.selectedBackup = fname;
                    })
                  }
                },
                (fname: string): string => fname
              )
            }
            .width('100%')
            .height(140)
            .scrollBar(BarState.Auto)
            .scrollBarWidth(3)
            .scrollBarColor($r('sys.color.comp_divider'))
          }

          Row({ space: Spacing.SM }) {
            Button(tr('从文件导入还原...', 'Import File...', this.appLang), { type: ButtonType.Capsule })
              .height(ControlSize.BTN_MD)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.font_primary'))
              .backgroundColor($r('sys.color.comp_background_tertiary'))
              .enabled(!this.busy && !this.isInstanceRunning)
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
              .onClick(() => {
                this.runImportRestore();
              })
            Blank()
            Button(tr('还原所选备份', 'Restore Selected', this.appLang), { type: ButtonType.Capsule })
              .height(ControlSize.BTN_MD)
              .padding({ left: Spacing.LG, right: Spacing.LG })
              .fontSize(FontSize.BODY_MD)
              .fontColor($r('sys.color.font_on_primary'))
              .backgroundColor($r('sys.color.warning'))
              .enabled(!this.busy && !this.isInstanceRunning && this.selectedBackup.length > 0)
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
              .onClick(() => {
                this.runRestore();
              })
          }
          .width('100%')
        }
        .width('100%')
        .padding(Spacing.LG)
        .borderRadius(Radius.CARD)
        .backgroundColor($r('sys.color.comp_background_primary'))
        .border({ width: 0.6, color: $r('sys.color.comp_divider') })

        if (this.busy) {
          Row({ space: Spacing.SM }) {
            LoadingProgress()
              .width(IconSize.MD)
              .height(IconSize.MD)
              .color($r('sys.color.brand'))
            Text(this.busyText)
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.font_secondary'))
          }
          .width('100%')
          .justifyContent(FlexAlign.Center)
          .transition(Motion.pillPopTransition())
        }
      }
      .width('100%')
      .padding({ left: Spacing.XXL, right: Spacing.XXL, top: Spacing.SM, bottom: Spacing.XL })
    }
    .width('100%')
    .height('100%')
    .align(Alignment.TopStart)
    .scrollBar(BarState.Auto)
    .scrollBarWidth(3)
    .scrollBarColor($r('sys.color.comp_divider'))
  }
}
