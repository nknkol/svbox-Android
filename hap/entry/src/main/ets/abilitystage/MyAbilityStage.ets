import { AbilityStage, Want } from '@kit.AbilityKit';
import { fileIo } from '@kit.CoreFileKit';
import { buffer } from '@kit.ArkTS';
import { hilog } from '@kit.PerformanceAnalysisKit';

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
    this.stageGuestRawfileBundle();
  }

  onAcceptWant(want: Want): string {
    if (want.abilityName === 'AppWindowAbility') {
      const rawPkg: Object | undefined = want.parameters ? want.parameters['androidPkg'] : undefined;
      const pkg: string = typeof rawPkg === 'string' && rawPkg.length > 0 ? rawPkg : 'default';
      const key: string = `svbox_app_${pkg}`;
      hilog.info(0x0000, TAG, 'onAcceptWant AppWindowAbility -> %{public}s', key);
      return key;
    }
    return 'EntryAbility';
  }
}
