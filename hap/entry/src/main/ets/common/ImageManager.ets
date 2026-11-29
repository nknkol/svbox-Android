import { http } from '@kit.NetworkKit';
import { zlib } from '@kit.BasicServicesKit';
import { fileIo } from '@kit.CoreFileKit';
import native from 'libentry.so';

export interface ImageItemStatus {
  id: string;
  installed: boolean;
  installedPath: string;
  installedMb: number;
  hasArchive: boolean;
  archivePath: string;
  archiveMb: number;
  builtIn: boolean;
}

export interface ImageDownloadProgress {
  itemId: string;
  phase: string;      // 'downloading' | 'extracting' | 'done' | 'error' | 'cancelled'
  percent: number;    // 0..100
  receivedMb: number;
  totalMb: number;
  detail: string;
}

interface MicrogApkEntry {
  fileName: string;
  url: string;
  destRel: string;
  estBytes: number;
}

export const AOSP14_PLAY_URL: string =
  'https://dl.google.com/android/repository/sys-img/google_apis_playstore/arm64-v8a-34_r14.zip';
export const AOSP14_PLAY_EST_BYTES: number = 1548905381;

export const MINDTHEGAPPS14_URL: string =
  'https://github.com/MindTheGapps/14.0.0-arm64/releases/download/MindTheGapps-14.0.0-arm64-20250203_200051/MindTheGapps-14.0.0-arm64-20250203_200051.zip';
export const MINDTHEGAPPS14_EST_BYTES: number = 432000000;

const MICROG_APKS: MicrogApkEntry[] = [
  {
    fileName: 'com.google.android.gms-252432036.apk',
    url: 'https://microg.org/fdroid/repo/com.google.android.gms-252432036.apk',
    destRel: 'system/priv-app/GmsCore/GmsCore.apk',
    estBytes: 108520063,
  },
  {
    fileName: 'com.google.android.gsf-8.apk',
    url: 'https://microg.org/fdroid/repo/com.google.android.gsf-8.apk',
    destRel: 'system/priv-app/GoogleServicesFramework/GoogleServicesFramework.apk',
    estBytes: 21872,
  },
  {
    fileName: 'com.android.vending-84022636.apk',
    url: 'https://microg.org/fdroid/repo/com.android.vending-84022636.apk',
    destRel: 'system/priv-app/Phonesky/Phonesky.apk',
    estBytes: 4212484,
  },
];

const MICROG_PRIVAPP_XML: string =
  '<?xml version="1.0" encoding="utf-8"?>\n' +
  '<permissions>\n' +
  '  <privapp-permissions package="com.google.android.gms">\n' +
  '    <permission name="android.permission.FAKE_PACKAGE_SIGNATURE" />\n' +
  '    <permission name="android.permission.INSTALL_LOCATION_PROVIDER" />\n' +
  '    <permission name="android.permission.CHANGE_DEVICE_IDLE_TEMP_WHITELIST" />\n' +
  '    <permission name="android.permission.UPDATE_APP_OPS_STATS" />\n' +
  '    <permission name="android.permission.MANAGE_USERS" />\n' +
  '    <permission name="android.permission.INTERACT_ACROSS_USERS" />\n' +
  '    <permission name="android.permission.READ_PRIVILEGED_PHONE_STATE" />\n' +
  '    <permission name="android.permission.NETWORK_SCAN" />\n' +
  '    <permission name="android.permission.ACCESS_NETWORK_CONDITIONS" />\n' +
  '    <permission name="android.permission.START_ACTIVITIES_FROM_BACKGROUND" />\n' +
  '  </privapp-permissions>\n' +
  '  <privapp-permissions package="com.google.android.gsf">\n' +
  '    <permission name="android.permission.INTERACT_ACROSS_USERS" />\n' +
  '    <permission name="android.permission.MANAGE_USERS" />\n' +
  '  </privapp-permissions>\n' +
  '  <privapp-permissions package="com.android.vending">\n' +
  '    <permission name="android.permission.FAKE_PACKAGE_SIGNATURE" />\n' +
  '    <permission name="android.permission.INSTALL_PACKAGES" />\n' +
  '    <permission name="android.permission.DELETE_PACKAGES" />\n' +
  '  </privapp-permissions>\n' +
  '</permissions>\n';

function pathExistsSync(p: string): boolean {
  if (p.length === 0) return false;
  try {
    return fileIo.accessSync(p);
  } catch (_e) {
    return false;
  }
}

function copyFileSync(srcPath: string, dstPath: string): void {
  const slashIdx: number = dstPath.lastIndexOf('/');
  if (slashIdx > 0) {
    native.ensureDir(dstPath.substring(0, slashIdx));
  }
  const srcFile: fileIo.File = fileIo.openSync(srcPath, fileIo.OpenMode.READ_ONLY);
  const dstFile: fileIo.File = fileIo.openSync(
    dstPath,
    fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC | fileIo.OpenMode.WRITE_ONLY
  );
  const buf: ArrayBuffer = new ArrayBuffer(262144);
  try {
    let n: number = fileIo.readSync(srcFile.fd, buf);
    while (n > 0) {
      fileIo.writeSync(dstFile.fd, buf, { length: n });
      n = fileIo.readSync(srcFile.fd, buf);
    }
  } finally {
    try { fileIo.closeSync(dstFile); } catch (_e) {}
    try { fileIo.closeSync(srcFile); } catch (_e) {}
  }
}

function writeTextFileSync(dstPath: string, content: string): void {
  const slashIdx: number = dstPath.lastIndexOf('/');
  if (slashIdx > 0) {
    native.ensureDir(dstPath.substring(0, slashIdx));
  }
  const dstFile: fileIo.File = fileIo.openSync(
    dstPath,
    fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC | fileIo.OpenMode.WRITE_ONLY
  );
  try {
    fileIo.writeSync(dstFile.fd, content);
  } finally {
    try { fileIo.closeSync(dstFile); } catch (_e) {}
  }
}

class ImageManagerService {
  private activeReq: http.HttpRequest | undefined = undefined;
  private activeItemId: string = '';
  private cancelRequested: boolean = false;

  public isBusy(): boolean {
    return this.activeItemId.length > 0;
  }

  public getActiveItemId(): string {
    return this.activeItemId;
  }

  public cancelActiveDownload(): void {
    this.cancelRequested = true;
    if (this.activeReq) {
      try {
        this.activeReq.destroy();
      } catch (_e) {
      }
      this.activeReq = undefined;
    }
  }

  public async probeItemStatus(itemId: string, filesDir: string, androidDir: string): Promise<ImageItemStatus> {
    if (itemId === 'redroid14') {
      const rootfsPath: string = `${androidDir}/rootfs14`;
      const ready: boolean = pathExistsSync(`${rootfsPath}/system/build.prop`);
      return {
        id: 'redroid14',
        installed: ready,
        installedPath: rootfsPath,
        installedMb: 0,
        hasArchive: false,
        archivePath: '',
        archiveMb: 0,
        builtIn: true,
      };
    }

    if (itemId === 'aosp14_play') {
      const unpackDir: string = `${filesDir}/images/aosp14_play`;
      const archivePath: string = `${filesDir}/image_cache/aosp14_play_arm64-v8a-34_r14.zip`;
      const installed: boolean =
        pathExistsSync(`${unpackDir}/arm64-v8a/system.img`) ||
        pathExistsSync(`${unpackDir}/.ready`);
      const hasArchive: boolean = pathExistsSync(archivePath);
      const installedMb: number = installed ? await native.getPathSizeMbAsync(unpackDir) : 0;
      const archiveMb: number = hasArchive ? await native.getPathSizeMbAsync(archivePath) : 0;
      return {
        id: 'aosp14_play',
        installed: installed,
        installedPath: unpackDir,
        installedMb: installedMb,
        hasArchive: hasArchive,
        archivePath: archivePath,
        archiveMb: archiveMb,
        builtIn: false,
      };
    }

    if (itemId === 'gms_full') {
      const sandboxLayer: string = `${filesDir}/gms_layer14`;
      const repoLayer: string = `${androidDir}/gms_layer14`;
      let installedPath: string = '';
      if (pathExistsSync(`${sandboxLayer}/system/priv-app/GmsCore/GmsCore.apk`)) {
        installedPath = sandboxLayer;
      } else if (pathExistsSync(`${repoLayer}/system/priv-app/GmsCore/GmsCore.apk`)) {
        installedPath = repoLayer;
      }
      const sandboxZip: string = `${filesDir}/image_cache/MindTheGapps-14.0.0-arm64.zip`;
      const repoZip: string = `${androidDir}/gms_cache/MindTheGapps-14.0.0-arm64.zip`;
      let archivePath: string = '';
      if (pathExistsSync(sandboxZip)) {
        archivePath = sandboxZip;
      } else if (pathExistsSync(repoZip)) {
        archivePath = repoZip;
      }
      const installedMb: number = installedPath.length > 0
        ? await native.getPathSizeMbAsync(installedPath)
        : 0;
      const archiveMb: number = archivePath.length > 0
        ? await native.getPathSizeMbAsync(archivePath)
        : 0;
      return {
        id: 'gms_full',
        installed: installedPath.length > 0,
        installedPath: installedPath,
        installedMb: installedMb,
        hasArchive: archivePath.length > 0,
        archivePath: archivePath,
        archiveMb: archiveMb,
        builtIn: false,
      };
    }

    // gms_microg
    const microgSandbox: string = `${filesDir}/microg_layer14`;
    const microgRepo: string = `${androidDir}/microg_layer14`;
    let installedPath: string = '';
    if (pathExistsSync(`${microgSandbox}/system/priv-app/GmsCore/GmsCore.apk`)) {
      installedPath = microgSandbox;
    } else if (pathExistsSync(`${microgRepo}/system/priv-app/GmsCore/GmsCore.apk`)) {
      installedPath = microgRepo;
    }
    const cacheDir: string = `${filesDir}/image_cache/microg14`;
    const hasArchive: boolean = pathExistsSync(`${cacheDir}/${MICROG_APKS[0].fileName}`);
    const installedMb: number = installedPath.length > 0
      ? await native.getPathSizeMbAsync(installedPath)
      : 0;
    const archiveMb: number = hasArchive ? await native.getPathSizeMbAsync(cacheDir) : 0;
    return {
      id: 'gms_microg',
      installed: installedPath.length > 0,
      installedPath: installedPath,
      installedMb: installedMb,
      hasArchive: hasArchive,
      archivePath: cacheDir,
      archiveMb: archiveMb,
      builtIn: false,
    };
  }

  public async probeAll(filesDir: string, androidDir: string): Promise<ImageItemStatus[]> {
    const ids: string[] = ['redroid14', 'aosp14_play', 'gms_full', 'gms_microg'];
    const out: ImageItemStatus[] = [];
    for (let i: number = 0; i < ids.length; i++) {
      const st: ImageItemStatus = await this.probeItemStatus(ids[i], filesDir, androidDir);
      out.push(st);
    }
    return out;
  }

  private async downloadFileStreaming(
    url: string,
    destPath: string,
    estBytes: number,
    onChunkProgress: (receivedBytes: number, totalBytes: number) => void
  ): Promise<void> {
    const slashIdx: number = destPath.lastIndexOf('/');
    if (slashIdx > 0) {
      native.ensureDir(destPath.substring(0, slashIdx));
    }
    const partPath: string = `${destPath}.part`;
    try {
      if (pathExistsSync(partPath)) {
        fileIo.unlinkSync(partPath);
      }
    } catch (_e) {
    }

    const outFile: fileIo.File = fileIo.openSync(
      partPath,
      fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC | fileIo.OpenMode.WRITE_ONLY
    );
    const req: http.HttpRequest = http.createHttp();
    this.activeReq = req;
    let received: number = 0;
    let total: number = estBytes;
    let writeErr: string = '';
    let lastEmitMs: number = 0;

    req.on('dataReceive', (chunk: ArrayBuffer) => {
      if (this.cancelRequested || writeErr.length > 0) return;
      if (chunk.byteLength <= 0) return;
      try {
        fileIo.writeSync(outFile.fd, chunk);
        received += chunk.byteLength;
        const now: number = Date.now();
        if (now - lastEmitMs >= 140) {
          lastEmitMs = now;
          onChunkProgress(received, total > received ? total : received);
        }
      } catch (e) {
        writeErr = `写入磁盘失败：${String(e)}`;
      }
    });

    req.on('dataReceiveProgress', (info: http.DataReceiveProgressInfo) => {
      if (this.cancelRequested) return;
      if (info.totalSize > 0) {
        total = info.totalSize;
      }
      const cur: number = info.receiveSize > received ? info.receiveSize : received;
      const now: number = Date.now();
      if (now - lastEmitMs >= 140) {
        lastEmitMs = now;
        onChunkProgress(cur, total > cur ? total : cur);
      }
    });

    let httpCode: number = 0;
    try {
      httpCode = await req.requestInStream(url, {
        method: http.RequestMethod.GET,
        usingCache: false,
        usingProxy: true,
        connectTimeout: 30000,
        readTimeout: 0,
      });
    } finally {
      try { req.off('dataReceive'); } catch (_e) {}
      try { req.off('dataReceiveProgress'); } catch (_e) {}
      try { req.destroy(); } catch (_e) {}
      if (this.activeReq === req) {
        this.activeReq = undefined;
      }
      try { fileIo.closeSync(outFile); } catch (_e) {}
    }

    if (this.cancelRequested) {
      try { fileIo.unlinkSync(partPath); } catch (_e) {}
      throw new Error('CANCELLED');
    }
    if (writeErr.length > 0) {
      try { fileIo.unlinkSync(partPath); } catch (_e) {}
      throw new Error(writeErr);
    }
    if (httpCode < 200 || httpCode >= 300) {
      try { fileIo.unlinkSync(partPath); } catch (_e) {}
      throw new Error(`服务器返回 HTTP ${httpCode}`);
    }
    if (received <= 0) {
      try { fileIo.unlinkSync(partPath); } catch (_e) {}
      throw new Error('下载内容为空');
    }
    onChunkProgress(received, total > received ? total : received);
    try {
      if (pathExistsSync(destPath)) {
        fileIo.unlinkSync(destPath);
      }
    } catch (_e) {
    }
    fileIo.renameSync(partPath, destPath);
  }

  public async downloadAndInstall(
    itemId: string,
    filesDir: string,
    androidDir: string,
    keepArchive: boolean,
    onProgress: (p: ImageDownloadProgress) => void
  ): Promise<string> {
    if (this.activeItemId.length > 0) {
      return 'ERR:已有正在进行的下载任务，请稍候或先取消';
    }
    this.activeItemId = itemId;
    this.cancelRequested = false;

    try {
      if (itemId === 'aosp14_play') {
        const archivePath: string = `${filesDir}/image_cache/aosp14_play_arm64-v8a-34_r14.zip`;
        const outDir: string = `${filesDir}/images/aosp14_play`;

        if (!pathExistsSync(archivePath)) {
          onProgress({
            itemId: itemId,
            phase: 'downloading',
            percent: 0,
            receivedMb: 0,
            totalMb: AOSP14_PLAY_EST_BYTES / (1024 * 1024),
            detail: '正在连接 Google 官方镜像仓库 (dl.google.com)...',
          });
          await this.downloadFileStreaming(
            AOSP14_PLAY_URL,
            archivePath,
            AOSP14_PLAY_EST_BYTES,
            (rec: number, tot: number) => {
              const pct: number = tot > 0 ? Math.min(99, Math.round((rec * 100) / tot)) : 0;
              onProgress({
                itemId: itemId,
                phase: 'downloading',
                percent: pct,
                receivedMb: rec / (1024 * 1024),
                totalMb: tot / (1024 * 1024),
                detail: `正在下载官方镜像 ${pct}%`,
              });
            }
          );
        }

        onProgress({
          itemId: itemId,
          phase: 'extracting',
          percent: 99,
          receivedMb: AOSP14_PLAY_EST_BYTES / (1024 * 1024),
          totalMb: AOSP14_PLAY_EST_BYTES / (1024 * 1024),
          detail: '正在解压 Android 14 Google Play 官方镜像...',
        });
        await native.deleteManagedPathAsync(outDir);
        native.ensureDir(outDir);
        await zlib.decompressFile(archivePath, outDir);
        writeTextFileSync(`${outDir}/.ready`, `url=${AOSP14_PLAY_URL}\n`);

        if (!keepArchive) {
          await native.deleteManagedPathAsync(archivePath);
        }
        onProgress({
          itemId: itemId,
          phase: 'done',
          percent: 100,
          receivedMb: AOSP14_PLAY_EST_BYTES / (1024 * 1024),
          totalMb: AOSP14_PLAY_EST_BYTES / (1024 * 1024),
          detail: keepArchive ? '下载与解压完成（已保留安装包）' : '下载与解压完成（已自动清理安装包）',
        });
        return 'OK';
      }

      if (itemId === 'gms_full') {
        const sandboxZip: string = `${filesDir}/image_cache/MindTheGapps-14.0.0-arm64.zip`;
        const repoZip: string = `${androidDir}/gms_cache/MindTheGapps-14.0.0-arm64.zip`;
        let useZip: string = sandboxZip;
        let reusedRepoZip: boolean = false;

        if (!pathExistsSync(sandboxZip)) {
          if (pathExistsSync(repoZip)) {
            // Copy into sandbox zip only if needed by zlib.decompressFile
            onProgress({
              itemId: itemId,
              phase: 'extracting',
              percent: 25,
              receivedMb: 0,
              totalMb: MINDTHEGAPPS14_EST_BYTES / (1024 * 1024),
              detail: '检测到本地已有安装包，正在载入解压...',
            });
            native.ensureDir(`${filesDir}/image_cache`);
            copyFileSync(repoZip, sandboxZip);
            reusedRepoZip = true;
          } else {
            onProgress({
              itemId: itemId,
              phase: 'downloading',
              percent: 0,
              receivedMb: 0,
              totalMb: MINDTHEGAPPS14_EST_BYTES / (1024 * 1024),
              detail: '正在下载 MindTheGapps 14 ARM64...',
            });
            await this.downloadFileStreaming(
              MINDTHEGAPPS14_URL,
              sandboxZip,
              MINDTHEGAPPS14_EST_BYTES,
              (rec: number, tot: number) => {
                const pct: number = tot > 0 ? Math.min(99, Math.round((rec * 100) / tot)) : 0;
                onProgress({
                  itemId: itemId,
                  phase: 'downloading',
                  percent: pct,
                  receivedMb: rec / (1024 * 1024),
                  totalMb: tot / (1024 * 1024),
                  detail: `正在下载完整 GMS 包 ${pct}%`,
                });
              }
            );
          }
        }

        const stageDir: string = `${filesDir}/image_cache/gms_stage_tmp`;
        const outDir: string = `${filesDir}/gms_layer14`;
        onProgress({
          itemId: itemId,
          phase: 'extracting',
          percent: 96,
          receivedMb: MINDTHEGAPPS14_EST_BYTES / (1024 * 1024),
          totalMb: MINDTHEGAPPS14_EST_BYTES / (1024 * 1024),
          detail: '正在解压并装配 gms_layer14 只读扩展层...',
        });
        await native.deleteManagedPathAsync(stageDir);
        native.ensureDir(stageDir);
        await zlib.decompressFile(useZip, stageDir);
        const asmRes: string = await native.assembleGmsLayerAsync(stageDir, outDir);
        if (!asmRes.startsWith('OK')) {
          return asmRes;
        }
        if (!keepArchive || reusedRepoZip) {
          await native.deleteManagedPathAsync(sandboxZip);
        }
        onProgress({
          itemId: itemId,
          phase: 'done',
          percent: 100,
          receivedMb: MINDTHEGAPPS14_EST_BYTES / (1024 * 1024),
          totalMb: MINDTHEGAPPS14_EST_BYTES / (1024 * 1024),
          detail: keepArchive ? '完整 GMS 扩展层已就绪（已保留安装包）' : '完整 GMS 扩展层已就绪（已清理安装包）',
        });
        return 'OK';
      }

      if (itemId === 'gms_microg') {
        const cacheDir: string = `${filesDir}/image_cache/microg14`;
        const outDir: string = `${filesDir}/microg_layer14`;
        native.ensureDir(cacheDir);
        let totalEst: number = 0;
        for (let i: number = 0; i < MICROG_APKS.length; i++) {
          totalEst += MICROG_APKS[i].estBytes;
        }
        let completedBytes: number = 0;

        for (let i: number = 0; i < MICROG_APKS.length; i++) {
          const item: MicrogApkEntry = MICROG_APKS[i];
          const cachedApk: string = `${cacheDir}/${item.fileName}`;
          if (!pathExistsSync(cachedApk)) {
            await this.downloadFileStreaming(
              item.url,
              cachedApk,
              item.estBytes,
              (rec: number, tot: number) => {
                const overallRec: number = completedBytes + rec;
                const overallTot: number = totalEst > overallRec ? totalEst : overallRec;
                const pct: number = overallTot > 0 ? Math.min(99, Math.round((overallRec * 100) / overallTot)) : 0;
                onProgress({
                  itemId: itemId,
                  phase: 'downloading',
                  percent: pct,
                  receivedMb: overallRec / (1024 * 1024),
                  totalMb: overallTot / (1024 * 1024),
                  detail: `正在下载 microG (${i + 1}/${MICROG_APKS.length}) ${pct}%`,
                });
              }
            );
          }
          completedBytes += item.estBytes;
        }

        onProgress({
          itemId: itemId,
          phase: 'extracting',
          percent: 98,
          receivedMb: totalEst / (1024 * 1024),
          totalMb: totalEst / (1024 * 1024),
          detail: '正在装配轻量 microG 扩展层...',
        });
        await native.deleteManagedPathAsync(outDir);
        for (let i: number = 0; i < MICROG_APKS.length; i++) {
          const item: MicrogApkEntry = MICROG_APKS[i];
          copyFileSync(`${cacheDir}/${item.fileName}`, `${outDir}/${item.destRel}`);
        }
        writeTextFileSync(`${outDir}/system/etc/permissions/privapp-permissions-microg.xml`, MICROG_PRIVAPP_XML);
        writeTextFileSync(`${outDir}/.microg_ready`, 'version=0.3.18.252432\n');

        if (!keepArchive) {
          await native.deleteManagedPathAsync(cacheDir);
        }
        onProgress({
          itemId: itemId,
          phase: 'done',
          percent: 100,
          receivedMb: totalEst / (1024 * 1024),
          totalMb: totalEst / (1024 * 1024),
          detail: keepArchive ? 'microG 扩展层已就绪（已保留安装包）' : 'microG 扩展层已就绪（已清理安装包）',
        });
        return 'OK';
      }

      return 'ERR:未知镜像 ID';
    } catch (e) {
      const msg: string = String(e);
      if (msg.indexOf('CANCELLED') >= 0 || this.cancelRequested) {
        onProgress({
          itemId: itemId,
          phase: 'cancelled',
          percent: 0,
          receivedMb: 0,
          totalMb: 0,
          detail: '已取消下载',
        });
        return 'CANCELLED';
      }
      onProgress({
        itemId: itemId,
        phase: 'error',
        percent: 0,
        receivedMb: 0,
        totalMb: 0,
        detail: `下载失败：${msg}`,
      });
      return `ERR:${msg}`;
    } finally {
      this.activeItemId = '';
      this.activeReq = undefined;
      this.cancelRequested = false;
    }
  }

  public async deleteArchive(status: ImageItemStatus): Promise<boolean> {
    if (!status.hasArchive || status.archivePath.length === 0) return false;
    return await native.deleteManagedPathAsync(status.archivePath);
  }

  public async deleteInstalled(status: ImageItemStatus): Promise<boolean> {
    if (status.builtIn || !status.installed || status.installedPath.length === 0) return false;
    return await native.deleteManagedPathAsync(status.installedPath);
  }
}

export const imageManager: ImageManagerService = new ImageManagerService();
