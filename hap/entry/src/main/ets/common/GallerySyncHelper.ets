import { common } from '@kit.AbilityKit';
import { fileIo as fs } from '@kit.CoreFileKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { saveMediaToHostGallery } from './UserDirHelper';

const TAG: string = 'SvboxGallerySync';
const DEDUP_FILE: string = 'synced_gallery_media.json';

class GallerySyncManager {
  private loaded: boolean = false;
  private syncing: boolean = false;
  private syncedKeys: Set<string> = new Set<string>();
  private dedupPath: string = '';

  private ensureLoaded(filesDir: string): void {
    if (this.loaded && this.dedupPath.length > 0) return;
    this.dedupPath = `${filesDir}/${DEDUP_FILE}`;
    this.loaded = true;
    try {
      if (fs.accessSync(this.dedupPath)) {
        const raw: string = fs.readTextSync(this.dedupPath);
        const arr: string[] = JSON.parse(raw) as string[];
        if (Array.isArray(arr)) {
          for (let i: number = 0; i < arr.length; i++) {
            this.syncedKeys.add(arr[i]);
          }
        }
      }
    } catch (_e) {
    }
  }

  private persist(): void {
    if (this.dedupPath.length === 0) return;
    try {
      const items: string[] = [];
      this.syncedKeys.forEach((k: string) => {
        items.push(k);
      });
      // Keep last 500 records bounded
      const trimmed: string[] = items.length > 500 ? items.slice(items.length - 500) : items;
      const f: fs.File = fs.openSync(
        this.dedupPath,
        fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC
      );
      try {
        fs.writeSync(f.fd, JSON.stringify(trimmed));
      } finally {
        fs.closeSync(f);
      }
    } catch (_e) {
    }
  }

  private isSupportedMediaExt(name: string): string {
    const dot: number = name.lastIndexOf('.');
    if (dot < 0) return '';
    const ext: string = name.substring(dot + 1).toLowerCase();
    if (ext === 'png' || ext === 'jpg' || ext === 'jpeg' || ext === 'webp' || ext === 'mp4') {
      return ext;
    }
    return '';
  }

  /**
   * Scans Android Pictures/Screenshots and DCIM/Screenshots & DCIM/Camera
   * for newly created media files and saves them to HarmonyOS Gallery via
   * WRITE_IMAGEVIDEO (one-way with dedup, never loops back).
   */
  public async scanAndSyncOnce(
    ctx: common.UIAbilityContext,
    filesDir: string,
    dataSubdirs: string[]
  ): Promise<number> {
    if (this.syncing || filesDir.length === 0 || dataSubdirs.length === 0) return 0;
    this.syncing = true;
    this.ensureLoaded(filesDir);
    let syncedCount: number = 0;
    const nowSec: number = Math.floor(Date.now() / 1000);
    try {
      const relDirs: string[] = [
        'data/media/0/Pictures/Screenshots',
        'data/media/0/DCIM/Screenshots',
        'data/media/0/DCIM/Camera',
      ];
      for (let d: number = 0; d < dataSubdirs.length; d++) {
        const sub: string = dataSubdirs[d];
        for (let r: number = 0; r < relDirs.length; r++) {
          const dirPath: string = `${filesDir}/${sub}/${relDirs[r]}`;
          let names: string[] = [];
          try {
            if (!fs.accessSync(dirPath)) continue;
            names = fs.listFileSync(dirPath);
          } catch (_e) {
            continue;
          }
          for (let i: number = 0; i < names.length; i++) {
            const name: string = names[i];
            if (name.startsWith('.')) continue;
            const ext: string = this.isSupportedMediaExt(name);
            if (ext.length === 0) continue;
            const fullPath: string = `${dirPath}/${name}`;
            let st: fs.Stat;
            try {
              st = fs.statSync(fullPath);
            } catch (_e) {
              continue;
            }
            if (!st.isFile() || st.size <= 0) continue;
            // Wait at least 1s after modification so partial writes finish
            if (nowSec - st.mtime < 1) continue;
            const key: string = `${sub}/${relDirs[r]}/${name}:${st.size}`;
            if (this.syncedKeys.has(key)) continue;
            const ok: boolean = await saveMediaToHostGallery(ctx, fullPath, ext);
            if (ok) {
              this.syncedKeys.add(key);
              syncedCount += 1;
              hilog.info(0x0000, TAG, 'Synced Android media to HarmonyOS Gallery: %{public}s', name);
            }
            // Limit burst per tick to avoid UI hiccups
            if (syncedCount >= 3) break;
          }
          if (syncedCount >= 3) break;
        }
        if (syncedCount >= 3) break;
      }
      if (syncedCount > 0) {
        this.persist();
      }
    } finally {
      this.syncing = false;
    }
    return syncedCount;
  }
}

export const gallerySyncManager: GallerySyncManager = new GallerySyncManager();
