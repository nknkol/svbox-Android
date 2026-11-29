import { LengthUnit } from '@kit.ArkUI';
import {
  ControlSize,
  FontSize,
  IconSize,
  Motion,
  Radius,
  Spacing
} from '../common/DesignTokens';
import {
  ImageDownloadProgress,
  ImageItemStatus,
  imageManager
} from '../common/ImageManager';
import { CreateInstanceOptions, DISK_SIZE_OPTIONS_GB, formatDiskSize } from '../model/InstanceModel';

@Component
struct CreateSegmentChip {
  @Prop label: string = '';
  @Prop active: boolean = false;
  onTap: () => void = (): void => {};

  build() {
    Button({ type: ButtonType.Normal }) {
      Text(this.label)
        .fontSize(FontSize.CAPTION)
        .fontWeight(this.active ? FontWeight.Medium : FontWeight.Normal)
        .fontColor(this.active ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
    }
    .height(ControlSize.BTN_SM)
    .padding({ left: Spacing.MD, right: Spacing.MD })
    .borderRadius(Radius.CAPSULE)
    .backgroundColor(this.active ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
    .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
    .hoverEffect(HoverEffect.Highlight)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
    .onClick(() => {
      this.onTap();
    })
  }
}

function emptyImageStatus(id: string, builtIn: boolean): ImageItemStatus {
  return {
    id: id,
    installed: builtIn,
    installedPath: '',
    installedMb: 0,
    hasArchive: false,
    archivePath: '',
    archiveMb: 0,
    builtIn: builtIn,
  };
}

@Component
export struct CreateInstanceSheet {
  filesDir: string = '';
  androidDir: string = '/storage/Users/currentUser/Workspace/svbox-Android';
  compactLayout: boolean = false;
  onConfirm: (opts: CreateInstanceOptions) => void = (): void => {};
  onCancel: () => void = (): void => {};
  onToast: (msg: string) => void = (): void => {};

  @State private deviceType: string = 'phone';
  @State private count: number = 1;
  @State private scenario: string = 'normal';
  @State private gpuMode: string = 'vulkan';
  @State private refreshRate: number = 120;
  @State private runMode: string = 'emulator';
  @State private diskLimitGb: number = 64;
  @State private compactDisk: boolean = false;
  @State private namePrefix: string = '';

  // Image & GMS layer selection + download management
  @State private baseImageId: string = 'redroid14';
  @State private gmsMode: string = 'none';
  @State private keepArchiveAfterExtract: boolean = true;
  @State private statusRedroid: ImageItemStatus = emptyImageStatus('redroid14', true);
  @State private statusAospPlay: ImageItemStatus = emptyImageStatus('aosp14_play', false);
  @State private statusGmsFull: ImageItemStatus = emptyImageStatus('gms_full', false);
  @State private statusMicrog: ImageItemStatus = emptyImageStatus('gms_microg', false);
  @State private probingImages: boolean = false;
  @State private activeDownloadId: string = '';
  @State private downloadPercent: number = 0;
  @State private downloadDetail: string = '';
  @State private downloadReceivedMb: number = 0;
  @State private downloadTotalMb: number = 0;

  aboutToAppear(): void {
    this.refreshImageStatuses();
  }

  private async refreshImageStatuses(): Promise<void> {
    if (this.filesDir.length === 0) return;
    this.probingImages = true;
    try {
      const list: ImageItemStatus[] = await imageManager.probeAll(this.filesDir, this.androidDir);
      for (let i: number = 0; i < list.length; i++) {
        const item: ImageItemStatus = list[i];
        if (item.id === 'redroid14') this.statusRedroid = item;
        else if (item.id === 'aosp14_play') this.statusAospPlay = item;
        else if (item.id === 'gms_full') this.statusGmsFull = item;
        else if (item.id === 'gms_microg') this.statusMicrog = item;
      }
    } catch (_e) {
    } finally {
      this.probingImages = false;
    }
  }

  private getStatusForItem(itemId: string): ImageItemStatus {
    if (itemId === 'redroid14') return this.statusRedroid;
    if (itemId === 'aosp14_play') return this.statusAospPlay;
    if (itemId === 'gms_full') return this.statusGmsFull;
    return this.statusMicrog;
  }

  private async startImageDownload(itemId: string): Promise<void> {
    if (this.filesDir.length === 0) return;
    if (this.activeDownloadId.length > 0) {
      this.onToast('已有下载任务正在进行，请稍候或先取消');
      return;
    }
    this.activeDownloadId = itemId;
    this.downloadPercent = 0;
    this.downloadReceivedMb = 0;
    this.downloadTotalMb = 0;
    this.downloadDetail = '准备开始...';

    const res: string = await imageManager.downloadAndInstall(
      itemId,
      this.filesDir,
      this.androidDir,
      this.keepArchiveAfterExtract,
      (p: ImageDownloadProgress) => {
        this.downloadPercent = p.percent;
        this.downloadReceivedMb = p.receivedMb;
        this.downloadTotalMb = p.totalMb;
        this.downloadDetail = p.detail;
      }
    );

    this.activeDownloadId = '';
    await this.refreshImageStatuses();

    if (res === 'OK') {
      if (itemId === 'aosp14_play') {
        this.baseImageId = 'aosp14_play';
      } else if (itemId === 'gms_full') {
        this.gmsMode = 'full';
      } else if (itemId === 'gms_microg') {
        this.gmsMode = 'microg';
      }
      this.onToast(this.downloadDetail.length > 0 ? this.downloadDetail : '下载与装配完成');
    } else if (res === 'CANCELLED') {
      this.onToast('已取消下载');
    } else {
      this.onToast(res.replace('ERR:', ''));
    }
  }

  private cancelImageDownload(): void {
    imageManager.cancelActiveDownload();
  }

  private async handleDeleteArchive(itemId: string): Promise<void> {
    if (this.activeDownloadId.length > 0) {
      this.onToast('下载进行中，暂不可删除缓存');
      return;
    }
    const st: ImageItemStatus = this.getStatusForItem(itemId);
    const ok: boolean = await imageManager.deleteArchive(st);
    await this.refreshImageStatuses();
    this.onToast(ok ? '已删除原始安装包，释放存储空间' : '删除安装包失败');
  }

  private async handleDeleteInstalled(itemId: string): Promise<void> {
    if (this.activeDownloadId.length > 0) {
      this.onToast('下载进行中，暂不可删除镜像');
      return;
    }
    const st: ImageItemStatus = this.getStatusForItem(itemId);
    const ok: boolean = await imageManager.deleteInstalled(st);
    await this.refreshImageStatuses();
    if (ok) {
      if (itemId === 'aosp14_play' && this.baseImageId === 'aosp14_play') {
        this.baseImageId = 'redroid14';
      } else if (itemId === 'gms_full' && this.gmsMode === 'full') {
        this.gmsMode = 'none';
      } else if (itemId === 'gms_microg' && this.gmsMode === 'microg') {
        this.gmsMode = 'none';
      }
    }
    this.onToast(ok ? '已删除已解压镜像/组件' : '删除失败');
  }

  private animateSelection(fn: () => void): void {
    try {
      this.getUIContext().animateTo({
        duration: Motion.DUR_SHORT,
        curve: Motion.SPRING_SNAPPY
      }, fn);
    } catch (_e) {
      fn();
    }
  }

  private formatSizeTag(mb: number): string {
    if (mb <= 0.05) return '';
    return formatDiskSize(mb);
  }

  @Builder
  private imageDownloadCard(
    itemId: string,
    title: string,
    desc: string,
    estSizeLabel: string,
    selected: boolean,
    status: ImageItemStatus,
    onSelect: () => void
  ) {
    Column({ space: Spacing.SM }) {
      Row({ space: Spacing.SM }) {
        Column({ space: 2 }) {
          Row({ space: Spacing.SM }) {
            Text(title)
              .fontSize(FontSize.BODY_MD)
              .fontWeight(FontWeight.Medium)
              .fontColor(selected ? $r('sys.color.font_emphasize') : $r('sys.color.font_primary'))
            if (status.builtIn) {
              Text('已内置')
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.confirm'))
                .padding({ left: 6, right: 6, top: 1, bottom: 1 })
                .borderRadius(Radius.BADGE)
                .backgroundColor($r('sys.color.comp_background_tertiary'))
            } else if (status.installed) {
              Text(status.installedMb > 0.05 ? `已就绪 · ${this.formatSizeTag(status.installedMb)}` : '已就绪')
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.confirm'))
                .padding({ left: 6, right: 6, top: 1, bottom: 1 })
                .borderRadius(Radius.BADGE)
                .backgroundColor($r('sys.color.comp_background_tertiary'))
            } else if (status.hasArchive) {
              Text(`已缓存安装包 · ${this.formatSizeTag(status.archiveMb)}`)
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_emphasize'))
                .padding({ left: 6, right: 6, top: 1, bottom: 1 })
                .borderRadius(Radius.BADGE)
                .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
            } else {
              Text(`未下载 · ${estSizeLabel}`)
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_tertiary'))
                .padding({ left: 6, right: 6, top: 1, bottom: 1 })
                .borderRadius(Radius.BADGE)
                .backgroundColor($r('sys.color.comp_background_tertiary'))
            }
          }
          .alignItems(VerticalAlign.Center)

          Text(desc)
            .fontSize(FontSize.MICRO)
            .fontColor($r('sys.color.font_tertiary'))
            .lineHeight(16)
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        if (selected) {
          SymbolGlyph($r('sys.symbol.checkmark_circle_fill'))
            .fontSize(IconSize.SM)
            .fontColor([$r('sys.color.icon_emphasize')])
        }
      }
      .width('100%')
      .alignItems(VerticalAlign.Top)

      if (this.activeDownloadId === itemId) {
        Column({ space: Spacing.XS }) {
          Row({ space: Spacing.SM }) {
            Text(this.downloadDetail)
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_emphasize'))
              .layoutWeight(1)
              .maxLines(1)
              .textOverflow({ overflow: TextOverflow.Ellipsis })
            if (this.downloadTotalMb > 0) {
              Text(`${this.downloadReceivedMb.toFixed(1)} / ${this.downloadTotalMb.toFixed(0)} MB`)
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_secondary'))
            }
            Button('取消', { type: ButtonType.Normal })
              .height(24)
              .padding({ left: Spacing.SM, right: Spacing.SM })
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.warning'))
              .backgroundColor($r('sys.color.comp_background_tertiary'))
              .borderRadius(Radius.SM)
              .onClick(() => {
                this.cancelImageDownload();
              })
          }
          .width('100%')
          .alignItems(VerticalAlign.Center)

          Progress({ value: this.downloadPercent, total: 100, type: ProgressType.Linear })
            .width('100%')
            .height(4)
            .color($r('sys.color.brand'))
            .backgroundColor($r('sys.color.comp_background_tertiary'))
        }
        .width('100%')
      } else if (!status.builtIn) {
        Flex({
          wrap: FlexWrap.Wrap,
          space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.XS, unit: LengthUnit.VP } }
        }) {
          if (!status.installed) {
            Button(status.hasArchive ? '解压本地安装包' : '下载并安装', { type: ButtonType.Normal })
              .height(26)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_on_primary'))
              .backgroundColor($r('sys.color.brand'))
              .borderRadius(Radius.SM)
              .enabled(this.activeDownloadId.length === 0)
              .opacity(this.activeDownloadId.length === 0 ? 1.0 : 0.45)
              .onClick(() => {
                this.startImageDownload(itemId);
              })
          }
          if (status.hasArchive) {
            Button(`删安装包 (${this.formatSizeTag(status.archiveMb)})`, { type: ButtonType.Normal })
              .height(26)
              .padding({ left: Spacing.SM, right: Spacing.SM })
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_secondary'))
              .backgroundColor($r('sys.color.comp_background_tertiary'))
              .borderRadius(Radius.SM)
              .enabled(this.activeDownloadId.length === 0)
              .onClick(() => {
                this.handleDeleteArchive(itemId);
              })
          }
          if (status.installed) {
            Button(`删除已解压 (${this.formatSizeTag(status.installedMb)})`, { type: ButtonType.Normal })
              .height(26)
              .padding({ left: Spacing.SM, right: Spacing.SM })
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.warning'))
              .backgroundColor($r('sys.color.comp_background_tertiary'))
              .borderRadius(Radius.SM)
              .enabled(this.activeDownloadId.length === 0)
              .onClick(() => {
                this.handleDeleteInstalled(itemId);
              })
          }
        }
        .width('100%')
      }
    }
    .width('100%')
    .padding(Spacing.MD)
    .borderRadius(Radius.CARD)
    .backgroundColor(selected
      ? $r('sys.color.comp_emphasize_tertiary')
      : $r('sys.color.comp_background_primary'))
    .border({
      width: selected ? 1.5 : 0.6,
      color: selected ? $r('sys.color.brand') : $r('sys.color.comp_divider')
    })
    .animation({ duration: Motion.DUR_SHORT, curve: Motion.SPRING_SNAPPY })
    .hoverEffect(HoverEffect.Highlight)
    .onClick(() => {
      this.animateSelection(onSelect);
    })
  }

  @Builder
  private typeCard(key: string, title: string, desc: string, iconRes: Resource) {
    Row({ space: Spacing.MD }) {
      Stack({ alignContent: Alignment.Center }) {
        Column()
          .width(ControlSize.BTN_MD)
          .height(ControlSize.BTN_MD)
          .borderRadius(Radius.MD)
          .backgroundColor(
            this.deviceType === key
              ? $r('sys.color.comp_emphasize_secondary')
              : $r('sys.color.comp_background_tertiary')
          )
          .animation({ duration: Motion.DUR_MICRO, curve: Motion.STD_CURVE })
        SymbolGlyph(iconRes)
          .fontSize(IconSize.MD)
          .fontColor([
            this.deviceType === key
              ? $r('sys.color.icon_emphasize')
              : $r('sys.color.icon_secondary')
          ])
      }
      Column({ space: Spacing.XS }) {
        Text(title)
          .fontSize(FontSize.BODY_LG)
          .fontWeight(FontWeight.Medium)
          .fontColor(
            this.deviceType === key
              ? $r('sys.color.font_emphasize')
              : $r('sys.color.font_primary')
          )
        Text(desc)
          .fontSize(FontSize.MICRO)
          .fontColor($r('sys.color.font_secondary'))
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
      }
      .alignItems(HorizontalAlign.Start)
      .layoutWeight(1)
    }
    .layoutWeight(1)
    .padding(Spacing.MD)
    .borderRadius(Radius.CARD)
    .backgroundColor(
      this.deviceType === key
        ? $r('sys.color.comp_emphasize_tertiary')
        : $r('sys.color.comp_background_primary')
    )
    .border({
      width: this.deviceType === key ? 1.5 : 0.6,
      color: this.deviceType === key ? $r('sys.color.brand') : $r('sys.color.comp_divider')
    })
    .animation({ duration: Motion.DUR_SHORT, curve: Motion.SPRING_SNAPPY })
    .hoverEffect(HoverEffect.Highlight)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(() => {
      this.animateSelection(() => {
        this.deviceType = key;
      });
    })
  }

  @Builder
  private scenarioCard(key: string, title: string, spec: string, desc: string) {
    Column({ space: Spacing.XS }) {
      Row() {
        Text(title)
          .fontSize(FontSize.BODY_MD)
          .fontWeight(FontWeight.Medium)
          .fontColor(
            this.scenario === key
              ? $r('sys.color.font_emphasize')
              : $r('sys.color.font_primary')
          )
        Blank()
        if (this.scenario === key) {
          SymbolGlyph($r('sys.symbol.checkmark'))
            .fontSize(IconSize.XS)
            .fontColor([$r('sys.color.icon_emphasize')])
            .transition(Motion.pillPopTransition())
        }
      }
      .width('100%')

      Text(spec)
        .fontSize(FontSize.MICRO)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('sys.color.font_secondary'))
      Text(desc)
        .fontSize(FontSize.MICRO)
        .fontColor($r('sys.color.font_tertiary'))
        .maxLines(2)
    }
    .width(this.compactLayout ? '100%' : undefined)
    .layoutWeight(this.compactLayout ? 0 : 1)
    .padding(Spacing.MD)
    .alignItems(HorizontalAlign.Start)
    .borderRadius(Radius.CARD)
    .backgroundColor(
      this.scenario === key
        ? $r('sys.color.comp_emphasize_tertiary')
        : $r('sys.color.comp_background_primary')
    )
    .border({
      width: this.scenario === key ? 1.5 : 0.6,
      color: this.scenario === key ? $r('sys.color.brand') : $r('sys.color.comp_divider')
    })
    .animation({ duration: Motion.DUR_SHORT, curve: Motion.SPRING_SNAPPY })
    .hoverEffect(HoverEffect.Highlight)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(() => {
      this.animateSelection(() => {
        this.scenario = key;
      });
    })
  }

  @Builder
  private countStepper() {
    Row({ space: Spacing.SM }) {
      Button({ type: ButtonType.Normal }) {
        SymbolGlyph($r('sys.symbol.minus'))
          .fontSize(IconSize.SM)
          .fontColor([this.count > 1 ? $r('sys.color.icon_primary') : $r('sys.color.icon_fourth')])
      }
      .width(ControlSize.BTN_SM)
      .height(ControlSize.BTN_SM)
      .padding(0)
      .borderRadius(Radius.SM)
      .backgroundColor($r('sys.color.comp_background_tertiary'))
      .enabled(this.count > 1)
      .hoverEffect(HoverEffect.Highlight)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
      .onClick(() => {
        if (this.count > 1) this.count -= 1;
      })

      Text(`${this.count}`)
        .fontSize(FontSize.BODY_LG)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('sys.color.font_primary'))
        .width(24)
        .textAlign(TextAlign.Center)

      Button({ type: ButtonType.Normal }) {
        SymbolGlyph($r('sys.symbol.plus'))
          .fontSize(IconSize.SM)
          .fontColor([this.count < 5 ? $r('sys.color.icon_primary') : $r('sys.color.icon_fourth')])
      }
      .width(ControlSize.BTN_SM)
      .height(ControlSize.BTN_SM)
      .padding(0)
      .borderRadius(Radius.SM)
      .backgroundColor($r('sys.color.comp_background_tertiary'))
      .enabled(this.count < 5)
      .hoverEffect(HoverEffect.Highlight)
      .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
      .onClick(() => {
        if (this.count < 5) this.count += 1;
      })
    }
    .height(ControlSize.INPUT_H)
    .alignItems(VerticalAlign.Center)
  }

  build() {
    Column({ space: 0 }) {
      Scroll() {
        Column({ space: Spacing.LG }) {
          // 1. Device Type
          Column({ space: Spacing.SM }) {
            Text('设备形态')
              .fontSize(FontSize.BODY_MD)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_secondary'))
            Row({ space: Spacing.MD }) {
              this.typeCard('phone', '手机', '720×1280 竖屏', $r('sys.symbol.phone_1'))
              this.typeCard('tablet', '平板', '1600×900 横屏', $r('sys.symbol.pad_fill'))
            }
            .width('100%')
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)

          // 2. Count & Name
          Row({ space: Spacing.LG }) {
            Column({ space: Spacing.SM }) {
              Text('创建数量')
                .fontSize(FontSize.BODY_MD)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_secondary'))
              this.countStepper()
            }
            .alignItems(HorizontalAlign.Start)

            Column({ space: Spacing.SM }) {
              Text('设备名称（可选）')
                .fontSize(FontSize.BODY_MD)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_secondary'))
              TextInput({ placeholder: '例如：工作环境 / 测试机', text: this.namePrefix })
                .height(ControlSize.INPUT_H)
                .fontSize(FontSize.BODY_MD)
                .fontColor($r('sys.color.font_primary'))
                .placeholderColor($r('sys.color.font_tertiary'))
                .backgroundColor($r('sys.color.comp_background_primary'))
                .borderRadius(Radius.MD)
                .border({ width: 0.6, color: $r('sys.color.comp_divider') })
                .maxLength(32)
                .onChange((val: string) => {
                  this.namePrefix = val;
                })
            }
            .layoutWeight(1)
            .alignItems(HorizontalAlign.Start)
          }
          .width('100%')

          // 3. System Image & Download / Cache Management
          Column({ space: Spacing.SM }) {
            Row({ space: Spacing.SM }) {
              Text('系统镜像与 Google 组件（按需下载 · 可保留或删除）')
                .fontSize(FontSize.BODY_MD)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_secondary'))
                .layoutWeight(1)
              Row({ space: Spacing.XS }) {
                Text('保留安装包')
                  .fontSize(FontSize.MICRO)
                  .fontColor($r('sys.color.font_secondary'))
                Toggle({ type: ToggleType.Switch, isOn: this.keepArchiveAfterExtract })
                  .selectedColor($r('sys.color.brand'))
                  .width(36)
                  .height(20)
                  .onChange((isOn: boolean) => {
                    this.keepArchiveAfterExtract = isOn;
                  })
              }
              .alignItems(VerticalAlign.Center)
            }
            .width('100%')
            .alignItems(VerticalAlign.Center)

            this.imageDownloadCard(
              'redroid14',
              'Redroid 14 ARM64（API 34 · 默认推荐）',
              '内置轻量镜像，原生 Maleoon Vulkan 硬件加速与自由多窗支持，开机即用',
              '内置',
              this.baseImageId === 'redroid14',
              this.statusRedroid,
              () => { this.baseImageId = 'redroid14'; }
            )

            this.imageDownloadCard(
              'aosp14_play',
              'Android 14 Google Play 官方镜像（ARM64 · API 34）',
              '直连 dl.google.com 下载官方镜像并支持独立删除安装包/镜像（底座启动适配中，当前创建后将优先以 Redroid 14 运行）',
              '约 1.44 GB',
              this.baseImageId === 'aosp14_play',
              this.statusAospPlay,
              () => { this.baseImageId = 'aosp14_play'; }
            )

            Text('Google 服务扩展层（只读 Overlay，不改动基础镜像）')
              .fontSize(FontSize.CAPTION)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_secondary'))
              .padding({ top: Spacing.XS })

            Row({ space: Spacing.SM }) {
              CreateSegmentChip({
                label: '不启用（纯净）',
                active: this.gmsMode === 'none',
                onTap: () => { this.animateSelection(() => { this.gmsMode = 'none'; }); }
              })
              CreateSegmentChip({
                label: this.statusMicrog.installed ? '轻量 microG ✓' : '轻量 microG',
                active: this.gmsMode === 'microg',
                onTap: () => { this.animateSelection(() => { this.gmsMode = 'microg'; }); }
              })
              CreateSegmentChip({
                label: this.statusGmsFull.installed ? '完整 GMS ✓' : '完整 GMS',
                active: this.gmsMode === 'full',
                onTap: () => { this.animateSelection(() => { this.gmsMode = 'full'; }); }
              })
            }
            .width('100%')

            if (this.gmsMode === 'microg') {
              this.imageDownloadCard(
                'gms_microg',
                '轻量开源 microG（GmsCore + GSF + FakeStore）',
                '免 Google 官方设备认证，低内存占用；适合基础推送与开源替代场景',
                '约 108 MB',
                true,
                this.statusMicrog,
                () => { this.gmsMode = 'microg'; }
              )
            } else if (this.gmsMode === 'full') {
              this.imageDownloadCard(
                'gms_full',
                '完整 GMS 扩展层（MindTheGapps 14 · Google Play 商店）',
                '完整 Play 服务与 Play 商店；首次使用支持内置一键官方认证向导及认证 ID 备份/导入',
                '约 412 MB',
                true,
                this.statusGmsFull,
                () => { this.gmsMode = 'full'; }
              )
            }
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)

          // 4. Scenario Presets
          Column({ space: Spacing.SM }) {
            Text('性能场景')
              .fontSize(FontSize.BODY_MD)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_secondary'))
            if (this.compactLayout) {
              Column({ space: Spacing.SM }) {
                this.scenarioCard('normal', '普通多开', '4 核 · 4 GB', '日常应用均衡流畅')
                this.scenarioCard('performance', '性能模式', '8 核 · 6 GB', '高帧率满血体验')
                this.scenarioCard('extreme', '极致多开', '2 核 · 2 GB', '轻量低占用环境')
              }
              .width('100%')
            } else {
              Row({ space: Spacing.MD }) {
                this.scenarioCard('normal', '普通多开', '4 核 · 4 GB', '日常应用均衡流畅')
                this.scenarioCard('performance', '性能模式', '8 核 · 6 GB', '高帧率满血体验')
                this.scenarioCard('extreme', '极致多开', '2 核 · 2 GB', '轻量低占用环境')
              }
              .width('100%')
            }
          }
          .width('100%')
          .alignItems(HorizontalAlign.Start)

          // 5. Graphics Engine, Refresh Rate, Launch Mode & Disk Size
          Column({ space: Spacing.MD }) {
            Row({ space: Spacing.MD }) {
              Text('渲染引擎')
                .fontSize(FontSize.BODY_MD)
                .fontColor($r('sys.color.font_secondary'))
                .width(64)
              Flex({
                wrap: FlexWrap.Wrap,
                space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
              }) {
                CreateSegmentChip({
                  label: 'Vulkan 加速',
                  active: this.gpuMode === 'vulkan',
                  onTap: () => { this.animateSelection(() => { this.gpuMode = 'vulkan'; }); }
                })
                CreateSegmentChip({
                  label: 'OpenGL ES',
                  active: this.gpuMode === 'gles',
                  onTap: () => { this.animateSelection(() => { this.gpuMode = 'gles'; }); }
                })
                CreateSegmentChip({
                  label: 'CPU 软渲',
                  active: this.gpuMode === 'swiftshader',
                  onTap: () => { this.animateSelection(() => { this.gpuMode = 'swiftshader'; }); }
                })
              }
              .layoutWeight(1)
            }
            .width('100%')
            .alignItems(VerticalAlign.Center)

            Row({ space: Spacing.MD }) {
              Text('屏幕帧率')
                .fontSize(FontSize.BODY_MD)
                .fontColor($r('sys.color.font_secondary'))
                .width(64)
              Flex({
                wrap: FlexWrap.Wrap,
                space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
              }) {
                CreateSegmentChip({
                  label: '60 Hz',
                  active: this.refreshRate === 60,
                  onTap: () => { this.animateSelection(() => { this.refreshRate = 60; }); }
                })
                CreateSegmentChip({
                  label: '90 Hz',
                  active: this.refreshRate === 90,
                  onTap: () => { this.animateSelection(() => { this.refreshRate = 90; }); }
                })
                CreateSegmentChip({
                  label: '120 Hz',
                  active: this.refreshRate === 120,
                  onTap: () => { this.animateSelection(() => { this.refreshRate = 120; }); }
                })
              }
              .layoutWeight(1)
            }
            .width('100%')
            .alignItems(VerticalAlign.Center)

            Row({ space: Spacing.MD }) {
              Text('窗口模式')
                .fontSize(FontSize.BODY_MD)
                .fontColor($r('sys.color.font_secondary'))
                .width(64)
              Flex({
                wrap: FlexWrap.Wrap,
                space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
              }) {
                CreateSegmentChip({
                  label: '传统模拟器',
                  active: this.runMode === 'emulator',
                  onTap: () => { this.animateSelection(() => { this.runMode = 'emulator'; }); }
                })
                CreateSegmentChip({
                  label: '自由多窗',
                  active: this.runMode === 'multiwindow',
                  onTap: () => { this.animateSelection(() => { this.runMode = 'multiwindow'; }); }
                })
              }
              .layoutWeight(1)
            }
            .width('100%')
            .alignItems(VerticalAlign.Center)

            Row({ space: Spacing.MD }) {
              Text('存储空间')
                .fontSize(FontSize.BODY_MD)
                .fontColor($r('sys.color.font_secondary'))
                .width(64)
              Flex({
                wrap: FlexWrap.Wrap,
                space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
              }) {
                ForEach(DISK_SIZE_OPTIONS_GB, (gb: number) => {
                  CreateSegmentChip({
                    label: `${gb} GB`,
                    active: this.diskLimitGb === gb,
                    onTap: () => { this.animateSelection(() => { this.diskLimitGb = gb; }); }
                  })
                }, (gb: number) => `create_disk_${gb}`)
              }
              .layoutWeight(1)
            }
            .width('100%')
            .alignItems(VerticalAlign.Center)
          }
          .width('100%')
          .padding(Spacing.LG)
          .borderRadius(Radius.CARD)
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: 0.6, color: $r('sys.color.comp_divider') })

          // 6. Compact Disk Mode
          Row({ space: Spacing.MD }) {
            Column({ space: Spacing.XS }) {
              Text('独立隔离数据分区（精简缓存模式）')
                .fontSize(FontSize.BODY_MD)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_primary'))
              Text('每台设备均拥有独立 /data 与 /sdcard 目录，互不干扰')
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_tertiary'))
            }
            .alignItems(HorizontalAlign.Start)
            .layoutWeight(1)

            Toggle({ type: ToggleType.Switch, isOn: this.compactDisk })
              .selectedColor($r('sys.color.brand'))
              .onChange((isOn: boolean) => {
                this.compactDisk = isOn;
              })
          }
          .width('100%')
          .padding({ left: Spacing.LG, right: Spacing.LG, top: Spacing.MD, bottom: Spacing.MD })
          .borderRadius(Radius.CARD)
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: 0.6, color: $r('sys.color.comp_divider') })
        }
        .width('100%')
        .padding({ left: Spacing.XXL, right: Spacing.XXL, top: Spacing.SM, bottom: Spacing.LG })
      }
      .width('100%')
      .layoutWeight(1)
      .align(Alignment.TopStart)
      .scrollBar(BarState.Auto)
      .scrollBarWidth(3)
      .scrollBarColor($r('sys.color.comp_divider'))

      Divider().color($r('sys.color.comp_divider')).opacity(0.4)

      Row({ space: Spacing.MD }) {
        if (!this.compactLayout) {
          Text(`将创建 ${this.count} 台独立 Android 14 设备`)
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_tertiary'))
        }
        Blank()
        Button('取消', { type: ButtonType.Capsule })
          .height(ControlSize.BTN_MD)
          .padding({ left: Spacing.XL, right: Spacing.XL })
          .fontSize(FontSize.BODY_LG)
          .fontColor($r('sys.color.font_primary'))
          .backgroundColor($r('sys.color.comp_background_tertiary'))
          .hoverEffect(HoverEffect.Highlight)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => {
            if (this.activeDownloadId.length > 0) {
              this.cancelImageDownload();
            }
            this.onCancel();
          })

        Button('立即创建', { type: ButtonType.Capsule })
          .height(ControlSize.BTN_MD)
          .padding({ left: Spacing.XXL, right: Spacing.XXL })
          .fontSize(FontSize.BODY_LG)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_on_primary'))
          .backgroundColor($r('sys.color.brand'))
          .enabled(this.activeDownloadId.length === 0)
          .opacity(this.activeDownloadId.length === 0 ? 1.0 : 0.45)
          .hoverEffect(HoverEffect.Highlight)
          .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
          .onClick(() => {
            if (this.gmsMode === 'full' && !this.statusGmsFull.installed) {
              this.onToast('请先点击上方「下载并安装」准备完整 GMS 扩展层，或切换为不启用');
              return;
            }
            if (this.gmsMode === 'microg' && !this.statusMicrog.installed) {
              this.onToast('请先点击上方「下载并安装」准备轻量 microG 扩展层，或切换为不启用');
              return;
            }
            this.onConfirm({
              deviceType: this.deviceType,
              androidVersion: 'Android 14',
              baseImageId: this.baseImageId,
              gmsMode: this.gmsMode,
              count: this.count,
              scenario: this.scenario,
              compactDisk: this.compactDisk,
              namePrefix: this.namePrefix,
              gpuMode: this.gpuMode,
              refreshRate: this.refreshRate,
              runMode: this.runMode,
              diskLimitGb: this.diskLimitGb,
            });
          })
      }
      .width('100%')
      .padding({ left: Spacing.XXL, right: Spacing.XXL, top: Spacing.MD, bottom: Spacing.LG })
    }
    .width('100%')
    .height('100%')
  }
}
