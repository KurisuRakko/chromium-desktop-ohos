import { common } from '@kit.AbilityKit';
import { util } from '@kit.ArkTS';
import { fileUri, picker } from '@kit.CoreFileKit';
import { PhonePageScroll } from './PhoneMotion';
import { PhoneActionButton, PreferenceGroup, PreferenceHeading, PreferenceRow, PreferenceSwitch, PreferenceValue } from './PhonePreference';
import { PhoneColors } from './PhoneThemeColors';

export interface PhoneExtension {
  id: string;
  name: string;
  version: string;
  source: string;
  state: string;
  canToggle: boolean;
  canRemove: boolean;
  canRun?: boolean;
  hasOptions?: boolean;
  // PNG data URL.
  icon?: string;
  warnings: string[];
}

// What Chromium parsed from the private copy that will be loaded.
export interface ExtensionReview {
  token: string;
  name: string;
  version: string;
  id: string;
  warnings: string[];
}

export interface ExtensionReply {
  request: string;
  status: string;
  developerMode?: boolean;
  canChangeDeveloperMode?: boolean;
  canInstall?: boolean;
  review?: ExtensionReview;
  tab?: number;
  navigation?: number;
  items?: PhoneExtension[];
}

interface ExtensionCommand {
  operation: string;
  request?: string;
  enabled?: boolean;
  id?: string;
  confirmed?: boolean;
  path?: string;
  token?: string;
  tab?: number;
  navigation?: number;
}

export function extensionError(status: string): string {
  switch (status) {
    case 'ok': return '';
    case 'invalid': return '请求无效，请刷新后重试。';
    case 'unavailable': return '扩展程序管理暂不可用。';
    case 'forbidden': return '当前不允许执行此操作。';
    case 'notFound': return '找不到该扩展程序，请刷新列表。';
    case 'busy': return '正在处理其他操作，请稍后刷新。';
    case 'expired': return '确认已失效，请重新选择文件夹。';
    case 'duplicate': return '已安装相同 ID 的扩展程序。请先移除，再重新添加。';
    case 'unsafeFolder': return '无法使用此文件夹。请选择包含 manifest.json 且不含符号链接的文件夹。';
    case 'tooLarge': return '文件夹过大或文件过多，无法添加。';
    case 'badManifest': return '无法读取 manifest.json，请检查扩展程序文件。';
    case 'unsupportedManifest': return '仅支持采用 Manifest V3 的扩展程序。';
    case 'copyFailed': return '无法复制扩展程序文件，请检查可用存储空间后重试。';
    case 'staleAction': return '页面已更改，请重新运行扩展程序。';
    case 'popupFailed': return '无法显示扩展程序的弹出窗口。';
    case 'noSidePanel': return '手机版不支持扩展程序的侧边栏。';
    case 'loadFailed': return '无法添加此扩展程序。';
    default: return '操作失败，请刷新后重试。';
  }
}

export function extensionIcon(item: PhoneExtension): ResourceStr {
  return item.icon || $r('app.media.phone_menu_extensions');
}

// Accept one folder from the system picker and nothing that decodes to
// another location. The browser checks the path again before copying.
export function extensionFolder(uri: string): string {
  if (!uri.startsWith('file://docs/storage/Users/') || /[?#]|%2f|%5c/i.test(uri)) { return ''; }
  const path = new fileUri.FileUri(uri).path;
  if (path !== decodeURIComponent(uri.slice('file://docs'.length)) ||
      !/^\/storage\/Users\/(currentUser|[0-9]+)\/[^/]/.test(path) ||
      /[\\\x00-\x1f\x7f]|\/\/|\/\.{1,2}(\/|$)/.test(path)) { return ''; }
  return path.endsWith('/') ? path.slice(0, -1) : path;
}

@Component
export struct PhoneExtensions {
  @Consume('phoneColors') colors: PhoneColors;
  @Prop @Watch('receive') reply: ExtensionReply;
  @Prop @Watch('visibilityChanged') visible: boolean = true;
  @Prop @Watch('refreshChanged') refreshKey: number = 0;
  @Prop bottomInset: number = 0;
  @Prop inTab: boolean = true;
  send: (value: string) => void = () => {};
  dismiss: () => void = () => {};
  openStore: () => void = () => {};
  @State private view: ExtensionReply = { request: '', status: '' };
  @State private pending: string = '';
  @State private prompt: number = 0;
  @State private message: string = '';
  @State private detailsId: string = '';
  @State private review: ExtensionReview | undefined = undefined;
  private operation: string = '';
  // The system folder picker hides this page until it returns.
  private picking: boolean = false;
  private nextPrompt: number = 0;
  private timer: number = -1;
  private active: boolean = false;

  aboutToAppear(): void {
    this.visibilityChanged();
  }
  aboutToDisappear(): void {
    this.stop();
  }
  private refreshChanged(): void {
    if (this.active && this.visible && !this.pending && !this.prompt) {
      this.refresh();
    }
  }
  private visibilityChanged(): void {
    if (this.visible && !this.active) {
      this.active = true;
      this.refresh();
    } else if (!this.visible && this.active && !this.picking) {
      this.stop();
    }
  }
  private stop(): void {
    this.dropReview();
    this.active = false;
    this.picking = false;
    clearTimeout(this.timer);
    this.pending = '';
    this.prompt = 0;
  }
  private idle(): boolean {
    return this.active && !this.pending && !this.prompt && !this.review;
  }
  private refresh(): void {
    this.dispatch({ operation: 'list' });
  }
  private dispatch(command: ExtensionCommand): void {
    if (!this.idle() || (command.operation !== 'list' && !this.view.items)) { return; }
    this.message = '';
    try {
      const request = util.generateRandomUUID(true);
      command.request = request;
      this.operation = command.operation;
      this.pending = request;
      this.timer = setTimeout(() => {
        if (this.active && this.pending === request) {
          this.fail('操作超时，请刷新以确认最新状态。');
        }
      }, command.operation === 'reviewUnpacked' || command.operation === 'confirmInstall' ? 120000 : 15000);
      this.send(JSON.stringify(command));
    } catch {
      this.fail('无法连接扩展程序管理，请刷新后重试。');
    }
  }
  private fail(message: string): void {
    clearTimeout(this.timer);
    this.pending = '';
    this.view = { request: '', status: '' };
    this.message = message;
  }
  private receive(): void {
    const reply = this.reply;
    if (!this.active || !this.pending || reply.request !== this.pending) { return; }
    const error = extensionError(reply.status);
    if (!Array.isArray(reply.items)) {
      this.fail(error || '无法获取扩展程序状态，请刷新。');
      return;
    }
    clearTimeout(this.timer);
    this.pending = '';
    this.view = reply;
    this.message = error;
    if (!error && this.operation === 'openOptions' && !this.inTab) { this.dismiss(); return; }
    if (error || this.operation !== 'reviewUnpacked') { return; }
    const review = reply.review;
    if (!review?.token || !review.id || !Array.isArray(review.warnings)) {
      this.message = '无法核对扩展程序的权限，请重新选择文件夹。';
      return;
    }
    this.review = review;
  }
  private confirm(title: string, message: string, label: string, command: ExtensionCommand): void {
    const token = ++this.nextPrompt;
    this.prompt = token;
    const finish = (accepted: boolean): void => {
      if (!this.active || this.prompt !== token) { return; }
      this.prompt = 0;
      if (accepted) { this.dispatch(command); }
    };
    try {
      this.getUIContext().showAlertDialog({ title, message,
        primaryButton: { value: '取消', action: () => finish(false) },
        secondaryButton: { value: label, action: () => finish(true) },
        cancel: () => finish(false)
      });
    } catch {
      finish(false);
      this.message = '无法显示确认对话框，请重试。';
    }
  }
  private developerMode(enabled: boolean): void {
    if (!this.idle() || !this.view.canChangeDeveloperMode || enabled === this.view.developerMode) { return; }
    const command: ExtensionCommand = { operation: 'setDeveloperMode', enabled };
    if (enabled) {
      this.confirm('开启开发者模式？',
        '开启后可以添加未经 Chrome 应用商店审核的扩展程序。恶意扩展程序可能会读取或更改您访问的网页内容。', '开启', command);
    } else {
      this.dispatch(command);
    }
  }
  private canInstall(): boolean {
    return this.idle() && !!this.view.developerMode && !!this.view.canInstall;
  }
  private async pickFolder(): Promise<void> {
    if (!this.canInstall()) { return; }
    const token = ++this.nextPrompt;
    this.prompt = token;
    this.picking = true;
    this.message = '';
    let path = '';
    try {
      const options = new picker.DocumentSelectOptions();
      options.selectMode = picker.DocumentSelectMode.FOLDER;
      options.maxSelectNumber = 1;
      const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
      const files = await new picker.DocumentViewPicker(context).select(options);
      if (files.length) {
        path = extensionFolder(files[0]);
        if (!path) { this.message = '请选择设备“文件管理”中的文件夹。'; }
      }
    } catch {
      this.message = '无法选择文件夹，请重试。';
    }
    if (!this.active || this.prompt !== token) { return; }
    this.prompt = 0;
    this.picking = false;
    if (path) { this.dispatch({ operation: 'reviewUnpacked', path, confirmed: true }); }
  }
  private decide(accepted: boolean): void {
    const review = this.review;
    if (!this.active || this.pending || !review) { return; }
    this.review = undefined;
    this.dispatch(accepted ? { operation: 'confirmInstall', token: review.token, confirmed: true } :
      { operation: 'cancelReview', token: review.token });
  }
  // Leaving the page declines the pending review. Nobody waits for the reply.
  private dropReview(): void {
    const review = this.review;
    this.review = undefined;
    if (!review) { return; }
    try {
      this.send(JSON.stringify({ operation: 'cancelReview', request: util.generateRandomUUID(true), token: review.token } as ExtensionCommand));
    } catch {}
  }
  private details(item: PhoneExtension): void {
    if (!this.idle() || !this.view.items?.includes(item)) { return; }
    this.detailsId = this.detailsId === item.id ? '' : item.id;
  }
  private toggle(item: PhoneExtension, enabled: boolean): void {
    if (!this.idle() || !this.view.items?.includes(item) || !item.canToggle ||
        item.state === 'blocked' || enabled === (item.state === 'enabled')) { return; }
    this.dispatch({ operation: 'setEnabled', id: item.id, enabled });
  }
  private options(item: PhoneExtension): void {
    if (!this.idle() || !this.view.items?.includes(item) || item.state !== 'enabled' || !item.hasOptions) { return; }
    this.dispatch({ operation: 'openOptions', id: item.id });
  }
  private remove(item: PhoneExtension): void {
    if (!this.idle() || !this.view.items?.includes(item) || !item.canRemove) { return; }
    this.confirm('移除扩展程序？', '将从此设备中移除“' + item.name + '”及其数据。',
      '移除', { operation: 'uninstall', id: item.id, confirmed: true });
  }
  private stateLabel(item: PhoneExtension): string {
    switch (item.state) {
      case 'enabled': return '已启用';
      case 'disabled': return '已停用';
      case 'terminated': return '已停止运行';
      default: return '已被阻止';
    }
  }
  private warningText(messages: string[]): string {
    return messages.length ? messages.join('\n') : '此扩展程序未申请需要特别提示的权限';
  }

  build() {
    Column() {
      Row() {
        if (!this.inTab) {
          PhoneActionButton({ source: $r('app.media.phone_back'), label: '返回', activate: () => this.dismiss() })
        }
        Text(this.review ? '添加扩展程序？' : '扩展程序').fontSize(22).fontColor(this.colors.ink).layoutWeight(1)
        PhoneActionButton({ source: $r('app.media.phone_refresh'), label: '刷新', available: this.idle(),
          activate: () => this.refresh() })
      }.width('100%').padding({ left: this.inTab ? 16 : 4, right: 4 }).height(56)
      if (this.message) {
        Text(this.message).width('100%').fontSize(14).lineHeight(20).fontColor(this.colors.subtle)
          .padding({ left: 32, right: 32, top: 8, bottom: 8 })
      }
      Column() {
        PhonePageScroll({ endInset: this.bottomInset }) {
          Column() {
            if (this.review) {
              this.permissionReview()
            } else if (this.view.items) {
              this.developer()
              this.installed()
            } else if (this.pending) {
              LoadingProgress().width(32).height(32).color(this.colors.accent).margin({ top: 48 })
                .accessibilityText('正在加载扩展程序')
            }
          }.width('100%').padding({ bottom: 16 })
        }
      }.width('100%').layoutWeight(1)
      if (this.review) {
        Row({ space: 8 }) {
          Button('取消').height(48).fontSize(14).fontColor(this.colors.accent).backgroundColor(Color.Transparent)
            .onClick(() => this.decide(false))
          Button('添加扩展程序').height(48).fontSize(14).fontColor(this.colors.onSelected).backgroundColor(this.colors.selected)
            .onClick(() => this.decide(true))
        }.width('100%').justifyContent(FlexAlign.End)
          .padding({ left: 16, right: 16, top: 8, bottom: this.bottomInset + 8 })
      }
    }.width('100%').height('100%')
  }

  @Builder
  developer() {
    PreferenceGroup() {
      PreferenceSwitch({ label: '开发者模式', isOn: !!this.view.developerMode,
        detail: this.view.canChangeDeveloperMode ? '允许从文件夹添加扩展程序' : '由管理员管理',
        available: this.idle() && !!this.view.canChangeDeveloperMode,
        change: (on: boolean) => this.developerMode(on) })
      if (this.view.developerMode && this.view.canInstall) {
        PreferenceRow({ label: '加载已解压的扩展程序',
          summary: this.pending && this.operation !== 'list' ? '正在处理…' : '选择包含 manifest.json 的文件夹',
          open: () => { this.pickFolder(); } })
      }
    }
  }

  @Builder
  permissionReview() {
    PreferenceGroup() {
      PreferenceValue({ label: this.review?.name ?? '', detail: '版本 ' + (this.review?.version ?? '') })
      PreferenceValue({ label: '权限', detail: this.warningText(this.review?.warnings ?? []) })
      PreferenceValue({ label: 'ID', detail: this.review?.id ?? '' })
    }
    Text('此扩展程序未经 Chrome 应用商店审核。请仅添加来源可信的扩展程序。添加后，浏览器会使用已复制的文件，原文件夹的更改不会生效。')
      .width('100%').fontSize(14).lineHeight(20).fontColor(this.colors.subtle)
      .padding({ left: 32, right: 32, top: 12, bottom: 8 })
  }

  // Read the state here. By-value builder parameters do not follow updates.
  @Builder
  installed() {
    if (this.view.items?.length) {
      PreferenceHeading({ label: '已安装' })
      PreferenceGroup() {
        ForEach(this.view.items, (item: PhoneExtension) => {
          PreferenceRow({ label: item.name, icon: extensionIcon(item), summary: this.stateLabel(item) + ' · ' + item.version,
            highlighted: this.detailsId === item.id, open: () => this.details(item) })
          if (this.detailsId === item.id) { this.controls(item) }
        }, (item: PhoneExtension) => this.view.request + item.id)
      }
    } else {
      Column({ space: 8 }) {
        Text('尚未安装扩展程序').fontSize(18).lineHeight(24).fontWeight(FontWeight.Medium).fontColor(this.colors.ink)
        Text('可从 Chrome 应用商店添加。仅支持采用 Manifest V3 的扩展程序。').fontSize(14).lineHeight(20).fontColor(this.colors.subtle)
      }.width('100%').padding({ left: 32, right: 32, top: 64, bottom: 24 })
      PreferenceGroup() {
        PreferenceRow({ label: '打开 Chrome 应用商店', open: () => this.openStore() })
      }
    }
  }

  @Builder
  controls(item: PhoneExtension) {
    PreferenceSwitch({ label: '启用', isOn: item.state === 'enabled',
      detail: item.canToggle ? '' : '此扩展程序的状态无法在此处更改',
      available: this.idle() && item.canToggle, change: (on: boolean) => this.toggle(item, on) })
    if (item.hasOptions && item.state === 'enabled') {
      PreferenceRow({ label: '扩展程序选项', summary: '在新标签页中打开', open: () => this.options(item) })
    }
    PreferenceValue({ label: '权限', detail: this.warningText(item.warnings) })
    PreferenceValue({ label: '来源', detail: item.source })
    PreferenceValue({ label: 'ID', detail: item.id })
    if (item.canRemove) {
      PreferenceRow({ label: '移除扩展程序', open: () => this.remove(item) })
    }
  }
}

// The toolbar puzzle menu. Running an extension closes this sheet first,
// because the sheet holds the focus that the browser needs for a popup.
@Component
export struct PhoneExtensionPanel {
  @Consume('phoneColors') colors: PhoneColors;
  @Prop @Watch('receive') reply: ExtensionReply;
  @Prop @Watch('refresh') refreshKey: number = 0;
  @Prop bottomInset: number = 0;
  // Zero fills the sheet.
  @Prop maxHeight: number = 0;
  @State private view: ExtensionReply = { request: '', status: '' };
  @State private message: string = '';
  private request: string = '';
  private timer: number = -1;
  send: (value: string) => void = () => {};
  run: (request: string, command: string) => void = () => {};
  manage: () => void = () => {};
  openStore: () => void = () => {};

  aboutToAppear(): void {
    this.refresh();
  }
  private refresh(): void {
    clearTimeout(this.timer);
    this.request = util.generateRandomUUID(true);
    this.timer = setTimeout(() => { this.message = '无法获取扩展程序，请重试。'; }, 15000);
    this.send(JSON.stringify({ operation: 'list', request: this.request } as ExtensionCommand));
  }
  aboutToDisappear(): void {
    clearTimeout(this.timer);
    this.request = '';
  }
  private receive(): void {
    if (!this.request || this.reply.request !== this.request) { return; }
    clearTimeout(this.timer);
    this.request = '';
    this.message = extensionError(this.reply.status);
    this.view = this.reply;
  }
  private enabledItems(): PhoneExtension[] {
    return (this.view.items || []).filter((item: PhoneExtension) => item.state === 'enabled');
  }
  private start(item: PhoneExtension): void {
    if (!item.canRun || this.view.tab === undefined || this.view.navigation === undefined) { return; }
    const request = util.generateRandomUUID(true);
    this.run(request, JSON.stringify({ operation: 'runAction', request, id: item.id,
      tab: this.view.tab, navigation: this.view.navigation } as ExtensionCommand));
  }

  // The popup follows the row heights below. Larger text only makes the list scroll.
  private panelHeight(): string | number {
    if (!this.maxHeight) { return '100%'; }
    const list = this.enabledItems().reduce((height: number, item: PhoneExtension) => height + (item.canRun ? 58 : 74), 0);
    return Math.min(this.maxHeight, Math.max(320, list + 212));
  }

  build() {
    Column() {
      Text('扩展程序').fontSize(22).fontColor(this.colors.ink).width('100%').height(72).padding({ left: 32, right: 32 })
      Scroll() {
        Column() {
          if (this.message) {
            Text(this.message).width('100%').fontSize(14).lineHeight(20).fontColor(this.colors.subtle)
              .padding({ left: 32, right: 32, bottom: 16 })
          } else if (this.view.items && !this.enabledItems().length) {
            Column({ space: 8 }) {
              Text('没有已启用的扩展程序').width('100%').fontSize(16).lineHeight(24).fontColor(this.colors.ink)
              Text('可从 Chrome 应用商店添加，或在管理页面中启用。').width('100%').fontSize(14).lineHeight(20).fontColor(this.colors.subtle)
            }.width('100%').padding({ left: 32, right: 32, bottom: 16 })
          }
          PreferenceGroup() {
            ForEach(this.enabledItems(), (item: PhoneExtension) => {
              PreferenceRow({ label: item.name, icon: extensionIcon(item), summary: item.canRun ? '' : '无法在此页面上使用',
                open: () => this.start(item) })
            }, (item: PhoneExtension) => this.view.request + item.id)
          }
        }.width('100%')
      }.width('100%').layoutWeight(1).align(Alignment.Top).scrollBar(BarState.Auto).edgeEffect(EdgeEffect.None)
      Column() {
        PreferenceGroup() {
          PreferenceRow({ label: '打开 Chrome 应用商店', open: () => this.openStore() })
          PreferenceRow({ label: '管理扩展程序', open: () => this.manage() })
        }
      }.width('100%').padding({ top: 8, bottom: this.bottomInset + 16 })
    }.width('100%').height(this.panelHeight())
  }
}
