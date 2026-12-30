// Run with node --test phone/tests/extensions.mjs (Node 22.13+).
import { strict as assert } from 'node:assert';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import { test } from 'node:test';
import { runInNewContext } from 'node:vm';

// Keep the component's fields, lifecycle, watcher and handlers; omit only ArkUI syntax.
const source = readFileSync(new URL('../ets/PhoneExtensions.ets', import.meta.url), 'utf8');
const logic = stripTypeScriptTypes(source.slice(0, source.indexOf('  build() {'))
  .replace(/^import .*$/gm, '').replace(/export /g, '').replace('struct PhoneExtensions', 'class PhoneExtensions')
  .replace(/@\w+(\('[^']*'\))?/g, '') + '}\nnew PhoneExtensions()');
const panelSource = source.slice(source.indexOf('export struct PhoneExtensionPanel'));
const panelLogic = stripTypeScriptTypes(source.slice(source.indexOf('export function extensionError'),
  source.indexOf('// Accept one folder')) + panelSource.slice(0, panelSource.indexOf('  build() {'))
  .replace('struct', 'class').replace(/@\w+(\('[^']*'\))?/g, '') + '}').replace(/export /g, '') + '\nnew PhoneExtensionPanel()';
const item = { id: 'a'.repeat(32), name: '示例', version: '1.0', state: 'enabled', canToggle: true, canRemove: true };

const folder = 'file://docs/storage/Users/currentUser/Download/ubol';
const settled = () => new Promise(resolve => setImmediate(resolve));

function fixture(visible = true) {
  const sent = [], dialogs = [], timers = new Map(), picks = [];
  let serial = 0, timer = 0, dismissed = 0;
  const sheet = runInNewContext(logic, {
    util: { generateRandomUUID: cache => { assert.equal(cache, true); return `request-${++serial}`; } },
    setTimeout(fn, ms) { assert.ok(ms > 0); timers.set(++timer, fn); return timer; },
    clearTimeout(id) { timers.delete(id); },
    fileUri: { FileUri: class { constructor(uri) { this.path = decodeURIComponent(uri.slice('file://docs'.length)); } } },
    picker: { DocumentSelectMode: { FOLDER: 1 }, DocumentSelectOptions: class {}, DocumentViewPicker: class {
      select(options) { return new Promise((resolve, reject) => picks.push({ options, resolve, reject })); }
    } },
  });
  Object.assign(sheet, {
    visible, reply: { request: '', status: '' }, send: value => sent.push(JSON.parse(value)), dismiss: () => dismissed++,
    getUIContext: () => ({ getHostContext: () => ({}), showAlertDialog: options => dialogs.push(options) })
  });
  sheet.aboutToAppear();
  function reply(overrides = {}) {
    sheet.reply = { request: sent.at(-1).request, status: 'ok', items: [{ ...item }], ...overrides };
    sheet.receive();
  }
  return { sheet, sent, dialogs, timers, picks, reply, dismissed: () => dismissed };
}

test('row permissions and uninstall confirmation apply only to the displayed item', () => {
  const { sheet, reply, sent, dialogs } = fixture();
  reply({ items: [{ ...item, canToggle: false, canRemove: false }] });
  sheet.toggle(sheet.view.items[0], false);
  sheet.remove(sheet.view.items[0]);
  assert.equal(dialogs.length, 0);
  sheet.refresh();
  reply({ items: [{ ...item, state: 'blocked' }] });
  const row = sheet.view.items[0];
  sheet.toggle(row, true);
  sheet.remove(row);
  assert.ok(dialogs[0].message.includes(item.name));
  dialogs[0].primaryButton.action();
  sheet.remove(row);
  assert.equal(sent.length, 2);
  dialogs[1].secondaryButton.action();
  assert.deepEqual(sent[2], { request: 'request-3', operation: 'uninstall', id: item.id, confirmed: true });
  reply({ status: 'notFound', items: [] });
  sheet.remove(row);
  assert.equal(dialogs.length, 2);
  assert.match(sheet.message, /找不到/);
});

test('a hidden manager does not load, accept old replies or reuse a confirmation', () => {
  const { sheet, sent, dialogs, timers, reply } = fixture(false);
  assert.equal(sent.length, 0);
  sheet.visible = true;
  sheet.visibilityChanged();
  assert.equal(sent.length, 1);
  reply({ request: 'stale' });
  assert.equal(sheet.view.items, undefined);
  reply();
  const first = sheet.view.items[0];
  sheet.details(first);
  assert.equal(sheet.detailsId, first.id);
  sheet.remove(first);
  sheet.visible = false;
  sheet.visibilityChanged();
  sheet.refreshChanged();
  sheet.visible = true;
  sheet.visibilityChanged();
  dialogs[0].secondaryButton.action();
  reply();
  sheet.toggle(first, false);
  assert.deepEqual(sent.map(x => x.operation), ['list', 'list']);
  sheet.toggle(sheet.view.items[0], false);
  assert.deepEqual(sent[2], { operation: 'setEnabled', request: 'request-3', id: item.id, enabled: false });
  sheet.aboutToDisappear();
  assert.equal(timers.size, 0);
});

test('timeouts invalidate a snapshot and only a fresh list enables actions', () => {
  const { sheet, sent, timers, reply } = fixture();
  reply();
  const row = sheet.view.items[0];
  sheet.toggle(row, false);
  [...timers.values()][0]();
  reply();
  sheet.toggle(row, false);
  assert.equal(sheet.view.items, undefined);
  assert.match(sheet.message, /超时/);
  sheet.refreshChanged();
  assert.equal(sent.at(-1).operation, 'list');
  reply({ status: 'unavailable', items: undefined });
  assert.equal(sheet.view.items, undefined);
});

const developer = { developerMode: true, canChangeDeveloperMode: true, canInstall: true };
const review = { token: 'token-1', name: '示例', version: '1.0', id: item.id, warnings: ['读取网页'] };

test('developer mode asks before enabling and respects management', () => {
  const { sheet, sent, dialogs, reply, picks } = fixture();
  reply({ developerMode: false, canChangeDeveloperMode: false, canInstall: false });
  sheet.developerMode(true);
  sheet.pickFolder();
  assert.equal(dialogs.length + picks.length, 0);
  sheet.refresh();
  reply({ ...developer, developerMode: false });
  sheet.developerMode(true);
  assert.equal(sent.length, 2);
  dialogs[0].secondaryButton.action();
  assert.deepEqual(sent[2], { operation: 'setDeveloperMode', request: 'request-3', enabled: true });
  reply(developer);
  sheet.developerMode(false);
  assert.equal(dialogs.length, 1);
  assert.equal(sent[3].enabled, false);
});

test('a picked folder is reviewed while the picker hides the page and approved once', async () => {
  const { sheet, sent, picks, reply } = fixture();
  reply(developer);
  sheet.pickFolder();
  sheet.pickFolder();
  assert.equal(picks.length, 1);
  assert.equal(picks[0].options.selectMode, 1);
  sheet.visible = false;
  sheet.visibilityChanged();
  picks[0].resolve([folder]);
  await settled();
  sheet.visible = true;
  sheet.visibilityChanged();
  assert.deepEqual(sent[1], { operation: 'reviewUnpacked', request: 'request-2',
    path: '/storage/Users/currentUser/Download/ubol', confirmed: true });
  reply({ ...developer, review });
  sheet.toggle(sheet.view.items[0], false);
  sheet.refresh();
  assert.equal(sent.length, 2);
  sheet.decide(true);
  sheet.decide(true);
  assert.deepEqual(sent.slice(2), [{ operation: 'confirmInstall', request: 'request-3', token: 'token-1', confirmed: true }]);
});

test('declining, leaving and malformed reviews never install', async () => {
  for (const leave of [sheet => sheet.decide(false), sheet => sheet.aboutToDisappear(),
    sheet => { sheet.visible = false; sheet.visibilityChanged(); }]) {
    const { sheet, sent, picks, reply } = fixture();
    reply(developer);
    sheet.pickFolder();
    picks[0].resolve([folder]);
    await settled();
    reply({ ...developer, review });
    leave(sheet);
    sheet.decide(true);
    assert.deepEqual(sent.slice(2), [{ operation: 'cancelReview', request: 'request-3', token: 'token-1' }]);
  }
  const { sheet, picks, reply } = fixture();
  reply(developer);
  sheet.pickFolder();
  picks[0].resolve([folder]);
  await settled();
  reply({ ...developer, review: { ...review, warnings: undefined } });
  assert.equal(sheet.review, undefined);
  assert.match(sheet.message, /无法核对/);
});

test('only one document folder is accepted from the picker', async () => {
  for (const [uris, message] of [[[], ''], [['file://media/Photo/1'], '请选择'], [[folder + '/..'], '请选择'],
    [[folder + '%2f..'], '请选择'], [[folder + '?a'], '请选择'], [['file://docs/storage/Users/currentUser/'], '请选择']]) {
    const { sheet, sent, picks, reply } = fixture();
    reply(developer);
    sheet.pickFolder();
    picks[0].resolve(uris);
    await settled();
    assert.equal(sent.length, 1, uris[0]);
    assert.ok(message ? sheet.message.includes(message) : !sheet.message);
    assert.ok(sheet.canInstall());
  }
  const { sheet, sent, picks, reply } = fixture();
  reply(developer);
  sheet.pickFolder();
  sheet.aboutToDisappear();
  picks[0].resolve([folder]);
  await settled();
  assert.equal(sent.length, 1);
});

test('options open once from an enabled extension and close only the overlay manager', () => {
  for (const inTab of [true, false]) {
    const { sheet, sent, reply, dismissed } = fixture();
    sheet.inTab = inTab;
    reply();
    sheet.options(sheet.view.items[0]);
    sheet.refresh();
    reply({ items: [{ ...item, hasOptions: true }] });
    sheet.options(sheet.view.items[0]);
    assert.deepEqual(sent[2], { operation: 'openOptions', request: 'request-3', id: item.id });
    reply();
    assert.equal(dismissed(), inTab ? 0 : 1);
  }
});

test('the panel runs one extension against the page it listed', () => {
  const sent = [], runs = [];
  let serial = 0;
  const panel = runInNewContext(panelLogic, { util: { generateRandomUUID: () => `request-${++serial}` },
    setTimeout: () => 1, clearTimeout() {} });
  Object.assign(panel, { send: value => sent.push(JSON.parse(value)),
    run: (request, command) => runs.push([request, JSON.parse(command)]) });
  panel.aboutToAppear();
  assert.deepEqual(sent, [{ operation: 'list', request: 'request-1' }]);
  const receive = reply => { panel.reply = reply; panel.receive(); };
  const items = [{ ...item, canRun: true }, { ...item, id: 'b'.repeat(32), canRun: false },
    { ...item, id: 'c'.repeat(32), state: 'disabled', canRun: true }];
  receive({ request: 'old', status: 'ok', items, tab: 1, navigation: 2 });
  assert.equal(panel.enabledItems().length, 0);
  receive({ request: 'request-1', status: 'ok', items, tab: 7, navigation: 9 });
  assert.equal(panel.enabledItems().length, 2);
  panel.start(panel.enabledItems()[1]);
  panel.start(panel.enabledItems()[0]);
  assert.deepEqual(runs, [['request-2', { operation: 'runAction', request: 'request-2', id: item.id, tab: 7, navigation: 9 }]]);
  receive({ request: 'request-1', status: 'ok', items: [] });
  assert.equal(panel.enabledItems().length, 2);
});

function panelFixture() {
  const sent = [];
  let serial = 0;
  const panel = runInNewContext(panelLogic, { util: { generateRandomUUID: () => `request-${++serial}` },
    setTimeout: () => 1, clearTimeout() {}, $r: name => name });
  Object.assign(panel, { send: value => sent.push(JSON.parse(value)) });
  panel.aboutToAppear();
  const receive = (items, request = sent.at(-1).request) => {
    panel.reply = { request, status: 'ok', items };
    panel.receive();
  };
  return { panel, sent, receive };
}

test('a refresh keeps the current rows and ignores the list it replaced', () => {
  const { panel, sent, receive } = panelFixture();
  receive([item]);
  panel.refresh();
  panel.refresh();
  assert.equal(panel.enabledItems().length, 1);
  receive([], sent[1].request);
  assert.equal(panel.enabledItems().length, 1);
  receive([item, { ...item, id: 'b'.repeat(32) }]);
  assert.equal(panel.enabledItems().length, 2);
});

test('the popup grows with its rows inside the available height and the sheet fills its detent', () => {
  const { panel, receive } = panelFixture();
  receive(Array(5).fill({ ...item, canRun: true }));
  assert.equal(panel.panelHeight(), '100%');
  panel.maxHeight = 900;
  const five = panel.panelHeight();
  assert.ok(five > 320 && five < 900);
  panel.refresh();
  receive([]);
  assert.equal(panel.panelHeight(), 320);
  panel.maxHeight = 240;
  assert.equal(panel.panelHeight(), 240);
  panel.maxHeight = 900;
  panel.refresh();
  receive(Array(40).fill(item));
  assert.equal(panel.panelHeight(), 900);
});

test('an extension without an icon uses the menu icon', () => {
  const start = source.indexOf('export function extensionIcon');
  const icon = runInNewContext('(' + stripTypeScriptTypes(source.slice(start, source.indexOf('\n}', start) + 2)
    .replace('export ', '')) + ')', { $r: name => name });
  assert.equal(icon({ ...item, icon: 'data:image/png;base64,AA' }), 'data:image/png;base64,AA');
  assert.equal(icon({ ...item, icon: '' }), 'app.media.phone_menu_extensions');
  assert.equal(icon(item), 'app.media.phone_menu_extensions');
});

const browser = readFileSync(new URL('../ets/PhoneBrowser.ets', import.meta.url), 'utf8');
const layoutSource = readFileSync(new URL('../ets/PhoneLayout.ets', import.meta.url), 'utf8');
const extract = (text, head) => {
  const start = text.indexOf(head);
  assert.ok(start >= 0, head);
  const indent = head.match(/^ */)[0];
  return text.slice(start, text.indexOf('\n' + indent + '}', start) + indent.length + 2);
};
const browserCode = stripTypeScriptTypes(extract(layoutSource, 'export function tabletToolbar').replace('export ', '') +
  '\nnew class {\n' + ['openExtensions', 'openWebStore', 'dismissToolbarPopup', 'onPrivateModeChanged', 'homeOverlayChanged',
  'readLayout', 'onBackPress', 'shouldShowToolbarShortcut', 'tabletButtons', 'showingScene']
  .map(name => extract(browser, '  ' + (name === 'onBackPress' ? '' : 'private ') + name + '(')).join('\n') +
  '\nnotice(state) {\n' + extract(browser, '      if (state.extensionNotice) {') + '\n}\n}');

function browserPage(overrides = {}) {
  const actions = [], notices = [];
  const page = runInNewContext(browserCode, {
    display: { getDefaultDisplaySync: () => ({ width: 1, height: 1, densityPixels: 1 }) },
    tabletDisplay: () => page.nextLarge });
  Object.assign(page, {
    activeId: 3, windowWidth: 840, windowHeight: 900, largeScreen: true, nextLarge: true, landscape: false, library: '',
    extensionSheet: false, libraryChange: 0, showHome: true, shortcutEnabled: true, shortcutAction: '扩展程序',
    currentUrl: 'https://example.org/', canSharePage: () => true, stripHeight: () => 40, toolbarTop: () => 80,
    nativeScene: () => '', updateWindowPrivacy() {}, syncBarColors() {}, showNotice: text => notices.push(text),
    action: (...args) => actions.push(args),
    getUIContext: () => ({ px2vp: value => value, getComponentUtils: () => ({ getRectangleById: () => {
      if (!page.tabletButtons().extensions) { throw new Error('missing'); }
      return { windowOffset: { x: 640, y: 84 }, size: { width: 48, height: 48 } };
    } }) }), ...overrides });
  return { page, actions, notices };
}

test('a large screen anchors the list to its button and a phone uses the sheet', () => {
  const { page } = browserPage({ menuOpen: true });
  page.openExtensions();
  assert.equal(page.menuOpen, false);
  assert.equal(page.extensionSheet, false);
  assert.equal(page.toolbarPopup.x + page.toolbarPopup.width, 688);
  assert.equal(page.toolbarPopup.edge, 136);
  const narrow = browserPage({ windowWidth: 340 }).page;
  narrow.openExtensions();
  assert.deepEqual([narrow.toolbarPopup.x, narrow.toolbarPopup.width], [8, 324]);
  const hidden = browserPage({ windowWidth: 400, shortcutAction: '翻译' }).page;
  assert.equal(hidden.tabletButtons().extensions, false);
  hidden.openExtensions();
  assert.equal(hidden.toolbarPopup.x + hidden.toolbarPopup.width, 392);
  const phone = browserPage({ largeScreen: false, windowWidth: 360 }).page;
  phone.openExtensions();
  assert.equal(phone.extensionSheet, true);
  assert.equal(phone.toolbarPopup, undefined);
  const incognito = browserPage({ privateMode: true }).page;
  incognito.openExtensions();
  assert.equal(incognito.toolbarPopup, undefined);
});

test('back, another tab, incognito, the tab grid and a fold close the list', () => {
  assert.match(browser, /@Watch\('dismissToolbarPopup'\) activeId/);
  assert.match(browser, /@Watch\('homeOverlayChanged'\) tabSheet/);
  assert.match(browser, /@Watch\('onPrivateModeChanged'\) privateMode/);
  const resized = { getWindowProperties: () => ({ windowRect: { width: 700, height: 800 } }) };
  const fold = page => { page.nextLarge = false; page.readLayout(resized); };
  for (const close of [page => assert.equal(page.onBackPress(), true), page => page.dismissToolbarPopup(),
    page => page.onPrivateModeChanged(), page => { page.tabSheet = true; page.homeOverlayChanged(); }, fold]) {
    const { page } = browserPage();
    page.openExtensions();
    assert.ok(page.toolbarPopup);
    close(page);
    assert.equal(page.toolbarPopup, undefined);
    assert.equal(page.extensionSheet, false);
  }
  const { page } = browserPage({ largeScreen: false, windowWidth: 360 });
  page.openExtensions();
  page.readLayout(resized);
  assert.equal(page.largeScreen, true);
  assert.equal(page.extensionSheet, false);
  assert.equal(page.toolbarPopup, undefined);
});

test('the extensions shortcut does not duplicate the large screen button', () => {
  const { page } = browserPage();
  assert.equal(page.tabletButtons().shortcut, false);
  assert.equal(page.tabletButtons().extensions, true);
  page.shortcutAction = '翻译';
  assert.equal(page.tabletButtons().shortcut, true);
  page.privateMode = true;
  assert.equal(page.tabletButtons().extensions, false);
  Object.assign(page, { privateMode: false, largeScreen: false, shortcutAction: '扩展程序' });
  assert.equal(page.shouldShowToolbarShortcut(), true);
});

test('the store opens in a new tab and leaves the list and the overlay manager', () => {
  for (const [largeScreen, library] of [[true, ''], [false, ''], [false, 'extensions']]) {
    const { page, actions } = browserPage({ largeScreen });
    if (!library) { page.openExtensions(); }
    page.library = library;
    page.openWebStore();
    assert.deepEqual([page.toolbarPopup, page.extensionSheet, page.library], [undefined, false, '']);
    assert.deepEqual(actions, [['new', 'https://chromewebstore.google.com/']]);
  }
});

test('an install notice is always shown and refreshes only a visible list', () => {
  for (const [state, refreshes] of [[{}, 0], [{ extensionSheet: true }, 1], [{ toolbarPopup: { kind: 'extensions' } }, 1],
    [{ toolbarPopup: { kind: 'tabs' } }, 0], [{ library: 'extensions' }, 1], [{ nativeScene: () => 'extensions' }, 1]]) {
    const { page, notices } = browserPage(state);
    page.notice({ extensionNotice: '已添加' });
    assert.deepEqual(notices, ['已添加']);
    assert.equal(page.libraryChange, refreshes);
  }
});
