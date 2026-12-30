// Original, deterministic library bindings for copies without local cover art.
const editions:Record<string,[string,string]>={
  mhf1:['I','#823c27'],mhf2:['II','#305687'],mhfu:['U','#22594f'],
  mhp3:['III','#653a59'],mhdos:['DOS','#644429'],mh2:['DOS','#644429'],
  mh3u:['3U','#125067'],mh4u:['4U','#993625']
};
const cache=new Map<string,string>();
function binding(id:string,cover:boolean){
  const key=(cover?'book:':'stamp:')+id;
  const existing=cache.get(key);
  if(existing)return existing;
  const [mark,ink]=editions[id]??['+','#564529'];
  const height=cover?320:200;
  const drawing=`<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 200 ${height}" width="200" height="${height}">
    ${cover?`<rect width="200" height="320" fill="${ink}"/><path stroke="#160b0380" stroke-width="10" d="M9 0v320"/><rect x="19" y="9" width="172" height="302" fill="none" stroke="#deb979"/><path fill="#e6bf78" d="M20 10h30L20 40M190 10h-30l30 30M20 310h30l-30-30M190 310h-30l30-30"/>`:''}
    <g transform="translate(${cover?105:100} ${height/2}) scale(${cover?0.82:1})">
      <path fill="${ink}" stroke="#ebc887" stroke-width="5" d="M0-96 90 0 0 96-90 0Z"/>
      <path fill="#ebc887" d="M-43-42-11-49 0-78 11-49 43-42 0-32ZM-43 42-11 49 0 78 11 49 43 42 0 32Z"/>
      <text y="15" text-anchor="middle" font-family="serif" font-weight="bold" font-size="46" fill="#fff1bd">${mark}</text>
    </g></svg>`;
  const url='data:image/svg+xml;charset=utf-8,'+encodeURIComponent(drawing);
  cache.set(key,url);
  return url;
}
export const coverFor=(id:string)=>binding(id,true);
export const beastEmblemFor=(id:string)=>binding(id,false);
