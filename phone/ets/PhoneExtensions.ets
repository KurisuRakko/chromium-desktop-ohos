import { util } from '@kit.ArkTS';
import { PhoneActionButton, PreferenceValue, PreferenceSwitch } from './PhonePreference';
import { PhoneColors } from './PhoneThemeColors';

export interface PhoneExtension {
  id: string;
  name: string;
  version: string;
  source: string;
  state: string;
  canToggle: boolean;
  canRemove: boolean;
  warnings: string[];
}

export interface ExtensionReply {
  request: string;
  status: string;
  items?: PhoneExtension[];
}

interface ExtensionCommand {
  operation: string;
  request?: string;
  enabled?: boolean;
  id?: string;
  confirmed?: boolean;
}

function extensionError(status: string): string {
  switch (status) {
    case 'ok': return '';
    case 'invalid': return '请求无效，请刷新后重试。';
    case 'unavailable': return '扩展程序管理暂不可用。';
    case 'forbidden': return '当前不允许执行此操作。';
    case 'notFound': return '找不到该扩展程序，请刷新列表。';
    case 'busy': return '正在处理其他操作，请稍后刷新。';
    default: return '操作失败，请刷新后重试。';
  }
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
  @State private view: ExtensionReply = { request: '', status: '' };
  @State private pending: string = '';
  @State private prompt: number = 0;
  @State private message: string = '';
  @State private detailsId: string = '';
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
    } else if (!this.visible && this.active) {
      this.stop();
    }
  }
  private stop(): void {
    this.active = false;
    clearTimeout(this.timer);
    this.pending = '';
    this.prompt = 0;
  }
  private idle(): boolean {
    return this.active && !this.pending && !this.prompt;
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
      this.pending = request;
      this.timer = setTimeout(() => {
        if (this.active && this.pending === request) {
          this.fail('操作超时，请刷新以确认最新状态。');
        }
      }, 15000);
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
  private details(item: PhoneExtension): void {
    if (!this.idle() || !this.view.items?.includes(item)) { return; }
    this.detailsId = this.detailsId === item.id ? '' : item.id;
  }
  private toggle(item: PhoneExtension, enabled: boolean): void {
    if (!this.idle() || !this.view.items?.includes(item) || !item.canToggle ||
        item.state === 'blocked' || enabled === (item.state === 'enabled')) { return; }
    this.dispatch({ operation: 'setEnabled', id: item.id, enabled });
  }
  private remove(item: PhoneExtension): void {
    if (!this.idle() || !this.view.items?.includes(item) || !item.canRemove) { return; }
    this.confirm('移除扩展程序？', '将从此设备中移除“' + item.name + '”。扩展程序数据也可能一并删除。',
      '移除', { operation: 'uninstall', id: item.id, confirmed: true });
  }
  private detail(item: PhoneExtension): string {
    switch (item.state) {
      case 'enabled': return '已启用 · 版本 ' + item.version;
      case 'disabled': return '已停用 · 版本 ' + item.version;
      case 'terminated': return '已停止 · 版本 ' + item.version;
      default: return '受限制 · 版本 ' + item.version;
    }
  }
  private warningText(messages: string[]): string {
    return messages.length ? messages.join('\n') : 'Chromium 没有列出权限警告。这不表示扩展程序没有权限。';
  }

  build() {
    Column() {
      Row() {
        if (!this.inTab) {
          PhoneActionButton({ source: $r('app.media.phone_back'), label: '返回', activate: () => this.dismiss() })
        }
        Text('扩展程序').fontSize(22).fontColor(this.colors.ink).layoutWeight(1)
        PhoneActionButton({ source: $r('app.media.phone_refresh'), label: '刷新', available: this.idle(),
          activate: () => this.refresh() })
      }.width('100%').padding({ left: this.inTab ? 16 : 4, right: 4 }).height(56)
      if (this.pending || this.message) {
        Text(this.pending ? '正在处理…' : this.message).fontSize(14).fontColor(this.colors.subtle)
          .width('100%').padding({ left: 16, right: 16, bottom: 8 })
      }
      if (this.view.items) {
        if (!this.view.items.length) {
          Text('尚未安装 MV3 扩展程序').fontSize(14).fontColor(this.colors.subtle)
            .margin({ top: 32 }).width('100%').textAlign(TextAlign.Center)
        }
        List() {
          ForEach(this.view.items, (item: PhoneExtension) => {
            ListItem() {
              Column() {
                PreferenceSwitch({ label: item.name, detail: this.detail(item), isOn: item.state === 'enabled',
                  available: this.idle() && item.canToggle && item.state !== 'blocked',
                  change: (on: boolean) => this.toggle(item, on) })
                Text(item.source).fontSize(13).fontColor(this.colors.subtle).width('100%')
                  .padding({ left: 16, right: 16, top: 2 })
                Row() {
                  Button(this.detailsId === item.id ? '收起详情' : '详情').fontSize(14).fontColor(this.colors.accent)
                    .backgroundColor(Color.Transparent).enabled(this.idle()).onClick(() => this.details(item))
                  Blank()
                  if (item.canRemove) {
                    Button('移除').fontSize(14).fontColor(this.colors.accent).backgroundColor(Color.Transparent)
                      .accessibilityText('移除' + item.name).enabled(this.idle()).onClick(() => this.remove(item))
                  }
                }.width('100%').padding({ left: 12, right: 12 })
                if (this.detailsId === item.id) {
                  Column({ space: 8 }) {
                    PreferenceValue({ label: '扩展程序 ID', detail: item.id })
                    PreferenceValue({ label: '安装来源', detail: item.source })
                    Text('权限提示').fontSize(16).fontColor(this.colors.ink).width('100%')
                    Text(this.warningText(item.warnings)).fontSize(14).fontColor(this.colors.subtle).width('100%')
                  }.width('100%').padding(16)
                }
                Divider().color(this.colors.outline)
              }.width('100%')
            }
          }, (item: PhoneExtension) => this.view.request + item.id)
        }.width('100%').layoutWeight(1)
      }
    }.width('100%').height('100%').padding({ bottom: this.bottomInset })
  }
}
