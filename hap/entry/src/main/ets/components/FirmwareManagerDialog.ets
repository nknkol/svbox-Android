import { common } from '@kit.AbilityKit';
import { picker } from '@kit.CoreFileKit';
import { LengthUnit } from '@kit.ArkUI';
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
  ImageDownloadProgress,
  ImageItemStatus,
  imageManager
} from '../common/ImageManager';
import { formatDiskSize } from '../model/InstanceModel';

function emptyFwStatus(id: string, supports32Bit: boolean): ImageItemStatus {
  return {
    id: id,
    installed: false,
    installedPath: '',
    installedMb: 0,
    canDeleteInstalled: false,
    hasArchive: false,
    archivePath: '',
    archiveMb: 0,
    supports32Bit: supports32Bit,
  };
}

@Component
export struct FirmwareManagerSheet {
  filesDir: string = '';
  androidDir: string = '/storage/Users/currentUser/Workspace/svbox-Android';
  @Prop highlightItemId: string = '';
  @Prop promptDeviceName: string = '';
  onClose: () => void = (): void => {};
  onToast: (msg: string) => void = (_msg: string): void => {};
  onFirmwareChanged: () => void = (): void => {};

  @StorageProp('appLang') appLang: string = getAppLang();
  @State private status64: ImageItemStatus = emptyFwStatus('redroid14', false);
  @State private status3264: ImageItemStatus = emptyFwStatus('redroid14_3264', true);
  @State private statusGoogle: ImageItemStatus = emptyFwStatus('aosp14_play', false);
  @State private probing: boolean = false;
  @State private activeId: string = '';
  @State private progressPct: number = 0;
  @State private receivedMb: number = 0;
  @State private totalMb: number = 0;
  @State private detailText: string = '';

  aboutToAppear(): void {
    this.refreshStatuses();
  }

  private async refreshStatuses(): Promise<void> {
    if (this.filesDir.length === 0) return;
    this.probing = true;
    try {
      this.status64 = await imageManager.probeItemStatus('redroid14', this.filesDir, this.androidDir);
      this.status3264 = await imageManager.probeItemStatus('redroid14_3264', this.filesDir, this.androidDir);
      this.statusGoogle = await imageManager.probeItemStatus('aosp14_play', this.filesDir, this.androidDir);
    } catch (_e) {
    } finally {
      this.probing = false;
    }
  }

  private async handleDownload(itemId: string): Promise<void> {
    if (this.filesDir.length === 0 || this.activeId.length > 0) return;
    this.activeId = itemId;
    this.progressPct = 0;
    this.receivedMb = 0;
    this.totalMb = 0;
    this.detailText = tr('正在连接高速下载节点...', 'Connecting to high-speed mirror...', this.appLang);

    const res: string = await imageManager.downloadAndInstall(
      itemId,
      this.filesDir,
      this.androidDir,
      false,
      (p: ImageDownloadProgress) => {
        this.progressPct = p.percent;
        this.receivedMb = p.receivedMb;
        this.totalMb = p.totalMb;
        this.detailText = p.detail;
      }
    );

    this.activeId = '';
    await this.refreshStatuses();
    this.onFirmwareChanged();

    if (res === 'OK') {
      this.onToast(tr('系统固件安装完成，现在可以启动设备了', 'Firmware installed. You can now start your device.', this.appLang));
    } else if (res === 'CANCELLED') {
      this.onToast(tr('已取消下载', 'Download cancelled', this.appLang));
    } else {
      this.onToast(res.replace('ERR:', ''));
    }
  }

  private async handleImportLocal(itemId: string): Promise<void> {
    if (this.filesDir.length === 0 || this.activeId.length > 0) return;
    try {
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(ctx);
      const opts: picker.DocumentSelectOptions = new picker.DocumentSelectOptions();
      opts.maxSelectNumber = 1;
      opts.fileSuffixFilters = [tr('系统固件包|.tar,.gz,.tgz,.zip', 'Firmware Package|.tar,.gz,.tgz,.zip', this.appLang)];
      const uris: string[] = await docPicker.select(opts);
      if (!uris || uris.length === 0 || !uris[0]) {
        return;
      }
      this.activeId = itemId;
      this.progressPct = 5;
      this.receivedMb = 0;
      this.totalMb = 0;
      this.detailText = tr('正在读取本地固件包...', 'Reading local firmware package...', this.appLang);
      const res: string = await imageManager.importLocalFirmware(
        itemId,
        uris[0],
        this.filesDir,
        (p: ImageDownloadProgress) => {
          this.progressPct = p.percent;
          this.receivedMb = p.receivedMb;
          this.totalMb = p.totalMb;
          this.detailText = p.detail;
        }
      );
      this.activeId = '';
      await this.refreshStatuses();
      this.onFirmwareChanged();
      if (res === 'OK') {
        this.onToast(tr('本地固件导入完成，现在可以启动设备了', 'Local firmware imported. You can now start your device.', this.appLang));
      } else {
        this.onToast(res.replace('ERR:', ''));
      }
    } catch (e) {
      this.activeId = '';
      this.onToast(tr(`选择文件失败：${String(e)}`, `Failed to pick file: ${String(e)}`, this.appLang));
    }
  }

  private async handleDelete(st: ImageItemStatus): Promise<void> {
    if (this.activeId.length > 0) return;
    const ok: boolean = await imageManager.deleteInstalled(st);
    await this.refreshStatuses();
    this.onFirmwareChanged();
    this.onToast(ok
      ? tr('已清理系统固件', 'Firmware removed', this.appLang)
      : tr('清理失败', 'Failed to remove firmware', this.appLang));
  }

  @Builder
  private firmwareCard(
    itemId: string,
    title: string,
    desc: string,
    archTag: string,
    estLabel: string,
    st: ImageItemStatus
  ) {
    Column({ space: Spacing.SM }) {
      Row({ space: Spacing.SM }) {
        Column({ space: 4 }) {
          Flex({
            wrap: FlexWrap.Wrap,
            alignItems: ItemAlign.Center,
            space: { main: { value: Spacing.XS, unit: LengthUnit.VP }, cross: { value: Spacing.XS, unit: LengthUnit.VP } }
          }) {
            Text(title)
              .fontSize(FontSize.BODY_LG)
              .fontWeight(FontWeight.Bold)
              .fontColor($r('sys.color.font_primary'))
            Text(archTag)
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_emphasize'))
              .padding({ left: 6, right: 6, top: 2, bottom: 2 })
              .borderRadius(Radius.BADGE)
              .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
            if (st.installed) {
              Text(st.installedMb > 0.05
                ? tr(`已安装 · ${formatDiskSize(st.installedMb)}`, `Installed · ${formatDiskSize(st.installedMb)}`, this.appLang)
                : tr('已安装', 'Installed', this.appLang))
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.confirm'))
                .padding({ left: 6, right: 6, top: 2, bottom: 2 })
                .borderRadius(Radius.BADGE)
                .backgroundColor('#1F64BB5C')
            } else {
              Text(tr(`未安装 · ${estLabel}`, `Not Installed · ${estLabel}`, this.appLang))
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.alert'))
                .padding({ left: 6, right: 6, top: 2, bottom: 2 })
                .borderRadius(Radius.BADGE)
                .backgroundColor('#1FED6F21')
            }
          }

          Text(desc)
            .fontSize(FontSize.MICRO)
            .fontColor($r('sys.color.font_tertiary'))
            .lineHeight(17)
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)
      }
      .width('100%')

      if (this.activeId === itemId) {
        Column({ space: Spacing.XS }) {
          Row({ space: Spacing.SM }) {
            Text(this.detailText)
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_emphasize'))
              .layoutWeight(1)
              .maxLines(2)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
            if (this.totalMb > 0) {
              Text(`${this.receivedMb.toFixed(1)} / ${this.totalMb.toFixed(0)} MB`)
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_secondary'))
                .flexShrink(0)
            }
            Button(tr('取消', 'Cancel', this.appLang), { type: ButtonType.Normal })
              .height(24)
              .padding({ left: Spacing.SM, right: Spacing.SM })
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.warning'))
              .backgroundColor('#1AE84026')
              .borderRadius(Radius.SM)
              .onClick(() => {
                imageManager.cancelActiveDownload();
              })
          }
          .width('100%')

          Progress({ value: this.progressPct, total: 100, type: ProgressType.Linear })
            .width('100%')
            .height(6)
            .color($r('sys.color.brand'))
            .backgroundColor($r('sys.color.comp_background_tertiary'))
        }
        .width('100%')
        .padding(Spacing.SM)
        .borderRadius(Radius.SM)
        .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
      } else {
        Flex({
          wrap: FlexWrap.Wrap,
          space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
        }) {
          Button(
            st.installed
              ? tr('重新下载校验', 'Re-download & Verify', this.appLang)
              : tr('一键下载安装', 'Download & Install', this.appLang),
            { type: ButtonType.Capsule }
          )
            .height(ControlSize.BTN_SM)
            .padding({ left: Spacing.MD, right: Spacing.MD })
            .fontSize(FontSize.CAPTION)
            .fontWeight(FontWeight.Medium)
            .fontColor(st.installed ? $r('sys.color.font_primary') : $r('sys.color.font_on_primary'))
            .backgroundColor(st.installed ? $r('sys.color.comp_background_tertiary') : $r('sys.color.brand'))
            .enabled(this.activeId.length === 0)
            .opacity(this.activeId.length === 0 ? 1.0 : 0.45)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
            .onClick(() => {
              this.handleDownload(itemId);
            })

          Button(tr('从本地导入 (.tar/.tar.gz)', 'Import Local (.tar/.tar.gz)', this.appLang), { type: ButtonType.Capsule })
            .height(ControlSize.BTN_SM)
            .padding({ left: Spacing.MD, right: Spacing.MD })
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_primary'))
            .backgroundColor($r('sys.color.comp_background_tertiary'))
            .enabled(this.activeId.length === 0)
            .opacity(this.activeId.length === 0 ? 1.0 : 0.45)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
            .onClick(() => {
              this.handleImportLocal(itemId);
            })

          if (st.installed && st.canDeleteInstalled) {
            Button(tr('删除固件', 'Delete Firmware', this.appLang), { type: ButtonType.Capsule })
              .height(ControlSize.BTN_SM)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.warning'))
              .backgroundColor('#1AE84026')
              .enabled(this.activeId.length === 0)
              .onClick(() => {
                this.handleDelete(st);
              })
          }
        }
        .width('100%')
      }
    }
    .width('100%')
    .padding(Spacing.LG)
    .borderRadius(Radius.CARD)
    .backgroundColor($r('sys.color.comp_background_primary'))
    .border({
      width: this.highlightItemId === itemId && !st.installed ? 1.5 : 0.6,
      color: this.highlightItemId === itemId && !st.installed ? $r('sys.color.brand') : $r('sys.color.comp_divider')
    })
    .alignItems(HorizontalAlign.Start)
  }

  build() {
    Column({ space: 0 }) {
      Row({ space: Spacing.SM }) {
        Column({ space: 2 }) {
          Text(tr('系统固件管理', 'Firmware Manager', this.appLang))
            .fontSize(FontSize.TITLE_MD)
            .fontWeight(FontWeight.Bold)
            .fontColor($r('sys.color.font_primary'))
          Text(tr(
            '首次使用需下载对应版本的 Android 14 系统固件（国内高速节点自动加速）',
            'Download an Android 14 firmware image before first launch (auto-accelerated mirrors)',
            this.appLang
          ))
            .fontSize(FontSize.MICRO)
            .fontColor($r('sys.color.font_tertiary'))
            .maxLines(2)
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        Button({ type: ButtonType.Circle }) {
          SymbolGlyph($r('sys.symbol.xmark'))
            .fontSize(IconSize.SM)
            .fontColor([$r('sys.color.icon_primary')])
        }
        .width(ControlSize.BTN_SM)
        .height(ControlSize.BTN_SM)
        .backgroundColor($r('sys.color.comp_background_tertiary'))
        .onClick(() => {
          this.onClose();
        })
      }
      .width('100%')
      .padding({ left: Spacing.XL, right: Spacing.XL, top: Spacing.LG, bottom: Spacing.MD })
      .alignItems(VerticalAlign.Center)

      Divider().color($r('sys.color.comp_divider')).opacity(0.35)

      Scroll() {
        Column({ space: Spacing.MD }) {
          if (this.promptDeviceName.length > 0) {
            Row({ space: Spacing.SM }) {
              SymbolGlyph($r('sys.symbol.info_circle'))
                .fontSize(IconSize.SM)
                .fontColor([$r('sys.color.icon_emphasize')])
              Text(tr(
                `「${this.promptDeviceName}」尚未安装系统固件，请点击下方「一键下载安装」或从本地导入后再启动设备。`,
                `"${this.promptDeviceName}" needs a system firmware image. Click "Download & Install" or import a local package below before starting.`,
                this.appLang
              ))
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.font_emphasize'))
                .layoutWeight(1)
                .lineHeight(18)
            }
            .width('100%')
            .padding(Spacing.MD)
            .borderRadius(Radius.MD)
            .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
            .transition(Motion.pillPopTransition())
          }

          this.firmwareCard(
            'redroid14',
            tr('Android 14 标准版', 'Android 14 Standard', this.appLang),
            tr(
              '默认设备推荐固件：轻量纯净 64 位，原生硬件图形加速，内存占用更低、启动更快。',
              'Recommended default firmware: lightweight 64-bit with hardware graphics acceleration, lower RAM usage, and faster boot.',
              this.appLang
            ),
            tr('64 位', '64-bit', this.appLang),
            tr('约 643 MB', '~643 MB', this.appLang),
            this.status64
          )

          this.firmwareCard(
            'redroid14_3264',
            tr('Android 14 兼容版', 'Android 14 Compatible', this.appLang),
            tr(
              '同时兼容 32 位与 64 位应用及游戏，适合运行较老的 32 位手游与经典应用。',
              'Supports both 32-bit and 64-bit apps and games, ideal for legacy 32-bit titles.',
              this.appLang
            ),
            tr('32/64 位', '32/64-bit', this.appLang),
            tr('约 763 MB', '~763 MB', this.appLang),
            this.status3264
          )

          this.firmwareCard(
            'aosp14_play',
            tr('Android 14 · Google 原版 (含 Google Play)', 'Android 14 · Google Stock (with Play Store)', this.appLang),
            tr(
              'Google 官方发布原版系统镜像，内置完整 Google Play 商店与 GMS 框架，适合海外应用与谷歌服务场景。',
              'Official Google system image with built-in Google Play Store and GMS framework for international apps.',
              this.appLang
            ),
            tr('Google 原版', 'Google Stock', this.appLang),
            tr('约 1.48 GB', '~1.48 GB', this.appLang),
            this.statusGoogle
          )

          Text(tr(
            '下载完成后固件会供本机所有同版本设备共用，无需重复下载；离线环境也可直接通过「从本地导入」载入 .tar / .tar.gz 固件包。',
            'Downloaded firmware is shared across all matching devices without re-downloading. Offline packages (.tar / .tar.gz) can also be imported locally.',
            this.appLang
          ))
            .fontSize(FontSize.MICRO)
            .fontColor($r('sys.color.font_tertiary'))
            .lineHeight(17)
        }
        .width('100%')
        .padding({ left: Spacing.XL, right: Spacing.XL, top: Spacing.MD, bottom: Spacing.XXL + Spacing.MD })
      }
      .width('100%')
      .layoutWeight(1)
      .align(Alignment.TopStart)
      .scrollBar(BarState.Auto)
      .scrollBarWidth(3)
      .scrollBarColor($r('sys.color.comp_divider'))
    }
    .width('100%')
    .height('100%')
  }
}
