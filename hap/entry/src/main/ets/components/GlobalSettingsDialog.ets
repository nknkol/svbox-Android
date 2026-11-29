import native from 'libentry.so';
import {
  ControlSize,
  FontSize,
  IconSize,
  Motion,
  Radius,
  Spacing
} from '../common/DesignTokens';
import { defaultGlobalSettings, GlobalSettings } from '../model/InstanceModel';

@Component
export struct GlobalSettingsSheet {
  initialSettings: GlobalSettings | undefined = undefined;
  @Prop compactLayout: boolean = false;
  @Prop embeddedTab: boolean = false;
  onSave: (next: GlobalSettings) => void = (): void => {};
  onCancel: () => void = (): void => {};
  onToast: (msg: string) => void = (): void => {};

  @State private containerWidthVp: number = 0;

  @State private autoBootDefault: boolean = false;
  @State private batchStartIntervalSec: number = 3;
  @State private windowArrangeMode: string = 'grid';
  @State private backupDir: string = '/storage/Users/currentUser/Download/svbox-backups';
  @State private sortBy: string = 'index';
  @State private viewMode: string = 'card';
  @State private dirStatusHint: string = '';

  @State private savedAutoBootDefault: boolean = false;
  @State private savedBatchStartIntervalSec: number = 3;
  @State private savedWindowArrangeMode: string = 'grid';
  @State private savedBackupDir: string = '/storage/Users/currentUser/Download/svbox-backups';

  aboutToAppear(): void {
    const def: GlobalSettings = defaultGlobalSettings();
    const src: GlobalSettings = this.initialSettings ?? def;
    this.autoBootDefault = src.autoBootDefault;
    this.batchStartIntervalSec = src.batchStartIntervalSec;
    this.windowArrangeMode = src.windowArrangeMode;
    this.backupDir = src.backupDir;
    this.sortBy = src.sortBy;
    this.viewMode = src.viewMode;

    this.savedAutoBootDefault = src.autoBootDefault;
    this.savedBatchStartIntervalSec = src.batchStartIntervalSec;
    this.savedWindowArrangeMode = src.windowArrangeMode;
    this.savedBackupDir = src.backupDir;
  }

  private isCompact(): boolean {
    return this.compactLayout || (this.containerWidthVp > 0 && this.containerWidthVp < 560);
  }

  private normalizedBackupDir(): string {
    const trimmed: string = this.backupDir.trim();
    return trimmed.length > 0 ? trimmed : '/storage/Users/currentUser/Download/svbox-backups';
  }

  private hasUnsavedChanges(): boolean {
    return this.autoBootDefault !== this.savedAutoBootDefault ||
      this.batchStartIntervalSec !== this.savedBatchStartIntervalSec ||
      this.windowArrangeMode !== this.savedWindowArrangeMode ||
      this.normalizedBackupDir() !== this.savedBackupDir;
  }

  private isModifiedFromDefault(): boolean {
    const def: GlobalSettings = defaultGlobalSettings();
    return this.autoBootDefault !== def.autoBootDefault ||
      this.batchStartIntervalSec !== def.batchStartIntervalSec ||
      this.windowArrangeMode !== def.windowArrangeMode ||
      this.normalizedBackupDir() !== def.backupDir;
  }

  private animateSelect(fn: () => void): void {
    try {
      this.getUIContext().animateTo({
        duration: Motion.DUR_SHORT,
        curve: Motion.SPRING_SNAPPY
      }, fn);
    } catch (_e) {
      fn();
    }
  }

  private resetToDefaults(): void {
    const def: GlobalSettings = defaultGlobalSettings();
    this.animateSelect(() => {
      this.autoBootDefault = def.autoBootDefault;
      this.batchStartIntervalSec = def.batchStartIntervalSec;
      this.windowArrangeMode = def.windowArrangeMode;
      this.backupDir = def.backupDir;
      this.dirStatusHint = '';
    });
    if (this.hasUnsavedChanges()) {
      this.onToast('已恢复默认配置，点击顶部「保存」生效');
    } else {
      this.onToast('当前已是默认配置');
    }
  }

  private handleSave(): void {
    const cleanDir: string = this.normalizedBackupDir();
    const next: GlobalSettings = {
      autoBootDefault: this.autoBootDefault,
      batchStartIntervalSec: this.batchStartIntervalSec,
      windowArrangeMode: this.windowArrangeMode,
      backupDir: cleanDir,
      sortBy: this.sortBy,
      viewMode: this.viewMode,
    };
    this.animateSelect(() => {
      this.backupDir = cleanDir;
      this.savedAutoBootDefault = next.autoBootDefault;
      this.savedBatchStartIntervalSec = next.batchStartIntervalSec;
      this.savedWindowArrangeMode = next.windowArrangeMode;
      this.savedBackupDir = next.backupDir;
    });
    this.onSave(next);
  }

  @Builder
  private arrangeModeCard(key: string, title: string, desc: string) {
    Column({ space: Spacing.XS }) {
      Text(title)
        .fontSize(FontSize.BODY_MD)
        .fontWeight(FontWeight.Medium)
        .fontColor(
          this.windowArrangeMode === key
            ? $r('sys.color.font_emphasize')
            : $r('sys.color.font_primary')
        )
      Text(desc)
        .fontSize(FontSize.MICRO)
        .fontColor($r('sys.color.font_tertiary'))
    }
    .width(this.isCompact() ? '100%' : undefined)
    .layoutWeight(this.isCompact() ? 0 : 1)
    .padding(Spacing.MD)
    .alignItems(HorizontalAlign.Start)
    .borderRadius(Radius.MD)
    .backgroundColor(
      this.windowArrangeMode === key
        ? $r('sys.color.comp_emphasize_tertiary')
        : $r('sys.color.background_secondary')
    )
    .border({
      width: this.windowArrangeMode === key ? 1.5 : 0.6,
      color: this.windowArrangeMode === key ? $r('sys.color.brand') : $r('sys.color.comp_divider')
    })
    .animation({ duration: Motion.DUR_SHORT, curve: Motion.SPRING_SNAPPY })
    .hoverEffect(HoverEffect.Highlight)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.97 })
    .onClick(() => {
      this.animateSelect(() => { this.windowArrangeMode = key; });
    })
  }

  build() {
    Column({ space: 0 }) {
      // Top Header Bar with dynamic Reset / Save buttons (no bottom footer bar)
      Row({ space: Spacing.SM }) {
        Column({ space: 2 }) {
          Text('设置中心')
            .fontSize(this.isCompact() ? FontSize.TITLE_MD : FontSize.TITLE_LG)
            .fontWeight(FontWeight.Bold)
            .fontColor($r('sys.color.font_primary'))
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
          Text('svbox Android · HarmonyOS')
            .fontSize(FontSize.MICRO)
            .fontColor($r('sys.color.font_tertiary'))
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        Row({ space: Spacing.SM }) {
          if (this.hasUnsavedChanges() || this.isModifiedFromDefault()) {
            Button(this.containerWidthVp > 0 && this.containerWidthVp < 380 ? '默认' : '恢复默认', { type: ButtonType.Capsule })
              .height(ControlSize.BTN_SM)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.font_secondary'))
              .backgroundColor($r('sys.color.comp_background_tertiary'))
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .transition(Motion.pillPopTransition())
              .onClick(() => {
                this.resetToDefaults();
              })
          }

          if (this.hasUnsavedChanges()) {
            Button('保存', { type: ButtonType.Capsule })
              .height(ControlSize.BTN_SM)
              .padding({ left: Spacing.LG, right: Spacing.LG })
              .fontSize(FontSize.CAPTION)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_on_primary'))
              .backgroundColor($r('sys.color.brand'))
              .hoverEffect(HoverEffect.Highlight)
              .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.95 })
              .transition(Motion.pillPopTransition())
              .onClick(() => {
                this.handleSave();
              })
          }

          if (!this.embeddedTab) {
            Button({ type: ButtonType.Circle }) {
              SymbolGlyph($r('sys.symbol.xmark'))
                .fontSize(IconSize.SM)
                .fontColor([$r('sys.color.icon_primary')])
            }
            .width(ControlSize.BTN_SM)
            .height(ControlSize.BTN_SM)
            .backgroundColor($r('sys.color.comp_background_tertiary'))
            .hoverEffect(HoverEffect.Highlight)
            .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
            .onClick(() => {
              this.onCancel();
            })
          }
        }
        .alignItems(VerticalAlign.Center)
        .flexShrink(0)
      }
      .width('100%')
      .padding({
        left: this.isCompact() ? Spacing.LG : Spacing.XXL,
        right: this.isCompact() ? Spacing.LG : Spacing.XXL,
        top: this.embeddedTab ? Spacing.MD : Spacing.LG,
        bottom: Spacing.MD
      })
      .alignItems(VerticalAlign.Center)

      Divider().color($r('sys.color.comp_divider')).opacity(0.35)

      Scroll() {
        Column({ space: Spacing.MD }) {
          // Startup & Multi-instance behavior
          Column({ space: Spacing.MD }) {
            Text('启动与多开')
              .fontSize(FontSize.BODY_MD)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_secondary'))

            Row({ space: Spacing.MD }) {
              Column({ space: Spacing.XS }) {
                Text('启动应用时自动开机默认设备')
                  .fontSize(FontSize.BODY_LG)
                  .fontColor($r('sys.color.font_primary'))
                Text('关闭后仅打开设备管理面板，按需启动指定实例')
                  .fontSize(FontSize.MICRO)
                  .fontColor($r('sys.color.font_tertiary'))
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)

              Toggle({ type: ToggleType.Switch, isOn: this.autoBootDefault })
                .selectedColor($r('sys.color.brand'))
                .onChange((isOn: boolean) => {
                  this.animateSelect(() => { this.autoBootDefault = isOn; });
                })
            }
            .width('100%')

            Divider().color($r('sys.color.comp_divider')).opacity(0.35)

            Row({ space: Spacing.MD }) {
              Column({ space: Spacing.XS }) {
                Text('批量操作间隔（秒）')
                  .fontSize(FontSize.BODY_LG)
                  .fontColor($r('sys.color.font_primary'))
                Text('避免短时间内触发过高 CPU / IO 峰值')
                  .fontSize(FontSize.MICRO)
                  .fontColor($r('sys.color.font_tertiary'))
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)

              Row({ space: Spacing.SM }) {
                Button({ type: ButtonType.Normal }) {
                  SymbolGlyph($r('sys.symbol.minus'))
                    .fontSize(IconSize.SM)
                    .fontColor([
                      this.batchStartIntervalSec > 1
                        ? $r('sys.color.icon_primary')
                        : $r('sys.color.icon_fourth')
                    ])
                }
                .width(ControlSize.BTN_SM)
                .height(ControlSize.BTN_SM)
                .padding(0)
                .borderRadius(Radius.SM)
                .backgroundColor($r('sys.color.comp_background_tertiary'))
                .enabled(this.batchStartIntervalSec > 1)
                .hoverEffect(HoverEffect.Highlight)
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
                .onClick(() => {
                  if (this.batchStartIntervalSec > 1) {
                    this.animateSelect(() => { this.batchStartIntervalSec -= 1; });
                  }
                })

                Text(`${this.batchStartIntervalSec} s`)
                  .fontSize(FontSize.BODY_MD)
                  .fontWeight(FontWeight.Medium)
                  .fontColor($r('sys.color.font_primary'))
                  .width(34)
                  .textAlign(TextAlign.Center)

                Button({ type: ButtonType.Normal }) {
                  SymbolGlyph($r('sys.symbol.plus'))
                    .fontSize(IconSize.SM)
                    .fontColor([
                      this.batchStartIntervalSec < 15
                        ? $r('sys.color.icon_primary')
                        : $r('sys.color.icon_fourth')
                    ])
                }
                .width(ControlSize.BTN_SM)
                .height(ControlSize.BTN_SM)
                .padding(0)
                .borderRadius(Radius.SM)
                .backgroundColor($r('sys.color.comp_background_tertiary'))
                .enabled(this.batchStartIntervalSec < 15)
                .hoverEffect(HoverEffect.Highlight)
                .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.92 })
                .onClick(() => {
                  if (this.batchStartIntervalSec < 15) {
                    this.animateSelect(() => { this.batchStartIntervalSec += 1; });
                  }
                })
              }
              .alignItems(VerticalAlign.Center)
              .flexShrink(0)
            }
            .width('100%')
          }
          .width('100%')
          .padding(this.isCompact() ? Spacing.MD : Spacing.LG)
          .borderRadius(Radius.CARD)
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: 0.6, color: $r('sys.color.comp_divider') })
          .alignItems(HorizontalAlign.Start)

          // Window Arrangement
          Column({ space: Spacing.MD }) {
            Text('窗口排列方式')
              .fontSize(FontSize.BODY_MD)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_secondary'))

            if (this.isCompact()) {
              Column({ space: Spacing.SM }) {
                this.arrangeModeCard('grid', '网格平铺（并排）', '按窗口宽度从左向右自动并排对齐')
                this.arrangeModeCard('cascade', '对角层叠排列', '沿对角线错开排列，方便快速切换窗口')
              }
              .width('100%')
            } else {
              Row({ space: Spacing.MD }) {
                this.arrangeModeCard('grid', '网格平铺（并排）', '按窗口宽度从左向右自动并排对齐')
                this.arrangeModeCard('cascade', '对角层叠排列', '沿对角线错开排列，方便快速切换窗口')
              }
              .width('100%')
            }
          }
          .width('100%')
          .padding(this.isCompact() ? Spacing.MD : Spacing.LG)
          .borderRadius(Radius.CARD)
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: 0.6, color: $r('sys.color.comp_divider') })
          .alignItems(HorizontalAlign.Start)

          // Backup Directory
          Column({ space: Spacing.MD }) {
            Text('数据与备份目录')
              .fontSize(FontSize.BODY_MD)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_secondary'))

            if (this.isCompact()) {
              Column({ space: Spacing.SM }) {
                TextInput({ text: this.backupDir })
                  .width('100%')
                  .height(ControlSize.INPUT_H)
                  .fontSize(FontSize.CAPTION)
                  .fontColor($r('sys.color.font_primary'))
                  .backgroundColor($r('sys.color.background_secondary'))
                  .borderRadius(Radius.MD)
                  .onChange((val: string) => {
                    this.backupDir = val;
                  })

                Row() {
                  if (this.dirStatusHint.length > 0) {
                    Text(this.dirStatusHint)
                      .fontSize(FontSize.MICRO)
                      .fontColor($r('sys.color.confirm'))
                      .layoutWeight(1)
                      .transition(Motion.pillPopTransition())
                  } else {
                    Blank()
                  }
                  Button('检查目录', { type: ButtonType.Capsule })
                    .height(ControlSize.BTN_SM)
                    .padding({ left: Spacing.LG, right: Spacing.LG })
                    .fontSize(FontSize.CAPTION)
                    .fontColor($r('sys.color.font_primary'))
                    .backgroundColor($r('sys.color.comp_background_tertiary'))
                    .hoverEffect(HoverEffect.Highlight)
                    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
                    .onClick(() => {
                      const ok: boolean = native.ensureDir(this.normalizedBackupDir());
                      this.dirStatusHint = ok ? '目录已就绪' : '无法创建目录，请检查路径权限';
                    })
                }
                .width('100%')
                .alignItems(VerticalAlign.Center)
              }
              .width('100%')
            } else {
              Row({ space: Spacing.SM }) {
                TextInput({ text: this.backupDir })
                  .layoutWeight(1)
                  .height(ControlSize.INPUT_H)
                  .fontSize(FontSize.CAPTION)
                  .fontColor($r('sys.color.font_primary'))
                  .backgroundColor($r('sys.color.background_secondary'))
                  .borderRadius(Radius.MD)
                  .onChange((val: string) => {
                    this.backupDir = val;
                  })
                Button('检查目录', { type: ButtonType.Capsule })
                  .height(ControlSize.INPUT_H)
                  .padding({ left: Spacing.LG, right: Spacing.LG })
                  .fontSize(FontSize.CAPTION)
                  .fontColor($r('sys.color.font_primary'))
                  .backgroundColor($r('sys.color.comp_background_tertiary'))
                  .hoverEffect(HoverEffect.Highlight)
                  .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.96 })
                  .onClick(() => {
                    const ok: boolean = native.ensureDir(this.normalizedBackupDir());
                    this.dirStatusHint = ok ? '目录已就绪' : '无法创建目录，请检查路径权限';
                  })
              }
              .width('100%')

              if (this.dirStatusHint.length > 0) {
                Text(this.dirStatusHint)
                  .fontSize(FontSize.MICRO)
                  .fontColor($r('sys.color.confirm'))
                  .transition(Motion.pillPopTransition())
              }
            }
          }
          .width('100%')
          .padding(this.isCompact() ? Spacing.MD : Spacing.LG)
          .borderRadius(Radius.CARD)
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: 0.6, color: $r('sys.color.comp_divider') })
          .alignItems(HorizontalAlign.Start)
        }
        .width('100%')
        .padding({
          left: this.isCompact() ? Spacing.LG : Spacing.XXL,
          right: this.isCompact() ? Spacing.LG : Spacing.XXL,
          top: Spacing.MD,
          bottom: Spacing.XL
        })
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
    .onAreaChange((_oldVal: Area, newVal: Area) => {
      const w: number = Number(newVal.width);
      if (w > 0) {
        this.containerWidthVp = w;
      }
    })
  }
}
