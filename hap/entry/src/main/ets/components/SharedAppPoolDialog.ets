import { common } from '@kit.AbilityKit';
import { LengthUnit } from '@kit.ArkUI';
import { fileIo, picker } from '@kit.CoreFileKit';
import native from 'libentry.so';
import {
  ControlSize,
  FontSize,
  IconSize,
  Radius,
  Spacing
} from '../common/DesignTokens';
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
    try {
      const raw: string = native.listRunningInstances(this.tempDir);
      const running: RunningInstanceBrief[] = JSON.parse(raw) as RunningInstanceBrief[];
      if (Array.isArray(running)) {
        for (let i: number = 0; i < running.length; i++) {
          const r: RunningInstanceBrief = running[i];
          if (!r.running) continue;
          const rep: string = await native.sendInstanceCtrlAsync(
            this.tempDir, r.instanceId, `INSTALL_SHARED_PKG ${pkgDir}`, 60000
          );
          if (rep.indexOf('OK') === 0) {
            synced += 1;
          }
        }
      }
    } catch (_e) {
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

      this.busyText = `正在导入 ${rawName} 到共享应用库...`;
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
          this.busyText = `已加入共享库，正在同步到运行中设备 (${pkg})...`;
          const synced: number = await this.syncPkgToRunningInstances(pkg);
          this.onToast(
            synced > 0
              ? `已共享 ${pkg}，并实时同步到 ${synced} 台运行中设备（其余设备启动即用）`
              : `已加入共享应用库 (${pkg})，所有已开启共享库的设备启动即用`
          );
        }
      } else {
        this.onToast(res.replace(/^ERR:/, '共享导入失败：'));
      }
    } catch (err) {
      this.onToast(`选择安装包失败：${String(err)}`);
    } finally {
      this.busyText = '';
    }
  }

  private async handleShareFromInst(pkg: string): Promise<void> {
    if (this.busyText.length > 0) return;
    const inst: DeviceInstance | undefined = this.findSelectedInst();
    if (!inst) return;
    this.busyText = `正在零拷贝共享 ${pkg}...`;
    try {
      const res: string = await native.shareInstanceAppAsync(this.filesDir, inst.dataSubdir, pkg, pkg);
      if (res.indexOf('OK:') === 0) {
        this.refreshPool();
        this.refreshInstanceApps();
        const synced: number = await this.syncPkgToRunningInstances(pkg);
        this.onToast(
          synced > 0
            ? `已零拷贝共享 ${pkg}（并同步到 ${synced} 台运行中设备）`
            : `已零拷贝共享 ${pkg}，其他设备启动即可直接运行，账号存档相互独立`
        );
      } else {
        this.onToast(res.replace(/^ERR:/, '共享失败：'));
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
      this.onToast(`已从共享应用库移除 ${pkg}`);
    } else {
      this.onToast(`移除失败：${res}`);
    }
  }

  build() {
    Column({ space: Spacing.MD }) {
      Row({ space: Spacing.MD }) {
        Column({ space: 2 }) {
          Text('共享应用与游戏库')
            .fontSize(FontSize.TITLE_LG)
            .fontWeight(FontWeight.Bold)
            .fontColor($r('sys.color.font_primary'))
          Text('单次安装，全容器零拷贝共用（仅占 1 份磁盘空间，每台设备账号与存档完全隔离）')
            .fontSize(FontSize.CAPTION)
            .fontColor($r('sys.color.font_secondary'))
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        Button('关闭', { type: ButtonType.Capsule })
          .height(ControlSize.BTN_SM)
          .padding({ left: Spacing.MD, right: Spacing.MD })
          .fontSize(FontSize.CAPTION)
          .fontColor($r('sys.color.font_primary'))
          .backgroundColor($r('sys.color.comp_background_tertiary'))
          .onClick(() => { this.onClose(); })
      }
      .width('100%')

      Row({ space: Spacing.SM }) {
        Button(`共享库 (${this.sharedApps.length})`, { type: ButtonType.Capsule })
          .height(ControlSize.BTN_SM)
          .padding({ left: Spacing.MD, right: Spacing.MD })
          .fontSize(FontSize.CAPTION)
          .fontColor(this.activeTab === 'pool' ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
          .backgroundColor(this.activeTab === 'pool' ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
          .onClick(() => { this.activeTab = 'pool'; this.refreshPool(); })

        Button('从已有设备提取共享', { type: ButtonType.Capsule })
          .height(ControlSize.BTN_SM)
          .padding({ left: Spacing.MD, right: Spacing.MD })
          .fontSize(FontSize.CAPTION)
          .fontColor(this.activeTab === 'promote' ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
          .backgroundColor(this.activeTab === 'promote' ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
          .onClick(() => { this.activeTab = 'promote'; this.refreshInstanceApps(); })

        Blank()

        Button(this.busyText.length > 0 ? '处理中...' : '+ 共享安装 APK / XAPK', { type: ButtonType.Capsule })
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
            Text('共享应用库暂无内容')
              .fontSize(FontSize.BODY_LG)
              .fontWeight(FontWeight.Medium)
              .fontColor($r('sys.color.font_primary'))
            Text('点击右上角「+ 共享安装 APK / XAPK」，或切换到「从已有设备提取共享」，安装一次即可让多开的全部容器共享该游戏。')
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
                    Text(`${item.pkg} · ${formatByteSize(item.sizeBytes)}${item.hasArm64 ? ' · ARM64' : ''}${item.hasArm32 ? ' · ARM32' : ''}${item.hasObb ? ' · 含 OBB' : ''}`)
                      .fontSize(FontSize.MICRO)
                      .fontColor($r('sys.color.font_tertiary'))
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                  }
                  .alignItems(HorizontalAlign.Start)
                  .layoutWeight(1)

                  Button('移除', { type: ButtonType.Capsule })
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
            Text('该设备中尚未检测到已安装的第三方应用')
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
                    Text(`占用 ${formatByteSize(ua.sizeBytes)} · 零拷贝硬链接提取（不增加额外磁盘占用）`)
                      .fontSize(FontSize.MICRO)
                      .fontColor($r('sys.color.font_tertiary'))
                  }
                  .alignItems(HorizontalAlign.Start)
                  .layoutWeight(1)

                  Button(ua.alreadyShared ? '重新同步' : '共享给全部设备', { type: ButtonType.Capsule })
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
