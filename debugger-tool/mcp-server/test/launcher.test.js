import { test } from 'node:test';
import assert from 'node:assert';
import { spawn } from 'node:child_process';
import * as path from 'node:path';
import { fileURLToPath } from 'node:url';
import { DBGpClient } from '../build/dbgp-client.js';
import { ScriptLauncher, toWindowsPath } from '../build/launcher.js';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const FAKE_AHK = path.join(__dirname, 'fixtures', 'fake-ahk.js');

// Exercise real stdio on every platform without launching a POSIX shell.
function fakeLauncher(t, client) {
  const launcher = new ScriptLauncher(client, (exe, args, options) => {
    assert.equal(exe, process.execPath);
    assert.deepEqual(args, ['/Debug=stdio', FAKE_AHK]);
    return spawn(exe, [FAKE_AHK, ...args], options);
  });
  t.after(() => launcher.terminate());
  return launcher;
}

const options = { exe: process.execPath, breakOnException: false, redirectStreams: false };

test('toWindowsPath converts /mnt/<drive>/ paths', () => {
  assert.equal(toWindowsPath('/mnt/c/Users/me/script.ahk'), 'C:\\Users\\me\\script.ahk');
  assert.equal(toWindowsPath('C:\\already\\windows.ahk'), 'C:\\already\\windows.ahk');
  assert.equal(toWindowsPath('relative.ahk'), 'relative.ahk');
});

test('launch waits for init and reports pid', async (t) => {
  const client = new DBGpClient(0);
  const launcher = fakeLauncher(t, client);
  const result = await launcher.launch(FAKE_AHK, options);
  assert.ok(result.pid > 0);
  assert.equal(result.initAttributes.appid, 'AutoHotkey');
  assert.equal(launcher.isRunning(), true);
  assert.equal(await launcher.waitForExit(1), null);
  assert.deepEqual(await launcher.terminate(), { code: 0 });
  assert.deepEqual(await launcher.waitForExit(1000), { code: 0 });
});

test('run produces stream output and exit is recorded', async (t) => {
  const client = new DBGpClient(0);
  const launcher = fakeLauncher(t, client);
  await launcher.launch(FAKE_AHK, options);
  const response = await client.run();
  assert.equal(response.status, 'stopping');
  assert.equal(client.getOutput('stdout'), 'fake output\n');

  assert.deepEqual(await launcher.waitForExit(5000), { code: 0 });
  assert.equal(launcher.isRunning(), false);
  assert.deepEqual(launcher.getExitInfo(), { code: 0 });
});

test('second launch while running is refused', async (t) => {
  const client = new DBGpClient(0);
  const launcher = fakeLauncher(t, client);
  await launcher.launch(FAKE_AHK, options);
  await assert.rejects(
    launcher.launch(FAKE_AHK, options),
    /already running/i
  );
});
