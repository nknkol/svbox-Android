import { fileIo as fs } from '@kit.CoreFileKit';
import { hilog } from '@kit.PerformanceAnalysisKit';

const TAG: string = 'SvboxTrayBridge';
const STATE_FILE: string = 'tray_state.json';
const CMD_FILE: string = 'tray_cmd.json';
const HEIGHT_FILE: string = 'tray_height.json';

export const TRAY_STALE_MS: number = 15000;

export interface TrayDeviceItem {
  id: string;
  name: string;
  runMode: string;
  running: boolean;
  paused: boolean;
  wmReady: boolean;
  fps: number;
  memMb: number;
}

export interface TrayQuickAppItem {
  pkg: string;
  label: string;
}

export class TraySnapshot {
  updatedAt: number = 0;
  lang: string = 'zh';
  runningCount: number = 0;
  totalCpuPct: number = 0;
  totalMemMb: number = 0;
  devices: TrayDeviceItem[] = [];
  quickApps: TrayQuickAppItem[] = [];
}

export class TrayCommand {
  seq: number = 0;
  cmd: string = ''; // 'open_main' | 'open_device' | 'start_device' | 'stop_device' | 'toggle_pause' | 'open_app' | 'stop_all' | 'open_settings' | 'quit'
  targetId: string = '';
  extra: string = '';
}

interface TrayHeightRecord {
  height: number;
  updatedAt: number;
}

export class TrayBridge {
  private static statePath(filesDir: string): string {
    return `${filesDir}/${STATE_FILE}`;
  }

  private static cmdPath(filesDir: string): string {
    return `${filesDir}/${CMD_FILE}`;
  }

  private static heightPath(filesDir: string): string {
    return `${filesDir}/${HEIGHT_FILE}`;
  }

  static writeState(filesDir: string, snap: TraySnapshot): void {
    if (!filesDir || filesDir.length === 0) return;
    try {
      const f: fs.File = fs.openSync(
        TrayBridge.statePath(filesDir),
        fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC
      );
      try {
        fs.writeSync(f.fd, JSON.stringify(snap));
      } finally {
        fs.closeSync(f);
      }
    } catch (e) {
      hilog.warn(0x0000, TAG, 'writeState failed: %{public}s', String(e));
    }
  }

  static readState(filesDir: string): TraySnapshot | undefined {
    if (!filesDir || filesDir.length === 0) return undefined;
    try {
      const text: string = fs.readTextSync(TrayBridge.statePath(filesDir));
      if (!text || text.length === 0) return undefined;
      const raw: TraySnapshot = JSON.parse(text) as TraySnapshot;
      const snap: TraySnapshot = new TraySnapshot();
      snap.updatedAt = typeof raw.updatedAt === 'number' ? raw.updatedAt : 0;
      snap.lang = raw.lang === 'en' ? 'en' : 'zh';
      snap.runningCount = typeof raw.runningCount === 'number' ? raw.runningCount : 0;
      snap.totalCpuPct = typeof raw.totalCpuPct === 'number' ? raw.totalCpuPct : 0;
      snap.totalMemMb = typeof raw.totalMemMb === 'number' ? raw.totalMemMb : 0;
      snap.devices = Array.isArray(raw.devices) ? raw.devices : [];
      snap.quickApps = Array.isArray(raw.quickApps) ? raw.quickApps : [];
      return snap;
    } catch (_e) {
      return undefined;
    }
  }

  static sendCommand(filesDir: string, cmd: string, targetId: string = '', extra: string = ''): void {
    if (!filesDir || filesDir.length === 0) return;
    try {
      const payload: TrayCommand = new TrayCommand();
      payload.seq = Date.now();
      payload.cmd = cmd;
      payload.targetId = targetId;
      payload.extra = extra;
      const f: fs.File = fs.openSync(
        TrayBridge.cmdPath(filesDir),
        fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC
      );
      try {
        fs.writeSync(f.fd, JSON.stringify(payload));
      } finally {
        fs.closeSync(f);
      }
    } catch (e) {
      hilog.warn(0x0000, TAG, 'sendCommand failed: %{public}s', String(e));
    }
  }

  static takeCommand(filesDir: string): TrayCommand | undefined {
    if (!filesDir || filesDir.length === 0) return undefined;
    const p: string = TrayBridge.cmdPath(filesDir);
    try {
      if (!fs.accessSync(p)) return undefined;
      const text: string = fs.readTextSync(p);
      try {
        fs.unlinkSync(p);
      } catch (_u) {
      }
      if (!text || text.length === 0) return undefined;
      const raw: TrayCommand = JSON.parse(text) as TrayCommand;
      if (!raw || typeof raw.cmd !== 'string' || raw.cmd.length === 0) return undefined;
      const out: TrayCommand = new TrayCommand();
      out.seq = typeof raw.seq === 'number' ? raw.seq : 0;
      out.cmd = raw.cmd;
      out.targetId = typeof raw.targetId === 'string' ? raw.targetId : '';
      out.extra = typeof raw.extra === 'string' ? raw.extra : '';
      return out;
    } catch (_e) {
      return undefined;
    }
  }

  static writePanelHeight(filesDir: string, heightVp: number): void {
    if (!filesDir || filesDir.length === 0) return;
    const clamped: number = Math.max(150, Math.min(460, Math.round(heightVp)));
    try {
      const rec: TrayHeightRecord = { height: clamped, updatedAt: Date.now() };
      const f: fs.File = fs.openSync(
        TrayBridge.heightPath(filesDir),
        fs.OpenMode.READ_WRITE | fs.OpenMode.CREATE | fs.OpenMode.TRUNC
      );
      try {
        fs.writeSync(f.fd, JSON.stringify(rec));
      } finally {
        fs.closeSync(f);
      }
    } catch (_e) {
    }
  }

  static readPanelHeight(filesDir: string): number {
    if (!filesDir || filesDir.length === 0) return 0;
    try {
      const text: string = fs.readTextSync(TrayBridge.heightPath(filesDir));
      if (!text || text.length === 0) return 0;
      const raw: TrayHeightRecord = JSON.parse(text) as TrayHeightRecord;
      if (raw && typeof raw.height === 'number' && raw.height >= 120) {
        return Math.max(150, Math.min(460, Math.round(raw.height)));
      }
    } catch (_e) {
    }
    return 0;
  }
}
