// Run with node --test phone/tests/video_saver.mjs (Node 22.13+).
import { strict as assert } from 'node:assert';
import { readFileSync } from 'node:fs';
import { stripTypeScriptTypes } from 'node:module';
import { test } from 'node:test';
import { setImmediate as flush } from 'node:timers/promises';

const source = stripTypeScriptTypes(readFileSync(new URL('../ets/PhoneVideoSaver.ets', import.meta.url), 'utf8')
  .replace(/^import .*$/gm, '').replace('export class', 'class'));
const PermissionStatus = { DENIED: -1, GRANTED: 0, NOT_DETERMINED: 1 };

function fixture(copy = async () => {}) {
  const calls = [];
  const access = {
    status: PermissionStatus.GRANTED,
    getSelfPermissionStatus() { return this.status; },
    async requestPermissionsFromUser() {
      calls.push('request');
      this.status = PermissionStatus.DENIED;
      return { authResults: [-1] };
    },
    async requestPermissionOnSetting() { calls.push('settings'); return [0]; },
  };
  const io = {
    async copyFile(path, fd) { calls.push([path, fd]); await copy(path); },
    async close(fd) { calls.push(['close', fd]); },
  };
  const helper = {
    async applyChanges(request) { calls.push(['apply', request.fd]); },
    async release() { calls.push('release'); },
  };
  let nextFd = 10;
  const photos = {
    PhotoType: { VIDEO: 2 },
    MediaAssetChangeRequest: {
      createAssetRequest() {
        const fd = nextFd++;
        return { fd, async getWriteCacheHandler() { return fd; } };
      },
    },
    getPhotoAccessHelper: () => helper,
  };
  const Saver = new Function('abilityAccessCtrl', 'fileIo', 'photoAccessHelper', source + '\nreturn PhoneVideoSaver;')(
    { PermissionStatus, GrantStatus: { PERMISSION_GRANTED: 0 }, createAtManager: () => access }, io, photos);
  return { saver: new Saver({}), calls, access, helper, io };
}

test('a failed copy closes its cache without publishing and the next download proceeds', async () => {
  const first = Promise.withResolvers();
  const { saver, calls } = fixture(path => path === '/Download/a.mp4' ? first.promise : undefined);
  const results = Promise.all([saver.save('/Download/a.mp4'), saver.save('/Download/b.mp4')]);
  await flush();
  assert.deepEqual(calls, [['/Download/a.mp4', 10]]);
  first.reject(Error('disk full'));
  assert.deepEqual(await results, ['failed', 'saved']);
  assert.deepEqual(calls, [['/Download/a.mp4', 10], ['close', 10], ['/Download/b.mp4', 11],
    ['close', 11], ['apply', 11], 'release']);
});

test('a write error reported on close prevents publication', async () => {
  const { saver, io, calls } = fixture();
  io.close = async () => { throw Error('quota exceeded'); };
  assert.equal(await saver.save('/Download/a.mp4'), 'failed');
  assert.deepEqual(calls, [['/Download/a.mp4', 10]]);
});

test('revocation at commit releases the helper and stops queued saves without prompting', async () => {
  const { saver, calls, access, helper } = fixture();
  helper.applyChanges = async () => {
    access.status = PermissionStatus.DENIED;
    throw Object.assign(Error('permission denied'), { code: 201 });
  };
  const results = await Promise.all([saver.save('/Download/a.mp4'), saver.save('/Download/b.mp4')]);
  assert.deepEqual(results, ['denied', 'denied']);
  assert.deepEqual(calls, [['/Download/a.mp4', 10], ['close', 10], 'release']);
});

test('only a later opt-in goes to settings after a refusal', async () => {
  const { saver, calls, access } = fixture();
  access.status = PermissionStatus.NOT_DETERMINED;
  assert.equal(await saver.requestPermission(), false);
  assert.deepEqual(calls, ['request']);
  assert.equal(await saver.requestPermission(), true);
  assert.deepEqual(calls, ['request', 'settings']);
});
