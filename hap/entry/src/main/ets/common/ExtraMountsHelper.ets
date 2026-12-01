import { fileIo as fs } from '@kit.CoreFileKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { GlobalSettings } from '../model/InstanceModel';
import {
  getPublicDesktopRoot,
  getPublicDocumentsRoot,
  getPublicDownloadRoot,
  PersistedMountEntry
} from './UserDirHelper';

const TAG: string = 'SvboxExtraMounts';
const EXTRA_MOUNTS_FILE: string = 'extra_mounts.conf';

function cleanRelGuestPath(rel: string): string {
  let out: string = rel.trim();
  while (out.startsWith('/')) {
    out = out.substring(1);
  }
  while (out.endsWith('/')) {
    out = out.substring(0, out.length - 1);
  }
  return out;
}

/**
 * Persists active HarmonyOS -> Android subdirectory passthroughs and custom
 * FILE_ACCESS_PERSIST mounts into `${filesDir}/extra_mounts.conf` (format:
 * `hostPath|guestSubdirRelativeToSdcard` per line) read by C++ AndroidRuntime
 * when spawning svbox containers.
 */
export function syncExtraMountsConfig(filesDir: string, gs: GlobalSettings): void {
  if (!filesDir || filesDir.length === 0) return;
  const lines: string[] = [];

  if (gs.passthroughDownload === true) {
    const dl: string = getPublicDownloadRoot();
    if (dl.length > 0) {
      lines.push(`${dl}|Download/HarmonyDownload`);
    }
  }
  if (gs.passthroughDocuments === true) {
    const docs: string = getPublicDocumentsRoot();
    if (docs.length > 0) {
      lines.push(`${docs}|Documents/HarmonyDocuments`);
    }
  }
  if (gs.passthroughDesktop === true) {
    const desk: string = getPublicDesktopRoot();
    if (desk.length > 0) {
      lines.push(`${desk}|HarmonyDesktop`);
    }
  }

  const mounts: PersistedMountEntry[] = gs.customMounts ?? [];
  const usedNames: Set<string> = new Set<string>();
  for (let i: number = 0; i < mounts.length; i++) {
    const m: PersistedMountEntry = mounts[i];
    if (!m.enabled || !m.hostPath || m.hostPath.length === 0) continue;
    let sub: string = cleanRelGuestPath(m.guestSubdir || m.name || `Mount_${i + 1}`);
    if (sub.length === 0 || sub.includes('..') || sub.includes('|')) continue;
    if (usedNames.has(sub)) {
      sub = `${sub}_${i + 1}`;
    }
    usedNames.add(sub);
    lines.push(`${m.hostPath}|HarmonyMounts/${sub}`);
  }

  const outPath: string = `${filesDir}/${EXTRA_MOUNTS_FILE}`;
  try {
    const f: fs.File = fs.openSync(
      outPath,
      fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC
    );
    try {
      const body: string = lines.length > 0 ? `${lines.join('\n')}\n` : '';
      fs.writeSync(f.fd, body);
    } finally {
      fs.closeSync(f);
    }
    hilog.info(0x0000, TAG, 'Wrote %{public}d extra mounts to %{public}s', lines.length, outPath);
  } catch (e) {
    hilog.warn(0x0000, TAG, 'syncExtraMountsConfig failed: %{public}s', String(e));
  }
}
