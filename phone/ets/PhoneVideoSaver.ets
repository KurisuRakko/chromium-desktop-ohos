import { abilityAccessCtrl, common, Permissions } from '@kit.AbilityKit';
import { BusinessError } from '@kit.BasicServicesKit';
import { fileIo } from '@kit.CoreFileKit';
import { photoAccessHelper } from '@kit.MediaLibraryKit';

const WRITE_IMAGEVIDEO: Permissions = 'ohos.permission.WRITE_IMAGEVIDEO';
type SaveResult = 'saved' | 'denied' | 'failed';

export class PhoneVideoSaver {
  private context: common.UIAbilityContext;
  private access: abilityAccessCtrl.AtManager = abilityAccessCtrl.createAtManager();
  private queue: Promise<SaveResult> = Promise.resolve<SaveResult>('saved');

  constructor(context: common.UIAbilityContext) {
    this.context = context;
  }

  async requestPermission(): Promise<boolean> {
    try {
      const status = this.access.getSelfPermissionStatus(WRITE_IMAGEVIDEO);
      if (status === abilityAccessCtrl.PermissionStatus.NOT_DETERMINED) {
        const result = await this.access.requestPermissionsFromUser(this.context, [WRITE_IMAGEVIDEO]);
        return result.authResults[0] === abilityAccessCtrl.GrantStatus.PERMISSION_GRANTED;
      }
      if (status === abilityAccessCtrl.PermissionStatus.DENIED) {
        const grants = await this.access.requestPermissionOnSetting(this.context, [WRITE_IMAGEVIDEO]);
        return grants[0] === abilityAccessCtrl.GrantStatus.PERMISSION_GRANTED;
      }
      return status === abilityAccessCtrl.PermissionStatus.GRANTED;
    } catch { return false; }
  }

  save(path: string): Promise<SaveResult> {
    this.queue = this.queue.then(() => this.saveOne(path))
      .catch((error: BusinessError): SaveResult => error?.code === 201 ? 'denied' : 'failed');
    return this.queue;
  }

  private async saveOne(path: string): Promise<SaveResult> {
    if (this.access.getSelfPermissionStatus(WRITE_IMAGEVIDEO) !== abilityAccessCtrl.PermissionStatus.GRANTED) {
      return 'denied';
    }
    const extension = path.toLowerCase().match(/\.([a-z0-9]+)$/)?.[1];
    if (!extension) { return 'failed'; }

    // URI imports require a sandbox file. Stage the public download in a new asset's cache instead.
    const request = photoAccessHelper.MediaAssetChangeRequest.createAssetRequest(this.context,
      photoAccessHelper.PhotoType.VIDEO, extension);
    const fd = await request.getWriteCacheHandler();
    try {
      await fileIo.copyFile(path, fd);
    } finally {
      await fileIo.close(fd);
    }

    const helper = photoAccessHelper.getPhotoAccessHelper(this.context);
    try {
      await helper.applyChanges(request);
      return 'saved';
    } finally {
      try { await helper.release(); } catch {}
    }
  }
}
