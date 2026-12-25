import { common } from '@kit.AbilityKit';
import { uniformTypeDescriptor as utd } from '@kit.ArkData';
import { fileIo as fs, fileUri } from '@kit.CoreFileKit';
import { systemShare } from '@kit.ShareKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import native from 'libentry.so';
import {
  ControlSize,
  FontSize,
  IconSize,
  Radius,
  Spacing
} from '../common/DesignTokens';
import { getAppLang, tr } from '../common/I18n';
import {
  buildAndroidMediaScanCmd,
  ensurePhoneShareDirAuthorized,
  exportFileViaPicker,
  getAppBundleName,
  importMultipleFilesToDir,
  isSandboxShareDir,
  openDirInSystemFileManager,
  PhoneShareAuthResult,
  pickPhotosToDir,
  resolveBestShareDir,
  saveMediaToHostGallery,
  supportsPublicDirObtain
} from '../common/UserDirHelper';

const TAG: string = 'SvboxSharedStorage';

interface SharedFileEntry {
  name: string;
  fullPath: string;
  sizeBytes: number;
  mtimeMs: number;
  isMedia: boolean;
  ext: string;
}

function getFileExt(name: string): string {
  const dot: number = name.lastIndexOf('.');
  if (dot < 0 || dot + 1 >= name.length) return '';
  return name.substring(dot + 1).toLowerCase();
}

function isMediaExt(ext: string): boolean {
  return ext === 'jpg' || ext === 'jpeg' || ext === 'png' || ext === 'webp' ||
    ext === 'gif' || ext === 'heic' || ext === 'bmp' ||
    ext === 'mp4' || ext === 'mov' || ext === 'mkv' || ext === 'webm';
}

function formatBytes(bytes: number): string {
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  if (bytes < 1024 * 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(1)} MB`;
  return `${(bytes / (1024 * 1024 * 1024)).toFixed(2)} GB`;
}

function guessUtdForFile(ext: string): string {
  if (ext === 'jpg' || ext === 'jpeg') return utd.UniformDataType.JPEG;
  if (ext === 'png') return utd.UniformDataType.PNG;
  if (ext === 'gif') return utd.UniformDataType.GIF;
  if (ext === 'webp' || ext === 'heic' || ext === 'bmp') return utd.UniformDataType.IMAGE;
  if (ext === 'mp4' || ext === 'mov' || ext === 'mkv' || ext === 'webm') return utd.UniformDataType.VIDEO;
  if (ext === 'pdf') return utd.UniformDataType.PDF;
  if (ext === 'txt' || ext === 'log' || ext === 'md' || ext === 'json') return utd.UniformDataType.PLAIN_TEXT;
  return utd.UniformDataType.FILE;
}

@Component
export struct SharedStorageSheet {
  filesDir: string = '';
  tempDir: string = '';
  instanceId: string = 'inst_0';
  dataSubdir: string = 'userdata14';
  @Prop isInstanceRunning: boolean = false;
  onClose: () => void = (): void => {};
  onToast: (msg: string) => void = (_msg: string): void => {};
  onShareDirUpdated: (newDir: string) => void = (_dir: string): void => {};

  @StorageProp('appLang') appLang: string = getAppLang();
  @State private activeTab: string = 'share'; // 'share' | 'download' | 'pictures'
  @State private shareDir: string = '';
  @State private entries: SharedFileEntry[] = [];
  @State private authorizing: boolean = false;
  @State private busy: boolean = false;

  aboutToAppear(): void {
    this.shareDir = resolveBestShareDir(this.filesDir);
    this.refreshList();
  }

  private currentHostDir(): string {
    if (this.activeTab === 'share') {
      return this.shareDir.length > 0 ? this.shareDir : resolveBestShareDir(this.filesDir);
    }
    const sub: string = this.dataSubdir.length > 0 ? this.dataSubdir : 'userdata14';
    if (this.activeTab === 'download') {
      return `${this.filesDir}/${sub}/data/media/0/Download`;
    }
    return `${this.filesDir}/${sub}/data/media/0/Pictures`;
  }

  private currentGuestDir(): string {
    if (this.activeTab === 'share') return '/storage/emulated/0/Download/HarmonyShare';
    if (this.activeTab === 'download') return '/storage/emulated/0/Download';
    return '/storage/emulated/0/Pictures';
  }

  private refreshList(): void {
    const dir: string = this.currentHostDir();
    const out: SharedFileEntry[] = [];
    try {
      native.ensureDir(dir);
      if (fs.accessSync(dir)) {
        const names: string[] = fs.listFileSync(dir);
        for (let i: number = 0; i < names.length; i++) {
          const name: string = names[i];
          if (name.startsWith('.')) continue;
          const full: string = `${dir}/${name}`;
          try {
            const st: fs.Stat = fs.statSync(full);
            if (!st.isFile()) continue;
            const ext: string = getFileExt(name);
            out.push({
              name: name,
              fullPath: full,
              sizeBytes: st.size,
              mtimeMs: st.mtime * 1000,
              isMedia: isMediaExt(ext),
              ext: ext,
            });
          } catch (_fe) {
          }
        }
        // Also scan Pictures/HarmonyShare when viewing Pictures tab
        if (this.activeTab === 'pictures') {
          const hsPic: string = `${dir}/HarmonyShare`;
          if (fs.accessSync(hsPic)) {
            const hNames: string[] = fs.listFileSync(hsPic);
            for (let j: number = 0; j < hNames.length; j++) {
              const hn: string = hNames[j];
              if (hn.startsWith('.')) continue;
              const hFull: string = `${hsPic}/${hn}`;
              try {
                const st: fs.Stat = fs.statSync(hFull);
                if (!st.isFile()) continue;
                const ext: string = getFileExt(hn);
                out.push({
                  name: `HarmonyShare/${hn}`,
                  fullPath: hFull,
                  sizeBytes: st.size,
                  mtimeMs: st.mtime * 1000,
                  isMedia: isMediaExt(ext),
                  ext: ext,
                });
              } catch (_he) {
              }
            }
          }
        }
      }
    } catch (e) {
      hilog.warn(0x0000, TAG, 'refreshList warn: %{public}s', String(e));
    }
    out.sort((a: SharedFileEntry, b: SharedFileEntry): number => b.mtimeMs - a.mtimeMs);
    this.entries = out;
  }

  private triggerGuestMediaScan(guestPaths: string[]): void {
    if (!this.isInstanceRunning || guestPaths.length === 0) return;
    const cmds: string = buildAndroidMediaScanCmd(guestPaths);
    const tmpBase: string = this.tempDir.length > 0 ? this.tempDir : '/data/storage/el2/base/haps/entry/temp';
    native.daemonRunGuestCmdAsync(this.instanceId, cmds, `${tmpBase}/scan_${Date.now()}.txt`).catch(() => {});
  }

  private async handleAuthorizePublicDownload(): Promise<void> {
    if (this.authorizing) return;
    this.authorizing = true;
    try {
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const res: PhoneShareAuthResult = await ensurePhoneShareDirAuthorized(ctx, this.filesDir);
      if (res.authorized) {
        this.shareDir = res.shareDir;
        this.onShareDirUpdated(res.shareDir);
        this.refreshList();
        const migNote: string = res.migratedCount > 0
          ? tr(`，已迁移 ${res.migratedCount} 个原有文件`, `, migrated ${res.migratedCount} file(s)`, this.appLang)
          : '';
        const restartNote: string = this.isInstanceRunning
          ? tr('（重启运行中的虚拟设备后挂载新路径）', ' (restart running device to mount new path)', this.appLang)
          : '';
        this.onToast(tr(
          `已开启系统下载目录：Download/${getAppBundleName()}/share${migNote}${restartNote}`,
          `Authorized Download/${getAppBundleName()}/share${migNote}${restartNote}`,
          this.appLang
        ));
      } else {
        this.onToast(tr('未完成授权，仍可使用应用内管理与导出文件', 'Authorization skipped; you can still manage and export files here', this.appLang));
      }
    } catch (e) {
      this.onToast(tr(`授权失败：${String(e)}`, `Authorization failed: ${String(e)}`, this.appLang));
    } finally {
      this.authorizing = false;
    }
  }

  private async handleImportFiles(): Promise<void> {
    if (this.busy) return;
    this.busy = true;
    try {
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const dstDir: string = this.activeTab === 'pictures'
        ? `${this.filesDir}/${this.dataSubdir.length > 0 ? this.dataSubdir : 'userdata14'}/data/media/0/Pictures/HarmonyShare`
        : this.currentHostDir();
      const guestBase: string = this.activeTab === 'pictures'
        ? '/storage/emulated/0/Pictures/HarmonyShare'
        : this.currentGuestDir();
      const imported: string[] = await importMultipleFilesToDir(ctx, dstDir, 12);
      if (imported.length === 0) return;
      const gPaths: string[] = [];
      for (let i: number = 0; i < imported.length; i++) {
        gPaths.push(`${guestBase}/${imported[i]}`);
      }
      this.triggerGuestMediaScan(gPaths);
      this.refreshList();
      this.onToast(tr(
        `已导入 ${imported.length} 个文件至 ${guestBase.replace('/storage/emulated/0/', '')}`,
        `Imported ${imported.length} file(s) to ${guestBase.replace('/storage/emulated/0/', '')}`,
        this.appLang
      ));
    } finally {
      this.busy = false;
    }
  }

  private async handleImportPhotos(): Promise<void> {
    if (this.busy) return;
    this.busy = true;
    try {
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const sub: string = this.dataSubdir.length > 0 ? this.dataSubdir : 'userdata14';
      const dstDir: string = `${this.filesDir}/${sub}/data/media/0/Pictures/HarmonyShare`;
      const imported: string[] = await pickPhotosToDir(ctx, dstDir, 12);
      if (imported.length === 0) return;
      const gPaths: string[] = [];
      for (let i: number = 0; i < imported.length; i++) {
        gPaths.push(`/storage/emulated/0/Pictures/HarmonyShare/${imported[i]}`);
      }
      this.triggerGuestMediaScan(gPaths);
      this.activeTab = 'pictures';
      this.refreshList();
      this.onToast(tr(
        `已导入 ${imported.length} 项媒体至 Pictures/HarmonyShare`,
        `Imported ${imported.length} item(s) to Pictures/HarmonyShare`,
        this.appLang
      ));
    } finally {
      this.busy = false;
    }
  }

  private async handleExportEntry(entry: SharedFileEntry): Promise<void> {
    try {
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const baseName: string = entry.name.includes('/')
        ? entry.name.substring(entry.name.lastIndexOf('/') + 1)
        : entry.name;
      if (entry.isMedia) {
        const savedGal: boolean = await saveMediaToHostGallery(ctx, entry.fullPath, entry.ext);
        if (savedGal) {
          this.onToast(tr(`已保存至本机图库：${baseName}`, `Saved to Gallery: ${baseName}`, this.appLang));
          return;
        }
      }
      const ok: boolean = await exportFileViaPicker(ctx, entry.fullPath, baseName);
      if (ok) {
        this.onToast(tr(`已导出：${baseName}`, `Exported: ${baseName}`, this.appLang));
      }
    } catch (e) {
      this.onToast(tr(`导出失败：${String(e)}`, `Export failed: ${String(e)}`, this.appLang));
    }
  }

  private async handleShareEntry(entry: SharedFileEntry): Promise<void> {
    try {
      const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const baseName: string = entry.name.includes('/')
        ? entry.name.substring(entry.name.lastIndexOf('/') + 1)
        : entry.name;
      const shareData: systemShare.SharedData = new systemShare.SharedData({
        utd: guessUtdForFile(entry.ext),
        uri: fileUri.getUriFromPath(entry.fullPath),
        title: baseName,
      });
      const ctrl: systemShare.ShareController = new systemShare.ShareController(shareData);
      await ctrl.show(ctx, {
        previewMode: systemShare.SharePreviewMode.DETAIL,
        selectionMode: systemShare.SelectionMode.SINGLE,
      });
    } catch (e) {
      this.onToast(tr(`调起系统分享失败：${String(e)}`, `Share failed: ${String(e)}`, this.appLang));
    }
  }

  private handleDeleteEntry(entry: SharedFileEntry): void {
    try {
      fs.unlinkSync(entry.fullPath);
      this.refreshList();
      this.onToast(tr(`已删除：${entry.name}`, `Deleted: ${entry.name}`, this.appLang));
    } catch (e) {
      this.onToast(tr(`删除失败：${String(e)}`, `Delete failed: ${String(e)}`, this.appLang));
    }
  }

  @Builder
  private tabPill(key: string, label: string) {
    Button(label, { type: ButtonType.Capsule })
      .height(30)
      .padding({ left: Spacing.MD, right: Spacing.MD })
      .fontSize(FontSize.CAPTION)
      .fontWeight(this.activeTab === key ? FontWeight.Medium : FontWeight.Normal)
      .fontColor(this.activeTab === key ? $r('sys.color.font_on_primary') : $r('sys.color.font_primary'))
      .backgroundColor(this.activeTab === key ? $r('sys.color.brand') : $r('sys.color.comp_background_tertiary'))
      .onClick((): void => {
        this.activeTab = key;
        this.refreshList();
      })
  }

  build() {
    Column({ space: Spacing.MD }) {
      Row({ space: Spacing.SM }) {
        Column({ space: 2 }) {
          Text(tr('共享存储与文件管理', 'Shared Storage & Files', this.appLang))
            .fontSize(FontSize.TITLE_SM)
            .fontWeight(FontWeight.Bold)
            .fontColor($r('sys.color.font_primary'))
          Text(this.shareDir)
            .fontSize(FontSize.MICRO)
            .fontColor($r('sys.color.font_tertiary'))
            .maxLines(1)
            .textOverflow({ overflow: TextOverflow.Ellipsis })
        }
        .alignItems(HorizontalAlign.Start)
        .layoutWeight(1)

        if (!isSandboxShareDir(this.shareDir)) {
          Button({ type: ButtonType.Circle }) {
            SymbolGlyph($r('sys.symbol.folder'))
              .fontSize(IconSize.SM)
              .fontColor([$r('sys.color.icon_primary')])
          }
          .width(ControlSize.BTN_SM)
          .height(ControlSize.BTN_SM)
          .backgroundColor($r('sys.color.comp_background_tertiary'))
          .onClick((): void => {
            const ctx: common.UIAbilityContext = this.getUIContext().getHostContext() as common.UIAbilityContext;
            openDirInSystemFileManager(ctx, this.shareDir).then((ok: boolean): void => {
              if (!ok) {
                this.onToast(tr('无法拉起系统文件管理，请手动在「下载」目录查看', 'Could not open File Manager; check Download folder manually', this.appLang));
              }
            });
          })
        }

        Button({ type: ButtonType.Circle }) {
          SymbolGlyph($r('sys.symbol.arrow_clockwise'))
            .fontSize(IconSize.SM)
            .fontColor([$r('sys.color.icon_primary')])
        }
        .width(ControlSize.BTN_SM)
        .height(ControlSize.BTN_SM)
        .backgroundColor($r('sys.color.comp_background_tertiary'))
        .onClick((): void => {
          this.shareDir = resolveBestShareDir(this.filesDir);
          this.refreshList();
        })

        Button({ type: ButtonType.Circle }) {
          SymbolGlyph($r('sys.symbol.xmark'))
            .fontSize(IconSize.SM)
            .fontColor([$r('sys.color.icon_primary')])
        }
        .width(ControlSize.BTN_SM)
        .height(ControlSize.BTN_SM)
        .backgroundColor($r('sys.color.comp_background_tertiary'))
        .onClick((): void => {
          this.onClose();
        })
      }
      .width('100%')

      if (!supportsPublicDirObtain() && isSandboxShareDir(this.shareDir)) {
        Column({ space: Spacing.SM }) {
          Row({ space: Spacing.SM }) {
            SymbolGlyph($r('sys.symbol.folder_badge_plus'))
              .fontSize(IconSize.MD)
              .fontColor([$r('sys.color.brand')])
            Column({ space: 2 }) {
              Text(tr('在鸿蒙「文件管理」中直接查看共享目录', 'View Shared Folder in HarmonyOS Files', this.appLang))
                .fontSize(FontSize.BODY_MD)
                .fontWeight(FontWeight.Medium)
                .fontColor($r('sys.color.font_primary'))
              Text(tr(
                `手机端受系统沙箱限制，授权后将在「我的手机 → Download → ${getAppBundleName()} → share」创建互通目录，系统文件管理可直接访问`,
                `Grant access once to expose Download/${getAppBundleName()}/share directly in HarmonyOS File Manager`,
                this.appLang
              ))
                .fontSize(FontSize.MICRO)
                .fontColor($r('sys.color.font_secondary'))
                .lineHeight(17)
            }
            .alignItems(HorizontalAlign.Start)
            .layoutWeight(1)
          }
          .width('100%')

          Button(
            this.authorizing
              ? tr('正在授权...', 'Authorizing...', this.appLang)
              : tr('一键授权公共下载目录', 'Authorize Public Download Folder', this.appLang),
            { type: ButtonType.Capsule }
          )
            .width('100%')
            .height(ControlSize.BTN_SM)
            .fontSize(FontSize.CAPTION)
            .fontWeight(FontWeight.Medium)
            .fontColor($r('sys.color.font_on_primary'))
            .backgroundColor($r('sys.color.brand'))
            .enabled(!this.authorizing)
            .onClick((): void => {
              this.handleAuthorizePublicDownload();
            })
        }
        .width('100%')
        .padding(Spacing.MD)
        .borderRadius(Radius.CARD)
        .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
      }

      Row({ space: Spacing.SM }) {
        this.tabPill('share', tr('共享互通', 'HarmonyShare', this.appLang))
        this.tabPill('download', tr('设备下载', 'Downloads', this.appLang))
        this.tabPill('pictures', tr('设备相册', 'Pictures', this.appLang))
      }
      .width('100%')

      Row({ space: Spacing.SM }) {
        Button(tr('导入文件', 'Import Files', this.appLang), { type: ButtonType.Capsule })
          .height(ControlSize.BTN_SM)
          .layoutWeight(1)
          .fontSize(FontSize.CAPTION)
          .fontWeight(FontWeight.Medium)
          .fontColor($r('sys.color.font_on_primary'))
          .backgroundColor($r('sys.color.brand'))
          .enabled(!this.busy)
          .onClick((): void => {
            this.handleImportFiles();
          })

        Button(tr('导入相册图片/视频', 'Import Photos/Videos', this.appLang), { type: ButtonType.Capsule })
          .height(ControlSize.BTN_SM)
          .layoutWeight(1)
          .fontSize(FontSize.CAPTION)
          .fontColor($r('sys.color.font_primary'))
          .backgroundColor($r('sys.color.comp_background_tertiary'))
          .enabled(!this.busy)
          .onClick((): void => {
            this.handleImportPhotos();
          })
      }
      .width('100%')

      Text(tr(
        `Android 路径：${this.currentGuestDir()}（共 ${this.entries.length} 个文件）`,
        `Android path: ${this.currentGuestDir()} (${this.entries.length} file(s))`,
        this.appLang
      ))
        .fontSize(FontSize.MICRO)
        .fontColor($r('sys.color.font_tertiary'))
        .width('100%')

      if (this.entries.length === 0) {
        Column({ space: Spacing.SM }) {
          SymbolGlyph($r('sys.symbol.folder'))
            .fontSize(36)
            .fontColor([$r('sys.color.icon_tertiary')])
          Text(tr('当前目录暂无文件', 'No files in this folder yet', this.appLang))
            .fontSize(FontSize.BODY_MD)
            .fontColor($r('sys.color.font_secondary'))
          Text(tr(
            '点击上方按钮导入文件，或在 Android 浏览器/应用中保存到 Download 目录即可在此查看与导出',
            'Import files above or save files inside Android Download/Pictures to view and export here',
            this.appLang
          ))
            .fontSize(FontSize.MICRO)
            .fontColor($r('sys.color.font_tertiary'))
            .textAlign(TextAlign.Center)
        }
        .width('100%')
        .layoutWeight(1)
        .justifyContent(FlexAlign.Center)
        .alignItems(HorizontalAlign.Center)
        .padding(Spacing.XL)
      } else {
        List({ space: Spacing.XS }) {
          ForEach(
            this.entries,
            (item: SharedFileEntry) => {
              ListItem() {
                Row({ space: Spacing.SM }) {
                  SymbolGlyph(item.isMedia ? $r('sys.symbol.picture') : $r('sys.symbol.doc_text'))
                    .fontSize(IconSize.MD)
                    .fontColor([$r('sys.color.icon_emphasize')])
                    .flexShrink(0)
                  Column({ space: 2 }) {
                    Text(item.name)
                      .fontSize(FontSize.BODY_MD)
                      .fontColor($r('sys.color.font_primary'))
                      .maxLines(1)
                      .textOverflow({ overflow: TextOverflow.Ellipsis })
                    Text(formatBytes(item.sizeBytes))
                      .fontSize(FontSize.MICRO)
                      .fontColor($r('sys.color.font_tertiary'))
                  }
                  .alignItems(HorizontalAlign.Start)
                  .layoutWeight(1)

                  Button(tr('导出', 'Export', this.appLang), { type: ButtonType.Capsule })
                    .height(26)
                    .padding({ left: 10, right: 10 })
                    .fontSize(FontSize.MICRO)
                    .fontColor($r('sys.color.font_emphasize'))
                    .backgroundColor($r('sys.color.comp_emphasize_tertiary'))
                    .onClick((): void => {
                      this.handleExportEntry(item);
                    })

                  Button({ type: ButtonType.Circle }) {
                    SymbolGlyph($r('sys.symbol.share'))
                      .fontSize(IconSize.XS)
                      .fontColor([$r('sys.color.icon_primary')])
                  }
                  .width(28)
                  .height(28)
                  .backgroundColor($r('sys.color.comp_background_tertiary'))
                  .onClick((): void => {
                    this.handleShareEntry(item);
                  })

                  Button({ type: ButtonType.Circle }) {
                    SymbolGlyph($r('sys.symbol.trash'))
                      .fontSize(IconSize.XS)
                      .fontColor([$r('sys.color.warning')])
                  }
                  .width(28)
                  .height(28)
                  .backgroundColor('#1AE84026')
                  .onClick((): void => {
                    this.handleDeleteEntry(item);
                  })
                }
                .width('100%')
                .padding({ left: Spacing.MD, right: Spacing.MD, top: Spacing.SM, bottom: Spacing.SM })
                .borderRadius(Radius.MD)
                .backgroundColor($r('sys.color.comp_background_primary'))
                .border({ width: 0.5, color: $r('sys.color.comp_divider') })
                .alignItems(VerticalAlign.Center)
              }
            },
            (item: SharedFileEntry): string => `${item.fullPath}_${item.mtimeMs}_${item.sizeBytes}`
          )
        }
        .width('100%')
        .layoutWeight(1)
      }
    }
    .width('100%')
    .height('100%')
    .padding(Spacing.LG)
    .backgroundColor($r('sys.color.background_secondary'))
  }
}
