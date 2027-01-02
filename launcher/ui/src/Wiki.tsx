import { Fragment, useEffect, useMemo, useRef, useState, type CSSProperties, type ReactNode } from 'react';
import { api, onEvent, type Element, type Game, type WikiData, type WikiMaterial, type WikiReply, type WikiText } from './bridge';
import { CloseIcon } from './icons';
import { RarityLegend, SheetIcon, WeaponTree, type Weapon } from './WeaponTree';
import { WishButton, WishButtons, WishlistPage, WishlistProvider, useWishlist } from './Wishlist';
import { materialsWish, type Wish } from './wishes';
import { carry, columnName, columnOrder, dropLines, levelName, monsterName, gameOf, questGroup, questGroups, rankName, shopFacts, shownColumns, stages, weaponClassName, wikiGames, zenny, type DropLists, type Quest } from './wikiGames';
import { ElementIcon, weaknessText } from './ElementIcon';

// The game wiki (docs/17-wiki.md): the categories as tables, the weapons as upgrade trees, and a page per item that
// every item name links to. What differs from game to game is in wikiGames.ts; a section or a number a game's file does not
// have is not shown.

type Category = 'items' | 'weapons' | 'armor' | 'monsters' | 'quests' | 'combinations' | 'skillTrees';
const categories: { id: Category; label: string }[] = [
  { id: 'items', label: 'Items' },
  { id: 'weapons', label: 'Weapons' },
  { id: 'armor', label: 'Armor' },
  { id: 'monsters', label: 'Monsters' },
  { id: 'quests', label: 'Quests' },
  { id: 'combinations', label: 'Combinations' },
  { id: 'skillTrees', label: 'Skills' },
];
const kRows = 200; // shown at once; the search narrows them down

type Row = { key: string; name: string; search?: string; icon?: number; item?: number; monster?: number; quest?: number; keyQuest?: boolean; armorSet?: number; cells: ReactNode[] };
type OpenItem = (id: number) => void;
type OpenMonster = (id: number) => void;
type OpenQuest = (id: number) => void;
// A page shown over the category: an item's, a monster's or a quest's, or the wishlist.
type Page = { kind: 'wishlist' | 'item' | 'monster' | 'quest' | 'armorSet' | 'armor'; id: number };

// Each quest once (the game lists some twice).
function uniqueQuests(wiki: WikiData): Quest[] {
  const seen = new Set<number>();
  return (wiki.quests ?? []).filter((q) => !seen.has(q.id) && !!seen.add(q.id));
}
// Whether the file tells which quests are key quests: a flag missing from an older or partial file is unknown, not false.
// The readers that tell it, with the first schema that has it (docs/17-wiki.md).
const keyQuestSchemas: Record<string, number> = { mhfu: 12, mhf2: 3, mhf1: 4, mhp3: 4, mh3u: 4 };
function hasKeyQuestInfo(wiki: WikiData): boolean {
  return wiki.schema >= (keyQuestSchemas[wiki.game] ?? Infinity) && !!wiki.quests?.length && wiki.quests.every((q) => typeof q.keyQuest === 'boolean');
}
type Filter = { weaponClass?: number; itemGroup?: string; questGroup?: string; questLevel?: number; keyQuestsOnly?: boolean; armorKind?: string; armorRarity?: number };

function KeyQuestBadge() {
  return <span aria-label="Key quest" style={{ display: 'inline-block', marginLeft: 8, padding: '2px 7px', borderRadius: 6, background: 'rgba(127,127,127,0.16)', fontSize: 11, fontWeight: 600, verticalAlign: 'middle' }}>Key quest</span>;
}

// The weapon classes the copy has, in the game's order, with their names.
function weaponClasses(wiki: WikiData): { id: number; weapon: Weapon; count: number }[] {
  const found = new Map<number, { id: number; weapon: Weapon; count: number }>();
  for (const w of wiki.weapons ?? []) {
    const c = found.get(w.class) ?? { id: w.class, weapon: w, count: 0 };
    c.count += 1;
    found.set(w.class, c);
  }
  return [...found.values()].sort((a, b) => a.id - b.id);
}
type Icons = NonNullable<WikiData['itemIcons']>;

// An item's icon: its square of the sheet the extraction drew (the game's own icon and colour), at its own size.
function ItemIcon({ icons, sprite }: { icons?: Icons; sprite?: number }) {
  return <SheetIcon icons={icons} sprite={sprite} />;
}

// A monster's icon: its own, else its species' (a subspecies' English name ends with the species' name: "Pink
// Rathian"; in Freedom it is the same name), else the question mark.
function iconSpecies(wiki: WikiData, id: number) {
  const m = wiki.monsters?.find((x) => x.id === id);
  if (!m || m.icon !== undefined) return undefined;
  return (wiki.monsters ?? []).filter((x) => x.icon !== undefined && x.name.en && (m.name.en === x.name.en || (m.name.en ?? '').endsWith(` ${x.name.en}`)))
    .sort((a, b) => b.name.en.length - a.name.en.length)[0];
}
function monsterCell(wiki: WikiData, id: number): number | undefined {
  const icons = wiki.monsterIcons;
  if (!icons) return undefined;
  return wiki.monsters?.find((x) => x.id === id)?.icon ?? iconSpecies(wiki, id)?.icon ?? icons.unknown;
}
// What a monster is weak to, on the corner of its icon.
function WeaknessBadges({ weakness, size }: { weakness: Element[]; size: number }) {
  const label = weaknessText(weakness);
  return (
    <span role="img" aria-label={label} title={label} style={{ display: 'inline-flex' }}>
      {weakness.map((e, n) => <ElementIcon key={e} element={e} size={size} style={{ marginLeft: n ? -size * 0.2 : 0 }} />)}
    </span>
  );
}
function MonsterIcon({ wiki, id, scale = 1 }: { wiki: WikiData; id: number; scale?: number }) {
  const icons = wiki.monsterIcons;
  const weakness = wiki.monsters?.find((x) => x.id === id)?.weakness ?? [];
  if (!icons) return weakness.length ? <WeaknessBadges weakness={weakness} size={16} /> : null;
  const badge = Math.round(Math.min(26, Math.max(14, icons.size * scale * 0.4)));
  return (
    <span style={{ position: 'relative', display: 'inline-flex', flexShrink: 0 }}>
      <SheetIcon icons={{ ...icons, count: icons.count ?? icons.columns * 8 }} sprite={monsterCell(wiki, id)} scale={scale} style={{ borderRadius: 6 }} />
      {weakness.length > 0 && <span style={{ position: 'absolute', top: -badge * 0.3, right: -badge * 0.3, display: 'inline-flex' }}><WeaknessBadges weakness={weakness} size={badge} /></span>}
    </span>
  );
}

// A name with its icon in front.
function Named({ icons, sprite, children }: { icons?: Icons; sprite?: number; children: ReactNode }) {
  return <span style={{ display: 'inline-flex', alignItems: 'center', gap: 8 }}><ItemIcon icons={icons} sprite={sprite} />{children}</span>;
}

// An item's name and icon that opens its page.
const linkStyle: CSSProperties = { background: 'none', border: 0, padding: 0, color: 'inherit', font: 'inherit', cursor: 'pointer', textAlign: 'left', textDecoration: 'underline', textDecorationColor: 'rgba(127,127,127,0.45)', textUnderlineOffset: 3 };
function ItemLink({ wiki, id, lang, onOpen, children }: { wiki: WikiData; id: number; lang: string; onOpen: OpenItem; children?: ReactNode }) {
  const i = wiki.items?.find((x) => x.id === id);
  const name = (i && (i.name[lang] ?? i.name.en)) || `#${id}`;
  return (
    <button type="button" style={linkStyle} onClick={() => onOpen(id)} title={`Open ${name}`}>
      <Named icons={wiki.itemIcons} sprite={i?.iconSprite}>{name}{children}</Named>
    </button>
  );
}

function rows(wiki: WikiData, category: Category, lang: string, open: OpenItem = () => {}, filter: Filter = {}): { head: string[]; rows: Row[] } {
  const { weaponClass } = filter;
  const t = (text: WikiText | undefined) => (text ? text[lang] ?? text.en ?? '' : '');
  const item = (id: number | undefined) => (id === undefined ? undefined : wiki.items?.find((i) => i.id === id));
  const itemName = (id: number | undefined) => (id === undefined ? '' : t(item(id)?.name) || `#${id}`);
  const named = (id: number) => <ItemLink wiki={wiki} id={id} lang={lang} onOpen={open} />;
  // The columns of which the file has something.
  const known = <T,>(list: T[], columns: [string, (x: T) => ReactNode][]) => columns.filter(([, get]) => list.some((x) => get(x) !== undefined));
  switch (category) {
    case 'items': {
      const families = gameOf(wiki).items;
      const columns = known(wiki.items ?? [], [['Rarity', (i) => i.rarity], ['Carry', (i) => carry(wiki, i)], ['Buy', (i) => i.buy], ['Sell', (i) => i.sell]]);
      return {
        head: ['Item', ...columns.map(([name]) => name)],
        rows: (wiki.items ?? []).filter((i) => !families || !filter.itemGroup || filter.itemGroup === 'all' || families.of(i) === filter.itemGroup)
          .map((i) => ({ key: `i${i.id}`, name: t(i.name), icon: i.iconSprite, item: i.id, cells: columns.map(([, get]) => get(i)) })),
      };
    }
    case 'weapons':
      // Shown as trees (WeaponTree); the rows only count them.
      return { head: [], rows: (wiki.weapons ?? []).filter((w) => weaponClass === undefined || w.class === weaponClass).map((w) => ({ key: w.uid, name: t(w.name), cells: [] })) };
    case 'armor':
      return {
        head: ['Set', 'Class', 'Rarity', 'Pieces', 'Defense', 'Skills'],
        rows: armorSets(wiki)
          .filter((s) => (!filter.armorKind || filter.armorKind === 'all' || s.kind === filter.armorKind) && (!filter.armorRarity || s.rarity === filter.armorRarity))
          .map((s) => {
            const pieces = s.pieces.map((n) => wiki.armor![n]);
            const skills = [...skillTotals(pieces, gameOf(wiki).torso?.tree).entries()].flatMap(([tree, p]) => { const k = activeSkill(wiki, tree, p); return k === undefined ? [] : [skillName(wiki, k, lang)]; });
            return { key: `set${s.index}`, name: setName(wiki, s, lang), search: [setName(wiki, s, lang), ...pieces.map((a) => t(a.name))].join(' '), armorSet: s.index,
              cells: [s.kind, s.rarity, pieces.length, pieces.reduce((n, a) => n + (a.defense ?? 0), 0), skills.join(', ') || '—'] };
          }),
      };
    case 'monsters':
      return { head: ['Monster'], rows: (wiki.monsters ?? []).map((m) => ({ key: `m${m.id}`, name: monsterName(wiki, m.id, lang), monster: m.id, cells: [] })) };
    case 'quests':
      return {
        head: ['Quest', 'Level', 'Goal', 'Map'],
        rows: uniqueQuests(wiki)
          .filter((q) => (!filter.questGroup || questGroup(wiki, q) === filter.questGroup) && (!filter.questLevel || q.level === filter.questLevel)
            && (!filter.keyQuestsOnly || q.keyQuest === true))
          .sort((a, b) => a.level - b.level || a.id - b.id)
          .map((q) => ({ key: `q${q.id}`, name: q.text[lang]?.name ?? q.text.en?.name ?? `#${q.id}`, quest: q.id, keyQuest: q.keyQuest,
            cells: [levelName(wiki, questGroup(wiki, q), q.level, 'Lv'), joinLines((q.text[lang] ?? q.text.en)?.goal, lang), t(q.mapName)] })),
      };
    case 'combinations':
      return { head: ['Result', 'Combine', 'Rate'], rows: combinations(wiki).map((c) => ({ key: c.key, name: itemName(c.result), icon: item(c.result)?.iconSprite, item: c.result, cells: [<span key="ab" style={{ display: 'inline-flex', alignItems: 'center', gap: 10 }}>{named(c.a)}+{named(c.b)}{c.c !== undefined && <>+{named(c.c)}</>}</span>, `${c.rate === undefined ? '' : `${c.rate}%`}${makes(c)}`] })) };
    case 'skillTrees': {
      const about = (wiki.skillTrees ?? []).some((s) => s.description);
      return {
        head: ['Skill tree', 'Skills', ...(about ? ['About'] : [])],
        rows: (wiki.skillTrees ?? []).filter((s) => s.id !== 0).map((s) => ({ key: `s${s.id}`, name: t(s.name),
          cells: [<TreeSkills key="s" wiki={wiki} lang={lang} tree={s.id} />, ...(about ? [joinLines(t(s.description), lang)] : [])] })),
      };
    }
  }
}

// The page opens on the game of the copy selected in the Library when it has a wiki, else on the first one the player has a
// copy of. The copy read is the selected one when it is of the chosen game, else the first one of it.
// The wishlist's chip, after the categories.
function WishlistChip({ on, onOpen }: { on: boolean; onOpen: () => void }) {
  const { list } = useWishlist();
  const name = list.hunters.find((h) => h.key === list.hunter)?.name;
  return <button className={'chip' + (on ? ' on' : '')} style={{ marginLeft: 'auto' }} onClick={onOpen} aria-pressed={on}>Wishlist{name ? ` (${name})` : ''} · {list.entries.length}</button>;
}

export function WikiPage({ games, selectedDisc }: { games: Game[]; selectedDisc?: string }) {
  const [wikiGame, setWikiGame] = useState(() => {
    const owned = wikiGames.filter((w) => games.some((g) => g.supported && g.id === w.id));
    return (owned.find((w) => games.some((g) => g.id === w.id && g.discId === selectedDisc)) ?? owned[0] ?? wikiGames[0]).id;
  });
  const copies = games.filter((g) => g.supported && g.id === wikiGame);
  const game = copies.find((g) => g.discId === selectedDisc) ?? copies[0];
  const wikiTitle = wikiGames.find((g) => g.id === wikiGame)?.title ?? wikiGame;
  const [reply, setReply] = useState<WikiReply | null>(null);
  const [chosen, setCategory] = useState<Category>('items');
  const [query, setQuery] = useState('');
  const [lang, setLang] = useState('en');
  const [weaponClass, setWeaponClass] = useState(0);
  const [itemGroupId, setItemGroupId] = useState('all');
  const [questGroupChosen, setQuestGroupId] = useState('');
  const [questLevel, setQuestLevel] = useState(0); // 0: every level
  const [keyQuestsOnly, setKeyQuestsOnly] = useState(false); // wiki filter, independent of the in-game labels setting
  const [armorKind, setArmorKind] = useState('all');
  const [armorRarity, setArmorRarity] = useState(0); // 0: every rarity
  const [selected, setSelected] = useState<string | undefined>();
  const [treeFull, setTreeFull] = useState(false); // the weapon tree over the whole window
  const fromFull = useRef(false); // the page was opened from there: Back returns to it
  // The item or monster page shown over the category (with the pages opened before it, for Back).
  const [pages, setPages] = useState<Page[]>([]);
  const open = (page: Page) => setPages((h) => (h[h.length - 1]?.kind === page.kind && h[h.length - 1]?.id === page.id ? h : [...h, page]));
  const openItem: OpenItem = (id) => open({ kind: 'item', id });
  const openMonster: OpenMonster = (id) => open({ kind: 'monster', id });
  const openQuest: OpenQuest = (id) => open({ kind: 'quest', id });
  const openSet = (id: number) => open({ kind: 'armorSet', id });
  const openArmor = (id: number) => open({ kind: 'armor', id });
  const page = pages[pages.length - 1];
  const gameId = game?.id ?? '';

  useEffect(() => {
    if (!gameId) return;
    let live = true;
    setReply(null); // another game's
    const load = () => api.mhf_getWiki(gameId).then((r) => { if (live) setReply(r); });
    load();
    const off = onEvent((e) => {
      if (e.type !== 'wiki' || e.game !== gameId) return;
      if (e.status === 'ready') load();
      else setReply({ status: e.status, message: e.message ?? '' });
    });
    return () => { live = false; off(); };
  }, [gameId, game?.discId]); // and its copy: 4 Ultimate and 4G are the same game here, with different texts

  const wiki = reply?.status === 'ready' ? reply.wiki : null;
  const keyQuestInfo = useMemo(() => !!wiki && hasKeyQuestInfo(wiki), [wiki]);
  useEffect(() => {
    if (wiki && !wiki.languages.includes(lang)) setLang(wiki.languages[0] ?? 'en');
  }, [wiki, lang]);
  const classes = useMemo(() => (wiki ? weaponClasses(wiki) : []), [wiki]);
  useEffect(() => {
    if (classes.length && !classes.some((c) => c.id === weaponClass)) setWeaponClass(classes[0].id);
  }, [classes, weaponClass]);
  // The categories the file has something in, with how much; another game may have others.
  const present = useMemo(() => (wiki ? categories.map((c) => ({ ...c, count: rows(wiki, c.id, 'en').rows.length })).filter((c) => c.count > 0) : []), [wiki]);
  const category = present.some((c) => c.id === chosen) ? chosen : present[0]?.id ?? chosen;
  const families = wiki ? gameOf(wiki).items : undefined;
  const groups = useMemo(() => (wiki ? questGroups(wiki) : []), [wiki]);
  const questGroupId = groups.some((g) => g.id === questGroupChosen) ? questGroupChosen : groups[0]?.id ?? '';
  const trees = category === 'weapons';
  const table = useMemo(() => (wiki && !trees ? rows(wiki, category, lang, openItem, { itemGroup: itemGroupId, questGroup: questGroupId, questLevel, keyQuestsOnly: keyQuestInfo && keyQuestsOnly, armorKind, armorRarity }) : null),
    [wiki, category, lang, trees, itemGroupId, questGroupId, questLevel, keyQuestInfo, keyQuestsOnly, armorKind, armorRarity]);
  // The levels the chosen quest group has.
  const questLevels = useMemo(() => (wiki ? [...new Set(uniqueQuests(wiki).filter((q) => questGroup(wiki, q) === questGroupId).map((q) => q.level))].sort((a, b) => a - b) : []), [wiki, questGroupId]);
  const shown = useMemo(() => {
    if (!table) return [];
    const q = query.trim().toLowerCase();
    return (q ? table.rows.filter((r) => (r.search ?? r.name).toLowerCase().includes(q)) : table.rows).slice(0, kRows);
  }, [table, query]);
  const goTo = (w: Weapon) => {
    setWeaponClass(w.class);
    setSelected(w.uid);
  };

  // A piece of the wishlist: a weapon in its tree, or a piece of armor's page.
  const openPiece = (kind: string, id: number) => {
    const w = wiki?.weapons?.find((x) => x.kind === kind && x.id === id);
    if (w) {
      setCategory('weapons');
      setPages([]);
      setQuery('');
      goTo(w);
      return;
    }
    const n = wiki?.armor?.findIndex((a) => a.slot === kind && a.id === id) ?? -1;
    if (n >= 0) openArmor(n);
  };

  const picker = (
    <div className="page-title" style={{ display: 'flex', flexWrap: 'wrap', alignItems: 'flex-end', justifyContent: 'space-between', gap: 12 }}>
      <div>
        <h2>Wiki</h2>
        <p>{game ? `Read from your own copy of the game (${game.discId}). Nothing is downloaded.` : 'Read from your own copy of the game. Nothing is downloaded.'}</p>
      </div>
      <label style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
        <span className="muted">Game</span>
        <select className="glass" style={{ height: 38, padding: '0 10px', color: 'inherit', font: 'inherit' }} value={wikiGame}
          onChange={(e) => { setWikiGame(e.target.value); setPages([]); setSelected(undefined); setQuery(''); setItemGroupId('all'); setQuestLevel(0); setKeyQuestsOnly(false); setArmorKind('all'); setArmorRarity(0); }} aria-label="Game">
          {wikiGames.map((g) => <option key={g.id} value={g.id}>{g.title}</option>)}
        </select>
      </label>
    </div>
  );
  if (!game) return <section style={{ display: 'flex', flexDirection: 'column', gap: 18 }}>{picker}<div className="empty"><b>No copy of {wikiTitle} yet</b><span>Add your copy in the Library: its wiki is read from it.</span></div></section>;
  return (
    <WishlistProvider gameId={gameId} discId={game.discId}>
    <section style={{ display: 'flex', flexDirection: 'column', gap: 18 }}>
      {picker}
      {!reply || reply.status === 'building' ? (
        <div className="empty"><b>Reading the wiki from your copy…</b><span>This takes a few seconds, once.</span></div>
      ) : reply.status !== 'ready' ? (
        <div className="empty">
          <b>{reply.status === 'unavailable' ? 'No wiki for this copy yet' : 'The wiki could not be read'}</b>
          <span>{reply.message}</span>
          {reply.status === 'failed' && <button className="ghost mid" onClick={() => api.mhf_rebuildWiki(gameId).then(setReply)}>Try again</button>}
        </div>
      ) : (
        <>
          <div style={{ display: 'flex', flexWrap: 'wrap', gap: 8, alignItems: 'center' }}>
            {present.map((c) => (
              <button key={c.id} className={'chip' + (category === c.id && page?.kind !== 'wishlist' ? ' on' : '')} onClick={() => { setCategory(c.id); setPages([]); }} aria-pressed={category === c.id && page?.kind !== 'wishlist'}>
                {c.label} · {c.count}
              </button>
            ))}
            <WishlistChip on={page?.kind === 'wishlist'} onOpen={() => setPages([{ kind: 'wishlist', id: 0 }])} />
          </div>
          {trees && (
            <div style={{ display: 'flex', flexWrap: 'wrap', gap: 6, alignItems: 'center' }} role="tablist" aria-label="Weapon type">
              {classes.map((c) => (
                <button key={c.id} role="tab" className={'chip' + (weaponClass === c.id ? ' on' : '')} onClick={() => { setWeaponClass(c.id); setSelected(undefined); setPages([]); }} aria-selected={weaponClass === c.id}>
                  {weaponClassName(reply.wiki, c.weapon, lang)} · {c.count}
                </button>
              ))}
            </div>
          )}
          {category === 'items' && families && (
            <div style={{ display: 'flex', flexWrap: 'wrap', gap: 6, alignItems: 'center' }} role="tablist" aria-label="Item family">
              {families.groups.map((g) => (
                <button key={g.id} role="tab" className={'chip' + (itemGroupId === g.id ? ' on' : '')} onClick={() => { setItemGroupId(g.id); setPages([]); }} aria-selected={itemGroupId === g.id}>
                  {g.label} · {g.id === 'all' ? reply.wiki.items?.length ?? 0 : (reply.wiki.items ?? []).filter((i) => families.of(i) === g.id).length}
                </button>
              ))}
            </div>
          )}
          {category === 'armor' && (
            <div style={{ display: 'flex', flexWrap: 'wrap', gap: 6, alignItems: 'center' }}>
              {['all', 'Blademaster', 'Gunner', 'Both'].map((k) => (
                <button key={k} className={'chip' + (armorKind === k ? ' on' : '')} onClick={() => { setArmorKind(k); setPages([]); }} aria-pressed={armorKind === k}>
                  {k === 'all' ? 'All sets' : k === 'Both' ? 'Both classes' : k} · {armorSets(reply.wiki).filter((s) => k === 'all' || s.kind === k).length}
                </button>
              ))}
              <select className="glass" style={{ height: 34, padding: '0 10px', color: 'inherit', font: 'inherit', marginLeft: 6 }} value={armorRarity} onChange={(e) => { setArmorRarity(Number(e.target.value)); setPages([]); }} aria-label="Rarity">
                <option value={0}>Every rarity</option>
                {[...new Set(armorSets(reply.wiki).map((s) => s.rarity))].sort((a, b) => a - b).map((r) => <option key={r} value={r}>Rarity {r}</option>)}
              </select>
            </div>
          )}
          {category === 'quests' && (
            <>
              {keyQuestInfo && (
                <div style={{ display: 'flex', flexWrap: 'wrap', gap: 6, alignItems: 'center' }} role="tablist" aria-label="Quest filter">
                  {[false, true].map((only) => (
                    <button key={String(only)} role="tab" className={'chip' + (keyQuestsOnly === only ? ' on' : '')} onClick={() => { setKeyQuestsOnly(only); setPages([]); }} aria-selected={keyQuestsOnly === only}>
                      {only ? 'Key quests' : 'All quests'}
                    </button>
                  ))}
                </div>
              )}
              {reply.wiki.game in keyQuestSchemas && !keyQuestInfo && <p className="muted" style={{ margin: 0 }}>Key quest information is unavailable for this wiki. Choose Read again to refresh it from your copy.</p>}
              {groups.length > 1 && <div style={{ display: 'flex', flexWrap: 'wrap', gap: 6, alignItems: 'center' }} role="tablist" aria-label="Quest group">
                {groups.map((g) => (
                  <button key={g.id} role="tab" className={'chip' + (questGroupId === g.id ? ' on' : '')} onClick={() => { setQuestGroupId(g.id); setQuestLevel(0); setPages([]); }} aria-selected={questGroupId === g.id}>
                    {g.label} · {uniqueQuests(reply.wiki).filter((q) => questGroup(reply.wiki, q) === g.id).length}
                  </button>
                ))}
              </div>}
              {questLevels.length > 1 && (
                <div style={{ display: 'flex', flexWrap: 'wrap', gap: 6, alignItems: 'center' }} role="tablist" aria-label="Quest level">
                  {[0, ...questLevels].map((l) => (
                    <button key={l} role="tab" className={'chip' + (questLevel === l ? ' on' : '')} onClick={() => { setQuestLevel(l); setPages([]); }} aria-selected={questLevel === l}>
                      {l === 0 ? 'All levels' : wiki && levelName(wiki, questGroupId, l, 'Level')}
                    </button>
                  ))}
                </div>
              )}
            </>
          )}
          <div style={{ display: 'flex', gap: 10, alignItems: 'center' }}>
            <input className="glass" style={{ flex: 1, height: 42, padding: '0 14px', color: 'inherit', font: 'inherit' }} placeholder={trees ? 'Find a weapon in this tree' : 'Search by name'} value={query} onChange={(e) => { setQuery(e.target.value); setPages([]); }} />
            <select className="glass" style={{ height: 42, padding: '0 10px', color: 'inherit', font: 'inherit' }} value={lang} onChange={(e) => setLang(e.target.value)} aria-label="Language">
              {reply.wiki.languages.map((l) => <option key={l} value={l}>{l.toUpperCase()}</option>)}
            </select>
            <button className="ghost mid" onClick={() => api.mhf_rebuildWiki(gameId).then(setReply)}>Read again</button>
          </div>
          {page && wiki && (() => {
            const back = () => {
              setPages((h) => h.slice(0, -1));
              if (trees && pages.length === 1 && fromFull.current) setTreeFull(true);
            };
            const backLabel = pages.length > 1 ? 'Back' : `Back to ${categories.find((c) => c.id === category)?.label ?? 'the list'}`;
            return page.kind === 'wishlist'
              ? <WishlistPage wiki={wiki} lang={lang} onItem={openItem} onPiece={openPiece} />
              : page.kind === 'item'
              ? <ItemPage key={`i${page.id}`} wiki={wiki} lang={lang} id={page.id} onOpen={openItem} onMonster={openMonster} onQuest={openQuest} onBack={back} backLabel={backLabel} />
              : page.kind === 'armorSet'
                ? <ArmorSetPage key={`s${page.id}`} wiki={wiki} lang={lang} index={page.id} onOpen={openItem} onPiece={openArmor} onBack={back} backLabel={backLabel} />
              : page.kind === 'armor'
                ? <ArmorPage key={`a${page.id}`} wiki={wiki} lang={lang} index={page.id} onOpen={openItem} onSet={openSet} onBack={back} backLabel={backLabel} />
              : page.kind === 'quest'
                ? <QuestPage key={`q${page.id}`} wiki={wiki} lang={lang} id={page.id} onOpen={openItem} onMonster={openMonster} onBack={back} backLabel={backLabel} />
                : <MonsterPage key={`m${page.id}`} wiki={wiki} lang={lang} id={page.id} onOpen={openItem} onQuest={openQuest} onBack={back} backLabel={backLabel} />;
          })()}
          {!page && trees && wiki && (
            <>
              <div style={{ display: 'flex', flexWrap: 'wrap', gap: '6px 20px', alignItems: 'center', justifyContent: 'space-between' }}>
                <RarityLegend wiki={wiki} cls={weaponClass} />
                <span className="muted" style={{ fontSize: 12 }}>Select a weapon to see its details. Drag the canvas to move around.</span>
              </div>
              <WeaponTree wiki={wiki} cls={weaponClass} lang={lang} query={query} selected={selected} onSelect={goTo}
                full={treeFull} onFull={setTreeFull}
                bar={<>
                  <select className="glass" style={{ height: 38, padding: '0 10px', color: 'inherit', font: 'inherit', borderRadius: 12 }} value={weaponClass} onChange={(e) => { setWeaponClass(Number(e.target.value)); setSelected(undefined); }} aria-label="Weapon type">
                    {classes.map((c) => <option key={c.id} value={c.id}>{weaponClassName(wiki, c.weapon, lang)}</option>)}
                  </select>
                  <input className="glass" style={{ flex: '1 1 200px', maxWidth: 420, height: 38, padding: '0 14px', color: 'inherit', font: 'inherit', borderRadius: 12 }} placeholder="Find a weapon in this tree" value={query} onChange={(e) => setQuery(e.target.value)} />
                  <RarityLegend wiki={wiki} cls={weaponClass} />
                </>}
                aside={selected && <WeaponDetails wiki={wiki} lang={lang} uid={selected} onGo={goTo} onClose={() => setSelected(undefined)}
                  onItem={(id) => { fromFull.current = treeFull; setTreeFull(false); openItem(id); }} />} />
            </>
          )}
          {!page && table && (
            <div className="glass" style={{ padding: 12, overflow: 'auto' }}>
              <table style={{ width: '100%', borderCollapse: 'collapse', fontSize: 14 }}>
                <thead><tr>{table.head.map((h) => <th key={h} style={{ textAlign: 'left', padding: '6px 8px' }} className="muted">{h}</th>)}</tr></thead>
                <tbody>
                  {shown.map((r) => (
                    <tr key={r.key}>
                      <td style={{ padding: '5px 8px', whiteSpace: 'nowrap' }}>
                        {r.item !== undefined ? <ItemLink wiki={reply.wiki} id={r.item} lang={lang} onOpen={openItem} />
                          : r.armorSet !== undefined ? <button type="button" style={{ ...linkStyle, color: reply.wiki.rarityColors?.[armorSets(reply.wiki)[r.armorSet].rarity - 1] }} onClick={() => openSet(r.armorSet!)} title={`Open ${r.name}`}>{r.name}</button>
                          : r.quest !== undefined ? <><button type="button" style={linkStyle} onClick={() => openQuest(r.quest!)} title={`Open ${r.name}`}>{r.name}</button>{r.keyQuest && keyQuestInfo && <KeyQuestBadge />}</>
                          : r.monster !== undefined ? <span style={{ display: 'inline-flex', alignItems: 'center', gap: 10 }}><MonsterIcon wiki={reply.wiki} id={r.monster} scale={0.75} /><button type="button" style={linkStyle} onClick={() => openMonster(r.monster!)} title={`Open ${r.name}`}>{r.name}</button></span>
                          : r.icon === undefined ? r.name : <Named icons={reply.wiki.itemIcons} sprite={r.icon}>{r.name}</Named>}
                      </td>
                      {r.cells.map((c, n) => <td key={n} style={{ padding: '5px 8px' }}>{c}</td>)}
                    </tr>
                  ))}
                </tbody>
              </table>
              {shown.length === kRows && <p className="muted" style={{ margin: '8px' }}>The first {kRows} are shown: search to narrow them down.</p>}
            </div>
          )}
        </>
      )}
    </section>
    </WishlistProvider>
  );
}

// Of a page's facts, those the file gives.
const facts = (list: [string, ReactNode][]) => list.filter(([, value]) => value !== undefined);
const slotsText = (slots: number | undefined) => (slots === undefined ? undefined : slots ? '◯'.repeat(slots) : '—');

// The selected weapon: its numbers, where it comes from and goes, and what it takes.
function WeaponDetails({ wiki, lang, uid, onGo, onItem, onClose }: { wiki: WikiData; lang: string; uid?: string; onGo: (w: Weapon) => void; onItem: OpenItem; onClose: () => void }) {
  const t = (text: WikiText | undefined) => (text ? text[lang] ?? text.en ?? '' : '');
  const weapons = wiki.weapons ?? [];
  const w = uid ? weapons.find((x) => x.uid === uid) : undefined;
  if (!w) return null;
  const get = (id: number) => weapons.find((x) => x.kind === w.kind && x.id === id);
  const colour = wiki.rarityColors?.[w.rarity - 1];
  const link = (x: Weapon) => (
    <button key={x.uid} onClick={() => onGo(x)} style={{ display: 'flex', alignItems: 'center', gap: 6, background: 'none', border: 0, padding: '2px 0', color: 'inherit', font: 'inherit', cursor: 'pointer', textAlign: 'left' }}>
      <SheetIcon icons={wiki.weaponIcons} sprite={x.iconSprite} />
      <span>{t(x.name)}{x.class !== w.class && <span className="muted"> ({weaponClassName(wiki, x, lang)})</span>}</span>
    </button>
  );
  const item = (m: WikiMaterial, n: number) => <div key={n}><ItemLink wiki={wiki} id={m.item} lang={lang} onOpen={onItem}> ×{m.quantity}</ItemLink></div>;
  // One that only the Awaken skill gives is in parentheses, as in the game.
  const elements = [w.element, w.status].flatMap((e) => (e ? [e] : []));
  const element = elements.length > 0 && elements.map((e, n) => (
    <Fragment key={n}>{n > 0 && ', '}{e.awaken ? <span className="muted" title="Needs the Awaken skill">({t(e.name)} {e.value})</span> : `${t(e.name)} ${e.value}`}</Fragment>
  ));
  const stats = facts([
    ['Rarity', <span style={{ color: colour }}>{w.rarity}</span>], ['Attack', w.attack],
    ['Element', w.element === undefined && w.status === undefined ? undefined : element || '—'],
    ['Affinity', w.affinity === undefined ? undefined : `${w.affinity}%`], ['Slots', slotsText(w.slots)], ['Defense', w.defense ? `+${w.defense}` : undefined],
    ['Price', w.price === undefined ? undefined : zenny(w.price)],
    ['Shelling', w.shelling && `${t(w.shelling.type).replace(/^\((.*)\)$/, '$1')} Lv ${w.shelling.level}`], ['Phial', w.phial && t(w.phial)],
  ]);
  const from = (w.upgradeFrom ?? []).map(get).filter((x): x is Weapon => !!x);
  const into = (w.upgradeInto ?? []).map(get).filter((x): x is Weapon => !!x);
  const piece = { kind: w.kind, id: w.id, name: t(w.name) };
  const heading: CSSProperties = { margin: '14px 0 6px', fontSize: 12, fontWeight: 600, textTransform: 'uppercase', letterSpacing: '0.06em' };
  return (
    <div className="glass weapon-tree-aside">
      <div style={{ display: 'flex', alignItems: 'center', gap: 12 }}>
        <SheetIcon icons={wiki.weaponIcons} sprite={w.iconSprite} scale={2} />
        <div>
          <div style={{ fontSize: 16, fontWeight: 600, color: colour }}>{t(w.name)}</div>
          <div className="muted">{weaponClassName(wiki, w, lang)}</div>
        </div>
        <button style={{ marginLeft: 'auto', alignSelf: 'flex-start', background: 'none', border: 0, padding: 4, color: 'inherit', cursor: 'pointer' }} onClick={onClose} aria-label="Close the details" title="Close the details"><CloseIcon size={16} /></button>
      </div>
      <dl style={{ display: 'grid', gridTemplateColumns: 'auto 1fr', gap: '4px 14px', margin: '14px 0 0' }}>
        {stats.map(([k, v]) => <Fragment key={k}><dt className="muted">{k}</dt><dd style={{ margin: 0 }}>{v}</dd></Fragment>)}
      </dl>
      <WishButtons>
        <WishButton wishes={[{ type: 'piece', ...piece }]}>Wishlist</WishButton>
        {!!w.upgradeMaterials?.length && <WishButton wishes={[materialsWish(wiki, lang, piece, 'upgrade', w.upgradeMaterials)]}>Upgrade materials</WishButton>}
        {(w.create ?? []).map((list, n, all) => list.length > 0 && <WishButton key={n} wishes={[materialsWish(wiki, lang, piece, `create${n}`, list)]}>{all.length > 1 ? `Materials (${n + 1})` : 'Materials'}</WishButton>)}
      </WishButtons>
      {w.description && t(w.description) && <p className="muted" style={{ whiteSpace: 'pre-line', margin: '12px 0 0' }}>{t(w.description)}</p>}
      {from.length > 0 && <><div className="muted" style={heading}>Upgrades from</div>{from.map(link)}</>}
      {w.upgradeMaterials && w.upgradeMaterials.length > 0 && <><div className="muted" style={heading}>Upgrade materials</div>{w.upgradeMaterials.map(item)}</>}
      {into.length > 0 && <><div className="muted" style={heading}>Upgrades into</div>{into.map(link)}</>}
      {(w.create ?? []).map((list, n) => <div key={n}><div className="muted" style={heading}>{w.create!.length > 1 ? `Create (${n + 1})` : 'Create'}</div>{list.map(item)}</div>)}
    </div>
  );
}

const having = (lists: number[][] | undefined, id: number) => (lists ?? []).flatMap((l, n) => (l.includes(id) ? [n] : []));

// "2 rewards, a 3rd at 69%": a capture's or a break's reward slots, each its chance out of 32.
function drawsText(draws?: number[]): string {
  if (!draws) return '';
  let n = 0;
  while (n < draws.length && draws[n] >= 32) n += 1;
  const ord = (k: number) => `${k}${k === 1 ? 'st' : k === 2 ? 'nd' : k === 3 ? 'rd' : 'th'}`;
  return `${n} reward${n === 1 ? '' : 's'}` + (n < draws.length && draws[n] > 0 ? `, a ${ord(n + 1)} at ${Math.round((draws[n] * 100) / 32)}%` : '');
}
// The combinations of two items, then those of three.
type Combination = NonNullable<WikiData['combinations']>[number] & { key: string; c?: number };
const combinations = (wiki: WikiData): Combination[] => [
  ...(wiki.combinations ?? []).map((c) => ({ ...c, key: `c${c.number}` })),
  ...(wiki.tripleCombinations ?? []).map((c) => ({ ...c, key: `t${c.number}` })),
];
// How many a combination makes, when it is not one.
const makes = (c: { min?: number; max?: number }) => (c.max === undefined ? '' : ` · makes ${c.min !== undefined && c.min !== c.max ? `${c.min}–${c.max}` : c.max}`);
// Which of a quest's reward lists it is; '' the main ones.
const rewardKind = (l: { additional: boolean; repel?: boolean; subquest?: boolean; condition?: string }) => (l.condition === 'part' ? 'part broken'
  : l.condition === 'damage' ? 'by damage dealt' : l.subquest ? 'sub-quest' : l.repel ? 'when repelled' : l.additional ? 'additional' : '');
const rewardTitles: Record<string, string> = { '': 'Rewards', 'part broken': 'For a broken part', 'by damage dealt': 'For the damage dealt', additional: 'Additional rewards', 'sub-quest': 'Sub-quest rewards', 'when repelled': 'When repelled' };
const percent = (r: number[]) => `${r[1]}%${r[2] !== undefined && r[2] > 1 ? ` ×${r[2]}` : ''}`;
// A monster's drop sources, in the order shown: its carves, then its capture and part breaks.
function dropSources(wiki: WikiData, d: NonNullable<WikiData['monsterDrops']>[number]) {
  const out: { key: string; name: string; lists: DropLists; note?: string; part?: WikiText }[] = [];
  if (d.carve) out.push({ key: 'carve', name: 'Carve', lists: d.carve });
  if (d.tail) out.push({ key: 'tail', name: 'Tail carve', lists: d.tail });
  if (d.shiny) out.push({ key: 'shiny', name: 'Shiny drop', lists: d.shiny });
  if (d.frenzy) out.push({ key: 'frenzy', name: 'Frenzied or apex', lists: d.frenzy });
  const parts = (d.rewards ?? []).filter((r) => !r.capture).sort((a, b) => (a.part ?? 0) - (b.part ?? 0));
  for (const r of d.rewards ?? []) if (r.capture) out.push({ key: 'capture', name: 'Capture', lists: r.lists, note: drawsText(wiki.captureDraws) });
  parts.forEach((r, n) => out.push({ key: `part${r.part}`, name: parts.length > 1 ? `Part break ${n + 1}` : 'Part break', lists: r.lists, note: drawsText(wiki.breakDraws), part: r.name }));
  return out;
}

const sourceName = (s: { name: string; part?: WikiText }, lang: string) => { const part = s.part && (s.part[lang] ?? s.part.en); return part || s.name; };

// A monster's drop table: an item per row, a rank per column, the chance per draw (and the quantity).
function DropTable({ wiki, lang, lists, onOpen }: { wiki: WikiData; lang: string; lists: DropLists; onOpen: OpenItem }) {
  const columns = shownColumns(wiki, lists);
  const items: number[] = [];
  for (const c of columns) for (const r of lists?.[c] ?? []) if (!items.includes(r[0])) items.push(r[0]);
  const cell: CSSProperties = { padding: '4px 10px', textAlign: 'right', whiteSpace: 'nowrap' };
  return (
    <table style={{ borderCollapse: 'collapse', fontSize: 14 }}>
      <thead><tr><th />{columns.map((c) => <th key={c} className="muted" style={{ ...cell, fontWeight: 500 }}>{columnName(wiki, c)}</th>)}</tr></thead>
      <tbody>
        {items.map((item) => (
          <tr key={item}>
            <td style={{ padding: '4px 10px 4px 0' }}><ItemLink wiki={wiki} id={item} lang={lang} onOpen={onOpen} /></td>
            {columns.map((c) => {
              const r = dropLines(wiki, lists?.[c], item);
              return <td key={c} style={cell} className={r.length ? undefined : 'muted'}>{r.length ? r.map(percent).join(', ') : '—'}</td>;
            })}
          </tr>
        ))}
      </tbody>
    </table>
  );
}

// A monster's page: its carves, capture and part break rewards, per rank.
function MonsterPage({ wiki, lang, id, onOpen, onQuest, onBack, backLabel }: { wiki: WikiData; lang: string; id: number; onOpen: OpenItem; onQuest: OpenQuest; onBack: () => void; backLabel: string }) {
  const t = (text: WikiText | undefined) => (text ? text[lang] ?? text.en ?? '' : '');
  const m = wiki.monsters?.find((x) => x.id === id);
  const d = wiki.monsterDrops?.find((x) => x.monster === id);
  const heading: CSSProperties = { margin: '18px 0 8px', fontSize: 12, fontWeight: 600, textTransform: 'uppercase', letterSpacing: '0.06em' };
  const sources = d ? dropSources(wiki, d) : [];
  // The quests it is in (a quest's rank is its rewards' column), by rank then stars.
  const quests = (wiki.questMonsters ?? []).flatMap((qm) => {
    const main = qm.monsters.includes(id), chance = qm.intruders?.find((x) => x[0] === id)?.[1];
    if (!main && chance === undefined) return [];
    const q = wiki.quests?.find((x) => x.id === qm.id);
    const column = wiki.questRewards?.find((x) => x.id === qm.id)?.column;
    return q ? [{ id: q.id, name: (q.text[lang] ?? q.text.en)?.name ?? `#${q.id}`, level: q.level, levelText: levelName(wiki, questGroup(wiki, q), q.level, 'Lv'), map: t(q.mapName), column, others: qm.monsters.filter((x) => x !== id), chance: main ? undefined : chance }] : [];
  }).sort((a, b) => (columnOrder(wiki, a.column) - columnOrder(wiki, b.column)) || a.level - b.level || a.id - b.id);
  const cell: CSSProperties = { padding: '3px 14px 3px 0', verticalAlign: 'top' };
  return (
    <div className="glass" style={{ padding: 20, fontSize: 14 }}>
      <button className="ghost mid" onClick={onBack}>← {backLabel}</button>
      <div style={{ display: 'flex', alignItems: 'center', gap: 14, marginTop: 16 }}>
        <MonsterIcon wiki={wiki} id={id} scale={2} />
        <div>
          <div style={{ fontSize: 20, fontWeight: 600 }}>{monsterName(wiki, id, lang)}</div>
          {m?.kind && <div className="muted" style={{ marginTop: 2 }}>{t(m.kind)}</div>}
          {m?.weakness && <div style={{ marginTop: 2 }}>{weaknessText(m.weakness)}</div>}
          {wiki.monsterIcons && iconSpecies(wiki, id) && <div className="muted" style={{ marginTop: 2, fontSize: 12 }}>The game has no icon of its own for it: {t(iconSpecies(wiki, id)!.name)}'s icon.</div>}
        </div>
      </div>
      {m?.notes?.map((n, k) => <p key={k} style={{ maxWidth: 640, lineHeight: 1.5, margin: '12px 0 0' }}>{t(n)}</p>)}
      {wiki.questMonsters && <div className="muted" style={heading}>Quests</div>}
      {quests.length ? (
        <table style={{ borderCollapse: 'collapse', fontSize: 14 }}>
          <tbody>
            {quests.map((q) => (
              <tr key={q.id}>
                <td style={cell}><button type="button" style={linkStyle} onClick={() => onQuest(q.id)}>{q.name}</button>{q.others.length > 0 && <span className="muted"> · with {q.others.map((o) => monsterName(wiki, o, lang)).join(', ')}</span>}{q.chance !== undefined && <span className="muted"> · may appear, {q.chance}%</span>}</td>
                <td className="muted" style={{ ...cell, whiteSpace: 'nowrap' }}>{columnName(wiki, q.column)}</td>
                <td className="muted" style={{ ...cell, whiteSpace: 'nowrap' }}>{q.levelText}</td>
                <td className="muted" style={{ ...cell, paddingRight: 0, whiteSpace: 'nowrap' }}>{q.map}</td>
              </tr>
            ))}
          </tbody>
        </table>
      ) : wiki.questMonsters && <p className="muted">In no quest.</p>}
      {sources.length ? sources.map((s) => (
        <div key={s.key}>
          <div className="muted" style={heading}>{sourceName(s, lang)}{s.note && <span style={{ textTransform: 'none', letterSpacing: 0, fontWeight: 400 }}> · {s.note}</span>}</div>
          <DropTable wiki={wiki} lang={lang} lists={s.lists} onOpen={onOpen} />
        </div>
      )) : wiki.monsterDrops && <p className="muted">No carves or rewards for this monster.</p>}
      {sources.length > 0 && (
        <p className="muted" style={{ fontSize: 12, marginTop: 16, maxWidth: 640 }}>
          Each percentage is the chance per draw: a carve draws once, a capture or a part break draws once per reward.
          {sources.some((s) => s.key.startsWith('part') && !s.part) && (sources.some((s) => s.part) ? ' The game\u2019s text names only some of the parts.' : ' The game does not name the parts.')}
        </p>
      )}
    </div>
  );
}

// A quest's page: what the game's quest board shows (client, description, goal, failure conditions, the two lines of
// main monsters), its numbers, its large monsters and its rewards.
function QuestPage({ wiki, lang, id, onOpen, onMonster, onBack, backLabel }: { wiki: WikiData; lang: string; id: number; onOpen: OpenItem; onMonster: OpenMonster; onBack: () => void; backLabel: string }) {
  const t = (text: WikiText | undefined) => (text ? text[lang] ?? text.en ?? '' : '');
  const q = uniqueQuests(wiki).find((x) => x.id === id);
  if (!q) return <div className="glass muted" style={{ padding: 20 }}>Quest #{id} is not in this copy. <button className="ghost mid" onClick={onBack}>{backLabel}</button></div>;
  const text = q.text[lang] ?? q.text.en ?? { name: `#${id}`, goal: '' };
  const lines = (s?: string) => (s ?? '').split('\n').map((x) => x.trim()).filter(Boolean);
  const heading: CSSProperties = { margin: '18px 0 8px', fontSize: 12, fontWeight: 600, textTransform: 'uppercase', letterSpacing: '0.06em' };
  const rewards = wiki.questRewards?.find((x) => x.id === id);
  const large = wiki.questMonsters?.find((x) => x.id === id)?.monsters ?? [];
  const intruders = wiki.questMonsters?.find((x) => x.id === id)?.intruders ?? [];
  const group = questGroups(wiki).find((g) => g.id === questGroup(wiki, q))?.label ?? '';
  const numbers = facts([
    ['Group', `${group} · ${levelName(wiki, questGroup(wiki, q), q.level, 'Level')}`], ['Map', t(q.mapName) || '—'], ['Time', q.minutes === undefined ? undefined : `${q.minutes} min`],
    ['Fee', q.fee === undefined ? undefined : zenny(q.fee)], ['Reward', q.reward === undefined ? undefined : zenny(q.reward)],
    ['Rewards for', rewards?.column === undefined ? undefined : columnName(wiki, rewards.column) || `Column ${rewards.column}`],
  ]);
  return (
    <div className="glass" style={{ padding: 20, fontSize: 14 }}>
      <button className="ghost mid" onClick={onBack}>← {backLabel}</button>
      <div style={{ fontSize: 20, fontWeight: 600, marginTop: 16 }}>{text.name}{q.keyQuest === true && hasKeyQuestInfo(wiki) && <KeyQuestBadge />}</div>
      {text.client && <div className="muted" style={{ marginTop: 2 }}>Client: {text.client}</div>}
      {text.description && <p style={{ maxWidth: 640, lineHeight: 1.5, margin: '12px 0 0' }}>{joinLines(text.description, lang)}</p>}
      <dl style={{ display: 'grid', gridTemplateColumns: 'auto 1fr', gap: '4px 18px', margin: '16px 0 0' }}>
        <dt className="muted">Goal</dt><dd style={{ margin: 0 }}>{joinLines(text.goal, lang)}</dd>
        {text.subGoal && <><dt className="muted">Sub-quest</dt><dd style={{ margin: 0 }}>{joinLines(text.subGoal, lang)}</dd></>}
        {text.failure && <><dt className="muted">Failure</dt><dd style={{ margin: 0 }}>{lines(text.failure).join(' · ')}</dd></>}
        {numbers.map(([k, v]) => <Fragment key={k}><dt className="muted">{k}</dt><dd style={{ margin: 0 }}>{v}</dd></Fragment>)}
      </dl>
      {(text.monsters !== undefined || large.length > 0) && <div className="muted" style={heading}>Main monsters</div>}
      {text.monsters !== undefined && (lines(text.monsters).length ? lines(text.monsters).map((l, n) => <div key={n}>{l}</div>) : <div className="muted">None.</div>)}
      {large.length > 0 && (
        <div style={{ display: 'flex', flexWrap: 'wrap', gap: 14, marginTop: 10 }}>
          {large.map((m) => (
            <span key={m} style={{ display: 'inline-flex', alignItems: 'center', gap: 8 }}>
              <MonsterIcon wiki={wiki} id={m} scale={0.75} />
              <button type="button" style={linkStyle} onClick={() => onMonster(m)}>{monsterName(wiki, m, lang)}</button>
            </span>
          ))}
        </div>
      )}
      {intruders.length > 0 && (
        <>
          <div className="muted" style={heading}>May also appear</div>
          <div style={{ display: 'flex', flexWrap: 'wrap', gap: 14 }}>
            {intruders.map(([m, chance], n) => (
              <span key={n} style={{ display: 'inline-flex', alignItems: 'center', gap: 8 }}>
                <MonsterIcon wiki={wiki} id={m} scale={0.75} />
                <span><button type="button" style={linkStyle} onClick={() => onMonster(m)}>{monsterName(wiki, m, lang)}</button> <span className="muted">{chance}%</span></span>
              </span>
            ))}
          </div>
        </>
      )}
      {(rewards?.lists ?? []).map((l, n) => (
        <div key={n}>
          <div className="muted" style={heading}>{rewardTitles[rewardKind(l)]}</div>
          <table style={{ borderCollapse: 'collapse', fontSize: 14 }}>
            <tbody>
              {[...l.items].sort((a, b) => b[1] - a[1]).map((r, k) => (
                <tr key={k}>
                  <td style={{ padding: '3px 14px 3px 0' }}><ItemLink wiki={wiki} id={r[0]} lang={lang} onOpen={onOpen} /></td>
                  <td className="muted" style={{ padding: '3px 14px 3px 0', whiteSpace: 'nowrap' }}>×{r[2]}</td>
                  <td style={{ padding: '3px 0', textAlign: 'right', whiteSpace: 'nowrap' }}>{r[1]}%</td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      ))}
      {rewards && rewards.lists.length > 0 && <p className="muted" style={{ fontSize: 12, marginTop: 10 }}>The chance per reward the quest draws.</p>}
      {wiki.questRewards && !rewards && <p className="muted" style={{ marginTop: 16 }}>No reward list for this quest.</p>}
    </div>
  );
}

// An item's page: its icon, description and numbers, who sells it and where it is found, what it combines into.
// Armor sets. The game has none: it lists each piece on its own. The launcher puts together the pieces of one rarity
// with the same resistances (a set's pieces share them), then, when that leaves several pieces for one part, the pieces
// whose names start alike, the n-th piece of each part (by number) making the n-th set. A game that numbers its sets
// (a piece's `set`) needs none of it.
type Armor = NonNullable<WikiData['armor']>[number];
type ArmorSet = { index: number; pieces: number[]; rarity: number; kind: 'Blademaster' | 'Gunner' | 'Both' };
const armorSlots = ['head', 'chest', 'arms', 'waist', 'legs'];
const slotNames: Record<string, string> = { head: 'Head', chest: 'Chest', arms: 'Arms', waist: 'Waist', legs: 'Legs' };
const resistanceNames: [string, string][] = [['fire', 'Fire'], ['water', 'Water'], ['thunder', 'Thunder'], ['ice', 'Ice'], ['dragon', 'Dragon']];
const setCache = new WeakMap<WikiData, ArmorSet[]>();
function armorSets(wiki: WikiData): ArmorSet[] {
  const cached = setCache.get(wiki);
  if (cached) return cached;
  const armor = wiki.armor ?? [];
  const reference = (a: Armor) => a.name.en ?? Object.values(a.name)[0] ?? '';
  const groups = new Map<string, number[]>();
  armor.forEach((a, n) => {
    const key = a.set !== undefined ? `set ${a.set}` : [a.rarity, ...resistanceNames.map(([k]) => a.resistances?.[k] ?? 0)].join(',');
    groups.set(key, [...(groups.get(key) ?? []), n]);
  });
  const sets: number[][] = [];
  const split = (list: number[]) => {
    const bySlot = armorSlots.map((s) => list.filter((n) => armor[n].slot === s).sort((x, y) => armor[x].id - armor[y].id));
    const count = Math.max(...bySlot.map((l) => l.length));
    for (let k = 0; k < count; ++k) sets.push(bySlot.flatMap((l) => (k < l.length ? [l[k]] : [])));
  };
  for (const list of groups.values()) {
    if (armor[list[0]].set !== undefined) { split(list); continue; }
    const counts = armorSlots.map((s) => list.filter((n) => armor[n].slot === s).length).filter((c) => c);
    if (counts.every((c) => c === counts[0])) { split(list); continue; }
    const byName = new Map<string, number[]>();
    for (const n of list) {
      // The first letters; a name without Latin letters (the Japanese text) by its first two characters.
      const name = reference(armor[n]);
      const key = name.toLowerCase().replace(/[^a-z]/g, '').slice(0, 5) || name.replace(/\s/g, '').slice(0, 2);
      byName.set(key, [...(byName.get(key) ?? []), n]);
    }
    for (const part of byName.values()) split(part);
  }
  const out = sets.map((pieces) => {
    const p = pieces.map((n) => armor[n]);
    const kind: ArmorSet['kind'] = p.some((a) => a.blademaster && !a.gunner) ? 'Blademaster' : p.some((a) => a.gunner && !a.blademaster) ? 'Gunner' : 'Both';
    return { index: 0, pieces, rarity: Math.max(...p.map((a) => a.rarity ?? 0)), kind };
  }).sort((a, b) => a.rarity - b.rarity || Math.min(...a.pieces) - Math.min(...b.pieces));
  out.forEach((s, n) => { s.index = n; });
  setCache.set(wiki, out);
  return out;
}
// The game's text broken in lines for its boxes, as one line: with spaces, or as it is in Japanese (no spaces between
// words).
function joinLines(text: string | undefined, lang: string, separator = ' '): string {
  const lines = (text ?? '').split('\n').map((x) => x.trim()).filter(Boolean);
  return lines.join(lang === 'ja' && separator === ' ' ? '' : separator);
}
// A set's name: the words of its first piece's name that most pieces' names have, else the first piece's name. The
// game shortens long names ("RathalosSoulLeggings"), so a word counts when it is in a name with its spaces removed (a
// one-letter word, a suffix such as "U", when that name ends with it).
function setName(wiki: WikiData, set: ArmorSet, lang: string): string {
  const names = set.pieces.map((n) => { const a = wiki.armor![n]; return a.name[lang] ?? a.name.en ?? ''; });
  if (names.length < 2) return names[0] ?? '';
  // Without spaces (the Japanese text), the longest start most of the pieces share, and the grade letter they end with
  // ("レウスヘルムＳ", "レウスメイルＳ"...: "レウスＳ"), up to a bracket ("夜叉【御面】", "夜叉【御手】"...: "夜叉").
  if (!names.some((n) => /\s/.test(n))) {
    const need = Math.ceil(names.length * 0.6);
    let start = '';
    for (const base of names)
      for (let n = base.length; n > start.length; --n)
        if (names.filter((x) => x.startsWith(base.slice(0, n))).length >= need) { start = base.slice(0, n); break; }
    start = start.replace(/[【（(].*$/, '').replace(/・+$/, '');
    const grade = /[Ａ-Ｚａ-ｚ０-９A-Za-z0-9改真]+$/.exec(names[0])?.[0] ?? '';
    const ending = grade && names.filter((x) => x.endsWith(grade)).length >= need && !start.endsWith(grade) ? grade : '';
    return start ? start + ending : names[0];
  }
  const has = (name: string, w: string) => {
    const flat = name.replace(/\s+/g, '').toLowerCase(), word = w.toLowerCase();
    return name.split(/\s+/).includes(w) || (word.length > 1 ? flat.includes(word) : flat.endsWith(word));
  };
  const words = names[0].split(/\s+/).filter((w) => w && names.filter((x) => has(x, w)).length >= Math.ceil(names.length * 0.6));
  return words.length ? words.join(' ') : names[0];
}
// A tree's points from pieces; a piece with Torso Inc (gameOf().torso) counts the chest's points once more.
function skillTotals(pieces: Armor[], torso: number | undefined): Map<number, number> {
  const totals = new Map<number, number>();
  const add = (tree: number, points: number) => totals.set(tree, (totals.get(tree) ?? 0) + points);
  const chest = pieces.find((a) => a.slot === 'chest');
  for (const a of pieces) {
    for (const s of a.skills) if (s.tree !== torso) add(s.tree, s.points);
    if (chest && a !== chest && a.skills.some((s) => s.tree === torso)) for (const s of chest.skills) if (s.tree !== torso) add(s.tree, s.points);
  }
  return totals;
}
// The skill a tree's total gives, if any.
function activeSkill(wiki: WikiData, tree: number, total: number): number | undefined {
  const list = wiki.skillTrees?.find((t) => t.id === tree)?.skills ?? [];
  const up = list.filter((s) => s.points > 0).find((s) => total >= s.points);
  if (up) return up.skill;
  return [...list.filter((s) => s.points < 0)].reverse().find((s) => total <= s.points)?.skill;
}
function TreeSkills({ wiki, lang, tree }: { wiki: WikiData; lang: string; tree: number }) {
  const t = (text: WikiText | undefined) => (text ? text[lang] ?? text.en ?? '' : '');
  const list = wiki.skillTrees?.find((x) => x.id === tree)?.skills ?? [];
  if (!list.length) return <span className="muted">—</span>;
  return <span>{list.map((s) => `${s.points > 0 ? '+' : ''}${s.points} ${t(wiki.skills?.find((k) => k.id === s.skill)?.name)}`).join(' · ')}</span>;
}
const treeName = (wiki: WikiData, tree: number, lang: string) => { const n = wiki.skillTrees?.find((x) => x.id === tree)?.name; return (n && (n[lang] ?? n.en)) || `Tree #${tree}`; };
const skillName = (wiki: WikiData, skill: number, lang: string) => { const n = wiki.skills?.find((x) => x.id === skill)?.name; return (n && (n[lang] ?? n.en)) || `Skill #${skill}`; };
const signed = (n: number) => (n > 0 ? `+${n}` : `${n}`);
const heading: CSSProperties = { margin: '18px 0 8px', fontSize: 12, fontWeight: 600, textTransform: 'uppercase', letterSpacing: '0.06em' };
const cell: CSSProperties = { padding: '4px 14px 4px 0', verticalAlign: 'top' };

// A set: its pieces, what they make together (defense, resistances, price, materials) and its skills when all is worn.
function ArmorSetPage({ wiki, lang, index, onOpen, onPiece, onBack, backLabel }: { wiki: WikiData; lang: string; index: number; onOpen: OpenItem; onPiece: (n: number) => void; onBack: () => void; backLabel: string }) {
  const set = armorSets(wiki)[index];
  if (!set) return <div className="glass muted" style={{ padding: 20 }}>This set is not in this copy. <button className="ghost mid" onClick={onBack}>{backLabel}</button></div>;
  const t = (text: WikiText | undefined) => (text ? text[lang] ?? text.en ?? '' : '');
  const pieces = set.pieces.map((n) => wiki.armor![n]);
  const torso = gameOf(wiki).torso;
  const totals = skillTotals(pieces, torso?.tree);
  const trees = [...totals.entries()].filter(([tree, p]) => tree && p).sort((a, b) => b[1] - a[1]);
  const active = trees.flatMap(([tree, p]) => { const s = activeSkill(wiki, tree, p); return s === undefined ? [] : [{ tree, points: p, skill: s }]; });
  const skillAbout = (id: number) => { const text = joinLines(t(wiki.skills?.find((s) => s.id === id)?.description), lang); return text && ` · ${text}`; };
  const doubled = torso && pieces.some((a) => a.skills.some((s) => s.tree === torso.tree));
  const materials = new Map<number, number>();
  for (const a of pieces) for (const m of a.create?.[0] ?? []) materials.set(m.item, (materials.get(m.item) ?? 0) + m.quantity);
  // Nothing when no piece has it.
  const sum = (f: (a: Armor) => number | undefined) => (pieces.some((a) => f(a) !== undefined) ? pieces.reduce((n, a) => n + (f(a) ?? 0), 0) : undefined);
  const colour = wiki.rarityColors?.[set.rarity - 1];
  const genders = pieces.every((a) => a.male && !a.female) ? 'Male only' : pieces.every((a) => a.female && !a.male) ? 'Female only' : 'Both';
  const numbers = facts([
    ['Class', set.kind === 'Both' ? 'Blademaster and Gunner' : set.kind], ['Gender', genders], ['Rarity', <span style={{ color: colour }}>{set.rarity}</span>],
    ['Pieces', `${pieces.length} of 5`], ['Defense', sum((a) => a.defense)],
    ...resistanceNames.map(([k, label]) => { const n = sum((a) => a.resistances?.[k]); return [`${label} res.`, n === undefined ? undefined : signed(n)] as [string, ReactNode]; }),
    ['Slots', pieces.some((a) => a.slots !== undefined) ? pieces.map((a) => a.slots ?? 0).join(' / ') : undefined],
    ['Price', sum((a) => a.price) === undefined ? undefined : zenny(sum((a) => a.price))],
  ]);
  return (
    <div className="glass" style={{ padding: 20, fontSize: 14 }}>
      <button className="ghost mid" onClick={onBack}>← {backLabel}</button>
      <div style={{ fontSize: 20, fontWeight: 600, marginTop: 16, color: colour }}>{setName(wiki, set, lang)}</div>
      <div className="muted" style={{ marginTop: 2 }}>{set.kind === 'Both' ? 'Armor set' : `${set.kind} armor set`}</div>
      <WishButtons>
        <WishButton wishes={pieces.map((a): Wish => ({ type: 'piece', kind: a.slot, id: a.id, name: t(a.name) }))}>All pieces to the wishlist</WishButton>
        <WishButton wishes={pieces.flatMap((a) => (a.create?.[0]?.length ? [materialsWish(wiki, lang, { kind: a.slot, id: a.id, name: t(a.name) }, 'create0', a.create[0])] : []))}>Materials for the whole set</WishButton>
      </WishButtons>
      <div className="muted" style={heading}>Pieces</div>
      <table style={{ borderCollapse: 'collapse' }}>
        <thead><tr className="muted">{['Part', 'Piece', 'Defense', 'Slots', 'Skills', 'Price'].map((h) => <th key={h} style={{ ...cell, textAlign: 'left', fontWeight: 500 }}>{h}</th>)}</tr></thead>
        <tbody>
          {set.pieces.map((n) => { const a = wiki.armor![n]; return (
            <tr key={a.uid}>
              <td className="muted" style={cell}>{slotNames[a.slot] ?? a.slot}</td>
              <td style={cell}><button type="button" style={linkStyle} onClick={() => onPiece(n)}>{t(a.name)}</button></td>
              <td style={cell}>{a.defense ?? '—'}</td>
              <td style={cell}>{slotsText(a.slots) ?? '—'}</td>
              <td style={cell}>{a.skills.map((s) => `${treeName(wiki, s.tree, lang)} ${signed(s.points)}`).join(', ') || '—'}</td>
              <td style={{ ...cell, whiteSpace: 'nowrap' }}>{zenny(a.price) || '—'}</td>
            </tr>
          ); })}
        </tbody>
      </table>
      <div className="muted" style={heading}>When all is worn</div>
      <dl style={{ display: 'grid', gridTemplateColumns: 'auto 1fr', gap: '4px 18px', margin: 0 }}>
        {numbers.map(([k, v]) => <Fragment key={k}><dt className="muted">{k}</dt><dd style={{ margin: 0 }}>{v}</dd></Fragment>)}
      </dl>
      <div className="muted" style={heading}>Skills</div>
      {active.length ? active.map((s) => <div key={s.tree} style={{ fontWeight: 600 }}>{skillName(wiki, s.skill, lang)} <span className="muted" style={{ fontWeight: 400 }}>({treeName(wiki, s.tree, lang)} {signed(s.points)}){skillAbout(s.skill)}</span></div>)
        : <div className="muted">The set alone activates no skill.</div>}
      <div className="muted" style={heading}>Skill points</div>
      <table style={{ borderCollapse: 'collapse' }}>
        <tbody>
          {trees.map(([tree, p]) => (
            <tr key={tree}>
              <td style={cell}>{treeName(wiki, tree, lang)}</td>
              <td style={{ ...cell, textAlign: 'right', fontVariantNumeric: 'tabular-nums' }}>{signed(p)}</td>
              <td className="muted" style={cell}><TreeSkills wiki={wiki} lang={lang} tree={tree} /></td>
            </tr>
          ))}
        </tbody>
      </table>
      {doubled && <p className="muted" style={{ fontSize: 12 }}>{torso.name}: that piece counts the chest's skill points once more (included above).</p>}
      {materials.size > 0 && (
        <>
          <div className="muted" style={heading}>Materials for the whole set</div>
          {[...materials.entries()].map(([item, q]) => <div key={item}><ItemLink wiki={wiki} id={item} lang={lang} onOpen={onOpen}> ×{q}</ItemLink></div>)}
        </>
      )}
    </div>
  );
}

// A piece of armor: its numbers, its skill points and what they lead to, its recipes and its set.
function ArmorPage({ wiki, lang, index, onOpen, onSet, onBack, backLabel }: { wiki: WikiData; lang: string; index: number; onOpen: OpenItem; onSet: (n: number) => void; onBack: () => void; backLabel: string }) {
  const a = wiki.armor?.[index];
  if (!a) return <div className="glass muted" style={{ padding: 20 }}>This piece is not in this copy. <button className="ghost mid" onClick={onBack}>{backLabel}</button></div>;
  const t = (text: WikiText | undefined) => (text ? text[lang] ?? text.en ?? '' : '');
  const piece = { kind: a.slot, id: a.id, name: t(a.name) };
  const set = armorSets(wiki).find((s) => s.pieces.includes(index));
  const colour = wiki.rarityColors?.[a.rarity - 1];
  const who = a.blademaster && a.gunner ? 'Blademaster and Gunner' : a.blademaster ? 'Blademaster' : 'Gunner';
  const gender = a.male && a.female ? 'Both' : a.male ? 'Male' : 'Female';
  const numbers = facts([
    ['Part', slotNames[a.slot] ?? a.slot], ['Class', who], ['Gender', gender], ['Rarity', <span style={{ color: colour }}>{a.rarity}</span>],
    ['Defense', a.defense], ['Slots', slotsText(a.slots)],
    ...resistanceNames.map(([k, label]) => { const n = a.resistances?.[k]; return [`${label} res.`, n === undefined ? undefined : signed(n)] as [string, ReactNode]; }),
    ['Price', a.price === undefined ? undefined : zenny(a.price)],
  ]);
  return (
    <div className="glass" style={{ padding: 20, fontSize: 14 }}>
      <button className="ghost mid" onClick={onBack}>← {backLabel}</button>
      <div style={{ fontSize: 20, fontWeight: 600, marginTop: 16, color: colour }}>{t(a.name)}</div>
      {set && <div style={{ marginTop: 4 }}><span className="muted">Set: </span><button type="button" style={linkStyle} onClick={() => onSet(set.index)}>{setName(wiki, set, lang)}</button></div>}
      <WishButtons>
        <WishButton wishes={[{ type: 'piece', ...piece }]}>Add to wishlist</WishButton>
        {(a.create ?? []).map((list, n, all) => list.length > 0 && <WishButton key={n} wishes={[materialsWish(wiki, lang, piece, `create${n}`, list)]}>{all.length > 1 ? `Materials (${n + 1})` : 'Materials'}</WishButton>)}
      </WishButtons>
      {t(a.description) && <p style={{ margin: '12px 0 0', maxWidth: 640 }}>{joinLines(t(a.description), lang)}</p>}
      <dl style={{ display: 'grid', gridTemplateColumns: 'auto 1fr', gap: '4px 18px', margin: '16px 0 0' }}>
        {numbers.map(([k, v]) => <Fragment key={k}><dt className="muted">{k}</dt><dd style={{ margin: 0 }}>{v}</dd></Fragment>)}
      </dl>
      <div className="muted" style={heading}>Skill points</div>
      {a.skills.length ? (
        <table style={{ borderCollapse: 'collapse' }}>
          <tbody>
            {a.skills.map((s) => (
              <tr key={s.tree}>
                <td style={cell}>{treeName(wiki, s.tree, lang)}</td>
                <td style={{ ...cell, textAlign: 'right' }}>{signed(s.points)}</td>
                <td className="muted" style={cell}>{s.tree === gameOf(wiki).torso?.tree ? 'Counts the chest\u2019s skill points once more' : <TreeSkills wiki={wiki} lang={lang} tree={s.tree} />}</td>
              </tr>
            ))}
          </tbody>
        </table>
      ) : <div className="muted">None.</div>}
      {(a.create ?? []).map((list, n) => (
        <div key={n}>
          <div className="muted" style={heading}>{(a.create?.length ?? 0) > 1 ? `Create (${n + 1})` : 'Create'}</div>
          {list.map((m, k) => <div key={k}><ItemLink wiki={wiki} id={m.item} lang={lang} onOpen={onOpen}> ×{m.quantity}</ItemLink></div>)}
        </div>
      ))}
    </div>
  );
}

// On a decoration's page: its slots and skill points, what the trees give, and its recipe.
// What a decoration is made of: a list per recipe; none for another item.
function decorationRecipes(wiki: WikiData, item: number): WikiMaterial[][] {
  const d = wiki.decorations?.find((x) => x.item === item);
  return d?.create ?? (d?.materials?.length ? [d.materials] : []);
}

function DecorationInfo({ wiki, lang, item, onOpen }: { wiki: WikiData; lang: string; item: number; onOpen: OpenItem }) {
  const d = wiki.decorations?.find((x) => x.item === item);
  if (!d) return null;
  return (
    <>
      <div className="muted" style={heading}>Decoration</div>
      <div style={{ marginBottom: 6 }}><span className="muted">Slots needed </span>{slotsText(d.slots) ?? '—'}</div>
      <table style={{ borderCollapse: 'collapse' }}>
        <tbody>
          {d.skills.map((s) => (
            <tr key={s.tree}>
              <td style={cell}>{treeName(wiki, s.tree, lang)}</td>
              <td style={{ ...cell, textAlign: 'right' }}>{signed(s.points)}</td>
              <td className="muted" style={cell}><TreeSkills wiki={wiki} lang={lang} tree={s.tree} /></td>
            </tr>
          ))}
        </tbody>
      </table>
      {decorationRecipes(wiki, item).map((list, n, all) => (
        <Fragment key={n}>
          <div className="muted" style={heading}>{all.length > 1 ? `Make it (${n + 1})` : 'Make it'}</div>
          {list.map((m, k) => <div key={k}><ItemLink wiki={wiki} id={m.item} lang={lang} onOpen={onOpen}> ×{m.quantity}</ItemLink></div>)}
        </Fragment>
      ))}
    </>
  );
}

function ItemPage({ wiki, lang, id, onOpen, onMonster, onQuest, onBack, backLabel }: { wiki: WikiData; lang: string; id: number; onOpen: OpenItem; onMonster: OpenMonster; onQuest: OpenQuest; onBack: () => void; backLabel: string }) {
  const [allRewards, setAllRewards] = useState(false);
  const t = (text: WikiText | undefined) => (text ? text[lang] ?? text.en ?? '' : '');
  const i = wiki.items?.find((x) => x.id === id);
  const heading: CSSProperties = { margin: '18px 0 8px', fontSize: 12, fontWeight: 600, textTransform: 'uppercase', letterSpacing: '0.06em' };
  const box: CSSProperties = { padding: '10px 14px', borderRadius: 10, background: 'rgba(127,127,127,0.08)', display: 'flex', flexDirection: 'column', gap: 2 };
  if (!i) return <div className="glass muted" style={{ padding: 20 }}>Item #{id} is not in this copy. <button className="ghost mid" onClick={onBack}>{backLabel}</button></div>;
  const sold = (wiki.shops ?? []).flatMap((shop) => {
    const at = having(shop.stock, id);
    if (!at.length && !shop.special?.includes(id)) return [];
    return [{ key: shop.id, ...shopFacts(wiki, shop.id, i, at, shop.stock.length) }];
  });
  const levels = (at: number[], of: number) => `${at.length === 1 ? 'Level' : 'Levels'} ${stages(at)} of ${of}`;
  const found: { key: string; name: ReactNode; what: ReactNode; note?: string }[] = [];
  // Monsters: per drop source, the ranks that give it.
  for (const d of wiki.monsterDrops ?? []) {
    const name = monsterName(wiki, d.monster, lang);
    for (const s of dropSources(wiki, d)) {
      const at = shownColumns(wiki, s.lists).flatMap((c) => {
        const r = dropLines(wiki, s.lists?.[c], id);
        return r.length ? [`${columnName(wiki, c)} ${r.map(percent).join(', ')}`] : [];
      });
      if (at.length)
        found.push({
          key: `d${d.monster}${s.key}`,
          name: <span><button type="button" style={linkStyle} onClick={() => onMonster(d.monster)} title={`Open ${name}`}>{name}</button> · {sourceName(s, lang)}</span>,
          what: at.join(' · '),
        });
    }
  }
  // Quests: per place (day and night together), its ranks.
  const game = gameOf(wiki);
  const places = new Map<string, Set<string>>();
  for (const g of wiki.gathering ?? []) {
    if (!g.items.includes(id)) continue;
    const map = game.dayMap?.[g.map] ?? g.map;
    const named = (wiki.gathering ?? []).find((x) => x.map === map)?.mapName ?? g.mapName;
    const name = game.places?.[map] ?? (t(named).replace(/\s*\((Day|Night|Nght)\)$/, '') || `Map ${map}`);
    places.set(name, (places.get(name) ?? new Set<string>()).add(g.rank));
  }
  for (const [name, ranks] of places)
    found.push({ key: `q${name}`, name, what: [...new Set(['low', 'high', 'g', ...ranks])].filter((r) => ranks.has(r)).map(rankName).join(' · '), note: 'Gathering points in quests' });
  const farm = wiki.farm, at = game.farm;
  const note = 'The level follows your progress in the game';
  const mining = having(farm?.mining, id), bugs = having(farm?.bugs, id);
  if (at && mining.length) found.push({ key: 'mining', name: `${at.name} · ${at.mining}`, what: levels(mining, farm?.mining?.length ?? 0), note });
  if (at && bugs.length) found.push({ key: 'bugs', name: `${at.name} · ${at.bugs}`, what: levels(bugs, farm?.bugs?.length ?? 0), note });
  if (at && farm?.fishing?.includes(id)) found.push({ key: 'fishing', name: `${at.name} · ${at.fishing}`, what: 'Any catch' });
  if (at && farm?.fields?.any?.includes(id)) found.push({ key: 'field', name: `${at.name} · ${at.fields}`, what: 'Any harvest' });
  for (const s of farm?.fields?.seeds ?? [])
    if (at && s.items.includes(id))
      found.push({ key: `seed${s.seed}`, name: `${at.name} · ${at.fields}`, what: <span style={{ display: 'flex', alignItems: 'center', gap: 6 }}>Planted with <ItemLink wiki={wiki} id={s.seed} lang={lang} onOpen={onOpen} /></span> });
  (farm?.trenya ?? []).forEach((trips, n) => {
    const kinds = having(trips, id);
    if (at && kinds.length) found.push({ key: `trenya${n}`, name: `${at.boat} · ${at.boatPlaces[n] ?? `Destination ${n + 1}`}`, what: `${kinds.length === 1 ? 'Trip kind' : 'Trip kinds'} ${stages(kinds)} of ${trips.length}` });
  });
  // Quest rewards: per quest list holding the item, its chance; the likeliest first.
  const questName = (qid: number) => {
    const q = wiki.quests?.find((x) => x.id === qid);
    return (q && (q.text[lang]?.name ?? q.text.en?.name)) || `Quest #${qid}`;
  };
  const rewards = (wiki.questRewards ?? []).flatMap((q) => q.lists.flatMap((l) => {
    return dropLines(wiki, l.items, id).map((record) => ({ id: q.id, name: questName(q.id), rank: columnName(wiki, q.column), kind: rewardKind(l), record }));
  })).sort((a, b) => b.record[1] - a.record[1]);
  const combos = combinations(wiki);
  const madeBy = combos.filter((c) => c.result === id);
  const usedIn = combos.filter((c) => c.result !== undefined && (c.a === id || c.b === id || c.c === id));
  const combo = (c: Combination, showResult: boolean) => (
    <div key={c.key} style={{ display: 'flex', flexWrap: 'wrap', alignItems: 'center', gap: 8, padding: '3px 0' }}>
      <ItemLink wiki={wiki} id={c.a} lang={lang} onOpen={onOpen} /> + <ItemLink wiki={wiki} id={c.b} lang={lang} onOpen={onOpen} />
      {c.c !== undefined && <>+ <ItemLink wiki={wiki} id={c.c} lang={lang} onOpen={onOpen} /></>}
      {showResult && c.result !== undefined && <>→ <ItemLink wiki={wiki} id={c.result} lang={lang} onOpen={onOpen} /></>}
      {c.rate !== undefined && <span className="muted">{c.rate}%{makes(c)}</span>}
    </div>
  );
  const price = (n: number | undefined) => (n === undefined ? undefined : n ? zenny(n) : '—');
  const stats = facts([['Rarity', i.rarity], ['Carry', carry(wiki, i)], ['Buy', price(i.buy)], ['Sell', price(i.sell)]]);
  const searched = wiki.monsterDrops || wiki.gathering || farm;
  return (
    <div className="glass" style={{ padding: 20, fontSize: 14 }}>
      <button className="ghost mid" onClick={onBack}>← {backLabel}</button>
      <div style={{ display: 'flex', alignItems: 'center', gap: 16, marginTop: 16 }}>
        <SheetIcon icons={wiki.itemIcons} sprite={i.iconSprite} scale={2} />
        <div>
          <div style={{ fontSize: 20, fontWeight: 600 }}>{t(i.name)}</div>
          <dl style={{ display: 'flex', flexWrap: 'wrap', gap: '4px 18px', margin: '6px 0 0' }}>
            {stats.map(([k, v]) => <div key={k} style={{ display: 'flex', gap: 6 }}><dt className="muted">{k}</dt><dd style={{ margin: 0 }}>{v}</dd></div>)}
          </dl>
        </div>
      </div>
      <WishButtons>
        <WishButton wishes={[{ type: 'item', id, quantity: 1, name: t(i.name) }]}>Add to wishlist</WishButton>
        {decorationRecipes(wiki, id).map((list, n, all) => <WishButton key={n} wishes={[materialsWish(wiki, lang, { kind: 'item', id, name: t(i.name) }, `create${n}`, list)]}>{all.length > 1 ? `Materials (${n + 1})` : 'Materials'}</WishButton>)}
      </WishButtons>
      {t(i.description) && <p style={{ margin: '16px 0 0', maxWidth: 640 }}>{joinLines(t(i.description), lang)}</p>}
      <DecorationInfo wiki={wiki} lang={lang} item={id} onOpen={onOpen} />
      {wiki.shops && <div className="muted" style={heading}>Sold by</div>}
      {sold.length ? (
        <div style={{ display: 'grid', gridTemplateColumns: 'repeat(auto-fill, minmax(240px, 1fr))', gap: 8 }}>
          {sold.map((s) => <div key={s.key} style={box}><b>{s.name}</b><span>{s.price}</span>{s.when && <span className="muted">{s.when}</span>}</div>)}
        </div>
      ) : wiki.shops && <div className="muted">No shop sells it.</div>}
      {searched && <div className="muted" style={heading}>Where to find it</div>}
      {found.length ? (
        <div style={{ display: 'grid', gridTemplateColumns: 'repeat(auto-fill, minmax(240px, 1fr))', gap: 8 }}>
          {found.map((f) => <div key={f.key} style={box}><b>{f.name}</b><span>{f.what}</span>{f.note && <span className="muted">{f.note}</span>}</div>)}
        </div>
      ) : searched && <div className="muted">{at ? `Not carved, gathered or found at the ${at.name}.` : wiki.gathering ? 'Not carved or gathered.' : 'No monster gives it.'}</div>}
      {rewards.length > 0 && (
        <>
          <div className="muted" style={heading}>Quest rewards</div>
          <table style={{ borderCollapse: 'collapse', fontSize: 14 }}>
            <tbody>
              {(allRewards ? rewards : rewards.slice(0, 10)).map((r, n) => (
                <tr key={n}>
                  <td style={{ padding: '3px 14px 3px 0' }}><button type="button" style={linkStyle} onClick={() => onQuest(r.id)}>{r.name}</button>{r.kind && <span className="muted"> ({r.kind})</span>}</td>
                  <td className="muted" style={{ padding: '3px 14px 3px 0' }}>{r.rank}</td>
                  <td style={{ padding: '3px 0', textAlign: 'right', whiteSpace: 'nowrap' }}>{percent(r.record)}</td>
                </tr>
              ))}
            </tbody>
          </table>
          {rewards.length > 10 && <button className="ghost mid" style={{ marginTop: 8 }} onClick={() => setAllRewards((v) => !v)}>{allRewards ? 'Show fewer' : `Show all ${rewards.length}`}</button>}
          <div className="muted" style={{ fontSize: 12, marginTop: 6 }}>The chance per reward the quest draws.</div>
        </>
      )}
      {madeBy.length > 0 && <><div className="muted" style={heading}>Combine</div>{madeBy.map((c) => combo(c, false))}</>}
      {usedIn.length > 0 && <><div className="muted" style={heading}>Used in combinations</div>{usedIn.map((c) => combo(c, true))}</>}
    </div>
  );
}
