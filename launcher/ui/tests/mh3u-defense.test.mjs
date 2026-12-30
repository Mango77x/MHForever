import assert from 'node:assert/strict';
import { createElement } from 'react';
import { renderToStaticMarkup } from 'react-dom/server';
import { createServer } from 'vite';

// Render the real settings page with the preview bridge's state; no native host is needed.
const storage = new Map();
globalThis.localStorage = {
  getItem: (key) => storage.get(key) ?? null,
  setItem: (key, value) => storage.set(key, value),
  removeItem: (key) => storage.delete(key),
};
globalThis.location = new URL('http://localhost/');
globalThis.window = { localStorage: globalThis.localStorage, addEventListener() {}, removeEventListener() {} };
const server = await createServer({
  server: { middlewareMode: true }, appType: 'custom',
  plugins: [{
    name: 'test-open-sections', enforce: 'pre',
    transform(_code, id) {
      // The accordion's browser-only store cannot be server rendered. Keep every section open,
      // while rendering the real page, real option conditions and real Toggle components.
      if (id.replaceAll('\\', '/').endsWith('/src/Section.tsx')) return `
        export const Section = ({ children }) => children;
        export const Subsection = Section;
        export const OpenAll = () => null;
        export const openSection = () => {};
      `;
    },
  }],
});
try {
  const { GameSettingsPage } = await server.ssrLoadModule('/src/SettingsPage.tsx');
  const { api } = await server.ssrLoadModule('/src/bridge.ts');
  const baseline = await api.mhf_getState();
  assert.equal(baseline.settings.removeMh3uDefenseBonus, false, 'Preview setting defaults to false');
  const label = 'Reduce innate defense to 1';
  for (const [id, platform, discId] of [
    ['mh3u', '3ds', 'CTR-P-AMHP'], ['mh3u', '3ds', 'CTR-P-AMHE'],
    ['mh4u', '3ds', 'CTR-P-BFGP'], ['mhfu', 'psp', 'ULES01213'], ['mh2', 'ps2', 'SLPM66280'],
  ]) {
    for (const enabled of [false, true]) {
      const game = { id, platform, discId, title: id, region: 'EU', supported: true };
      const state = { ...baseline, games: [game], selectedDiscId: discId,
        settings: { ...baseline.settings, removeMh3uDefenseBonus: enabled } };
      const noop = () => {};
      const html = renderToStaticMarkup(createElement(GameSettingsPage, {
        state, onChange: noop, onChangeCopy: noop, onRemoveCopy: noop, onLocateExecutable: noop,
        onState: noop, say: noop, onBack: noop, onControls: noop,
      }));
      const verified = id === 'mh3u' && discId === 'CTR-P-AMHP';
      assert.equal(html.includes(label), verified, `${id} ${discId}: verified Europe-only setting visibility (${enabled})`);
      if (verified) {
        assert.match(html, /50 to 1 \(49 fewer\)/);
        assert.match(html, /Armor, skills and item modifiers are unchanged/);
        assert.match(html, /Europe only/);
        assert.match(html, /Restart the game/);
        assert.match(html, new RegExp(`aria-label="${label}"[^>]*aria-checked="${enabled}"|aria-checked="${enabled}"[^>]*aria-label="${label}"`));
      }
    }
  }
  console.log('MH3U defense UI: preview default and title-specific toggle states passed');
} finally {
  await server.close();
}
