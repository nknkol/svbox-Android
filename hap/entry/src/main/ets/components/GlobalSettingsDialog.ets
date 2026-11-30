import native, { HostCapabilityInfo } from 'libentry.so';
import { autoStartupManager } from '@kit.AbilityKit';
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
  formatMbToGb,
  formatPerfTierLabel,
  getDeviceFormLabel,
  getHostCapability,
  getMaxConcurrentSlots,
  isSystemFreeformWindow
} from '../common/DeviceProfile';
import { defaultGlobalSettings, DeviceInstance, GlobalSettings } from '../model/InstanceModel';

@Component
export struct GlobalSettingsSheet {
  initialSettings: GlobalSettings | undefined = undefined;
  filesDir: string = '';
  @Prop instances: DeviceInstance[] = [];
  @Prop runningInstanceIds: string[] = [];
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
  @State private fusionDeviceId: string = 'inst_0';
  @State private autoStartFusionOnLaunch: boolean = false;
  @State private bridgeNotifications: boolean = true;
  @State private wallResolutionKey: string = '960x540';
  @State private wallColumns: number = 0;
  @State private sysAutoStartupText: string = '未检测到系统开机自启';
  @State private dirStatusHint: string = '';
  @State private hostCap: HostCapabilityInfo | undefined = undefined;

  @State private savedAutoBootDefault: boolean = false;
  @State private savedBatchStartIntervalSec: number = 3;
  @State private savedWindowArrangeMode: string = 'grid';
  @State private savedBackupDir: string = '/storage/Users/currentUser/Download/svbox-backups';
  @State private savedFusionDeviceId: string = 'inst_0';
  @State private savedAutoStartFusionOnLaunch: boolean = false;
  @State private savedBridgeNotifications: boolean = true;
  @State private savedWallResolutionKey: string = '960x540';
  @State private savedWallColumns: number = 0;

  aboutToAppear(): void {
    const def: GlobalSettings = defaultGlobalSettings();
    const src: GlobalSettings = this.initialSettings ?? def;
    this.autoBootDefault = src.autoBootDefault;
    this.batchStartIntervalSec = src.batchStartIntervalSec;
    this.windowArrangeMode = src.windowArrangeMode;
    this.backupDir = src.backupDir;
    this.sortBy = src.sortBy;
    this.viewMode = src.viewMode;
    this.fusionDeviceId = src.fusionDeviceId ?? '';
    this.autoStartFusionOnLaunch = src.autoStartFusionOnLaunch === true;
    this.bridgeNotifications = src.bridgeNotifications !== false;
    this.wallResolutionKey = src.wallResolutionKey && src.wallResolutionKey.length > 0 ? src.wallResolutionKey : '960x540';
    this.wallColumns = src.wallColumns ?? 0;

    this.savedAutoBootDefault = src.autoBootDefault;
    this.savedBatchStartIntervalSec = src.batchStartIntervalSec;
    this.savedWindowArrangeMode = src.windowArrangeMode;
    this.savedBackupDir = src.backupDir;
    this.savedFusionDeviceId = src.fusionDeviceId ?? '';
    this.savedAutoStartFusionOnLaunch = this.autoStartFusionOnLaunch;
    this.savedBridgeNotifications = this.bridgeNotifications;
    this.savedWallResolutionKey = this.wallResolutionKey;
    this.savedWallColumns = this.wallColumns;
    this.hostCap = getHostCapability(this.filesDir);
    try {
      autoStartupManager.getAutoStartupStatusForSelf().then((enabled: boolean) => {
        this.sysAutoStartupText = enabled ? '已在系统设置开启开机自启' : '未开启（可在系统设置 → 应用启动管理中开启）';
      }).catch(() => {
        this.sysAutoStartupText = '可在系统设置 → 应用启动管理中配置';
      });
    } catch (_e) {
      this.sysAutoStartupText = '可在系统设置 → 应用启动管理中配置';
    }
  }

  private isCompact(): boolean {
    return this.compactLayout || (this.containerWidthVp > 0 && this.containerWidthVp < 560);
  }

  private isCurrentFusionRunning(): boolean {
    if (this.savedFusionDeviceId.length === 0) {
      return false;
    }
    return this.runningInstanceIds.indexOf(this.savedFusionDeviceId) >= 0;
  }

  private normalizedBackupDir(): string {
    const trimmed: string = this.backupDir.trim();
    return trimmed.length > 0 ? trimmed : '/storage/Users/currentUser/Download/svbox-backups';
  }

  private hasUnsavedChanges(): boolean {
    return this.autoBootDefault !== this.savedAutoBootDefault ||
      this.batchStartIntervalSec !== this.savedBatchStartIntervalSec ||
      this.windowArrangeMode !== this.savedWindowArrangeMode ||
      this.normalizedBackupDir() !== this.savedBackupDir ||
      this.fusionDeviceId !== this.savedFusionDeviceId ||
      this.autoStartFusionOnLaunch !== this.savedAutoStartFusionOnLaunch ||
      this.bridgeNotifications !== this.savedBridgeNotifications ||
      this.wallResolutionKey !== this.savedWallResolutionKey ||
      this.wallColumns !== this.savedWallColumns;
  }

  private isModifiedFromDefault(): boolean {
    const def: GlobalSettings = defaultGlobalSettings();
    return this.autoBootDefault !== def.autoBootDefault ||
      this.batchStartIntervalSec !== def.batchStartIntervalSec ||
      this.windowArrangeMode !== def.windowArrangeMode ||
      this.normalizedBackupDir() !== def.backupDir ||
      this.fusionDeviceId !== def.fusionDeviceId ||
      this.autoStartFusionOnLaunch !== def.autoStartFusionOnLaunch ||
      this.bridgeNotifications !== def.bridgeNotifications ||
      this.wallResolutionKey !== def.wallResolutionKey ||
      this.wallColumns !== def.wallColumns;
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
      this.autoStartFusionOnLaunch = def.autoStartFusionOnLaunch;
      this.bridgeNotifications = def.bridgeNotifications;
      this.wallResolutionKey = def.wallResolutionKey;
      this.wallColumns = def.wallColumns;
      if (!this.isCurrentFusionRunning()) {
        this.fusionDeviceId = def.fusionDeviceId;
      }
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
      fusionDeviceId: this.fusionDeviceId,
      autoStartFusionOnLaunch: this.autoStartFusionOnLaunch,
      bridgeNotifications: this.bridgeNotifications,
      wallResolutionKey: this.wallResolutionKey,
      wallColumns: this.wallColumns,
    };
    this.animateSelect(() => {
      this.backupDir = cleanDir;
      this.savedAutoBootDefault = next.autoBootDefault;
      this.savedBatchStartIntervalSec = next.batchStartIntervalSec;
      this.savedWindowArrangeMode = next.windowArrangeMode;
      this.savedBackupDir = next.backupDir;
      this.savedFusionDeviceId = next.fusionDeviceId;
      this.savedAutoStartFusionOnLaunch = next.autoStartFusionOnLaunch;
      this.savedBridgeNotifications = next.bridgeNotifications;
      this.savedWallResolutionKey = next.wallResolutionKey;
      this.savedWallColumns = next.wallColumns;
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

  @Builder
  private capMetricPill(label: string, val: string) {
    Column({ space: 2 }) {
      Text(label)
        .fontSize(FontSize.BADGE)
        .fontColor($r('sys.color.font_tertiary'))
      Text(val)
        .fontSize(FontSize.CAPTION)
        .fontWeight(FontWeight.Medium)
        .fontColor($r('sys.color.font_primary'))
    }
    .padding({ left: Spacing.MD, right: Spacing.MD, top: Spacing.SM, bottom: Spacing.SM })
    .borderRadius(Radius.MD)
    .backgroundColor($r('sys.color.background_secondary'))
    .alignItems(HorizontalAlign.Start)
  }

  build() {
    Column({ space: 0 }) {
      // Top Header Bar with dynamic Reset / Save buttons
      Row({ space: Spacing.SM }) {
        Column({ space: 2 }) {
          Text('应用设置')
            .fontSize(this.isCompact() ? FontSize.TITLE_MD : FontSize.TITLE_LG)
            .fontWeight(FontWeight.Bold)
            .fontColor($r('sys.color.font_primary'))
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
          Text(`Android 空间 · ${getDeviceFormLabel()}`)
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
          // 1. Global Single Fusion Mode Binding Card
          Column({ space: Spacing.SM }) {
            Row({ space: Spacing.SM }) {
              Text('融合模式绑定设备')
                .fontSize(FontSize.BODY_MD)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_secondary'))
                .layoutWeight(1)
              Text('全局限 1 台')
                .fontSize(FontSize.BADGE)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_emphasize'))
                .padding({ left: Spacing.SM, right: Spacing.SM, top: 2, bottom: 2 })
                .borderRadius(Radius.BADGE)
                .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
            }
            .width('100%')

            Text('融合模式允许将安卓应用作为独立原生窗口与系统融合运行，支持分屏与任务切换。其余设备将自动以传统模式运行；当前绑定的设备关机后可随时切换。')
              .fontSize(FontSize.MICRO)
              .fontColor($r('sys.color.font_tertiary'))
              .lineHeight(17)

            if (this.isCurrentFusionRunning()) {
              Row({ space: Spacing.XS + 2 }) {
                SymbolGlyph($r('sys.symbol.lock'))
                  .fontSize(IconSize.XS)
                  .fontColor([$r('sys.color.alert')])
                Text('当前融合模式设备正在运行中，请先停止该设备后再切换绑定对象')
                  .fontSize(FontSize.MICRO)
                  .fontColor($r('sys.color.alert'))
                  .layoutWeight(1)
              }
              .width('100%')
              .padding({ left: Spacing.SM, right: Spacing.SM, top: Spacing.XS + 2, bottom: Spacing.XS + 2 })
              .borderRadius(Radius.SM)
              .backgroundColor('#1FED6F21')
            }

            Flex({
              wrap: FlexWrap.Wrap,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
            }) {
              Button('不启用（全部传统模式）', { type: ButtonType.Capsule })
                .height(ControlSize.BTN_SM)
                .padding({ left: Spacing.MD, right: Spacing.MD })
                .fontSize(FontSize.CAPTION)
                .fontColor(this.fusionDeviceId === '' ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
                .backgroundColor(this.fusionDeviceId === '' ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
                .enabled(!this.isCurrentFusionRunning())
                .opacity(this.isCurrentFusionRunning() ? 0.5 : 1.0)
                .onClick(() => {
                  this.animateSelect(() => { this.fusionDeviceId = ''; });
                })

              ForEach(
                this.instances,
                (inst: DeviceInstance) => {
                  Button(`#${inst.index} ${inst.name}`, { type: ButtonType.Capsule })
                    .height(ControlSize.BTN_SM)
                    .padding({ left: Spacing.MD, right: Spacing.MD })
                    .fontSize(FontSize.CAPTION)
                    .fontColor(this.fusionDeviceId === inst.id ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
                    .backgroundColor(this.fusionDeviceId === inst.id ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
                    .enabled(!this.isCurrentFusionRunning())
                    .opacity(this.isCurrentFusionRunning() ? 0.5 : 1.0)
                    .onClick(() => {
                      this.animateSelect(() => { this.fusionDeviceId = inst.id; });
                    })
                },
                (inst: DeviceInstance): string => `fuse_${inst.id}_${this.fusionDeviceId === inst.id ? 1 : 0}_${this.isCurrentFusionRunning() ? 1 : 0}`
              )
            }
            .width('100%')

            Divider().strokeWidth(0.5).color($r('sys.color.comp_divider'))

            Row({ space: Spacing.MD }) {
              Column({ space: Spacing.XS }) {
                Text('启动应用时自动拉起融合模式')
                  .fontSize(FontSize.BODY_MD)
                  .fontColor($r('sys.color.font_primary'))
                Text(`后台静默启动融合设备（不弹桌面）。系统开机自启：${this.sysAutoStartupText}`)
                  .fontSize(FontSize.MICRO)
                  .fontColor($r('sys.color.font_tertiary'))
                  .lineHeight(16)
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)

              Toggle({ type: ToggleType.Switch, isOn: this.autoStartFusionOnLaunch })
                .selectedColor($r('sys.color.brand'))
                .onChange((v: boolean) => { this.autoStartFusionOnLaunch = v; })
            }
            .width('100%')
            .alignItems(VerticalAlign.Center)

            Row({ space: Spacing.MD }) {
              Column({ space: Spacing.XS }) {
                Text('Android 通知桥接')
                  .fontSize(FontSize.BODY_MD)
                  .fontColor($r('sys.color.font_primary'))
                Text('将融合模式设备内的应用消息同步到鸿蒙系统通知栏，点击通知可直达对应应用窗口')
                  .fontSize(FontSize.MICRO)
                  .fontColor($r('sys.color.font_tertiary'))
                  .lineHeight(16)
              }
              .alignItems(HorizontalAlign.Start)
              .layoutWeight(1)

              Toggle({ type: ToggleType.Switch, isOn: this.bridgeNotifications })
                .selectedColor($r('sys.color.brand'))
                .onChange((v: boolean) => { this.bridgeNotifications = v; })
            }
            .width('100%')
            .alignItems(VerticalAlign.Center)

            Divider().strokeWidth(0.5).color($r('sys.color.comp_divider'))

            Column({ space: Spacing.XS }) {
              Text('嵌入管理器（多开墙）统一分辨率与比例')
                .fontSize(FontSize.BODY_MD)
                .fontColor($r('sys.color.font_primary'))
              Text('确保所有嵌入管理器的游戏多开画面分辨率一致、等比例对齐显示')
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_tertiary'))
              Flex({
                wrap: FlexWrap.Wrap,
                space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
              }) {
                ForEach(['960x540', '1280x720', '540x960', '720x1280'], (rk: string) => {
                  Button(rk === '960x540' ? '960×540（横屏轻快）' :
                    (rk === '1280x720' ? '1280×720（横屏高清）' :
                    (rk === '540x960' ? '540×960（竖屏轻快）' : '720×1280（竖屏高清）')), { type: ButtonType.Capsule })
                    .height(ControlSize.BTN_SM)
                    .padding({ left: Spacing.MD, right: Spacing.MD })
                    .fontSize(FontSize.CAPTION)
                    .fontColor(this.wallResolutionKey === rk ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
                    .backgroundColor(this.wallResolutionKey === rk ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
                    .onClick(() => {
                      this.animateSelect(() => { this.wallResolutionKey = rk; });
                    })
                }, (rk: string): string => `wall_res_${rk}_${this.wallResolutionKey === rk ? 1 : 0}`)
              }
              .width('100%')
              .margin({ top: Spacing.XS })
            }
            .width('100%')
            .alignItems(HorizontalAlign.Start)
          }
          .width('100%')
          .padding(this.isCompact() ? Spacing.MD : Spacing.LG)
          .borderRadius(Radius.CARD)
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: 0.6, color: $r('sys.color.comp_divider') })
          .alignItems(HorizontalAlign.Start)

          // 2. Host Hardware Performance Capability Card (clean product copy)
          if (this.hostCap) {
            Column({ space: Spacing.SM }) {
              Row({ space: Spacing.SM }) {
                Text('本机性能评估')
                  .fontSize(FontSize.BODY_MD)
                  .fontWeight(FontWeight.Medium)
                  .fontColor($r('sys.color.font_secondary'))
                  .layoutWeight(1)
                Text(formatPerfTierLabel(this.hostCap.perfTier))
                  .fontSize(FontSize.BADGE)
                  .fontWeight(FontWeight.Medium)
                  .fontColor($r('sys.color.confirm'))
                  .padding({ left: Spacing.SM, right: Spacing.SM, top: 2, bottom: 2 })
                  .borderRadius(Radius.BADGE)
                  .backgroundColor('#1F64BB5C')
              }
              .width('100%')

              Flex({
                wrap: FlexWrap.Wrap,
                space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
              }) {
                this.capMetricPill('同时运行上限', `${getMaxConcurrentSlots(this.hostCap)} 台`)
                this.capMetricPill('安全内存配额', formatMbToGb(this.hostCap.safeMemBudgetMb))
                this.capMetricPill('单设备核心上限', `${this.hostCap.maxGuestCores} 核`)
                this.capMetricPill('原生分辨率', this.hostCap.allowNativeResolution ? '已解锁' : '旗舰机型专享')
              }
              .width('100%')

              Text('系统会根据当前已运行设备的内存分配动态校验剩余空间，防止同时运行多台设备时超出硬件承载上限。')
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_tertiary'))
                .lineHeight(16)
            }
            .width('100%')
            .padding(this.isCompact() ? Spacing.MD : Spacing.LG)
            .borderRadius(Radius.CARD)
            .backgroundColor($r('sys.color.comp_background_primary'))
            .border({ width: 0.6, color: $r('sys.color.comp_divider') })
            .alignItems(HorizontalAlign.Start)
          }

          // 3. Startup & Multi-instance behavior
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
                Text('关闭后仅打开设备管理面板，按需启动指定设备')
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
                Text('批量启动间隔（秒）')
                  .fontSize(FontSize.BODY_LG)
                  .fontColor($r('sys.color.font_primary'))
                Text('错峰启动多台设备，降低瞬间资源占用')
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

          // 4. Window Arrangement (only relevant in System Freeform mode: PC & Tablet Freeform)
          if (isSystemFreeformWindow()) {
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
          }

          // 5. Backup Directory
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
          bottom: Spacing.XXL + Spacing.MD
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
