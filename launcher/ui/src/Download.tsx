import {useEffect, useState} from 'react';
import {HeroScenery,heroSky} from './GameArt';
import './download.css';

const repo='https://github.com/Mango77x/MHForever';
const options=[
  ['Windows 64-bit','Portable ZIP · Extract and open MHForever.exe','windows-x64.zip'],
  ['Linux & Steam Deck','x64 · Unpack the tar.gz archive','linux-x64.tar.gz'],
  ['Android APK','ARM64 · Android 8 or newer','android-arm64.apk'],
  ['Source on GitHub','GPL-3.0 · Build the launcher or contribute',repo],
  ['Discord community','Find a hunting party or ask for help','https://discord.gg/6xrxY2buDf']
];
type Asset={name:string;browser_download_url:string};
export function Download({back}:{back:(page:number)=>void}){
  const [active,setActive]=useState(0);
  const [assets,setAssets]=useState<Asset[]>([]);
  const [version,setVersion]=useState('');
  useEffect(()=>{
    const controller=new AbortController();
    const timer=setTimeout(()=>controller.abort(),6500);
    async function lookup(){
      const res=await fetch('https://api.github.com/repos/Mango77x/MHForever/releases/latest',{signal:controller.signal,credentials:'omit'});
      if(!res.ok)return;
      const release=await res.json();
      setAssets(release.assets.filter((a:Asset)=>a.browser_download_url.startsWith(repo+'/releases/download/')));
      setVersion(release.tag_name);
    }
    lookup().catch(()=>{}).finally(()=>clearTimeout(timer));
    return ()=>{clearTimeout(timer);controller.abort()};
  },[]);
  return <div className="supply">
    <section className="expedition">
      <div><button data-nav-default="" onClick={()=>back(0)}>‹ Guild Guide</button>
      <button onClick={()=>back(5)}>Community expedition roadmap ›</button></div>
      <ol>{[
        ['Released','PSP multiplayer','Public halls and private rooms'],
        ['Released','Seven games','PSP, PS2 and 3DS titles'],
        ['Planned','More hunts','Additional games in the series'],
        ['Ongoing','Open development','Community contributions on GitHub']
      ].map(([stage,title,note])=><li key={title}><small>{stage}</small><strong>{title}</strong>{note}</li>)}</ol>
    </section>
    <article className="supplyPaper">
      <h1 aria-label="Download">{[...'DOWNLOAD'].map((c,i)=><span aria-hidden="true" key={i}><b>{c}</b></span>)}</h1>
      <nav aria-label="Downloads and community" onKeyDown={e=>{
        if(e.key!=='ArrowDown'&&e.key!=='ArrowUp')return;
        e.preventDefault();e.stopPropagation();
        const items=Array.from(e.currentTarget.querySelectorAll('a'));
        items[(items.indexOf(e.target as HTMLAnchorElement)+(e.key==='ArrowDown'?1:-1)+items.length)%items.length].focus();
      }}>
        {options.map(([title,note,path],i)=>{
          const file=assets.find(a=>a.name.endsWith('-'+path));
          const external=path.startsWith('https:');
          const href=external?path:file?.browser_download_url||repo+'/releases';
          return <a key={title} href={href} target="_blank" rel="noopener noreferrer"
            className={active===i?'chosen':''} onFocus={()=>setActive(i)} onMouseEnter={()=>setActive(i)}>
            <span><svg aria-hidden="true" viewBox="0 0 24 24" width="1em" height="1em" fill="none" stroke="currentColor" strokeWidth="2">{symbols[i]}</svg></span><div><strong>{title}</strong>
            <small>{external?'':file?version+' · ':'GitHub releases · '}{note}</small></div>
          </a>;
        })}
      </nav>
      <figure aria-hidden="true"><div className="routeVista" style={{background:heroSky()}}><HeroScenery layer={()=>({})}/></div></figure>
      <footer>Free and open source. Bring your own game image.</footer>
    </article>
  </div>;
}
const symbols=[
  <path fill="currentColor" stroke="none" d="M2 5l9-1.4V11H2zm11-1.7L22 2v9h-9zM2 13h9v7.4L2 19zm11 0h9v9l-9-1.3z"/>,
  <><rect x="1.5" y="5" width="21" height="14" rx="4"/><path d="M5 12h5m-2.5-2.5v5m7-1.5h2m1-3h2"/></>,
  <><rect x="5" y="2" width="14" height="20" rx="2"/><path d="M10 18h4"/></>,
  <path d="M8 6l-6 6 6 6m8-12 6 6-6 6M14 3l-4 18"/>,
  <path d="M3 4h18v13H10l-6 4v-4H3zM7 9h10M7 13h6"/>
];
