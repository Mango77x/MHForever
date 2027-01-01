import React from 'react';
import { createRoot } from 'react-dom/client';
import { WikiPage } from '../src/Wiki';
import { api } from '../src/bridge';
import '../src/styles.css';

const quest = (id, name, level, flag) => ({ id, level, ...(flag === undefined ? {} : { keyQuest: flag }),
  text: { en: { name, goal: 'Synthetic goal' } }, mapName: { en: 'Synthetic map' } });
const wiki = { schema: 12, game: 'mhfu', disc: 'TEST', languages: ['en'], quests: [
  quest(10001, 'Synthetic Alpha', 1, true), quest(10002, 'Synthetic Ordinary', 1, false),
  quest(10003, 'Synthetic Plain', 1, false), quest(10004, 'Synthetic Beta', 2, true),
  quest(2001, 'Synthetic Guild', 1, true),
] };
const root = createRoot(document.getElementById('root'));
let assertions = 0;
const check = (condition, message) => { if (!condition) throw new Error(message); assertions++; };
const wait = async (predicate) => {
  for (let n = 0; n < 100; n++) { if (predicate()) return; await new Promise(r => setTimeout(r, 20)); }
  throw new Error('Timed out waiting for WikiPage');
};
const buttons = () => [...document.querySelectorAll('button')];
const button = (text) => buttons().find(b => b.textContent === text);
const click = async (text) => { check(!!button(text), `Missing button: ${text}`); button(text).click(); await new Promise(r => setTimeout(r, 30)); };
const names = () => [...document.querySelectorAll('tbody tr td:first-child button')].map(b => b.textContent);
async function mount(data, keyQuests = false) {
  root.render(null);
  await new Promise(r => setTimeout(r, 30));
  api.mhf_getWiki = async () => ({ status: 'ready', wiki: data });
  root.render(<WikiPage key={`${data.game}-${keyQuests}`} games={[{ id: data.game, discId: data.disc, supported: true, settings: { keyQuests } }]} selectedDisc={data.disc} />);
  await wait(() => document.querySelector('tbody'));
}
try {
  if (new URL(location.href).searchParams.has('live')) {
    const data = await fetch('/wiki-acceptance-data').then(r => { if (!r.ok) throw new Error('Cannot read WIKI_JSON_PATH'); return r.json(); });
    api.mhf_rebuildWiki = async () => ({ status: 'ready', wiki: data });
    await mount(data);
    window.wikiTestResult = { status: 'manual-acceptance', game: data.game };
  } else {
  await mount(wiki);
  check(!!button('All quests'), 'MHFU must offer All quests');
  check(!!button('Key quests'), 'MHFU must offer Key quests independently of the in-game setting');
  check(names().length === 4, 'All quests preserves ordinary and unknown quests');
  await click('Key quests');
  check(names().join('|') === 'Synthetic Alpha|Synthetic Beta', 'Only explicit true flags are key quests');
  check(document.querySelectorAll('tbody [aria-label="Key quest"]').length === 2, 'Key quest badges appear in the list');
  await click('Synthetic Alpha');
  check(document.querySelectorAll('[aria-label="Key quest"]').length === 1, 'Quest detail retains the key quest badge');
  check(document.body.textContent.includes('Synthetic goal') && document.body.textContent.includes('Synthetic map'), 'Quest facts are preserved');
  await click('← Back to Quests');
  check(button('Key quests').getAttribute('aria-selected') === 'true', 'Back preserves key filter state');
  await click('Level 1');
  check(names().join('|') === 'Synthetic Alpha', 'Level and key quest filters compose');
  const search = document.querySelector('input');
  const input = async (value) => {
    Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set.call(search, value);
    search.dispatchEvent(new Event('input', { bubbles: true }));
    await new Promise(r => setTimeout(r, 30));
  };
  await input('Beta');
  check(names().length === 0, 'Search does not bypass key quest or level filters');
  await input('Alpha');
  check(names().join('|') === 'Synthetic Alpha', 'Search composes with level and key quest filters');
  await input('');
  await click('All levels');
  await click('Guild · High Rank · 1');
  check(names().join('|') === 'Synthetic Guild', 'Group/rank filter composes with key quests');
  await click('Village Elder · 4');
  await click('All quests');
  check(names().length === 4, 'All quests restores ordinary and unknown rows');
  for (const name of ['Synthetic Ordinary', 'Synthetic Plain']) {
    await click(name);
    check(!document.querySelector('[aria-label="Key quest"]'), 'False flags never acquire a detail badge');
    await click('← Back to Quests');
  }
  await mount(wiki, true);
  await click('Key quests');
  check(names().length === 2, 'In-game setting enabled leaves wiki filter behavior unchanged');
  for (const data of [
    { ...wiki, schema: 11, quests: wiki.quests.map(({ keyQuest, ...q }) => q) },
    { ...wiki, schema: 11 }, // an old file with unexpected flags
    { ...wiki, quests: [quest(10001, 'Synthetic Partial', 1, true), quest(10002, 'Synthetic Missing', 1)] },
  ]) {
    await mount(data);
    check(!button('Key quests'), 'Incomplete/stale MHFU data must not offer an apparently empty Key quests filter');
    check(document.body.textContent.includes('Read again') && document.body.textContent.includes('Key quest information is unavailable'), 'Missing capability explains how to refresh the wiki');
    check(names().length === data.quests.filter(q => q.id >= 10000).length, 'Unknown flags do not hide baseline quests');
    check(!document.querySelector('[aria-label="Key quest"]'), `Schema ${data.schema}: no list badge without complete information`);
    for (const name of names()) {
      await click(name);
      check(!document.querySelector('[aria-label="Key quest"]'), `Schema ${data.schema}, ${name}: no detail badge without complete information`);
      await click('← Back to Quests');
    }
  }
  await mount({ ...wiki, quests: wiki.quests.map(q => ({ ...q, keyQuest: false })) });
  await click('Key quests');
  check(names().length === 0, 'Complete explicit false flags are a valid zero-key result, unlike unknown flags');
  const open = async (group) => { // the group that has the quests
    const populated = [...document.querySelectorAll('[aria-label="Quest group"] button')].find(b => b.textContent.endsWith(group));
    if (!names().length && populated) await click(populated.textContent);
  };
  for (const [game, schema, ids, group] of [['mhf2', 3, [10001, 10002]], ['mhf1', 4, [10001, 10002]], ['mhp3', 4, [103, 106]], ['mh3u', 4, [1102, 1104], 'village']]) {
    const quests = [{ ...quest(ids[0], 'Synthetic Key', 1, true), group }, { ...quest(ids[1], 'Synthetic Other', 1, false), group }];
    await mount({ ...wiki, game, schema, quests });
    await open(' · 2');
    check(names().length === 2, `${game}: both quests are listed`);
    await click('Key quests');
    check(names().join('|') === 'Synthetic Key', `${game}: the filter keeps its key quest`);
    await click('Synthetic Key');
    check(document.querySelectorAll('[aria-label="Key quest"]').length === 1, `${game}: detail badge`);
    await mount({ ...wiki, game, schema: schema - 1, quests: quests.map(({ keyQuest, ...q }) => q) });
    check(!button('Key quests') && document.body.textContent.includes('Key quest information is unavailable'), `${game}: an older file says to read again`);
  }
  for (const game of ['mhdos', 'mh4u']) {
    await mount({ ...wiki, game, quests: [{ ...quest(10001, 'Synthetic Other', 1, true), group: game === 'mh4u' ? 'caravan' : 'village' }] });
    const group = document.querySelector('[aria-label="Quest group"] button:not([aria-selected="true"])');
    if (!names().length && group) {
      const populated = [...document.querySelectorAll('[aria-label="Quest group"] button')].find(b => b.textContent.endsWith(' · 1'));
      if (populated) await click(populated.textContent);
    }
    check(!button('Key quests') && !button('All quests'), `${game}: key quest controls must be absent`);
    check(!document.querySelector('[aria-label="Key quest"]'), `${game}: list badge must be absent even with an unexpected flag`);
    check(names().join('|') === 'Synthetic Other', `${game}: existing quest list is preserved`);
    await click('Synthetic Other');
    check(!document.querySelector('[aria-label="Key quest"]'), `${game}: detail badge must be absent`);
    check(document.body.textContent.includes('Synthetic goal'), `${game}: detail facts are preserved`);
  }
  window.wikiTestResult = { status: 'passed', assertions };
  }
} catch (error) {
  window.wikiTestResult = { status: 'failed', assertions, message: error.message, stack: error.stack };
}
document.body.dataset.testStatus = window.wikiTestResult.status;
console.log(JSON.stringify(window.wikiTestResult));
