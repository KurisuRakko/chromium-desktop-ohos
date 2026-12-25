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
const item = { id: 'a'.repeat(32), name: '示例', version: '1.0', state: 'enabled', canToggle: true, canRemove: true };

function fixture(visible = true) {
  const sent = [], dialogs = [], timers = new Map();
  let serial = 0, timer = 0, dismissed = 0;
  const sheet = runInNewContext(logic, {
    util: { generateRandomUUID: cache => { assert.equal(cache, true); return `request-${++serial}`; } },
    setTimeout(fn, ms) { assert.ok(ms > 0); timers.set(++timer, fn); return timer; },
    clearTimeout(id) { timers.delete(id); },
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
  return { sheet, sent, dialogs, timers, reply, dismissed: () => dismissed };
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
