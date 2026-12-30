import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';

// Fast source-contract checks while the native build is owned by integration.
// Public API/CLI execution coverage also lives in the C++ launcher tests.
const native = readFileSync(new URL('../native/launcher.cpp', import.meta.url), 'utf8');
const cli = readFileSync(new URL('../native/cli.cpp', import.meta.url), 'utf8');

test('native launch forwarding requires a 3 Ultimate copy', () => {
  const condition = native.match(/if \(([^\n]+)\)\s*\n\s*plan\.args\.push_back\("--mh3u-no-defense-bonus"\)/)?.[1];
  assert.ok(condition, 'defense CLI forwarding condition exists');
  assert.match(condition, /std::string_view\(entry\.game\) == "mh3u"/);
  assert.match(condition, /s\["removeMh3uDefenseBonus"\]\.as_bool\(\)/);
  assert.ok(!condition.includes('||'), 'no other game');
});

test('CLI accepts the defense setting as a per-copy boolean', () => {
  const whitelist = cli.match(/kBoolSettings\[\] = \{([\s\S]*?)\};/)?.[1];
  assert.ok(whitelist?.includes('"removeMh3uDefenseBonus"'), 'boolean --set whitelist includes defense setting');
  const launcherOnly = cli.match(/bool is_launcher_only_setting[^\{]*\{([\s\S]*?)\n\}/)?.[1];
  assert.ok(!launcherOnly?.includes('removeMh3uDefenseBonus'), 'defense setting remains per-copy');
});

test('CLI help documents the numerical effect', () => {
  const usage = cli.match(/void usage\(\) \{([\s\S]*?)\n\}/)?.[1];
  assert.match(usage, /removeMh3uDefenseBonus: true or false/);
  assert.match(usage, /50 to 1.*49 fewer/);
  assert.match(usage, /[Rr]estart/);
});
