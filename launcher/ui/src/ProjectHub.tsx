import {useEffect, useRef, useState} from 'react';
import {coverFor} from './guildAssets';
import {GuildMark} from './BoxArt';
import '@fontsource/crimson-pro/latin-500.css';
import '@fontsource/crimson-pro/latin-500-italic.css';
import './hub.css';
import {Download} from './Download';

const site = 'https://mango77x.github.io/MHForever-site/';
const repo = 'https://github.com/Mango77x/MHForever';
const board = 'https://trello.com/b/SXqtYryY/mhforever-roadmap';
const sections = ['Project details','Games','How it works','Frame rate','Status','Roadmap','FAQ','Download'];
const games = [
  ['mhf1','Freedom','PSP','Europe, North America, Japan'],
  ['mhdos','2 (Dos)','PS2','Japan'],
  ['mhf2','Freedom 2','PSP','Europe, North America'],
  ['mhfu','Freedom Unite','PSP','Europe, North America, Japan'],
  ['mhp3','Portable 3rd','PSP','Japan'],
  ['mh3u','3 Ultimate','3DS','Europe, North America'],
  ['mh4u','4 Ultimate','3DS','Europe, North America, Japan'],
];
const questions = [
  ['Do I need my own game?','Yes. Bring your own disc or cartridge image. The launcher prepares it locally. This preview uses sample entries only.'],
  ['How does it run on a computer?','The project translates the original program into native code ahead of time and supplies the system functions it needs.'],
  ['Which editions can I use?','See Games for regions. Portable 2nd G and 4G are the Japanese counterparts of Freedom Unite and 4 Ultimate. Dos requires AVX2. The two 3DS titles require a decrypted .cci image.'],
  ['Can I use a Steam Deck or a phone?','Use the Linux release on Steam Deck. Android requires a 64-bit ARM device running Android 8 or later. Performance depends on the device.'],
  ['Can friends using PPSSPP join?','Yes, for PSP titles. Use compatible editions and the same server. Open Gathering Hall to manage the room.'],
  ['Where are the graphics options?','Select a copy under Play, open Game settings and choose Video. Available frame rates and resolution options depend on the game.'],
  ['Can I install mods and HD textures?','Open the settings for the selected copy. Mods and texture packs have separate sections. Supply packs compatible with that game.'],
  ['Can I move my saves?','Open Game settings and choose Saves. Match the regional edition when importing PSP or PPSSPP saves. Back up Android saves before uninstalling.'],
  ['Which games have achievements?','RetroAchievements casual mode supports eligible copies of Freedom, Freedom Unite, Portable 3rd and Dos. Sign in under Settings.'],
  ['Who maintains MHForever?','This is an independent fan project. The maintainer describes using AI for development, testing and translations, with human review.'],
  ['How do I report a problem?','Include the launcher version, game edition, device and steps to reproduce it in a GitHub issue. Leave out game files and private codes.'],
];

function Out({href,children}:{href:string;children:string}) {
  return <a tabIndex={0} href={href} target="_blank" rel="noopener noreferrer">{children}<svg aria-hidden="true" viewBox="0 0 16 16" width="13" height="13"><path fill="currentColor" d="M4 3h9v9l-2.3-2.3V7L4 14l-2-2 7-6.8H6.2z"/></svg></a>;
}

function FrameStudy() {
  const [rate,setRate]=useState(60);
  const [playing,setPlaying]=useState(()=>!window.matchMedia('(prefers-reduced-motion: reduce)').matches);
  const tracks=useRef<HTMLDivElement>(null);
  const elapsed=useRef(0);
  useEffect(()=>{
    let previous=0, handle=0;
    const draw=(now:number)=>{
      if(previous) elapsed.current+=Math.min(now-previous,100);
      previous=now;
      tracks.current?.querySelectorAll<HTMLElement>('.flight').forEach((el,i)=>{
        const fps=i?rate:30;
        const t=Math.floor(elapsed.current*fps/1000)/fps;
        el.style.transform='translateX('+(100*(t%1.6)/1.6)+'%)';
      });
      if(playing) handle=requestAnimationFrame(draw);
    };
    handle=requestAnimationFrame(draw);
    return ()=>cancelAnimationFrame(handle);
  },[rate,playing]);
  return <>
    <p>Freedom Unite runs at 30 fps on PSP. Interpolation draws intermediate frames to smooth motion. Compare the two arrows at the same travel speed.</p>
    <div className="rates">{[30,60,90,120,180].map(n=><button key={n} aria-pressed={n===rate} onClick={()=>setRate(n)}>{n}</button>)}
      <button onClick={()=>setPlaying(!playing)}>{playing?'Pause':'Resume'}</button></div>
    <div ref={tracks} className="frameRange">{[30,rate].map((n,i)=><div key={i}><strong>{n} fps</strong><div className="course"><div className="flight"><i/></div></div></div>)}</div>
    <p>Each frame lasts about <b>{(1000/rate).toFixed(1)} ms</b> at {rate} fps. Your display limits the motion you can see. This illustration leaves game settings unchanged.</p>
    <p className="fine">Change the actual target in Game settings → Video. Heavy scenes can run below the target.</p>
  </>;
}

type Summary={release:string; date:string; stars:string; issues:string; build:string; notes:string};
function Status(){
  const [summary,setSummary]=useState<Summary>();
  const [message,setMessage]=useState('');
  const controller=useRef<AbortController|null>(null);
  useEffect(()=>()=>controller.current?.abort(),[]);
  async function refresh(){
    controller.current?.abort();
    const request=new AbortController();
    controller.current=request;
    const timer=setTimeout(()=>request.abort(),8500);
    setMessage('Checking GitHub…');
    try{
      const data=await Promise.all(['','/releases/latest','/actions/runs?per_page=1'].map(async path=>{
        const response=await fetch('https://api.github.com/repos/Mango77x/MHForever'+path,{signal:request.signal,credentials:'omit'});
        if(!response.ok) throw new Error();
        return response.json();
      }));
      const [project,release,actions]=data;
      const run=actions.workflow_runs?.[0];
      setSummary({release:release.tag_name,date:new Date(project.pushed_at).toLocaleDateString(),stars:project.stargazers_count.toLocaleString(),issues:String(project.open_issues_count),build:run?.conclusion||run?.status||'Unavailable',notes:(release.body||'').slice(0,350)});
      setMessage('Checked at '+new Date().toLocaleTimeString());
    }catch{setMessage('Could not refresh. Open GitHub for current figures.');}
    finally{clearTimeout(timer);}
  }
  return <>
    <p>The project lists seven playable games across PSP, PS2 and 3DS. Your Library shows only the copies you have added.</p>
    <div className="hubLinks"><button className="inkLink" disabled={message==='Checking GitHub…'} onClick={refresh}>Check GitHub</button><Out href={repo+'/releases/latest'}>Latest release</Out><Out href={repo+'/actions'}>Builds</Out><Out href={repo+'/issues'}>Issues</Out></div>
    <p role="status" className="fine">{message||'Checks the public repository on request. No game data is sent.'}</p>
    {summary && <><dl className="report">{[['Latest release',summary.release],['Last push',summary.date],['Stars',summary.stars],['Open issues and pull requests',summary.issues],['Latest workflow',summary.build]].map(([k,v])=><div key={k}><dt>{k}</dt><dd>{v}</dd></div>)}</dl>
    {summary.notes && <details><summary tabIndex={0}>Release notes excerpt</summary><p>{summary.notes}</p></details>}</>}
  </>;
}

export function ProjectHub({onPlay,onHall,onLibrary}:{onPlay:()=>void;onHall:()=>void;onLibrary:()=>void}){
  const [page,setPage]=useState(()=>location.hash==='#download'?7:0);
  const body=useRef<HTMLElement>(null);
  useEffect(()=>{body.current?.scrollTo(0,0)},[page]);
  if(page===7) return <Download back={setPage}/>;
  return <div className="handbook">
    <nav className="binding" aria-label="Project guide">
      <div className="bookName"><GuildMark/> Guild Guide</div>
      {sections.map((name,i)=><button key={name} data-nav-default={page===i?'':undefined} aria-current={page===i?'page':undefined} onClick={()=>setPage(i)}><small>{String(i+1).padStart(2,'0')}</small>{name}</button>)}
      <div className="bookSource"><Out href={site}>Project website</Out></div>
    </nav>
    <article className="leaf chapter" ref={body} aria-label={sections[page]}>
      <div className="rubric"><h1>{page===0?'MHForever':sections[page]}</h1><span>{page+1} / {sections.length}</span></div>
      {page===0 && <>
        <div className="introduction">
          <div className="collection" aria-hidden="true">{['mhp3','mhf2','mhfu'].map(id=><img key={id} src={coverFor(id)} alt=""/>)}</div>
          <div><h2>Classic hunts on modern hardware</h2>
          <p>MHForever brings seven <em>Monster Hunter</em> games to Windows, Linux and Android. It translates the original programs ahead of time so they run natively.</p>
          <p>You supply your own game image. The launcher checks it and prepares your copy locally.</p></div>
        </div>
        <div className="orders"><button className="inkLink" onClick={()=>setPage(2)}>How it works ›</button><button className="depart" onClick={onPlay}><GuildMark/>Select game</button></div>
        <div className="hubLinks"><button className="inkLink" onClick={()=>setPage(7)}>Downloads ›</button><Out href={repo}>Source code</Out><Out href="https://discord.gg/6xrxY2buDf">Discord</Out></div>
        <p className="fine credit">Independent fan project. Monster Hunter belongs to Capcom.</p>
      </>}
      {page===1 && <><p>Supported editions by platform and region</p><div className="catalog">{games.map(([id,name,platform,regions])=><div key={id}><img src={coverFor(id)} alt=""/><strong>{name}</strong><span>{platform}</span><small>{regions}</small></div>)}</div>
        <p className="fine">The original PS2 game, Monster Hunter G, Tri and Generations Ultimate are listed as unimplemented.</p>
        <div className="hubLinks"><button onClick={onLibrary} className="inkLink">My library ›</button><Out href={site+'#games'}>Full catalog</Out></div></>}
      {page===2 && <><ol className="guideSteps">{[
        ['Get the launcher','Unpack the Windows ZIP or Linux archive. For Android, use the APK from the project’s releases.'],
        ['Add your copy','Choose Add copy on the Play tab. Select your own supported disc image or decrypted 3DS cartridge image.'],
        ['Check the edition','Wait for the launcher to verify and prepare the files locally. Confirm the game and region before importing saves.'],
        ['Depart','Select your game and choose Depart on hunt. Use Game settings to change controls, video or mods. For PSP multiplayer, meet in the Gathering Hall.']
      ].map(([title,copy])=><li key={title}><strong>{title}</strong><p>{copy}</p></li>)}</ol><div className="hubLinks"><Out href={repo+'/releases'}>Releases</Out><button className="inkLink" onClick={onPlay}>Play ›</button><button className="inkLink" onClick={onHall}>Gathering Hall ›</button></div></>}
      {page===3 && <FrameStudy/>}
      {page===4 && <Status/>}
      {page===5 && <><h2>Completed</h2><ul className="milestones">{['PSP runtime and code translation','Windows, Linux and Android releases','Four PSP titles with multiplayer','3 Ultimate and 4 Ultimate, including 4G','Dos with Japanese and English patch support','Mods and HD texture packs across supported titles'].map(t=><li key={t}>{t}</li>)}</ul>
        <h2>Planned</h2><p>The team plans to extend support to additional entries in the series. No release dates are listed on the website.</p>
        <div className="hubLinks"><Out href={board}>Public roadmap</Out></div></>}
      {page===6 && <>{questions.map(([q,a])=><details key={q}><summary tabIndex={0}>{q}</summary><p>{a}</p></details>)}<div className="hubLinks"><Out href={repo+'/issues'}>Report a problem</Out><Out href={site}>Project website</Out></div></>}
    </article>
  </div>;
}
