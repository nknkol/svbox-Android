import { geoLocationManager } from '@kit.LocationKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import native from 'libentry.so';
import { daemonClient } from './DaemonClient';
import { isLocationPermissionGranted } from './UserDirHelper';

const TAG: string = 'SvboxLocation';
const MIN_PUSH_INTERVAL_MS: number = 1000;

function isValidCoordinates(lat: number, lon: number): boolean {
  if (!Number.isFinite(lat) || !Number.isFinite(lon)) return false;
  if (lat < -90 || lat > 90 || lon < -180 || lon > 180) return false;
  // Filter invalid (0, 0) uninitialized cached fixes
  if (Math.abs(lat) < 1e-6 && Math.abs(lon) < 1e-6) return false;
  return true;
}

class HostLocationBridge {
  private activeTokens: Map<string, string> = new Map<string, string>();
  private subscribed: boolean = false;
  private targetInstanceId: string = '';
  private lastPushMs: number = 0;
  private locationCb: ((loc: geoLocationManager.Location) => void) | undefined = undefined;

  private pushLocation(loc: geoLocationManager.Location): void {
    const instId: string = this.targetInstanceId;
    if (!this.subscribed || instId.length === 0 || !daemonClient.isRunning(instId)) {
      return;
    }
    const lat: number = loc.latitude;
    const lon: number = loc.longitude;
    if (!isValidCoordinates(lat, lon)) {
      return;
    }
    const now: number = Date.now();
    if (now - this.lastPushMs < MIN_PUSH_INTERVAL_MS) {
      return;
    }
    this.lastPushMs = now;

    const alt: number = Number.isFinite(loc.altitude) ? loc.altitude : 0;
    const acc: number = (Number.isFinite(loc.accuracy) && loc.accuracy > 0) ? loc.accuracy : 5;
    const speed: number = (Number.isFinite(loc.speed) && loc.speed >= 0) ? loc.speed : 0;
    const dirVal: number = Number.isFinite(loc.direction) && loc.direction >= 0 ? loc.direction : 0;

    const cmd: string = `SET_LOCATION ${lat.toFixed(7)} ${lon.toFixed(7)} ${alt.toFixed(2)} ${acc.toFixed(2)} ${speed.toFixed(2)} ${dirVal.toFixed(2)}`;
    try {
      native.daemonWmRpcAsync(instId, cmd, 2500).catch(() => {});
    } catch (_e) {
    }
  }

  private seedLastLocation(): void {
    try {
      const lastLoc: geoLocationManager.Location = geoLocationManager.getLastLocation();
      if (lastLoc && isValidCoordinates(lastLoc.latitude, lastLoc.longitude)) {
        this.pushLocation(lastLoc);
      }
    } catch (_e) {
    }
  }

  private syncSubscription(preferredInstId: string): void {
    let nextInst: string = preferredInstId;
    if (nextInst.length === 0) {
      this.activeTokens.forEach((instId: string) => {
        if (instId.length > 0 && daemonClient.isRunning(instId)) {
          nextInst = instId;
        }
      });
    }
    if (nextInst.length === 0 || !daemonClient.isRunning(nextInst)) {
      this.stopSubscription();
      return;
    }
    if (!isLocationPermissionGranted()) {
      this.stopSubscription();
      return;
    }
    try {
      if (!geoLocationManager.isLocationEnabled()) {
        this.stopSubscription();
        return;
      }
    } catch (_e) {
      this.stopSubscription();
      return;
    }

    if (this.subscribed && this.targetInstanceId === nextInst) {
      return;
    }
    if (this.subscribed) {
      this.targetInstanceId = nextInst;
      this.lastPushMs = 0;
      this.seedLastLocation();
      return;
    }

    this.targetInstanceId = nextInst;
    this.subscribed = true;
    this.lastPushMs = 0;
    this.seedLastLocation();

    const cb = (loc: geoLocationManager.Location): void => {
      this.pushLocation(loc);
    };
    this.locationCb = cb;
    const req: geoLocationManager.ContinuousLocationRequest = {
      interval: 2,
      locationScenario: geoLocationManager.UserActivityScenario.DAILY_LIFE_SERVICE,
    };
    try {
      geoLocationManager.on('locationChange', req, cb);
      hilog.info(0x0000, TAG, 'Location bridge started for inst=%{public}s (tokens=%{public}d)',
        nextInst, this.activeTokens.size);
    } catch (e) {
      hilog.warn(0x0000, TAG, 'geoLocationManager.on failed: %{public}s', String(e));
      this.locationCb = undefined;
      try {
        const singleReq: geoLocationManager.SingleLocationRequest = {
          locatingPriority: geoLocationManager.LocatingPriority.PRIORITY_LOCATING_SPEED,
          locatingTimeoutMs: 5000,
        };
        geoLocationManager.getCurrentLocation(singleReq).then((loc: geoLocationManager.Location) => {
          this.pushLocation(loc);
        }).catch(() => {});
      } catch (_se) {
      }
    }
  }

  private stopSubscription(): void {
    if (this.locationCb) {
      try {
        geoLocationManager.off('locationChange', this.locationCb);
      } catch (_e) {
      }
      this.locationCb = undefined;
    }
    if (this.subscribed) {
      hilog.info(0x0000, TAG, 'Location bridge stopped for inst=%{public}s', this.targetInstanceId);
    }
    this.subscribed = false;
    this.targetInstanceId = '';
  }

  public acquire(token: string, instanceId: string): void {
    if (!token || token.length === 0 || !instanceId || instanceId.length === 0) return;
    this.activeTokens.set(token, instanceId);
    this.syncSubscription(instanceId);
  }

  public release(token: string): void {
    if (!token || token.length === 0) return;
    this.activeTokens.delete(token);
    if (this.activeTokens.size === 0) {
      this.stopSubscription();
    } else {
      this.syncSubscription('');
    }
  }

  public releaseInstance(instanceId: string): void {
    if (!instanceId || instanceId.length === 0) return;
    const toRemove: string[] = [];
    this.activeTokens.forEach((inst: string, tok: string) => {
      if (inst === instanceId) {
        toRemove.push(tok);
      }
    });
    for (let i: number = 0; i < toRemove.length; i++) {
      this.activeTokens.delete(toRemove[i]);
    }
    if (this.activeTokens.size === 0) {
      this.stopSubscription();
    } else {
      this.syncSubscription('');
    }
  }

  public refreshIfActive(instanceId: string): void {
    if (!instanceId || instanceId.length === 0) return;
    let hasActiveToken: boolean = false;
    this.activeTokens.forEach((inst: string) => {
      if (inst === instanceId) {
        hasActiveToken = true;
      }
    });
    if (!hasActiveToken) return;
    if (this.subscribed && this.targetInstanceId === instanceId) {
      this.lastPushMs = 0;
      this.seedLastLocation();
    } else {
      this.syncSubscription(instanceId);
    }
  }
}

export const hostLocationBridge: HostLocationBridge = new HostLocationBridge();
