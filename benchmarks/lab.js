// SPDX-License-Identifier: MIT
'use strict';
const by=id=>document.getElementById(id), db=JSON.parse(by('data').textContent);
let polish=navigator.language.toLowerCase().startsWith('pl'), light=false;
let key=db.order[0], metric='frame_ms', selected=null;
const l=(en,pl)=>polish?pl:en;
const text=(id,t)=>{by(id).textContent=t;};
const label=a=>l(...a);
const num=(v,d=2)=>v.toFixed(d).replace('.',polish?',':'.');
const pretty=v=>num(v,v===0?0:v<10?3:v<1000?2:1);
const ratio=(b,a)=>a>0&&b>0?num(b/a,2)+'×':'—';
const med=a=>{const b=[...a].sort((x,y)=>x-y),k=b.length>>1;return b.length%2?b[k]:(b[k-1]+b[k])/2;};
const extent=(a,d)=>Math.min(...a)===Math.max(...a)?pretty(a[0]):[Math.min(...a),Math.max(...a)].map(x=>d===undefined?pretty(x):num(x,d)).join(' – ');
const sourceUrl='https://github.com/DXtR1337/forge-renderer/blob/v0.1.0/benchmarks/results/t4/';
const names={
  paired:['Meridian / shutter','Meridian / migawka'],
  orbit:['Orbit / film frame 250','Orbita / klatka filmu 250'],
  horizon:['Eclipse / film frame 480','Zaćmienie / klatka filmu 480'],
  motion:['Moving geometry','Ruchoma geometria'],
  submit:['Dispatch and transfers','Wysyłanie poleceń i danych'],
  shader:['Traversal / 12 samples','Przecięcia / 12 próbek'],
  heavy:['Traversal / 64 samples','Przecięcia / 64 próbki'],
  high:['Traversal / 256 samples','Przecięcia / 256 próbek'],
  geometry:['Layout / 12 samples','Układ danych / 12 próbek'],
  geometry64:['Layout / 64 samples','Układ danych / 64 próbki'],
  'geometry-motion':['Layout / shutter','Układ danych / ruch'],
  seed:['Rotations / default','Rotacje / domyślne'],
  sequence:['Rotations / stratified','Rotacje / warstwowe']
};
const labels={
  frame_ms:['Frame ready','Gotowa klatka'],
  gpu_trace_ms:['GPU · path tracing','GPU · śledzenie ścieżek'],
  cpu_build_ms:['CPU · hierarchy build','CPU · budowa drzewa'],
  upload_ms:['CPU · upload','CPU · przesyłanie'],
  cpu_pose_ms:['CPU · pose and build','CPU · poza i drzewo'],
  gpu_post_ms:['GPU · post processing','GPU · obróbka obrazu'],
  fence_wait_ms:['CPU · slot wait','CPU · czekanie na bufor'],
  readback_ms:['Image readback','Odczyt obrazu'],
  write_ms:['Write files','Zapis plików'],
  process_ms:['Whole process','Cały proces']
};
const descriptions={
  frame_ms:['Pose preparation through image readback. The extra HDR transfer and output files are timed separately.',
    'Od przygotowania pozy do odczytu obrazu. Dodatkowy transfer HDR i zapis plików są poza tym czasem.'],
  process_ms:['Each launch includes the first frame, driver startup, both file outputs and process exit.',
    'Każde uruchomienie obejmuje pierwszą klatkę, start sterownika, zapis obu plików i zamknięcie procesu.'],
  fence_wait_ms:['An explicit wait for a ring slot. The driver can still block internally when this reads zero.',
    'Jawne czekanie na wolne miejsce w buforze. Przy zerze sterownik nadal może blokować pracę.'],
  readback_ms:['Reading the display buffer and fault count can include waiting for prior GPU commands.',
    'Odczyt obrazu i licznika błędów może obejmować oczekiwanie na wcześniejsze polecenia GPU.']
};
function select(id,options,current) {
  by(id).replaceChildren(...options.map(([k,t])=>new Option(label(t),k,false,k===current)));
}
function source(hash,path){
  by('raw').hidden=!db.stock;
  if(db.stock)by('raw').href=sourceUrl+path;
  text('raw',l('View source data','Dane źródłowe'));
  text('hash','SHA-256 · '+hash);
}
function pick(){
  const p=db.reports[key];
  const options=p.labels.filter(n=>n!==p.baseline&&p.modes[n].valid);
  const score=n=>med(p.modes[n].values.frame_ms);
  selected=options.sort((a,b)=>score(a)-score(b))[0]||p.labels[1];
}
function chart(a,b,bad,rounds) {
  const scale=Math.max(...a,...b)||1, n=a.length;
  const w=Math.max(254,Math.floor(by('plot').clientWidth||420)),h=156;
  const group=n/rounds,x0=53,dx=(w-x0-7)/n;
  const y=v=>h-26-v/scale*(h-45);
  let html='<svg role="img" viewBox="0 0 '+w+' '+h+'" aria-label="'+l('Paired observations','Pomiary parami')+'">';
  for(const v of [0,scale/2,scale]){
    html+='<text x="'+(x0-7)+'" text-anchor="end" y="'+(y(v)+4)+'">'+pretty(v)+'</text>';
    html+='<line class="grid" x1="'+x0+'" x2="'+(w-5)+'" y1="'+y(v)+'" y2="'+y(v)+'"/>';
  }
  for(let i=0;i<rounds;i++){
    const x=x0+i*dx*group;
    if(i>0)html+='<line class="div" x1="'+x+'" x2="'+x+'" y1="8" y2="130"/>';
    if(group*dx>17)html+='<text text-anchor="middle" x="'+(x+group*dx/2)+'" y="150">'+(i+1)+'</text>';
  }
  for(let i=0;i<n;i++){
    const x=x0+dx*(i+.5),sub=Math.min(5,dx*.32);
    html+='<g><title>'+pretty(b[i])+' → '+pretty(a[i])+' ms</title>';
    html+='<line class="stick" x1="'+x+'" x2="'+x+'" y1="'+y(a[i])+'" y2="'+y(b[i])+'"/>';
    html+='<circle class="dot'+(bad?' warn':'')+'" r="'+Math.max(1.7,sub*.81)+'" cx="'+x+'" cy="'+y(a[i])+'"/>';
    html+='<line class="mark" x1="'+(x-sub)+'" x2="'+(x+sub)+'" y1="'+y(b[i])+'" y2="'+y(b[i])+'"/></g>';
  }
  by('plot').innerHTML=html+'</svg>';
}
function table(a,b,p) {
  const process=metric==='process_ms';
  const columns=[l('Run','Seria')];
  if(!process)columns.push(l('Frame','Klatka'));
  columns.push(p.baseline+' (ms)',selected+' (ms)','Δ ms');
  const row=(values,tag='td')=>{
    const tr=document.createElement('tr');
    values.forEach(v=>{const c=document.createElement(tag); c.textContent=v;tr.append(c);});return tr;
  };
  by('columns').replaceChildren(row(columns,'th'));
  const stride=process?1:(p.frames-1);
  by('rows').replaceChildren(...a.map((ms,i)=>{
    const data=[1+Math.floor(i/stride)];
    if(!process)data.push(1+p.first+i%stride);
    return row([...data,num(b[i],4),num(ms,4),num(ms-b[i],4)]);
  }));
}
function paint(){
  const p=db.reports[key], m=p.modes[selected], ref=p.modes[p.baseline];
  const a=m.values[metric], b=ref.values[metric], ma=med(a),mb=med(b);
  text('dimensions',p.width+' × '+p.height+'   ·   '+p.samples+' spp');
  text('shutter',p.phases+' '+l('shutter phases','faz migawki')+'  ·  '+m.filter);
  text('rankTitle',l('Median time','Mediana czasu'));
  text('rankIntro',l('Select a row to compare each observation.','Wybierz wiersz, aby porównać poszczególne pomiary.'));
  const top=Math.max(...p.labels.map(n=>med(p.modes[n].values[metric])))||1;
  by('list').replaceChildren(...p.labels.map(n=>{
    const v=p.modes[n],t=med(v.values[metric]);
    const button=document.createElement('button');
    button.className='mode'+(n===p.baseline?' base':'')+(!v.valid?' bad':'');
    button.setAttribute('aria-pressed',String(n===selected));
    button.dataset.key=n;
    button.title=v.flags;
    const name=document.createElement('span');name.className='nm';name.textContent=n;
    if(!v.valid)name.append(' ◇');
    const bar=document.createElement('span'), ink=document.createElement('i');
    bar.className='track';ink.style.width=(100*t/top)+'%';bar.append(ink);
    const number=document.createElement('strong');number.textContent=pretty(t);
    button.append(name,bar,number);
    button.onclick=()=>{selected=n;paint();by('list').querySelector('[aria-pressed=true]').focus({preventScroll:true});};
    return button;
  }));
  text('baselineKey',l('Reference','Punkt odniesienia'));text('candidateKey',l('Matched','Zgodny obraz'));
  text('warnKey',l('Inspect differences','Sprawdź różnice'));
  const desc=descriptions[metric]||['The timers can overlap. Their sum will count some work twice.',
    'Niektóre zegary mierzą pracę równocześnie. Po zsumowaniu część czasu policzymy dwukrotnie.'];
  text('method',label(desc)+' '+(metric==='process_ms'?
    l('Warm-up runs are excluded.','Rozgrzewki są pominięte.'):
    l('Warm-ups and the first frame of each run are omitted.','Pominięto rozgrzewki i pierwszą klatkę każdego uruchomienia.')));
  text('mode',selected);by('check').className='status'+(m.valid?'':' bad');
  text('check',!m.rays?l('Failed ray test','Błąd testu promieni'):!m.stable?l('Varies on repeat','Brak powtarzalności'):
     m.valid?l('HDR + RGBA match','Zgodne HDR i RGBA'):l('Pixels differ','Różne piksele'));
  text('notice',!m.rays?l('Historical control. A distant parallel box fails the rejection test.','Próba historyczna. Test nie odrzucił odległego pudełka przy równoległym promieniu.'):
    !m.valid?l('Treat this path as a different output.','Ta ścieżka dała inny wynik obrazu.'):'');
  by('notice').hidden=m.valid;
  text('nameA',selected+' · ms');text('nameB',p.baseline+' · ms');
  text('valueA',pretty(ma));text('valueB',pretty(mb));
  text('rangeA',extent(a));text('rangeB',extent(b));
  const ok=m.valid&&ref.valid;
  text('legend',l('By run','Według serii')+'  ·  '+a.length+' '+l('pairs','par'));
  text('count',ok?l('Ratio ','Iloraz ')+p.baseline+'/'+selected+'  '+ratio(mb,ma):l('No ranking','Poza rankingiem'));
  chart(a,b,!m.valid,p.rounds);
  const data=[[l('Launches','Wywołania GPU'),'dispatches'],['glFlush','flushes'],
    [l('Batch','Paczka'),'batch'], [l('Strip height','Wysokość pasa'),'rows'],
    [l('BVH refits','Aktualizacje BVH'),'refits'],[l('Pose buffer','Bufor pozy'),'buffer_bytes']];
  by('counts').replaceChildren(...data.map(([name,k])=>{
    const d=document.createElement('div'), label=document.createElement('span'), b=document.createElement('b');
    label.textContent=name;const [lo,hi]=m.counts[k],format=x=>k==='buffer_bytes'?num(x/1048576,2):String(x);
    b.textContent=(lo===hi?format(lo):format(lo)+'–'+format(hi))+(k==='buffer_bytes'?' MiB':'');
    d.append(label,b);return d;
  }));
  text('cmd',m.flags+(m.shader==='base'?'':'   ·   GLSL / '+m.shader));
  text('audit',l('Changed pixels across ','Różniące się piksele w ')+m.checked+
    l(' images including warm-up and first frames',' obrazach, łącznie z rozgrzewką i pierwszymi klatkami')+' · HDR '+
    m.changes.f32+' · RGBA '+m.changes.rgba+'. '+(key.startsWith('geometry')?l('Experimental geometry branch.','Osobna gałąź geometrii.'):''));
  text('tableTitle',l('All paired observations','Wszystkie pary pomiarów'));
  table(a,b,p);source(p.digest,'sweeps/'+key+'.json');
}

function lightField(){
  const score=db.light,base=med(score.planes.total),fast=med(score.atlas.total);
  text('payoff',l('Full bake · ratio of medians','Całe przygotowanie · iloraz median'));
  text('ratio',ratio(base,fast));
  text('elapsed',num(base)+' s  →  '+num(fast)+' s');
  text('why',l('Four alternating pairs on the same GPU. Every linear RGB32F face, the six reflection images and the final packed cache matched bit for bit.',
      'Cztery pary w naprzemiennej kolejności na tej samej karcie. Wszystkie widoki RGB32F, sześć obrazów odbicia i wynikowy plik są zgodne bit w bit.'));
  text('diagramText',l('Six directions per probe. An atlas groups 9 × 9 probes per image.',
      'Sześć kierunków dla jednego punktu. Jedna plansza mieści 9 × 9 punktów.'));
  for(const name of ['planes','atlas']){
    const block=by(name),jobs=score[name],title=document.createElement('h2');
    title.textContent=name==='planes'?l('Separate faces','Oddzielne obrazy'):l('Packed atlas','Plansze');
    const files=document.createElement('p');files.className='quiet';
    files.textContent=jobs.files+l(' diffuse images + 6 reflections',' obrazów pola + 6 odbić');
    block.replaceChildren(title,files);
    for(const [k,t] of [['total',l('Full bake','Całość')],['field',l('Diffuse field','Pole światła')],['gpu',l('GPU trace · field','Śledzenie na GPU · pole')]]){
      const section=document.createElement('div'),line=document.createElement('div'),title=document.createElement('span');
      const value=document.createElement('b'),bar=document.createElement('div'),fill=document.createElement('i'),detail=document.createElement('small');
      section.className='panelrow';line.className='line';title.textContent=t;value.textContent=num(med(jobs[k]),3)+' s';
      line.append(title,value);bar.className='track';
      fill.style.width=100*med(jobs[k])/base+'%';fill.style.background=name==='planes'?'var(--sun)':'var(--cyan)';
      bar.append(fill);detail.textContent=jobs[k].map(x=>num(x,3)).join('  ·  ')+' s';
      section.append(line,bar,detail);block.append(section);
    }
  }
  source(score.digest,'probes.json');
}
function translate(){
  const device=db.device.join(' · '),gpu=db.device[0].split('/')[0];
  const frames=db.order.reduce((n,k)=>n+db.reports[k].rendered,0);
  document.documentElement.lang=l('en','pl');
  text('lang',l('PL','EN'));text('device',device);text('gpu',device);
  text('methodUrl',l('Method and limits','Metoda i ograniczenia'));
  by('theme').title=l('Switch light and dark','Zmień motyw');
  by('theme').setAttribute('aria-label',by('theme').title);
  by('tabs').hidden=!db.light;
  by('experiment').hidden=light;by('lighting').hidden=!light;
  by('sweep').setAttribute('aria-pressed',String(!light));by('light').setAttribute('aria-pressed',String(light));
  text('crumb',gpu+' / '+(light?l('405 probes','405 punktów'):db.order.length+l(' trials · ',' prób · ')+frames+l(' frames',' klatek')));
  text('headline',light?l('Lighting a workshop','Światło w pracowni'):l('Where the frame time goes','Ile czasu zajmuje klatka?'));
  text('sweep',l('Frame timings','Czasy klatek'));text('light',l('Light field','Pole światła'));
  text('caseLabel',l('Experiment','Eksperyment'));text('metricLabel',l('Measure','Pomiar'));
  select('case',db.order.map(k=>[k,names[k]]),key);select('metric',Object.entries(labels),metric);
  if(light)lightField();else paint();
}
by('sweep').onclick=()=>{light=false;translate();};
by('light').onclick=()=>{light=!!db.light;translate();};
by('lang').onclick=()=>{polish=!polish;translate();};
by('theme').onclick=()=>{
  const paper=document.documentElement.dataset.theme==='ink';
  document.documentElement.dataset.theme=paper?'paper':'ink';
  by('theme').setAttribute('aria-pressed',String(paper));
};
by('case').onchange=e=>{key=e.target.value;pick();paint();};
by('metric').onchange=e=>{metric=e.target.value;paint();};
let pending;
addEventListener('resize',()=>{clearTimeout(pending);pending=setTimeout(()=>{if(!light)paint();},90);});
pick();translate();
