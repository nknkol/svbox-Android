import { common } from '@kit.AbilityKit';
import { LengthUnit } from '@kit.ArkUI';
import { fileIo, picker } from '@kit.CoreFileKit';
import native from 'libentry.so';
import { daemonClient, DaemonRuntimeStatus } from '../common/DaemonClient';
import {
  ControlSize,
  FontSize,
  IconSize,
  Radius,
  Spacing
} from '../common/DesignTokens';
import { getAppLang, tr } from '../common/I18n';
import { DeviceInstance } from '../model/InstanceModel';

export interface SharedAppRecord {
  pkg: string;
  label: string;
  sizeBytes: number;
  hasArm64: boolean;
  hasArm32: boolean;
  hasObb: boolean;
  addedAt: number;
}

export interface InstanceUserAppRecord {
  pkg: string;
  sizeBytes: number;
  alreadyShared: boolean;
}

export interface RunningInstanceBrief {
  instanceId: string;
  hostPid: number;
  running: boolean;
  paused: boolean;
  wmAgentReady: boolean;
  fps: number;
  adbPort: number;
  memMb: number;
  configuredMemMb?: number;
  cpuPct: number;
  activeProcs: number;
  statusText: string;
}

function formatByteSize(bytes: number): string {
  if (bytes <= 0) return '0 MB';
  const mb: number = bytes / (1024 * 1024);
  if (mb >= 1024) {
    return `${(mb / 1024).toFixed(2)} GB`;
  }
  return `${mb.toFixed(1)} MB`;
}

@Component
export struct SharedAppPoolDialog {
  @Prop filesDir: string = '';
  @Prop tempDir: string = '';
  @Prop instances: DeviceInstance[] = [];
  onClose: () => void = (): void => {};
  onToast: (msg: string) => void = (_msg: string): void => {};

  @StorageProp('appLang') appLang: string = getAppLang();
  @State private activeTab: string = 'pool'; // 'pool' | 'promote'
  @State private sharedApps: SharedAppRecord[] = [];
  @State private selectedInstId: string = '';
  @State private instApps: InstanceUserAppRecord[] = [];
  @State private busyText: string = '';

  aboutToAppear(): void {
    if (this.instances.length > 0) {
      this.selectedInstId = this.instances[0].id;
    }
    this.refreshPool();
    this.refreshInstanceApps();
  }

  private refreshPool(): void {
    try {
      const raw: string = native.listSharedApps(this.filesDir);
      const parsed: SharedAppRecord[] = JSON.parse(raw) as SharedAppRecord[];
      this.sharedApps = Array.isArray(parsed) ? parsed : [];
    } catch (_e) {
      this.sharedApps = [];
    }
  }

  private refreshInstanceApps(): void {
    const inst: DeviceInstance | undefined = this.findSelectedInst();
    if (!inst) {
      this.instApps = [];
      return;
    }
    try {
      const raw: string = native.listInstanceUserApps(this.filesDir, inst.dataSubdir);
      const parsed: InstanceUserAppRecord[] = JSON.parse(raw) as InstanceUserAppRecord[];
      this.instApps = Array.isArray(parsed) ? parsed : [];
    } catch (_e) {
      this.instApps = [];
    }
  }

  private findSelectedInst(): DeviceInstance | undefined {
    for (let i: number = 0; i < this.instances.length; i++) {
      if (this.instances[i].id === this.selectedInstId) {
        return this.instances[i];
      }
    }
    return this.instances.length > 0 ? this.instances[0] : undefined;
  }

  private async syncPkgToRunningInstances(pkg: string): Promise<number> {
    const pkgDir: string = native.getSharedPkgDir(this.filesDir, pkg);
    if (pkgDir.length === 0 || this.tempDir.length === 0) return 0;
    let synced: number = 0;
    const runningIds: Set<string> = new Set<string>();
    try {
      const daemonList: DaemonRuntimeStatus[] = daemonClient.listRunning();
      for (let i: number = 0; i < daemonList.length; i++) {
        if (daemonList[i].running && daemonList[i].instanceId.length > 0) {
          runningIds.add(daemonList[i].instanceId);
        }
      }
    } catch (_e) {
    }
    try {
      const raw: string = native.listRunningInstances(this.tempDir);
      const running: RunningInstanceBrief[] = JSON.parse(raw) as RunningInstanceBrief[];
      if (Array.isArray(running)) {
        for (let i: number = 0; i < running.length; i++) {
          if (running[i].running && running[i].instanceId.length > 0) {
            runningIds.add(running[i].instanceId);
          }
        }
      }
    } catch (_e) {
    }
    const idList: string[] = Array.from(runningIds);
    for (let i: number = 0; i < idList.length; i++) {
      try {
        const rep: string = await native.sendInstanceCtrlAsync(
          this.tempDir, idList[i], `INSTALL_SHARED_PKG ${pkgDir}`, 60000
        );
        if (rep.indexOf('OK') === 0) {
          synced += 1;
        }
      } catch (_e) {
      }
    }
    return synced;
  }

  private async handlePickSharedPackage(): Promise<void> {
    if (this.busyText.length > 0) return;
    try {
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(ctx);
      const opt: picker.DocumentSelectOptions = new picker.DocumentSelectOptions();
      opt.maxSelectNumber = 1;
      opt.fileSuffixFilters = ['.apk', '.xapk', '.apks'];
      const uris: string[] = await docPicker.select(opt);
      if (!uris || uris.length === 0) return;

      const srcUri: string = uris[0];
      const rawName: string = decodeURIComponent(srcUri.substring(srcUri.lastIndexOf('/') + 1));
      const cleanLabel: string = rawName.replace(/\.(apk|xapk|apks)$/i, '');
      const stagePath: string = `${this.tempDir}/shared_import_${Date.now()}.pkg`;

      this.busyText = tr(
        `正在导入 ${rawName} 到共享应用库...`,
        `Importing ${rawName} to Shared App Pool...`,
        this.appLang
      );
      const inFile: fileIo.File = fileIo.openSync(srcUri, fileIo.OpenMode.READ_ONLY);
      const outFile: fileIo.File = fileIo.openSync(
        stagePath,
        fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC | fileIo.OpenMode.WRITE_ONLY
      );
      try {
        const chunk: ArrayBuffer = new ArrayBuffer(256 * 1024);
        while (true) {
          const n: number = fileIo.readSync(inFile.fd, chunk);
          if (n <= 0) break;
          fileIo.writeSync(outFile.fd, chunk, { length: n });
        }
      } finally {
        try { fileIo.closeSync(inFile); } catch (_e) {}
        try { fileIo.closeSync(outFile); } catch (_e) {}
      }

      const res: string = await native.addSharedAppAsync(this.filesDir, stagePath, cleanLabel);
      try { fileIo.unlinkSync(stagePath); } catch (_e) {}

      if (res.indexOf('OK:') === 0) {
        const parts: string[] = res.split(':');
        const pkg: string = parts.length > 1 ? parts[1] : '';
        this.refreshPool();
        this.refreshInstanceApps();
        if (pkg.length > 0) {
          this.busyText = tr(
            `已加入共享库，正在同步到运行中设备 (${pkg})...`,
            `Added to pool, syncing to running devices (${pkg})...`,
            this.appLang
          );
          const synced: number = await this.syncPkgToRunningInstances(pkg);
          this.onToast(
            synced > 0
              ? tr(
                  `已共享 ${pkg}，并实时同步到 ${synced} 台运行中设备（其余设备启动即用）`,
                  `Shared ${pkg} and synced to ${synced} running device(s) (ready on boot for others)`,
                  this.appLang
                )
              : tr(
                  `已加入共享应用库 (${pkg})，所有已开启共享库的设备启动即用`,
                  `Added ${pkg} to Shared App Pool. Ready on boot for devices with sharing enabled.`,
                  this.appLang
                )
          );
        }
      } else {
        this.onToast(res.replace(/^ERR:/, tr('共享导入失败：', 'Shared import failed: ', this.appLang)));
      }
    } catch (err) {
      this.onToast(tr(`选择安装包失败：${String(err)}`, `Failed to pick package: ${String(err)}`, this.appLang));
    } finally {
      this.busyText = '';
    }
  }

  private async handleShareFromInst(pkg: string): Promise<void> {
    if (this.busyText.length > 0) return;
    const inst: DeviceInstance | undefined = this.findSelectedInst();
    if (!inst) return;
    this.busyText = tr(`正在共享提取 ${pkg}...`, `Sharing ${pkg}...`, this.appLang);
    try {
      const res: string = await native.shareInstanceAppAsync(this.filesDir, inst.dataSubdir, pkg, pkg);
      if (res.indexOf('OK:') === 0) {
        this.refreshPool();
        this.refreshInstanceApps();
        const synced: number = await this.syncPkgToRunningInstances(pkg);
        this.onToast(
          synced > 0
            ? tr(
                `已共享 ${pkg}（并同步到 ${synced} 台运行中设备）`,
                `Shared ${pkg} (synced to ${synced} running device(s))`,
                this.appLang
              )
            : tr(
                `已共享 ${pkg}，其他设备启动即可直接运行，账号存档相互独立`,
                `Shared ${pkg}. Other devices can run it immediately with separate accounts and data.`,
                this.appLang
              )
        );
      } else {
        this.onToast(res.replace(/^ERR:/, tr('共享失败：', 'Share failed: ', this.appLang)));
      }
    } finally {
      this.busyText = '';
    }
  }

  private handleRemoveShared(pkg: string): void {
    const res: string = native.removeSharedApp(this.filesDir, pkg);
    if (res === 'OK') {
      this.refreshPool();
      this.refreshInstanceApps();
      this.onToast(tr(`已从共享应用库移除 ${pkg}`, `Removed ${pkg} from Shared App Pool`, this.appLang));
    } else {
      this.onToast(tr(`移除失败：${res}`, `Failed to remove: ${res}`, this.appLang));
    }
  }

  build() {
    Column({ space: Spacing.MD }) {
      Row({ space: Spacing.MD }) {
        Column({ space: 2 }) {
          Text(tr('共享应用与游戏库', 'Shared App & Game Pool', this.appLang))
            .fontSize(FontSize.TITLE_LG)
            .fontWeight(FontWeight.Bold)
            .fontColor($r('sys.color.font_primary'))
          Text(tr(
            '多设备共享，不重复占用空间（每台设备账号与存档相互独立）',
            'Shared across devices with zero duplicate storage (each device keeps separate accounts & data)',
            this.appLang
          ))
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_secondary'))
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        Button(tr('关闭', 'Close', this.appLang), { type: ButtonType.Capsule })
          .height(ControlSize.BTN_SM)
          .padding({ left: Spacing.MD, right: Spacing.MD })
          .fontSize(FontSize.CAPTION)
          .fontColor($r('sys.color.font_primary'))
          .backgroundColor($r('sys.color.comp_background_tertiary'))
          .onClick(() => { this.onClose(); })
      }
      .width('100%')

      Flex({
        wrap: FlexWrap.Wrap,
        justifyContent: FlexAlign.SpaceBetween,
        alignItems: ItemAlign.Center,
        space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
      }) {
        Flex({
          wrap: FlexWrap.Wrap,
          alignItems: ItemAlign.Center,
          space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
        }) {
          Button(tr(`共享库 (${this.sharedApps.length})`, `Pool (${this.sharedApps.length})`, this.appLang), { type: ButtonType.Capsule })
            .height(ControlSize.BTN_SM)
            .padding({ left: Spacing.MD, right: Spacing.MD })
            .fontSize(FontSize.CAPTION)
            .fontColor(this.activeTab === 'pool' ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
            .backgroundColor(this.activeTab === 'pool' ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
            .onClick(() => { this.activeTab = 'pool'; this.refreshPool(); })

          Button(tr('从已有设备提取共享', 'Share from Device', this.appLang), { type: ButtonType.Capsule })
            .height(ControlSize.BTN_SM)
            .padding({ left: Spacing.MD, right: Spacing.MD })
            .fontSize(FontSize.CAPTION)
            .fontColor(this.activeTab === 'promote' ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
            .backgroundColor(this.activeTab === 'promote' ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
            .onClick(() => { this.activeTab = 'promote'; this.refreshInstanceApps(); })
        }

        Button(
          this.busyText.length > 0
            ? tr('处理中...', 'Processing...', this.appLang)
            : tr('+ 共享安装 APK / XAPK', '+ Install Shared APK / XAPK', this.appLang),
          { type: ButtonType.Capsule }
        )
          .height(ControlSize.BTN_SM)
          .padding({ left: Spacing.MD, right: Spacing.MD })
          .fontSize(FontSize.CAPTION)
          .fontColor($r('sys.color.font_on_primary'))
          .backgroundColor($r('sys.color.brand'))
          .enabled(this.busyText.length === 0)
          .onClick(() => { this.handlePickSharedPackage(); })
      }
      .width('100%')

      if (this.busyText.length > 0) {
        Row({ space: Spacing.SM }) {
          LoadingProgress().width(16).height(16).color($r('sys.color.brand'))
          Text(this.busyText)
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_emphasize'))
            .layoutWeight(1)
        }
        .width('100%')
        .padding({ left: Spacing.MD, right: Spacing.MD, top: Spacing.SM, bottom: Spacing.SM })
        .borderRadius(Radius.MD)
        .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
      }

      if (this.activeTab === 'pool') {
        if (this.sharedApps.length === 0) {
          Column({ space: Spacing.SM }) {
            SymbolGlyph($r('sys.symbol.square_grid_2x2'))
              .fontSize(36)
              .fontColor([$r('sys.color.font_tertiary')])
            Text(tr('共享应用库暂无内容', 'No Shared Apps Yet', this.appLang))
              .fontSize(FontSize.BODY_LG)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_primary'))
            Text(tr(
              '点击上方「+ 共享安装 APK / XAPK」，或切换到「从已有设备提取共享」，安装一次即可供多台设备共同使用。',
              'Tap "+ Install Shared APK / XAPK" above or switch to "Share from Device" to install once and share across all devices.',
              this.appLang
            ))
              .fontSize(FontSize.CAPTION)
              .fontColor($r('sys.color.font_secondary'))
              .textAlign(TextAlign.Center)
          }
          .width('100%')
          .padding({ top: 36, bottom: 36, left: 24, right: 24 })
          .alignItems(HorizontalAlign.Center)
        } else {
          List({ space: Spacing.SM }) {
            ForEach(this.sharedApps, (item: SharedAppRecord) => {
              ListItem() {
                Row({ space: Spacing.MD }) {
                  Column({ space: 3 }) {
                    Text(item.label)
                      .fontSize(FontSize.BODY_MD)
                      .fontWeight(FontWeight.Medium)
                      .fontColor($r('sys.color.font_primary'))
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                    Text(`${item.pkg} · ${formatByteSize(item.sizeBytes)}${item.hasArm64 ? ' · ARM64' : ''}${item.hasArm32 ? ' · ARM32' : ''}${item.hasObb ? tr(' · 含数据包', ' · Includes data pack', this.appLang) : ''}`)
                      .fontSize(FontSize.MICRO)
                      .fontColor($r('sys.color.font_tertiary'))
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                  }
                  .alignItems(HorizontalAlign.Start)
                  .layoutWeight(1)

                  Button(tr('移除', 'Remove', this.appLang), { type: ButtonType.Capsule })
                    .height(ControlSize.BTN_XS)
                    .padding({ left: Spacing.SM, right: Spacing.SM })
                    .fontSize(FontSize.MICRO)
                    .fontColor($r('sys.color.warning'))
                    .backgroundColor($r('sys.color.comp_background_tertiary'))
                    .onClick(() => { this.handleRemoveShared(item.pkg); })
                }
                .width('100%')
                .padding(Spacing.MD)
                .borderRadius(Radius.MD)
                .backgroundColor($r('sys.color.comp_background_secondary'))
              }
            }, (item: SharedAppRecord): string => `shared_${item.pkg}`)
          }
          .width('100%')
          .layoutWeight(1)
        }
      } else {
        Flex({
          wrap: FlexWrap.Wrap,
          space: { main: { value: Spacing.SM, unit: LengthUnit.VP }, cross: { value: Spacing.SM, unit: LengthUnit.VP } }
        }) {
          ForEach(this.instances, (inst: DeviceInstance) => {
            Button(inst.name, { type: ButtonType.Capsule })
              .height(ControlSize.BTN_XS)
              .padding({ left: Spacing.MD, right: Spacing.MD })
              .fontSize(FontSize.MICRO)
              .fontColor(this.selectedInstId === inst.id ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
              .backgroundColor(this.selectedInstId === inst.id ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
              .onClick(() => {
                this.selectedInstId = inst.id;
                this.refreshInstanceApps();
              })
          }, (inst: DeviceInstance): string => `pick_inst_${inst.id}`)
        }
        .width('100%')

        if (this.instApps.length === 0) {
          Column({ space: Spacing.SM }) {
            Text(tr('该设备中尚未检测到已安装的第三方应用', 'No third-party apps detected on this device', this.appLang))
              .fontSize(FontSize.BODY_MD)
              .fontColor($r('sys.color.font_secondary'))
          }
          .width('100%')
          .padding({ top: 32, bottom: 32 })
          .alignItems(HorizontalAlign.Center)
        } else {
          List({ space: Spacing.SM }) {
            ForEach(this.instApps, (ua: InstanceUserAppRecord) => {
              ListItem() {
                Row({ space: Spacing.MD }) {
                  Column({ space: 2 }) {
                    Text(ua.pkg)
                      .fontSize(FontSize.BODY_MD)
                      .fontWeight(FontWeight.Medium)
                      .fontColor($r('sys.color.font_primary'))
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                    Text(tr(
                      `占用 ${formatByteSize(ua.sizeBytes)} · 秒级共享提取，不占额外空间`,
                      `${formatByteSize(ua.sizeBytes)} · Instant space-saving share`,
                      this.appLang
                    ))
                      .fontSize(FontSize.MICRO)
                      .fontColor($r('sys.color.font_tertiary'))
                  }
                  .alignItems(HorizontalAlign.Start)
                  .layoutWeight(1)

                  Button(
                    ua.alreadyShared
                      ? tr('重新同步', 'Resync', this.appLang)
                      : tr('共享给全部设备', 'Share to All', this.appLang),
                    { type: ButtonType.Capsule }
                  )
                    .height(ControlSize.BTN_XS)
                    .padding({ left: Spacing.MD, right: Spacing.MD })
                    .fontSize(FontSize.MICRO)
                    .fontColor(ua.alreadyShared ? $r('sys.color.font_primary') : $r('sys.color.font_on_primary'))
                    .backgroundColor(ua.alreadyShared ? $r('sys.color.comp_background_tertiary') : $r('sys.color.brand'))
                    .enabled(this.busyText.length === 0)
                    .onClick(() => { this.handleShareFromInst(ua.pkg); })
                }
                .width('100%')
                .padding(Spacing.MD)
                .borderRadius(Radius.MD)
                .backgroundColor($r('sys.color.comp_background_secondary'))
              }
            }, (ua: InstanceUserAppRecord): string => `inst_app_${this.selectedInstId}_${ua.pkg}`)
          }
          .width('100%')
          .layoutWeight(1)
        }
      }
    }
    .width('100%')
    .height('100%')
    .padding(Spacing.LG)
    .backgroundColor($r('sys.color.comp_background_primary'))
    .borderRadius(Radius.CARD)
  }
}
