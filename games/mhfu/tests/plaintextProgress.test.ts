import assert from 'node:assert/strict';
import test from 'node:test';
import { awardCount, plaintextSize, readPlaintextProgress, supportsPlaintextImport } from '../tools/plaintextProgress.ts';

function fixture(...bases: number[]) {
  const buffer = new ArrayBuffer(plaintextSize);
  const v = new DataView(buffer);
  for (const base of bases) {
    v.setUint16(base, 65, true);
    v.setUint8(base + 0x12, 1);
  }
  return { buffer, v };
}

test('empty save and separate character slots', () => {
  assert.deepEqual(readPlaintextProgress(fixture().buffer), []);
  const { buffer, v } = fixture(0x1000, 0xd7200);
  v.setUint8(0xd7200 + 0x67400, 4);
  const rows = readPlaintextProgress(buffer);
  assert.deepEqual(rows.map(h => h.slot), [1, 3]);
  assert.deepEqual(rows.map(h => h.awards), [[], [2]]);
});
test('award bits across bytes and 32-bit boundary, ignoring unused high bits', () => {
  const { buffer, v } = fixture(0x1000);
  v.setUint8(0x1000 + 0x67400, 0x81);
  v.setUint8(0x1000 + 0x67404, 1);
  v.setUint8(0x1000 + 0x67405, 0x80);
  v.setUint8(0x1000 + 0x67406, 0xff);
  assert.deepEqual(readPlaintextProgress(buffer)[0].awards, [0, 7, 32, awardCount - 1]);
});
test('quest bit mapping, HR and skipping reserved IDs', () => {
  const { buffer, v } = fixture(0x1000);
  const mark = (bit: number) => {
    const at = 0x1000 + 0x3f88 + (bit >> 3);
    v.setUint8(at, v.getUint8(at) | (1 << (bit & 7)));
  };
  mark(0); mark(44); // first quest and 1104 (19 + 22 + 3)
  mark(100); // reserved: 2001 starts at 87, only 13 real IDs
  mark(102); // 2101
  const row = readPlaintextProgress(buffer)[0];
  assert.deepEqual(row.quests, [1, 1104, 2101]);
  assert.equal(row.hunterRank, 2);
});
test('little endian record tables and play time are independent', () => {
  const { buffer, v } = fixture(0x1000);
  v.setUint16(0x1000 + 0x4248 + 4, 300, true);
  v.setUint16(0x1000 + 0x402c + 4, 8, true);
  v.setUint16(0x1000 + 0x4194 + 4, 82, true);
  v.setUint16(0x1000 + 0x40e0 + 4, 119, true);
  v.setUint32(0x1000 + 0x3fc8, 76543, true);
  const row = readPlaintextProgress(buffer)[0];
  assert.deepEqual(row.monsters, [{ id: 2, kills: 300, captures: 8, minSize: 82, maxSize: 119 }]);
  assert.equal(row.playSeconds, 76543);
});
test('reject encrypted lengths, malformed character headers and unsupported copies', () => {
  assert.throws(() => readPlaintextProgress(new ArrayBuffer(0x16a100)));
  const { buffer, v } = fixture(0x1000);
  v.setUint8(0x1000 + 0x13, 9);
  assert.throws(() => readPlaintextProgress(buffer));
  const game = { discId: 'ULES01213', version: '1.01', verification: 'verified', supported: true };
  assert.equal(supportsPlaintextImport(game), true);
  for (const discId of ['ULJM05500', 'ULJM05500-FUC', 'ULES00318', 'ULES00318-FDX'])
    assert.equal(supportsPlaintextImport({ ...game, discId }), false);
  assert.equal(supportsPlaintextImport({ ...game, version: '1.00' }), false);
  assert.equal(supportsPlaintextImport({ ...game, verification: 'unverified' }), false);
});

test('full bitmaps include only mapped flags and preserve all three slot boundaries', () => {
  const bases = [0x1000, 0x6c100, 0xd7200];
  const { buffer, v } = fixture(...bases);
  for (const [index, base] of bases.entries()) {
    for (let i = 0; i < 64; i++) v.setUint8(base + 0x3f88 + i, 0xff);
    for (let i = 0; i < 6; i++) v.setUint8(base + 0x67400 + i, 0xff);
    v.setUint16(base + 0x4248, 0xffff, true); // reserved monster ID 0
    v.setUint16(base + 0x4248 + 89 * 2, 0xffff - index, true);
    v.setUint32(base + 0x3fc8, 0xffffffff - index, true);
  }
  const rows = readPlaintextProgress(buffer);
  assert.deepEqual(rows.map(h => h.slot), [1, 2, 3]);
  for (const [index, row] of rows.entries()) {
    assert.equal(row.awards.length, 48);
    assert.equal(row.quests.length, 450);
    assert.equal(new Set(row.quests).size, row.quests.length);
    assert.equal(row.quests[0], 1);
    assert.equal(row.quests.at(-1), 22006);
    assert.equal(row.hunterRank, 9);
    assert.deepEqual(row.monsters, [{ id: 89, kills: 0xffff - index, captures: 0, minSize: 0, maxSize: 0 }]);
    assert.equal(row.playSeconds, 0xffffffff - index);
  }
});
