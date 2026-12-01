import { abilityAccessCtrl, bundleManager, common, Permissions } from '@kit.AbilityKit';
import { Environment, fileIo, fileUri, picker } from '@kit.CoreFileKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import native from 'libentry.so';

const TAG: string = 'SvboxUserDir';
const FOLDER_OBTAIN_SYSCAP: string = 'SystemCapability.FileManagement.File.Environment.FolderObtain';
const BUNDLE_NAME: string = 'org.svbox.android';

export function supportsPublicDirObtain(): boolean {
  try {
    return canIUse(FOLDER_OBTAIN_SYSCAP);
  } catch (_e) {
    return false;
  }
}

export function getAppBundleName(): string {
  try {
    const info: bundleManager.BundleInfo = bundleManager.getBundleInfoForSelfSync(
      bundleManager.BundleFlag.GET_BUNDLE_INFO_DEFAULT
    );
    if (info && info.name && info.name.length > 0) {
      return info.name;
    }
  } catch (_e) {
  }
  return BUNDLE_NAME;
}

export function getAppDownloadDirPath(): string {
  try {
    const uri: string = `file://docs/storage/Users/currentUser/Download/${getAppBundleName()}`;
    const resolved: string = new fileUri.FileUri(uri).path;
    if (resolved && resolved.length > 0) {
      return resolved;
    }
  } catch (_e) {
  }
  return `/storage/Users/currentUser/Download/${BUNDLE_NAME}`;
}

export function getPublicDownloadRoot(): string {
  if (supportsPublicDirObtain()) {
    try {
      const p: string = Environment.getUserDownloadDir();
      if (p && p.length > 0) {
        return p;
      }
    } catch (_e) {
    }
  }
  return '';
}

export function getPublicDocumentsRoot(): string {
  if (supportsPublicDirObtain()) {
    try {
      const p: string = Environment.getUserDocumentDir();
      if (p && p.length > 0) {
        return p;
      }
    } catch (_e) {
    }
  }
  return '';
}

export function isDirWritable(dirPath: string): boolean {
  if (!dirPath || dirPath.length === 0) return false;
  try {
    if (!native.ensureDir(dirPath)) {
      return false;
    }
    return fileIo.accessSync(dirPath, fileIo.AccessModeType.WRITE);
  } catch (_e) {
    return false;
  }
}

export async function requestPublicDirPermissions(ctx: common.UIAbilityContext): Promise<boolean> {
  if (!supportsPublicDirObtain()) {
    return false;
  }
  try {
    const atManager: abilityAccessCtrl.AtManager = abilityAccessCtrl.createAtManager();
    const perms: Array<Permissions> = [
      'ohos.permission.READ_WRITE_DOWNLOAD_DIRECTORY',
      'ohos.permission.READ_WRITE_DOCUMENTS_DIRECTORY',
    ];
    const res = await atManager.requestPermissionsFromUser(ctx, perms);
    if (res && res.authResults && res.authResults.length > 0) {
      const downloadGranted: boolean = res.authResults[0] === 0;
      const docsGranted: boolean = res.authResults.length > 1 && res.authResults[1] === 0;
      hilog.info(0x0000, TAG, 'Public dir auth result: download=%{public}d docs=%{public}d',
        downloadGranted ? 1 : 0, docsGranted ? 1 : 0);
      return downloadGranted || docsGranted;
    }
  } catch (e) {
    hilog.warn(0x0000, TAG, 'requestPublicDirPermissions skipped: %{public}s', String(e));
  }
  return false;
}

/**
 * Authorizes a persistent per-app folder under Download/<bundleName> via
 * DocumentViewPicker (DocumentSaveMode.DOWNLOAD) — requires zero ACL permissions
 * and works on 2in1, Tablet, and Phone.
 */
export async function authorizeAppDownloadDir(ctx: common.UIAbilityContext): Promise<string> {
  try {
    const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(ctx);
    const saveOpts: picker.DocumentSaveOptions = new picker.DocumentSaveOptions();
    saveOpts.pickerMode = picker.DocumentPickerMode.DOWNLOAD;
    const uris: Array<string> = await docPicker.save(saveOpts);
    if (uris && uris.length > 0 && uris[0].length > 0) {
      const path: string = new fileUri.FileUri(uris[0]).path;
      if (path && path.length > 0) {
        return path;
      }
    }
  } catch (e) {
    hilog.warn(0x0000, TAG, 'authorizeAppDownloadDir failed: %{public}s', String(e));
  }
  return '';
}

/**
 * Requests user-grant Download/Documents directory permission (PC & Tablet API 26+)
 * or falls back to DocumentViewPicker DOWNLOAD mode (Phone / declined grant),
 * returning a guaranteed writable public Download base directory (or '' if canceled).
 */
export async function ensurePublicDownloadAccess(ctx: common.UIAbilityContext): Promise<string> {
  if (supportsPublicDirObtain()) {
    const granted: boolean = await requestPublicDirPermissions(ctx);
    if (granted) {
      const dlRoot: string = getPublicDownloadRoot();
      if (dlRoot.length > 0 && isDirWritable(`${dlRoot}/svbox-backups`)) {
        return dlRoot;
      }
    }
  }
  const appDl: string = await authorizeAppDownloadDir(ctx);
  if (appDl.length > 0 && isDirWritable(appDl)) {
    return appDl;
  }
  return '';
}

export function resolveBestBackupDir(filesDir: string, preferred?: string): string {
  const pref: string = (preferred ?? '').trim();
  if (pref.length > 0 && isDirWritable(pref)) {
    return pref;
  }
  const dlRoot: string = getPublicDownloadRoot();
  if (dlRoot.length > 0) {
    const cand: string = `${dlRoot}/svbox-backups`;
    if (isDirWritable(cand)) {
      return cand;
    }
  }
  const appDl: string = getAppDownloadDirPath();
  if (appDl.length > 0) {
    const cand: string = `${appDl}/backups`;
    if (isDirWritable(cand)) {
      return cand;
    }
  }
  const sandboxFallback: string = filesDir.length > 0 ? `${filesDir}/backups` : '/data/storage/el2/base/haps/entry/files/backups';
  native.ensureDir(sandboxFallback);
  return sandboxFallback;
}

export function resolveBestShareDir(filesDir: string): string {
  const dlRoot: string = getPublicDownloadRoot();
  if (dlRoot.length > 0) {
    const cand: string = `${dlRoot}/svbox-share`;
    if (isDirWritable(cand)) {
      return cand;
    }
  }
  const appDl: string = getAppDownloadDirPath();
  if (appDl.length > 0) {
    const cand: string = `${appDl}/share`;
    if (isDirWritable(cand)) {
      return cand;
    }
  }
  const sandboxFallback: string = filesDir.length > 0 ? `${filesDir}/share` : '/data/storage/el2/base/haps/entry/files/share';
  native.ensureDir(sandboxFallback);
  return sandboxFallback;
}

function streamCopyFd(srcFd: number, dstFd: number): void {
  const chunkSize: number = 1024 * 1024;
  const buf: ArrayBuffer = new ArrayBuffer(chunkSize);
  let totalRead: number = 0;
  while (true) {
    const n: number = fileIo.readSync(srcFd, buf);
    if (n <= 0) break;
    fileIo.writeSync(dstFd, buf, { length: n });
    totalRead += n;
  }
  hilog.info(0x0000, TAG, 'streamCopyFd copied %{public}d bytes', totalRead);
}

/**
 * Exports a local sandbox/backup file to a user-chosen destination via DocumentViewPicker.save().
 * Requires zero directory permissions.
 */
export async function exportFileViaPicker(
  ctx: common.UIAbilityContext,
  srcFilePath: string,
  suggestedName: string
): Promise<boolean> {
  try {
    const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(ctx);
    const saveOpts: picker.DocumentSaveOptions = new picker.DocumentSaveOptions();
    saveOpts.newFileNames = [suggestedName];
    const uris: Array<string> = await docPicker.save(saveOpts);
    if (!uris || uris.length === 0 || uris[0].length === 0) {
      return false;
    }
    const src: fileIo.File = fileIo.openSync(srcFilePath, fileIo.OpenMode.READ_ONLY);
    try {
      const dst: fileIo.File = fileIo.openSync(
        uris[0],
        fileIo.OpenMode.READ_WRITE | fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC
      );
      try {
        streamCopyFd(src.fd, dst.fd);
      } finally {
        fileIo.closeSync(dst);
      }
    } finally {
      fileIo.closeSync(src);
    }
    return true;
  } catch (e) {
    hilog.error(0x0000, TAG, 'exportFileViaPicker failed: %{public}s', String(e));
    return false;
  }
}

/**
 * Imports a user-selected file via DocumentViewPicker.select() into a local sandbox path.
 * Returns the selected file's display name on success, or '' if canceled/failed.
 */
export async function importFileViaPicker(
  ctx: common.UIAbilityContext,
  dstFilePath: string,
  fileSuffixFilters: string[]
): Promise<string> {
  try {
    const docPicker: picker.DocumentViewPicker = new picker.DocumentViewPicker(ctx);
    const opts: picker.DocumentSelectOptions = new picker.DocumentSelectOptions();
    opts.maxSelectNumber = 1;
    if (fileSuffixFilters.length > 0) {
      opts.fileSuffixFilters = fileSuffixFilters;
    }
    const uris: Array<string> = await docPicker.select(opts);
    if (!uris || uris.length === 0 || uris[0].length === 0) {
      return '';
    }
    const uri: string = uris[0];
    const parts: string[] = uri.split('/');
    let displayName: string = parts.length > 0 ? parts[parts.length - 1] : 'backup.tar.gz';
    try {
      displayName = decodeURIComponent(displayName);
    } catch (_e) {
    }
    const src: fileIo.File = fileIo.openSync(uri, fileIo.OpenMode.READ_ONLY);
    try {
      const dst: fileIo.File = fileIo.openSync(
        dstFilePath,
        fileIo.OpenMode.READ_WRITE | fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC
      );
      try {
        streamCopyFd(src.fd, dst.fd);
      } finally {
        fileIo.closeSync(dst);
      }
    } finally {
      fileIo.closeSync(src);
    }
    return displayName;
  } catch (e) {
    hilog.error(0x0000, TAG, 'importFileViaPicker failed: %{public}s', String(e));
    return '';
  }
}
