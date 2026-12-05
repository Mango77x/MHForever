// Independently implemented, read-only experimental parser of the plaintext
// MHFU character layout. Research provenance and limitations: docs/launcher-achievements.md.
// These are relative file/character offsets, not guest virtual addresses.
export const plaintextSize = 0x16a0e8;
export const awardCount = 48;
const slots = [0x1000, 0x6c100, 0xd7200] as const;
const runs = [
  [1,10,10], [101,9,9], [1001,22,22], [1101,26,26], [1201,20,20],
  [2001,13,15], [2101,27,30], [2201,36,40], [3001,25,30], [3101,27,30], [3201,33,40],
  [4001,7,7], [10001,5,5], [10101,18,18], [10201,18,18], [10301,19,20],
  [10401,18,20], [10501,11,15], [11001,14,20], [11101,19,25], [11201,26,30],
  [20001,18,18], [21001,23,30], [22001,6,6],
] as const;
const urgentIds = [1104,1201,1218,2120,2201,3009,3103,3228];
export const questCount = runs.reduce((n, run) => n + run[1], 0);
export type HunterProgress = {
  slot: number;
  hunterRank: number;
  playSeconds: number;
  awards: number[];
  quests: number[];
  monsters: { id: number; kills: number; captures: number; minSize: number; maxSize: number }[];
};

export function supportsPlaintextImport(game: { discId: string; version: string; verification: string; supported: boolean }): boolean {
  return game.supported && game.verification === 'verified' && game.version === '1.01'
    && (game.discId === 'ULES01213' || game.discId === 'ULUS10391');
}

// Caller explicitly supplies a fully plaintext local file. Length and structural
// checks are not authentication and do not establish which disc produced it.
export function readPlaintextProgress(buffer: ArrayBuffer): HunterProgress[] {
  if (buffer.byteLength !== plaintextSize) throw new Error('Expected a fully decrypted MHFU plaintext export; encrypted saves are not supported.');
  const view = new DataView(buffer);
  const hunters: HunterProgress[] = [];
  for (const [index, base] of slots.entries()) {
    if (view.getUint16(base, true) === 0) continue;
    if (view.getUint8(base + 0x12) !== 1 || view.getUint8(base + 0x13) > 1)
      throw new Error('Unrecognised character header. Check the source and region of your plaintext export.');
    const flag = (offset: number, bit: number) => Boolean(view.getUint8(base + offset + Math.floor(bit / 8)) & (1 << (bit % 8)));
    const awards = Array.from({ length: awardCount }, (_, id) => id).filter(id => flag(0x67400, id));
    const quests: number[] = [];
    let bit = 0;
    for (const [first, count, width] of runs) {
      for (let i = 0; i < count; i++) if (flag(0x3f88, bit + i)) quests.push(first + i);
      bit += width; // Reserved IDs still consume flag positions.
    }
    const questSet = new Set(quests);
    let hunterRank = 1;
    urgentIds.forEach((id, i) => { if (questSet.has(id)) hunterRank = i + 2; });
    const read16 = (offset: number, id: number) => view.getUint16(base + offset + id * 2, true);
    const monsters: HunterProgress['monsters'] = [];
    for (let id = 1; id < 90; id++) {
      const row = { id, kills: read16(0x4248, id), captures: read16(0x402c, id),
        minSize: read16(0x4194, id), maxSize: read16(0x40e0, id) };
      if (row.kills || row.captures || row.minSize || row.maxSize) monsters.push(row);
    }
    hunters.push({ slot: index + 1, hunterRank, playSeconds: view.getUint32(base + 0x3fc8, true), awards, quests, monsters });
  }
  return hunters;
}
