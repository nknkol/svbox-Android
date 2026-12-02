import { AbilityStage, Want } from '@kit.AbilityKit';
import { fileIo } from '@kit.CoreFileKit';
import { buffer } from '@kit.ArkTS';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { initAppLang } from '../common/I18n';
import { GlobalSettings, instanceManager } from '../model/InstanceModel';

const TAG: string = 'SvboxStage';

export default class MyAbilityStage extends AbilityStage {
  private readSmallTextSync(path: string): string {
    try {
      if (!fileIo.accessSync(path)) return '';
      const st: fileIo.Stat = fileIo.statSync(path);
      if (st.size <= 0 || st.size > 4096) return '';
      const f: fileIo.File = fileIo.openSync(path, fileIo.OpenMode.READ_ONLY);
      const ab: ArrayBuffer = new ArrayBuffer(st.size);
      try {
        fileIo.readSync(f.fd, ab);
      } finally {
        try { fileIo.closeSync(f); } catch (_e) {}
      }
      return buffer.from(ab).toString('utf-8').trim();
    } catch (_e) {
      return '';
    }
  }

  private stageGuestRawfileBundle(): void {
    try {
      const filesDir: string = this.context.filesDir;
      if (!filesDir || filesDir.length === 0) return;
      const verBytes: Uint8Array = this.context.resourceManager.getRawFileContentSync('svbox_guest.ver');
      const bundleVer: string = buffer.from(verBytes).toString('utf-8').trim();
      if (bundleVer.length === 0) return;

      const installedVer: string = this.readSmallTextSync(`${filesDir}/guest_bundle/.ver`);
      if (installedVer === bundleVer) {
        return;
      }

      const tarBytes: Uint8Array = this.context.resourceManager.getRawFileContentSync('svbox_guest.tar.gz');
      const tarDst: string = `${filesDir}/guest_bundle.tar.gz`;
      const verDst: string = `${filesDir}/guest_bundle.ver`;

      const tf: fileIo.File = fileIo.openSync(
        tarDst,
        fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC | fileIo.OpenMode.WRITE_ONLY
      );
      try {
        const ab: ArrayBuffer = tarBytes.buffer.slice(tarBytes.byteOffset, tarBytes.byteOffset + tarBytes.byteLength);
        fileIo.writeSync(tf.fd, ab);
      } finally {
        try { fileIo.closeSync(tf); } catch (_e) {}
      }

      const vf: fileIo.File = fileIo.openSync(
        verDst,
        fileIo.OpenMode.CREATE | fileIo.OpenMode.TRUNC | fileIo.OpenMode.WRITE_ONLY
      );
      try {
        fileIo.writeSync(vf.fd, `${bundleVer}\n`);
      } finally {
        try { fileIo.closeSync(vf); } catch (_e) {}
      }
      hilog.info(0x0000, TAG, 'Staged guest_bundle.tar.gz (ver=%{public}s, bytes=%{public}d)', bundleVer, tarBytes.byteLength);
    } catch (e) {
      hilog.warn(0x0000, TAG, 'stageGuestRawfileBundle skipped: %{public}s', String(e));
    }
  }

  onCreate(): void {
    hilog.info(0x0000, TAG, 'MyAbilityStage onCreate');
    try {
      const gs: GlobalSettings = instanceManager.getGlobalSettings(this.context.filesDir);
      initAppLang(gs.language);
    } catch (_e) {
      initAppLang('auto');
    }
    this.stageGuestRawfileBundle();
  }

  private sanitizeInstanceKey(raw: Object | undefined): string {
    const s: string = typeof raw === 'string' && raw.length > 0 ? raw : 'inst_0';
    let out: string = '';
    for (let i: number = 0; i < s.length; i++) {
      const ch: string = s.charAt(i);
      const code: number = s.charCodeAt(i);
      const ok: boolean = (code >= 48 && code <= 57) || (code >= 65 && code <= 90) ||
        (code >= 97 && code <= 122) || ch === '_' || ch === '-';
      if (ok) {
        out += ch;
      }
    }
    if (out.length === 0) return 'inst_0';
    if (out.length <= 24) return out;
    let h: number = 2166136261;
    for (let i: number = 0; i < out.length; i++) {
      h ^= out.charCodeAt(i);
      h = Math.imul(h, 16777619) >>> 0;
    }
    return `i_${h.toString(16)}_${out.substring(out.length - 8)}`;
  }

  onNewProcessRequest(want: Want): string {
    if (want.abilityName === 'EmulatorWindowAbility' || want.abilityName === 'AppWindowAbility') {
      const instKey: string = this.sanitizeInstanceKey(want.parameters ? want.parameters['instanceId'] : undefined);
      const procTag: string = `emu_${instKey}`;
      hilog.info(0x0000, TAG, 'onNewProcessRequest %{public}s -> %{public}s', want.abilityName ?? '', procTag);
      return procTag;
    }
    return 'main';
  }

  onAcceptWant(want: Want): string {
    const instKey: string = this.sanitizeInstanceKey(want.parameters ? want.parameters['instanceId'] : undefined);
    if (want.abilityName === 'EmulatorWindowAbility') {
      const key: string = `svbox_emu_${instKey}`;
      hilog.info(0x0000, TAG, 'onAcceptWant EmulatorWindowAbility -> %{public}s', key);
      return key;
    }
    if (want.abilityName === 'AppWindowAbility') {
      const rawPkg: Object | undefined = want.parameters ? want.parameters['androidPkg'] : undefined;
      const pkg: string = typeof rawPkg === 'string' && rawPkg.length > 0 ? rawPkg : 'default';
      const key: string = `svbox_app_${instKey}_${pkg}`;
      hilog.info(0x0000, TAG, 'onAcceptWant AppWindowAbility -> %{public}s', key);
      return key;
    }
    return 'EntryAbility';
  }
}
