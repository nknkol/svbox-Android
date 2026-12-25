import native from 'libentry.so';
import { LengthUnit } from '@kit.ArkUI';
import { findPresetByKey, ResolutionPresetItem } from '../common/AppWindowPrefs';
import { daemonClient, DaemonRuntimeStatus, daemonXComponentId } from '../common/DaemonClient';
import { ControlSize, FontSize, IconSize, Radius, Spacing } from '../common/DesignTokens';
import { getAppLang, tr } from '../common/I18n';
import { DeviceInstance } from '../model/InstanceModel';

@Component
export struct MultiOpenWallView {
  @Prop instances: DeviceInstance[] = [];
  @Prop wallInstanceIds: string[] = [];
  @Prop runningStatuses: DaemonRuntimeStatus[] = [];
  @Prop wallResolutionKey: string = '960x540';
  @Prop wallColumns: number = 0;
  @Prop compactLayout: boolean = false;
  onStartIntoWall: (inst: DeviceInstance) => void = (): void => {};
  onBatchStartWall: () => void = (): void => {};
  onPopOutStandalone: (inst: DeviceInstance) => void = (): void => {};
  onHideToBackground: (inst: DeviceInstance) => void = (): void => {};
  onStopInstance: (inst: DeviceInstance) => void = (): void => {};
  onChangeWallRes: (resKey: string) => void = (): void => {};
  onChangeWallCols: (cols: number) => void = (): void => {};
  onFocusChange: (id: string) => void = (): void => {};

  @StorageProp('appLang') appLang: string = getAppLang();
  @State private focusedId: string = '';
  @State private showFocusChrome: boolean = false;
  @State private wallW: number = 960;
  @State private wallH: number = 600;

  private setFocused(id: string): void {
    this.focusedId = id;
    this.showFocusChrome = false;
    this.onFocusChange(id);
  }

  private getFocusedInstance(): DeviceInstance | undefined {
    if (this.focusedId.length === 0) return undefined;
    const list: DeviceInstance[] = this.getWallInstances();
    for (let i: number = 0; i < list.length; i++) {
      if (list[i].id === this.focusedId) return list[i];
    }
    return undefined;
  }

  private computeFocusedSurfaceSize(): number[] {
    const preset: ResolutionPresetItem = this.getWallPreset();
    const aspect: number = preset.w / Math.max(1, preset.h);
    const availW: number = Math.max(240, this.wallW);
    const availH: number = Math.max(200, this.wallH);
    let fitW: number = availW;
    let fitH: number = fitW / aspect;
    if (fitH > availH) {
      fitH = availH;
      fitW = fitH * aspect;
    }
    return [Math.max(160, Math.floor(fitW)), Math.max(120, Math.floor(fitH))];
  }

  private getWallPreset(): ResolutionPresetItem {
    return findPresetByKey(this.wallResolutionKey && this.wallResolutionKey.length > 0 ? this.wallResolutionKey : '960x540');
  }

  private getWallInstances(): DeviceInstance[] {
    const out: DeviceInstance[] = [];
    for (let i: number = 0; i < this.wallInstanceIds.length; i++) {
      const id: string = this.wallInstanceIds[i];
      for (let j: number = 0; j < this.instances.length; j++) {
        if (this.instances[j].id === id) {
          out.push(this.instances[j]);
          break;
        }
      }
    }
    return out;
  }

  private getTraditionalCandidates(): DeviceInstance[] {
    const out: DeviceInstance[] = [];
    for (let i: number = 0; i < this.instances.length; i++) {
      if (this.instances[i].runMode !== 'multiwindow') {
        out.push(this.instances[i]);
      }
    }
    return out;
  }

  private getStatusOf(id: string): DaemonRuntimeStatus | undefined {
    for (let i: number = 0; i < this.runningStatuses.length; i++) {
      if (this.runningStatuses[i].instanceId === id) {
        return this.runningStatuses[i];
      }
    }
    return undefined;
  }

  private isInstanceRunning(id: string): boolean {
    const st: DaemonRuntimeStatus | undefined = this.getStatusOf(id);
    return st !== undefined && st.running;
  }

  private effectiveCols(tileCount: number): number {
    if (this.focusedId.length > 0) return 1;
    if (this.wallColumns === 2 || this.wallColumns === 3) {
      return Math.min(tileCount, this.wallColumns);
    }
    if (tileCount <= 1) return 1;
    if (this.compactLayout) return 1;
    if (tileCount <= 4) return 2;
    return this.wallW >= 1200 ? 3 : 2;
  }

  private computeTileSurfaceSize(tileCount: number): number[] {
    const preset: ResolutionPresetItem = this.getWallPreset();
    const aspect: number = preset.w / Math.max(1, preset.h);
    const cols: number = this.effectiveCols(tileCount);
    const rows: number = Math.max(1, Math.ceil(tileCount / cols));
    const gap: number = Spacing.MD;
    const headerH: number = 34;
    const availW: number = Math.max(180, (this.wallW - gap * (cols + 1)) / cols);
    const availH: number = Math.max(140, (this.wallH - gap * (rows + 1)) / rows - headerH);

    let fitW: number = availW;
    let fitH: number = fitW / aspect;
    if (fitH > availH) {
      fitH = availH;
      fitW = fitH * aspect;
    }
    return [Math.max(120, Math.floor(fitW)), Math.max(90, Math.floor(fitH))];
  }

  private isNarrowTile(totalCount: number): boolean {
    const cols: number = this.effectiveCols(totalCount);
    const estTileW: number = (this.wallW - Spacing.MD * (cols + 1)) / Math.max(1, cols);
    return this.compactLayout || cols >= 3 || estTileW < 380;
  }

  @Builder
  private tileActionIcon(sym: Resource, active: boolean, danger: boolean, compact: boolean, onTap: () => void) {
    Button({ type: ButtonType.Normal }) {
      SymbolGlyph(sym)
        .fontSize(compact ? 13 : 14)
        .fontColor([danger ? $r('sys.color.warning') : (active ? $r('sys.color.brand') : $r('sys.color.icon_primary'))])
    }
    .width(compact ? 22 : 26)
    .height(compact ? 22 : 26)
    .borderRadius(Radius.SM)
    .backgroundColor(active ? $r('sys.color.comp_emphasize_tertiary') : Color.Transparent)
    .hoverEffect(HoverEffect.Highlight)
    .clickEffect({ level: ClickEffectLevel.LIGHT, scale: 0.9 })
    .onClick(onTap)
  }

  @Builder
  private tileOverflowMenu(inst: DeviceInstance) {
    Menu() {
      MenuItem({ content: tr('回到桌面 (Home)', 'Home', this.appLang) })
        .onClick(() => {
          native.daemonSendNavKey(inst.id, 'home', 0);
        })
      MenuItem({
        content: (this.getStatusOf(inst.id)?.muted === true)
          ? tr('取消静音', 'Unmute', this.appLang)
          : tr('静音', 'Mute', this.appLang)
      })
        .onClick(() => {
          const curMuted: boolean = this.getStatusOf(inst.id)?.muted === true;
          native.daemonSetMuted(inst.id, !curMuted);
        })
      MenuItem({ content: tr('弹出独立窗口', 'Pop Out Window', this.appLang) })
        .onClick(() => {
          if (this.focusedId === inst.id) this.setFocused('');
          this.onPopOutStandalone(inst);
        })
      MenuItem({ content: tr('隐藏到后台运行', 'Hide to Background', this.appLang) })
        .onClick(() => {
          if (this.focusedId === inst.id) this.setFocused('');
          this.onHideToBackground(inst);
        })
    }
  }

  @Builder
  private wallTile(inst: DeviceInstance, totalCount: number) {
    Column() {
      // Tile Header Bar (adapts cleanly for narrow / 3-col tiles without clipping)
      Row({ space: this.isNarrowTile(totalCount) ? 2 : Spacing.XS }) {
        Circle({ width: 7, height: 7 })
          .fill(this.isInstanceRunning(inst.id) ? $r('sys.color.confirm') : $r('sys.color.alert'))
          .flexShrink(0)
        Text(`#${inst.index} ${inst.name}`)
          .fontSize(FontSize.CAPTION)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_primary'))
          .maxLines(1)
          .textOverflow({ overflow: TextOverflow.Ellipsis })
          .layoutWeight(1)

        if (!this.isNarrowTile(totalCount)) {
          Text(`${this.getStatusOf(inst.id)?.fps ?? 0}/${inst.refreshRate}Hz`)
            .fontSize(FontSize.MICRO)
            .fontColor($r('sys.color.font_emphasize'))
            .padding({ left: 6, right: 6, top: 1, bottom: 1 })
            .borderRadius(Radius.BADGE)
            .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
            .flexShrink(0)
        }

        this.tileActionIcon($r('sys.symbol.chevron_left'), false, false, this.isNarrowTile(totalCount), () => {
          native.daemonSendNavKey(inst.id, 'back', 0);
        })

        if (!this.isNarrowTile(totalCount)) {
          this.tileActionIcon($r('sys.symbol.house'), false, false, false, () => {
            native.daemonSendNavKey(inst.id, 'home', 0);
          })
          this.tileActionIcon(
            (this.getStatusOf(inst.id)?.muted === true) ? $r('sys.symbol.speaker_slash') : $r('sys.symbol.speaker_wave_2'),
            this.getStatusOf(inst.id)?.muted === true,
            false,
            false,
            () => {
              const curMuted: boolean = this.getStatusOf(inst.id)?.muted === true;
              native.daemonSetMuted(inst.id, !curMuted);
            }
          )
        }

        this.tileActionIcon(
          this.focusedId === inst.id
            ? $r('sys.symbol.arrow_down_right_and_arrow_up_left')
            : $r('sys.symbol.arrow_up_left_and_arrow_down_right'),
          this.focusedId === inst.id,
          false,
          this.isNarrowTile(totalCount),
          () => {
            this.setFocused(this.focusedId === inst.id ? '' : inst.id);
          }
        )

        if (this.isNarrowTile(totalCount)) {
          Button({ type: ButtonType.Normal }) {
            SymbolGlyph($r('sys.symbol.dot_grid_1x2'))
              .fontSize(13)
              .fontColor([$r('sys.color.icon_primary')])
          }
          .width(22)
          .height(22)
          .borderRadius(Radius.SM)
          .backgroundColor(Color.Transparent)
          .hoverEffect(HoverEffect.Highlight)
          .bindMenu(this.tileOverflowMenu(inst))
        } else {
          this.tileActionIcon($r('sys.symbol.arrow_up_right'), false, false, false, () => {
            if (this.focusedId === inst.id) this.setFocused('');
            this.onPopOutStandalone(inst);
          })
          this.tileActionIcon($r('sys.symbol.minus'), false, false, false, () => {
            if (this.focusedId === inst.id) this.setFocused('');
            this.onHideToBackground(inst);
          })
        }

        this.tileActionIcon($r('sys.symbol.power'), false, true, this.isNarrowTile(totalCount), () => {
          if (this.focusedId === inst.id) this.setFocused('');
          this.onStopInstance(inst);
        })
      }
      .width('100%')
      .height(34)
      .padding({ left: Spacing.SM, right: Spacing.XS })
      .backgroundColor($r('sys.color.comp_background_primary'))
      .border({ width: { bottom: 0.6 }, color: $r('sys.color.comp_divider') })
      .alignItems(VerticalAlign.Center)

      // Zero-Copy Cross-Process Vulkan Viewport (uniform resolution & uniform aspect ratio!)
      Stack({ alignContent: Alignment.Center }) {
        XComponent({
          id: daemonXComponentId(inst.id, 0),
          type: XComponentType.SURFACE,
          libraryname: 'entry'
        })
          .focusable(true)
          .width(this.computeTileSurfaceSize(totalCount)[0])
          .height(this.computeTileSurfaceSize(totalCount)[1])
          .renderFit(RenderFit.RESIZE_FILL)
          .backgroundColor('#000000')

        if (!this.isInstanceRunning(inst.id) ||
            ((this.getStatusOf(inst.id)?.frames ?? 0) === 0 && !(this.getStatusOf(inst.id)?.wmAgentReady ?? false))) {
          Column({ space: Spacing.SM }) {
            LoadingProgress()
              .width(28)
              .height(28)
              .color($r('sys.color.brand'))
            Text(this.isInstanceRunning(inst.id)
              ? tr('正在启动系统画面...', 'Starting display...', this.appLang)
              : tr('正在启动设备...', 'Starting device...', this.appLang))
              .fontSize(FontSize.CAPTION)
              .fontColor('#E5E7EB')
          }
          .padding(Spacing.MD)
          .borderRadius(Radius.MD)
          .backgroundColor('#CC11141B')
        }
      }
      .width('100%')
      .layoutWeight(1)
      .backgroundColor('#0D0F14')
      .clip(true)
    }
    .width('100%')
    .height(this.computeTileSurfaceSize(totalCount)[1] + 34)
    .borderRadius(Radius.CARD)
    .clip(true)
    .border({ width: 1, color: $r('sys.color.comp_divider') })
    .backgroundColor('#0D0F14')
  }

  @Builder
  private pureCanvasExpandedView(inst: DeviceInstance) {
    Stack({ alignContent: Alignment.Center }) {
      // Clicking blank backdrop outside the Android screen toggles the floating menu
      Column()
        .width('100%')
        .height('100%')
        .backgroundColor('#000000')
        .onClick(() => {
          this.showFocusChrome = !this.showFocusChrome;
        })

      XComponent({
        id: daemonXComponentId(inst.id, 0),
        type: XComponentType.SURFACE,
        libraryname: 'entry'
      })
        .focusable(true)
        .defaultFocus(true)
        .width(this.computeFocusedSurfaceSize()[0])
        .height(this.computeFocusedSurfaceSize()[1])
        .renderFit(RenderFit.RESIZE_FILL)
        .backgroundColor('#000000')

      // Subtle top-center handle pill when chrome is hidden (guarantees access even if canvas fills 100%)
      if (!this.showFocusChrome) {
        Column() {
          Row()
            .width(44)
            .height(5)
            .borderRadius(3)
            .backgroundColor('#66FFFFFF')
        }
        .position({ x: '50%', y: 8 })
        .markAnchor({ x: '50%', y: 0 })
        .padding({ left: 16, right: 16, top: 4, bottom: 8 })
        .onClick(() => {
          this.showFocusChrome = true;
        })
      }

      // Floating Title & Controls Overlay (wraps cleanly on narrow viewports)
      if (this.showFocusChrome) {
        Flex({
          wrap: FlexWrap.Wrap,
          justifyContent: FlexAlign.Center,
          alignItems: ItemAlign.Center,
          space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.XS, unit: LengthUnit.VP } }
        }) {
          Button(tr('返回多开墙', 'Back to Wall', this.appLang), { type: ButtonType.Capsule })
            .height(28)
            .padding({ left: Spacing.MD, right: Spacing.MD })
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_on_primary'))
            .backgroundColor($r('sys.color.brand'))
            .onClick(() => {
              this.setFocused('');
            })

          Text(`#${inst.index} ${inst.name}`)
            .fontSize(FontSize.CAPTION)
            .fontWeight(FontWeight.Medium)
            .fontColor('#F3F4F6')
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
            .constraintSize({ maxWidth: 160 })

          if (this.getWallInstances().length > 1) {
            ForEach(
              this.getWallInstances(),
              (other: DeviceInstance) => {
                Button(`#${other.index}`, { type: ButtonType.Capsule })
                  .height(24)
                  .padding({ left: 8, right: 8 })
                  .fontSize(FontSize.MICRO)
                  .fontColor(other.id === inst.id ? '#FFFFFF' : '#D1D5DB')
                  .backgroundColor(other.id === inst.id ? $r('sys.color.brand') : '#33FFFFFF')
                  .onClick(() => {
                    this.focusedId = other.id;
                  })
              },
              (other: DeviceInstance): string => `fsw_${other.id}_${other.id === inst.id ? 1 : 0}`
            )
          }

          this.tileActionIcon($r('sys.symbol.chevron_left'), false, false, false, () => {
            native.daemonSendNavKey(inst.id, 'back', 0);
          })
          this.tileActionIcon($r('sys.symbol.house'), false, false, false, () => {
            native.daemonSendNavKey(inst.id, 'home', 0);
          })
          this.tileActionIcon(
            (this.getStatusOf(inst.id)?.muted === true) ? $r('sys.symbol.speaker_slash') : $r('sys.symbol.speaker_wave_2'),
            this.getStatusOf(inst.id)?.muted === true,
            false,
            false,
            () => {
              const curMuted: boolean = this.getStatusOf(inst.id)?.muted === true;
              native.daemonSetMuted(inst.id, !curMuted);
            }
          )
          this.tileActionIcon($r('sys.symbol.arrow_up_right'), false, false, false, () => {
            this.setFocused('');
            this.onPopOutStandalone(inst);
          })
          this.tileActionIcon($r('sys.symbol.minus'), false, false, false, () => {
            this.setFocused('');
            this.onHideToBackground(inst);
          })
          this.tileActionIcon($r('sys.symbol.power'), false, true, false, () => {
            this.setFocused('');
            this.onStopInstance(inst);
          })
          this.tileActionIcon($r('sys.symbol.xmark'), false, false, false, () => {
            this.showFocusChrome = false;
          })
        }
        .constraintSize({ maxWidth: Math.max(260, this.wallW - 24) })
        .padding({ left: Spacing.MD, right: Spacing.SM, top: 6, bottom: 6 })
        .borderRadius(20)
        .backgroundColor('#E0161920')
        .border({ width: 0.6, color: '#33FFFFFF' })
        .position({ x: '50%', y: 14 })
        .markAnchor({ x: '50%', y: 0 })
      }
    }
    .width('100%')
    .height('100%')
    .backgroundColor('#000000')
    .onAreaChange((_oldVal: Area, newVal: Area) => {
      const w: number = Number(newVal.width);
      const h: number = Number(newVal.height);
      if (w > 120 && h > 120) {
        this.wallW = w;
        this.wallH = h;
      }
    })
  }

  build() {
    Stack() {
      if (this.focusedId.length > 0 && this.getFocusedInstance() !== undefined) {
        this.pureCanvasExpandedView(this.getFocusedInstance()!)
      } else {
        Column({ space: 0 }) {
          // Multi-Open Wall Control Bar (wraps cleanly when viewport is narrow)
          Flex({
            wrap: FlexWrap.Wrap,
            justifyContent: FlexAlign.SpaceBetween,
            alignItems: ItemAlign.Center,
            space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.XS, unit: LengthUnit.VP } }
          }) {
            Row({ space: Spacing.XS }) {
              SymbolGlyph($r('sys.symbol.rectangle_on_rectangle'))
                .fontSize(IconSize.SM)
                .fontColor([$r('sys.color.brand')])
              Text(tr('嵌入多开墙', 'Multi-Open Wall', this.appLang))
                .fontSize(FontSize.BODY_LG)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_primary'))
              Text(tr(
                `${this.getWallInstances().length} 台同屏 · 统一 ${this.getWallPreset().w}×${this.getWallPreset().h}`,
                `${this.getWallInstances().length} active · ${this.getWallPreset().w}×${this.getWallPreset().h}`,
                this.appLang
              ))
                .fontSize(FontSize.CAPTION)
                .fontColor($r('sys.color.font_secondary'))
                .maxLines(1)
                .textOverflow({ overflow: TextOverflow.Ellipsis })
            }
            .alignItems(VerticalAlign.Center)

            Flex({
              wrap: FlexWrap.Wrap,
              alignItems: ItemAlign.Center,
              space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.XS, unit: LengthUnit.VP } }
            }) {
              if (!this.compactLayout) {
                Row({ space: Spacing.XS }) {
                  ForEach(['960x540', '1280x720', '540x960'], (rk: string) => {
                    Button(
                      rk === '960x540'
                        ? tr('横屏轻快', 'Landscape Lite', this.appLang)
                        : (rk === '1280x720'
                          ? tr('横屏高清', 'Landscape HD', this.appLang)
                          : tr('竖屏轻快', 'Portrait Lite', this.appLang)),
                      { type: ButtonType.Capsule }
                    )
                      .height(26)
                      .padding({ left: Spacing.SM + 2, right: Spacing.SM + 2 })
                      .fontSize(FontSize.MICRO)
                      .fontColor(this.wallResolutionKey === rk ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
                      .backgroundColor(this.wallResolutionKey === rk ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
                      .onClick(() => { this.onChangeWallRes(rk); })
                  }, (rk: string): string => `wbar_${rk}_${this.wallResolutionKey === rk ? 1 : 0}_${this.appLang}`)
                }
              }

              if (this.focusedId.length > 0) {
                Button(tr('恢复网格', 'Back to Grid', this.appLang), { type: ButtonType.Capsule })
                  .height(28)
                  .padding({ left: Spacing.MD, right: Spacing.MD })
                  .fontSize(FontSize.CAPTION)
                  .fontColor($r('sys.color.font_on_primary'))
                  .backgroundColor($r('sys.color.brand'))
                  .onClick(() => { this.focusedId = ''; })
              } else {
                Row({ space: 4 }) {
                  ForEach([0, 2, 3], (c: number) => {
                    Button(
                      c === 0
                        ? tr('自动', 'Auto', this.appLang)
                        : tr(`${c}列`, `${c} Cols`, this.appLang),
                      { type: ButtonType.Capsule }
                    )
                      .height(26)
                      .padding({ left: Spacing.SM, right: Spacing.SM })
                      .fontSize(FontSize.MICRO)
                      .fontColor(this.wallColumns === c ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
                      .backgroundColor(this.wallColumns === c ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
                      .onClick(() => { this.onChangeWallCols(c); })
                  }, (c: number): string => `wcol_${c}_${this.wallColumns === c ? 1 : 0}_${this.appLang}`)
                }
              }
            }
          }
          .width('100%')
          .padding({ left: Spacing.LG, right: Spacing.LG, top: Spacing.SM, bottom: Spacing.SM })
          .backgroundColor($r('sys.color.comp_background_primary'))
          .border({ width: { bottom: 0.6 }, color: $r('sys.color.comp_divider') })

          // Main Grid / Focus Viewport or Empty State
          if (this.getWallInstances().length === 0) {
            Column({ space: Spacing.LG }) {
              SymbolGlyph($r('sys.symbol.rectangle_on_rectangle'))
                .fontSize(44)
                .fontColor([$r('sys.color.icon_tertiary')])
              Text(tr('暂无嵌入多开墙运行的设备', 'No Devices on the Multi-Open Wall', this.appLang))
                .fontSize(FontSize.TITLE_SM)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_primary'))
              Text(tr(
                '适合同时运行多台设备（如多账号挂机或并行演示），所有嵌入画面自动保持统一分辨率与等比例对齐，且可随时与独立窗口、后台运行无缝切换。',
                'Run multiple devices side by side (e.g. multi-account tasks or side-by-side preview) with uniform resolution and aspect ratio, switching seamlessly with standalone windows or background mode.',
                this.appLang
              ))
                .fontSize(FontSize.BODY_MD)
                .fontColor($r('sys.color.font_secondary'))
                .textAlign(TextAlign.Center)
                .constraintSize({ maxWidth: 480 })
                .lineHeight(20)

              if (this.getTraditionalCandidates().length > 0) {
                Flex({
                  wrap: FlexWrap.Wrap,
                  justifyContent: FlexAlign.Center,
                  space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
                }) {
                  ForEach(
                    this.getTraditionalCandidates(),
                    (inst: DeviceInstance) => {
                      Button(
                        this.isInstanceRunning(inst.id)
                          ? tr(`载入 #${inst.index} ${inst.name}`, `Attach #${inst.index} ${inst.name}`, this.appLang)
                          : tr(`启动 #${inst.index} ${inst.name}`, `Start #${inst.index} ${inst.name}`, this.appLang),
                        { type: ButtonType.Capsule }
                      )
                        .height(ControlSize.BTN_MD)
                        .padding({ left: Spacing.LG, right: Spacing.LG })
                        .fontSize(FontSize.BODY_MD)
                        .fontColor(this.isInstanceRunning(inst.id) ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
                        .backgroundColor(this.isInstanceRunning(inst.id) ? $r('sys.color.brand') : $r('sys.color.comp_background_primary'))
                        .border({ width: 0.6, color: $r('sys.color.comp_divider') })
                        .onClick(() => { this.onStartIntoWall(inst); })
                    },
                    (inst: DeviceInstance): string => `cand_${inst.id}_${this.isInstanceRunning(inst.id) ? 1 : 0}_${this.appLang}`
                  )
                }
                .width('100%')
                .constraintSize({ maxWidth: 640 })

                if (this.getTraditionalCandidates().length >= 2) {
                  Button(tr('一键启动全部传统设备至多开墙', 'Start All Emulator Devices to Wall', this.appLang), { type: ButtonType.Capsule })
                    .height(ControlSize.BTN_MD)
                    .padding({ left: Spacing.XL, right: Spacing.XL })
                    .fontSize(FontSize.BODY_MD)
                    .fontWeight(FontWeight.Medium)
                    .fontColor($r('sys.color.font_on_primary'))
                    .backgroundColor($r('sys.color.brand'))
                    .onClick(() => { this.onBatchStartWall(); })
                }
              } else {
                Text(tr(
                  '请先在「设备」页新建传统模式设备（建议选择「多开优化」预设）',
                  'Create a Classic Emulator device on the Devices tab first (Multi-Open preset recommended).',
                  this.appLang
                ))
                  .fontSize(FontSize.CAPTION)
                  .fontColor($r('sys.color.font_tertiary'))
              }
            }
            .width('100%')
            .layoutWeight(1)
            .padding(Spacing.XXL)
            .justifyContent(FlexAlign.Center)
            .alignItems(HorizontalAlign.Center)
          } else {
            Scroll() {
              GridRow({
                columns: this.effectiveCols(this.focusedId.length > 0 ? 1 : this.getWallInstances().length),
                gutter: { x: Spacing.MD, y: Spacing.MD }
              }) {
                ForEach(
                  this.focusedId.length > 0
                    ? this.getWallInstances().filter((x: DeviceInstance): boolean => x.id === this.focusedId)
                    : this.getWallInstances(),
                  (inst: DeviceInstance) => {
                    GridCol() {
                      this.wallTile(inst, this.focusedId.length > 0 ? 1 : this.getWallInstances().length)
                    }
                  },
                  (inst: DeviceInstance): string => `wtile_${inst.id}_${this.focusedId === inst.id ? 1 : 0}_${this.wallResolutionKey}`
                )
              }
              .width('100%')
              .padding(Spacing.MD)
            }
            .width('100%')
            .layoutWeight(1)
            .scrollBar(BarState.Auto)
            .onAreaChange((_oldVal: Area, newVal: Area) => {
              const w: number = Number(newVal.width);
              const h: number = Number(newVal.height);
              if (w > 120 && h > 120) {
                this.wallW = w;
                this.wallH = h;
              }
            })
          }
        }
        .width('100%')
        .height('100%')
        .backgroundColor($r('sys.color.background_secondary'))
      }
    }
    .width('100%')
    .height('100%')
  }
}
