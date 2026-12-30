import {useState, type ReactNode} from 'react';
import {selectedGame} from './bridge';
import type {HallProps} from './Home';
import {beastEmblemFor} from './guildAssets';
import {WaxSeal} from './GuildArt';
import {adhocServers} from './servers';
import {formatRoomCode,newRoomCode} from './rooms';
import {copyEdition,formatInvite} from './roomInvite';
import {formatFriendCode,offlineAfterMs} from './friendNetwork';
import {AchievementsCard} from './RetroAchievements';
import './hallBook.css';

const pages=['Halls','Rooms','Friends','Invites'] as const;
type Page=typeof pages[number];
type Line={id:string;title:string;note:string;mark?:string;art?:string};
const titles={Halls:'Online Gathering Halls',Rooms:'Private Rooms',Friends:'Hunter Directory',Invites:'Invitations'};

export function HallBook({props,form,reset}:{props:HallProps;form:(done:()=>void)=>ReactNode;reset:()=>void}){
 const {state,friends,onFriends,onLibrary,onOnlineSettings,onRoom,onCopy,onJoin,playing}=props;
 const game=selectedGame(state);
 const server=state.settings.adhocServer||'';
 const room=state.settings.adhocRoom||'';
 const offline=!game || !game.supported || ['3ds','ps2'].includes(game.platform||'');
 const [page,setPage]=useState<Page>('Halls');
 const [choice,select]=useState('');
 const [visible,reveal]=useState('');
 const privateRoom=!!(server && room);
 const custom=server && !adhocServers.some(s=>s.host===server);
 const servers=custom?[{name:'Custom relay',host:server,location:'Custom'},...adhocServers]:adhocServers;
 const pending=friends.invites.length+friends.requests.length;
 const friendsName=(key:string)=>friends.friends.find(f=>f.key===key)?.name||'Hunter';
 const location=(key:string)=>{
   const p=friends.presence[key];
   if(!p || Date.now()-p.seen>offlineAfterMs)return 'Offline';
   if(!p.playing)return 'In the launcher';
   return [p.game,p.placeHidden?'Location hidden':p.server].filter(Boolean).join(' · ');
 };
 const current:Line={id:'current',title:privateRoom?'Private room':server?'Public halls':'Choose a relay',note:server||'Open connection settings',mark:server?'Selected':'Offline',art:game?.id};
 const join:Line={id:'join',title:'Join with a code',note:'Room code or invitation',art:'mhf1'};
 const create:Line={id:'create',title:'Create private room',note:server||'Choose a relay first',art:'mhf2'};
 const entries:Record<Page,Line[]>={
   Halls:[
     ...privateRoom?[current]:[],
     ...servers.map((s,i)=>({id:'host:'+s.host,title:s.name,note:s.host,mark:server===s.host&&!room?'Selected':s.location,art:['mhp3','mhf2','mh4u','mhdos','mh3u'][i%5]})),
     {id:'relay',title:'Custom relay',note:'Connection settings'}
   ],
   Rooms:[current,join,create],
   Friends:[{id:'self',title:state.pseudonym||'Hunter',note:'Your guild card',art:game?.id},...friends.friends.map(f=>({id:'friend:'+f.key,title:f.name||'Friend',note:location(f.key)}))],
   Invites:[...friends.invites.map(i=>({id:'invite:'+i.from,title:friendsName(i.from),note:i.server,mark:i.room?'Private':'Public'})),...friends.requests.map(r=>({id:'request:'+r.key,title:r.name||'Hunter',note:'Friend request'})),join]
 };
 const rows=entries[page];
 const row=rows.find(r=>r.id===choice)||rows[0];
 const host=servers.find(s=>'host:'+s.host===row.id);
 const invite=friends.invites.find(i=>'invite:'+i.from===row.id);
 const request=friends.requests.find(r=>'request:'+r.key===row.id);
 const friend=friends.friends.find(f=>'friend:'+f.key===row.id);
 const active=row.id==='current'||(host?.host===server&&!room);
 const blocked=offline||playing;
 const choose=(p:Page,id='')=>{reset();reveal('');setPage(p);select(id)};
 const currentRoom=active && privateRoom;
 const subtitle=page==='Friends'?friends.friends.length+' friends':page==='Invites'?pending+' pending':offline?'Local play only':privateRoom?'Private room':server?'Public halls':'Offline';
 const detail=(label:string,value:string)=><div><dt>{label}</dt><dd>{value}</dd></div>;
 const control=(text:string,fn:()=>void,disabled=false)=><button className="hallCommand" onClick={fn} disabled={disabled}>{text}</button>;
 const serverLink=control('Choose relay',onOnlineSettings);
 const launch=control('Join & launch',()=>onJoin(server,room),blocked||!state.executable.found);
 return <section className="guildBook" aria-label="Gathering Hall book">
   <nav className="bookTabs" aria-label="Gathering Hall sections">{pages.map(p=><button key={p} aria-current={page===p?'page':undefined} onClick={()=>choose(p)}>{p}{p==='Invites'&&pending?' ('+pending+')':''}</button>)}</nav>
   <div className="openPages">
    <section className="directory">
     <h1>{titles[page]}</h1>
     <div className="directoryHead"><span>{page==='Friends'?'Guild records':page==='Invites'?'Incoming':game?.title||'No copy selected'}</span><b>{subtitle}</b></div>
     <div className="hallRows">
     {rows.map(r=><button key={r.id} className="hallEntry" data-nav-default={r===row?'':undefined} aria-pressed={r===row} onClick={()=>choose(page,r.id)}>
       <span className="hallIcon">{r.art?<img src={beastEmblemFor(r.art)} alt=""/>:<span>{r.id==='relay'?'⚙':r.title.slice(0,1)}</span>}</span>
       <span><strong>{r.title}</strong><small>{r.note}</small></span>
       {r.mark&&<em>{r.mark}</em>}
     </button>)}
     </div>
     <div className="bookFoot">{page==='Friends'||page==='Invites'?<><b>{friends.ready?'Guild contacts':'Friends network offline'}</b><span>{page==='Invites'&&!pending?'No pending invitations. You can still enter a room code.':'Manage contacts and friend requests in Friends.'}</span></>:<><b>{offline?'Online play requires a supported PSP copy':'PSP cross-play'}</b><span>{offline?'Select another game in the library.':'Use the same relay and a compatible edition to meet PSP and PPSSPP players.'}</span></>}</div>
    </section>
    <section className="facing">
     <div className="hallSlip">
      <div className="hunterHead">
       {game&&<img src={beastEmblemFor(game.id)} alt=""/>}
       <div><small>Hunter’s Guild Card</small><h2>{state.pseudonym||'Hunter'}</h2></div>
       {game?.verification==='verified'&&<span title="Game copy verified"><WaxSeal size={58}/></span>}
      </div>
      <div className="hallBody" key={page+row.id}>
      {page==='Friends'?<>
       <h3>{friend?friend.name||'Friend':'Your friend code'}</h3>
       {friend?<p>{location(friend.key)}</p>:friends.code?<div className="folio-room-plate"><code>{formatFriendCode(friends.code)}</code><button className="frp-toggle" onClick={()=>onCopy(formatFriendCode(friends.code),'Friend code')}>Copy</button></div>:<p>Friend codes are available when the friends network is running.</p>}
       <dl>{detail('Friends',String(friends.friends.length))}{detail('Pending requests',String(friends.requests.length))}{detail('Room visibility',state.settings.shareFriendLocation===false?'Hidden':'Online friends')}</dl>
       {!friend && game?.achievements && <details><summary tabIndex={0}>Guild awards</summary><AchievementsCard state={state} game={game} onSettings={props.onAccountSettings}/></details>}
       <div className="bookActions">{control('Manage friends',onFriends)}{control('View invites',()=>choose('Invites'))}</div>
      </>:request?<><h3>Friend request</h3><p>{row.title} wants to be your friend.</p><div className="bookActions">{control('Accept',()=>friends.accept(request))}{control('Decline',()=>friends.decline(request,false))}</div></>:row.id==='relay'?<><h3>Custom relay</h3><p>Enter a server address in Online settings. Everyone in the party must use the same relay.</p><div className="bookActions">{serverLink}</div></>:offline?<><h3>Local play</h3><p>{game?game.title+' does not support online halls in this build.':'Choose a game before joining a room.'}</p><div className="bookActions">{control('Choose game',onLibrary)}</div></>:row.id==='join'?<><h3>Join a room</h3>{playing?<p>Close the running game before changing rooms.</p>:form(()=>choose('Rooms','current'))}</>:<>
       {currentRoom?<div className="folio-room-plate"><div><div className="frp-label">Private room code</div><div className="frp-val">{visible===room?formatRoomCode(room):'••••-••••'}</div></div><button className="frp-toggle" onClick={()=>reveal(visible===room?'':room)}>{visible===room?'Hide':'Show'}</button></div>:<h3>{invite?'Invitation from '+row.title:row.title}</h3>}
       <dl>{detail(host?'Relay':'Active relay',host?.host||invite?.server||server||'Offline')}{detail('Selected copy',game.title+' · '+game.region)}{detail('Disc ID',game.discId)}
       {host&&detail('Location',host.location)}
       {currentRoom&&detail('Room visibility',state.settings.shareFriendLocation===false?'Hidden':'Online friends')}</dl>
       {currentRoom&&<div className="slipLinks"><button onClick={()=>onCopy(formatInvite(server,room,copyEdition(game)),'Room invite')}>Copy invite</button><button onClick={()=>onCopy(formatRoomCode(room),'Room code')}>Copy code</button></div>}
       {playing?<p>Close the game before changing halls.</p>:!state.executable.found?<p>Locate the executable in Play before launching.</p>:row.id==='create'?<p>{privateRoom?'A new code replaces your current room selection.':'Share the new code with the hunters you want to invite.'}</p>:host&&!active?<p>{privateRoom?'Selecting a public hall leaves your private room.':'Select this relay before launching the game.'}</p>:invite?<p>Confirm the game edition with your friend before launching.</p>:game.id==='mhfu'?<p>Freedom Unite and Portable 2nd G use different hall names. Match editions with your party.</p>:null}
       <div className="bookActions">
        {invite?<>{control('Join & launch',()=>{friends.dismissInvite(invite);onJoin(invite.server,invite.room)},blocked||!state.executable.found)}{control('Dismiss',()=>friends.dismissInvite(invite))}</>:row.id==='create'?server?control('Create room',()=>{onRoom(newRoomCode());choose('Rooms','current')},blocked):serverLink:host&&!active?control('Select public hall',()=>onRoom('',host.host),blocked):<>
        {server?launch:serverLink}
        {control(privateRoom?'Join another room':'Create room',()=>choose('Rooms',privateRoom?'join':'create'),playing)}</>}
       </div>
      </>}
      </div>
      <div className="slipLinks endLinks"><button onClick={onLibrary}>Change game</button><button onClick={onOnlineSettings}>Connection settings</button></div>
     </div>
    </section>
   </div>
 </section>
}
