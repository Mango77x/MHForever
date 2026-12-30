import { useState, memo } from 'react';
import {HallBook} from './HallBook';
import type {FriendsModel} from './Friends';
import { selectedGame, type State } from './bridge';





import { copyEdition, editionName, readInvite, sharesHalls } from './roomInvite';

import {BoxArt,GuildMark} from './BoxArt';
import {copyLabel,gameName,hours,lastPlayed} from './format';
import {SlidersIcon,PlusIcon} from './icons';
export type HallProps = {
 friends:FriendsModel;
 onFriends:()=>void;
 onJoin:(server:string,room:string)=>void;
 playing:boolean;
 hall:boolean;

 onLibrary:()=>void;
  state: State;
  onPlay: () => void;
  onAddCopy: () => void;
  onLocateExecutable: () => void;
  onSettings: () => void;
  onOnlineSettings: () => void;
  onAccountSettings: () => void;
  onRoom: (code: string, server?: string) => void;
  onSelectCopy: (discId: string) => Promise<void>;
  onCopy: (text: string, label: string) => void;
};

function GatheringHallFolio(props:HallProps) {
  const {state,onRoom,onSelectCopy,onAddCopy}=props;
  const [typed, setTyped] = useState('');
  const [switching, setSwitching] = useState(false);
  const [switchError, setSwitchError] = useState(false);

  const server = state.settings.adhocServer ?? '';
  const game = selectedGame(state);
  const invite = readInvite(typed, server);
  const localEdition = copyEdition(game);
  const requested = invite?.edition;
  const compatible = !requested || sharesHalls(requested, localEdition);
  const installed = state.games.filter((g) => g.supported);
  const exactCopy = requested && requested !== localEdition
    ? installed.find((g) => copyEdition(g) === requested)
    : undefined;
  const alternative = exactCopy ?? (requested && !compatible
    ? installed.find((g) => sharesHalls(requested, copyEdition(g)))
    : undefined);

  const selectCopy = async (discId: string) => {
    setSwitching(true);
    setSwitchError(false);
    try {
      await onSelectCopy(discId);
    } catch {
      setSwitchError(true);
    } finally {
      setSwitching(false);
    }
  };
  const cancel = () => {
    setSwitchError(false);
    setTyped('');
  };
  const join = (done:()=>void) => {
    if (!invite || !compatible || switching) return;
    onRoom(invite.room, invite.server);
    done();
    setSwitchError(false);
    setTyped('');
  };

  return <HallBook props={props} reset={cancel} form={done => (
          <>
            <p className="folio-copy">Paste an MHForever invite, or an 8-character room code if you use the same server.</p>
            <input
              className="folio-input"
              value={typed}
              placeholder="K7QF-29XM"
              aria-label="Room code or invitation"
              autoComplete="off"
              maxLength={300}
              aria-invalid={typed.trim() !== '' && !invite}
              spellCheck={false}
              autoFocus
              disabled={switching}
              onChange={(e) => { setTyped(e.target.value); setSwitchError(false); }}
              onKeyDown={(e) => { if (e.key === 'Enter') join(done); if (e.key === 'Escape') { e.stopPropagation(); done(); } }}
            />
            {invite && (
              <div className="folio-invite-box" aria-live="polite">
                <dl>
                  <dt>Server</dt><dd>{invite.server}</dd>
                  <dt>Host edition</dt><dd>{requested ? editionName(requested) : 'Unspecified · check with friend'}</dd>
                  {requested && <><dt>Your copy</dt><dd>{game ? `${gameName(game)} · ${game.region}` : 'No game selected'}</dd></>}
                </dl>
                {requested && !compatible && <p>{game ? 'These copies use different halls.' : 'Add a compatible copy to join.'}</p>}
                {requested && compatible && requested !== localEdition && <p>These editions share halls, but quests can differ.</p>}
                {alternative && (
                  <button className="folio-btn" disabled={switching} onClick={() => selectCopy(alternative.discId)}>
                    Use my {gameName(alternative)} · {alternative.region}
                  </button>
                )}
                {requested && !compatible && !alternative && (
                  <button className="folio-btn" onClick={onAddCopy}>Add a compatible copy</button>
                )}
                {switchError && <p role="alert">Could not select that copy. Try again.</p>}
              </div>
            )}
            {typed.trim() && !invite && (
              <p className="folio-copy">{server ? 'Enter an eight-character room code or paste the full invite.' : 'Offline. Paste the full invite or choose a server first.'}</p>
            )}
            <div className="folio-actions">
              <button className="folio-btn primary" onClick={()=>join(done)} disabled={!invite || !compatible || switching}>Join Room</button>
              <button className="folio-btn" onClick={done} disabled={switching}>Cancel</button>
            </div>
          </>
  )}/>;
}

// Keep the decoded covers in fixed layers so focus and selection share a transition.
const CoverStack = memo(function CoverStack({games, current, custom}: {
  games: State['games']; current: string; custom: boolean
}) {
  return <div className="case" aria-hidden="true">
    {games.map(g => <div key={g.discId} className={'coverLayer'+(g.discId === current ? ' showing' : '')}>
      <BoxArt game={g} custom={custom}/>
    </div>)}
  </div>;
});

export function Home(props: HallProps) {
  const { state, onSettings, onAddCopy, onPlay, onLocateExecutable, onSelectCopy, onLibrary } = props;
  const game = selectedGame(state);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const [inspect, setInspect] = useState('');
  const custom = state.settings.useCustomArt ?? true;
  const focusGame = state.games.find(g => g.discId === inspect) || game;
  const previewing = focusGame?.discId !== game?.discId;
  const choose = async (disc: string) => {
    if (busy) return;
    if (disc === game?.discId) {setInspect(''); return;}
    setInspect(disc);
    setBusy(true);
    setError('');
    try { await onSelectCopy(disc); }
    catch { setError('Could not switch games. Check the copy in Library.'); }
    finally { setBusy(false); setInspect(value => value === disc ? '' : value); }
  };

  if (props.hall) return <GatheringHallFolio {...props}/>;

  const action = !game ? onAddCopy : !state.executable.found ? onLocateExecutable : onPlay;
  return <div className="register">
    <section className="specimen" aria-label="Game cover">
      <div className="wheel" aria-hidden="true"/>
      {focusGame ? <>
        <CoverStack games={state.games} current={focusGame.discId} custom={custom}/>
        <div className="imprint" aria-live="polite">
          <h2>{focusGame.title}</h2>
          <span>{focusGame.stats ? hours(focusGame.stats.secondsPlayed)+' played' : focusGame.region}
          {focusGame.stats?.lastPlayed ? '   ·   Last played '+lastPlayed(focusGame.stats.lastPlayed) : ''}</span>
        </div>
      </> : <GuildMark/>}
    </section>
    <section className="paperStack" aria-label="Game selection">
      <div className="leaf">
        <div className="rubric"><GuildMark/><h1>Select Game</h1>
          <button className="inkLink" onClick={onAddCopy}><PlusIcon size={15}/>Add copy</button>
        </div>
        <div className="entries" onBlur={e=>{if(!e.currentTarget.contains(e.relatedTarget))setInspect('')}}>
          {state.games.map((g, index) => {
            const active = game?.discId === g.discId;
            return <button key={g.id+g.discId}
              aria-pressed={active} data-nav-default={active ? '' : undefined}
              aria-label={g.title+' · '+g.region+' · '+g.discId}
              className="entry" title={g.discId+' · '+copyLabel(g.verification)}
              onFocus={()=>setInspect(g.discId)}
              onClick={()=>void choose(g.discId)}>
              <span className="ordinal">{String(index+1).padStart(2,'0')}</span>
              <BoxArt game={g} custom={custom}/>
              <span className="gameTitle">{g.title}</span>
              <span className="version">{g.region}</span>
              <span className="platform">{(g.platform || 'psp').toUpperCase()}</span>
            </button>;
          })}
          {!state.games.length && <p>Add your own game image to begin. The launcher checks it locally.</p>}
        </div>
        {game && <div className="entryInfo" aria-live="polite">
          <span>{busy ? 'Selecting…' : previewing ? 'Confirm to select '+focusGame?.title : game.title+'  ·  '+copyLabel(game.verification)}</span>
          <button onClick={onLibrary} className="inkLink">Manage copies ›</button>
        </div>}
        {(error || game?.notice) && <p role="alert">{error || game?.notice}</p>}
        <div className="orders">
          {game && <button onClick={onSettings} className="gear"><SlidersIcon size={18}/>Game settings</button>}
          <button disabled={busy} data-nav-default={!game?'':undefined} onClick={action} className="depart">
            <GuildMark/>{!game?'Add game':!state.executable.found?'Locate executable':'Depart on hunt'}
          </button>
        </div>
      </div>
    </section>
  </div>;
}
