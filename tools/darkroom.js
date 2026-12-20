// SPDX-License-Identifier: MIT
'use strict';
const q = id => document.getElementById(id);
let db=null, W=0, H=0, N=0, M=0, D=0, pixels=0, packet=null, working=false;
const img = q('image'), ctx = img.getContext('2d', {alpha:false,willReadFrequently:true});
let pl = navigator.language.toLowerCase().startsWith('pl');
const L = (en,polish) => pl ? polish : en;
const copy = {
  headline:['Paint the shutter','Maluj czas światłem'],
  load:['Open grade','Wczytaj'], save:['Save grade','Zapisz'],
  compare:['Hold for original','Przytrzymaj oryginał'],
  style:['Light & time','Światło i czas'], reset:['Reset','Od zera'],
  light:['Light groups','Grupy światła'], time:['Inside the exposure','Wewnątrz ekspozycji'],
  shutter:['Shutter','Migawka'],brush:['Time brush','Pędzel czasu'],
  off:['View','Widok'],pin:['Freeze','Zamroź'],erase:['Erase','Gumka'],clear:['Clear','Wyczyść'],
  undo:['Undo','Cofnij'],radius:['Brush size','Rozmiar pędzla'],
  more:['How it works','Jak to działa'],
  openPrint:['Open PNG','Otwórz PNG'], selectPrint:['Choose a PNG','Wybierz plik PNG'],
  welcome:['Light and time in one photograph','Światło i czas w jednym zdjęciu'],
  intro:['Drop a Forge PNG here. Change the lamps, choose the moment and paint where motion stops. Your next PNG can keep every layer.',
         'Przeciągnij tu PNG z Forge. Zmień światło, wybierz chwilę i zamaluj miejsca, w których ruch ma się zatrzymać. Zapisz obraz razem z warstwami.'],
  privacy:['Everything stays in this tab.','Plik zostaje na Twoim urządzeniu.'],
  grade:['Grade · JSON','Ustawienia · JSON'],
  png:['Flat PNG','Płaski PNG'], scene:['3D scene · .forge','Scena 3D · .forge'],
  restore:['Original .fneg','Oryginał .fneg'],pfm:['Develop HDR · PFM','Wywołaj HDR · PFM'],
  exactHint:['Full precision restores the recorded samples and verifies their SHA-256. Use a desktop with enough free memory.',
             'Pełna precyzja wymaga odtworzenia danych i sprawdzenia SHA-256. Wybierz komputer z zapasem wolnej pamięci.'],
  fineprint:['Live PNG includes the light layers, time samples and brush mask. Master PNG also keeps the original negative. Send the original file to keep these edits. Flat PNG exports the visible preview only.',
             'Live PNG zachowuje światła, fazy ruchu i maskę pędzla. Master PNG zawiera też pełny negatyw. Wyślij go jako plik, bo serwisy mogą usunąć warstwy. Płaski PNG zawiera sam podgląd.']
};
const labels = [['Light A','Lampy A'],['Light B','Lampy B'],['Emission','Emisja'],['Environment & rest','Otoczenie i reszta'],['Exposure','Ekspozycja']];
const names = {open:['Full exposure','Cały ruch'],single:['One moment','Jedna faza'],
  rear:['Rear curtain','Druga kurtyna'],split:['Double flash','Dwa błyski'],
  prism:['Colour over time','Barwy czasu'],cross:['Alternating lamps','Naprzemienne lampy']};
const palette = [
  [['Daylight','Dzień'], 'open', ['#ffffff','#ffffff','#ffffff','#ffffff'], [1,1,1,1,0], ['#ffcc7f','#65c3e3']],
  [['Afterglow','Smuga'], 'rear', ['#fff0c1','#83c5ff','#ffbf80','#a4cef0'],[1.4,1.22,1.04,.68,0],['#ffb450','#325590']],
  [['Two flashes','Podwójny błysk'], 'split', ['#ffd29a','#c5f6ff','#fce3a2','#c0d0ff'], [1.32,1.4,1.12,.6,.05],['#ff8b38','#00e8e4']],
  [['Prism','Pryzmat'], 'prism',['#ffbdfe','#affff9','#fff1ef','#e2c7ff'],[1.37,1.45,.84,.69,.14],['#ff6fb1','#655cf0']],
  [['Midnight','Północ'], 'cross',['#9982ff','#98faff','#62e6ff','#83a1ff'],[.76,1.56,.95,.36,-.18],['#5656ff','#79fff4']],
  [['Still','Stopklatka'], 'single',['#ffffff','#ffffff','#ffffff','#ffffff'],[1,1,1,1,0],['#ffffff','#bec7d8']]
];
const original = {shape:'open', colors:palette[0][2], values:palette[0][3], pick:M, look:0};
let s = {...original}, mode='off', ready=false, holding=false, paint=null;
let raw, field, pin, saved, baseImage, neutralReady=false, recompose=0, maskSize=0;
let mask=null;
const historyStack = [];
const thumbs = [], controls = [], looks = [];
const tr = a => a[pl?1:0];
const number = (x,k=0) => x.toFixed(k).replace('.',pl?',':'.');
const fmt = x => Math.abs(x)<.005 ? '0' : (x>0?'+':'−')+number(Math.abs(x),1);
const cap = (v,lo=0,hi=1) => Math.min(hi,Math.max(lo,v));
let start=0;
const ms = i => (db.phases[i].time-start)*1000;
const st = () => performance.now();
const set = (id,val) => { q(id).textContent=val; };
const pressed = (el,on) => el.setAttribute('aria-pressed',String(on));

function bytes64(b) {
  let chunks=[];
  for(let i=0;i<b.length;i+=24576) chunks.push(String.fromCharCode(...b.subarray(i,i+24576)));
  return btoa(chunks.join(''));
}
function decode(s) {
  const x=atob(s), b=new Uint8Array(x.length);
  for(let i=0;i<b.length;i++) b[i]=x.charCodeAt(i);
  return b;
}
function adjust(input) {
  input.style.setProperty('--at',100*(+input.value-input.min)/(input.max-input.min)+'%');
}
function weights(state, local, db=packet.db) {
  const N=db.phases.length, M=N>>1;
  // Entries are chronological, matching the JSON recipe. Renormalise for unequal samples.
  const shape=local?'single':state.shape;
  const rgba=state.colors.map(hex=>[1,3,5].map(i=>parseInt(hex.slice(i,i+2),16)/255));
  const table=Array.from({length:N},(_,i)=>{
    const x=M ? (i-M)/M : 0;
    return Array.from({length:4},(_,g)=>[0,1,2].map(c=>{
      if(!M) return 1;
      if(shape==='single') return i===state.pick ? 1:0;
      if(shape==='rear') return .17 + (i===N-1?3:0);
      if(shape==='prism') return .035+Math.exp(-((x-[.82,0,-.82][c])**2)*6.8);
      if(shape==='split') return .02+(i===0?[.11,.8,1][c]:i===N-1?[1,.42,.045][c]:0);
      if(shape==='cross') return g===0?Math.exp(-4.2*(x+1)):g===1?Math.exp(4.2*(x-1)):g===2?.07+(i===M?2:0):1;
      return 1;
    }));
  });
  for(let g=0;g<4;g++) for(let c=0;c<3;c++){
    let sum=0;
    for(let i=0;i<N;i++) sum+=table[i][g][c]*db.phases[i].samples;
    const gain=state.values[g]*Math.pow(2,state.values[4])*rgba[g][c]*db.samples/sum;
    for(let i=0;i<N;i++) table[i][g][c]*=gain;
  }
  return table;
}
function unpackGains(state, local=false) {
  const cube=weights(state,local), a=new Float32Array(D*256);
  const inverse=new Float64Array(256);
  for(let v=0;v<=255;v++) inverse[v]=Math.expm1(v*db.log/255)/1024;
  for(let i=0;i<N;i++) for(let g=0;g<4;g++) for(let c=0;c<3;c++){
    const scale=cube[i][g][c]*db.phases[i].samples/db.samples;
    for(let v=0;v<=255;v++) a[((12*i+3*g+c)<<8)+v]=inverse[v]*scale;
  }
  return a;
}
let basis=null, shapeKey='', pinKey='';
function gains(state) {
  const values=new Float64Array(12);
  for(let k=0;k<12;k++){
    const g=(k/3)|0,t=1+(k%3)*2;
    const tint=parseInt(state.colors[g].slice(t,t+2),16)/255;
    values[k]=Math.pow(2,state.values[4])*state.values[g]*tint;
  }
  return values;
}
// Cache an RGB triplet per light group. A gain or tint edit never revisits the nine shutter phases.
function integrate(state,dest,local=false) {
  const key=state.shape==='single'?'single'+state.pick:state.shape;
  const amount=gains(state);
  if(local || state.shape==='single') {
    const signature=[state.pick,...amount].join('|');
    if(local && pinKey===signature) return;
    if(local) pinKey=signature;
    const map=unpackGains(state,true).subarray(state.pick*12*256);
    reduceMoment(raw,map,dest,state.pick*12,D);
    return;
  }
  if(key!==shapeKey){
    const white={...state,colors:['#ffffff','#ffffff','#ffffff','#ffffff'],values:[1,1,1,1,0]};
    const lookup=unpackGains(white);
    if(!basis)basis=new Float32Array(pixels*12);
    filterTime(raw,lookup,basis,D);
    shapeKey=key;
  }
  adjustGains(basis,amount,dest);
}
function reduceMoment(data,map,out,first,stride){
  for(let p=first,k=0;k<out.length;k+=3,p+=stride){
    out[k]=map[data[p]]+map[768+data[p+3]]+map[1536+data[p+6]]+map[2304+data[p+9]];
    out[k+1]=map[256+data[p+1]]+map[1024+data[p+4]]+map[1792+data[p+7]]+map[2560+data[p+10]];
    out[k+2]=map[512+data[p+2]]+map[1280+data[p+5]]+map[2048+data[p+8]]+map[2816+data[p+11]];
  }
}
function filterTime(data,map,out,stride){
  for(let p=0,k=0;p<data.length;p+=stride,k+=12){
    for(let g=0;g<12;g+=3){
      let r=0,b=0,a=0;
      for(let j=g;j<stride;j+=12){
        r+=map[(j<<8)+data[p+j]];
        a+=map[(j<<8)+256+data[p+j+1]];
        b+=map[(j<<8)+512+data[p+j+2]];
      }
      out[k+g]=r;out[k+g+1]=a;out[k+g+2]=b;
    }
  }
}
function adjustGains(data,a,dst){
  for(let p=0,k=0;p<data.length;p+=12,k+=3){
    dst[k]=data[p]*a[0]+data[p+3]*a[3]+data[p+6]*a[6]+data[p+9]*a[9];
    dst[k+1]=data[p+1]*a[1]+data[p+4]*a[4]+data[p+7]*a[7]+data[p+10]*a[10];
    dst[k+2]=data[p+2]*a[2]+data[p+5]*a[5]+data[p+8]*a[8]+data[p+11]*a[11];
  }
}
function curve(a){const v=Math.max(0,a);return Math.min(1,v*(2.51*v+.03)/(v*(2.43*v+.59)+.14));}
const levels = new Float32Array(8193);
for(let i=0;i<levels.length;i++) levels[i]=Math.pow(i/8192,1/2.24);
function gamma(x) { return levels[cap(Math.round(x*8192),0,8192)]; }
function tone(data,k,r,g,b,dx,dy) {
  const factor=.76*db.gain*(1.02-.57*(dx*dx+dy*dy));
  r*=factor;g*=factor;b*=factor;
  const white=.065*curve(.2126*r+.7152*g+.0722*b);
  r=.935*curve(r)+white;g=.935*curve(g)+white;b=.935*curve(b)+white;
  const y=.2126*r+.7152*g+.0722*b, sat=db.saturation;
  data[k]=255*(.994*gamma(y+(r-y)*sat)+.005);
  data[k+1]=255*(.99*gamma(y+(g-y)*sat)+.011);
  data[k+2]=255*(.985*gamma(y+(b-y)*sat)+.018);
  data[k+3]=255;
}
function redraw(x0=0,y0=0,x1=W,y1=H) {
  if(!ready) return;
  const dst=saved.data;
  for(let y=y0;y<y1;y++) for(let x=x0;x<x1;x++) {
    const p=y*W+x,j=3*p,t=mask[p]/255,u=1-t;
    tone(dst,p*4,field[j]*u+pin[j]*t,field[j+1]*u+pin[j+1]*t,field[j+2]*u+pin[j+2]*t,
         (x+.5)/W-.5,(y+.5)/H-.5);
  }
  if(!holding) ctx.putImageData(saved,0,0,x0,y0,x1-x0,y1-y0);
}
function display(){
  if(!ready)return;
  recompose=0;
  const t=st();
  integrate(s,field);
  integrate(s,pin,true);
  redraw();
  if(!neutralReady){
    baseImage=ctx.getImageData(0,0,W,H);
    neutralReady=true;
  }
  set('clock', number(st()-t,1)+' ms  ·  '+L('local mix','lokalny miks'));
}
function schedule(){
  if(ready&&!recompose)recompose=requestAnimationFrame(display);
}
function flush(){
  if(recompose){cancelAnimationFrame(recompose);display();}
}
function showReference(on) {
  if(!ready)return;
  holding=on;pressed(q('hold'),on);q('over').hidden=!on;
  ctx.putImageData(on?baseImage:saved,0,0);
}
function makeThumb(canvas,i){
  const c=canvas.getContext('2d',{alpha:false}), w=canvas.width=Math.max(1,Math.min(144,Math.round(104*W/H))),
        h=canvas.height=Math.max(1,Math.min(104,Math.round(w*H/W)));
  const out=c.createImageData(w,h),row=12*i;
  const lut=Array.from({length:256},(_,j)=>Math.expm1(db.log*j/255)/1024);
  for(let y=0;y<h;y++)for(let x=0;x<w;x++){
    let k=(Math.floor((y+.5)*H/h)*W+Math.floor((x+.5)*W/w))*D+row;
    let r=0,g=0,b=0;
    for(let j=0;j<12;j+=3){
      r+=lut[raw[k+j]];g+=lut[raw[k+j+1]];b+=lut[raw[k+j+2]];
    }
    tone(out.data,4*(y*w+x),r,g,b,(x+.5)/w-.5,(y+.5)/h-.5);
  }
  c.putImageData(out,0,0);
}

function refreshControls(){
  for(let i=0;i<5;i++){
    const {color,slider,output}=controls[i];
    if(color)color.value=s.colors[i];
    slider.value=String(s.values[i]);
    adjust(slider);
    output.value=(i===4?number(s.values[i],2)+' EV':number(s.values[i],2)+'×');
  }
  looks.forEach((b,i)=>pressed(b,i===s.look));
  thumbs.forEach((b,i)=>pressed(b,i===s.pick));
  q('shape').value=s.shape;
  set('time',fmt(ms(s.pick))+' ms  ·  '+(s.pick+1)+' / '+N);
  document.querySelectorAll('#modes button').forEach(b=>pressed(b,b.dataset.mode===mode));
  q('diameter').value=Math.max(1,Math.round(+q('radius').value*Math.min(W,H)/50))+' px';
  adjust(q('radius'));
  q('stroke').hidden=mode==='off';
  img.classList.toggle('active',mode!=='off');
  q('cursor').style.display='none';
  q('undo').disabled=historyStack.length===0;
  q('clear').disabled=!maskSize;
  set('prompt',mode==='off'
    ? L('Pick Freeze, then paint where you want just one instant of the exposure.','Wybierz „Zamroź” i zamaluj miejsce, w którym chcesz zatrzymać ruch.')
    : L('Drag on the picture. The selected moment applies to the entire mask.','Maluj po obrazie. Wybór chwili zmienia cały zamalowany obszar.'));
  set('hint',mode==='off'
    ? L('Pick a frame to isolate that instant. Hold the original button or Space to compare.','Kliknij miniaturę, aby wybrać jedną chwilę. Przytrzymaj przycisk oryginału lub spację, aby porównać.')
    : L('Choose the moment for the brush. The background keeps its current shutter.','Wybierz chwilę dla pędzla. Reszta kadru zachowa swoje rozmycie.'));
}
function translate(){
  document.documentElement.lang=pl?'pl':'en';
  document.querySelectorAll('[data-text]').forEach(el=>{el.textContent=tr(copy[el.dataset.text]);});
  set('lang',L('PL','EN'));
  if(!db)return;
  q('bundle').title=L('Save an editable PNG with all layers','Zapisz PNG razem z warstwami');
  q('bundle').setAttribute('aria-label',q('bundle').title);
  set('over',L('Original exposure','Oryginalna ekspozycja'));
  set('resolution',W+' × '+H+'  ·  '+db.samples+' spp  ·  '+N+' '+L('phases','faz'));
  set('source','SHA-256  '+db.source.slice(0,14)+'…');
  q('source').title=db.source;
  for(let k of ['load','save']) {
    q(k).title=tr(copy[k])+' JSON';
    q(k).setAttribute('aria-label',q(k).title);
  }
  img.setAttribute('aria-label',L('Developed exposure. Use Freeze or Erase to edit the mask.',
                                  'Podgląd ekspozycji. Wybierz Zamroź lub Gumkę, aby edytować maskę.'));
  q('shape').setAttribute('aria-label',tr(copy.shutter));
  looks.forEach((b,i)=>{b.lastChild.textContent=tr(palette[i][0]);});
  [...q('shape').options].forEach(o=>{o.textContent=tr(names[o.value]);});
  controls.forEach(({color,label,slider},i)=>{
    label.textContent=tr(labels[i]);
    slider.setAttribute('aria-label',label.textContent);
    if(color)color.setAttribute('aria-label',L('Tint ','Barwa · ')+label.textContent);
  });
  thumbs.forEach((b,i)=>{
    const text=fmt(ms(i))+' ms';
    b.title=text+'  ·  '+db.phases[i].samples+' spp';
    b.lastChild.textContent=i===M?'0':(ms(i)>0?'+':'−')+Math.round(Math.abs(ms(i)));
    b.setAttribute('aria-label',L('Moment ','Chwila ')+(i+1)+', '+text);
  });
  refreshControls();
}
function choose(index){
  if(!ready)return;
  const [,shape,colors,values]=palette[index];
  s={shape,colors:colors.slice(),values:values.slice(),look:index,pick:s.pick};
  set('message','');refreshControls();schedule();
}
function construct(){
  for(const name of Object.keys(names)) {
    const o=document.createElement('option');
    o.value=name;q('shape').append(o);
  }
  palette.forEach((look,i)=>{
    const b=document.createElement('button'), swatch=document.createElement('i');
    swatch.style.background='linear-gradient(125deg,'+look[4].join(',')+')';
    b.append(swatch,document.createElement('span'));
    b.onclick=()=>choose(i);
    looks.push(b);q('looks').append(b);
  });
  for(let i=0;i<5;i++){
    const line=document.createElement('div'), label=document.createElement('label');
    const output=document.createElement('output'), slider=document.createElement('input');
    const color=i===4?null:document.createElement('input');
    line.className='strip';
    if(color) {
      color.type='color';color.id='tint'+i;
      color.oninput=()=>{s.colors[i]=color.value;s.look=-1;refreshControls();schedule();};
      line.append(color);
    }else{
      const unit=document.createElement('span');
      unit.className='ev';unit.textContent='EV';line.append(unit);
    }
    slider.type='range';slider.id='val'+i;label.htmlFor=slider.id;
    slider.min=i===4?-3:0;slider.max=i===4?3:4;slider.step=.01;
    slider.oninput=()=>{s.values[i]=+slider.value;s.look=-1;refreshControls();schedule();};
    line.append(label,output,slider);
    controls.push({slider,label,color,output});
    q('sliders').append(line);
  }
  q('phases').style.setProperty('--n',N>1?N:4);
  for(let i=0;i<N;i++){
    const b=document.createElement('button'), c=document.createElement('canvas');
    b.className='thumb';
    b.append(c,document.createElement('span'));
    b.onclick=()=>{
      if(!ready)return;
      s.pick=i;
      if(mode==='off'){s.shape='single';s.look=-1;}
      refreshControls();schedule();
    };
    q('phases').append(b);thumbs.push(b);
  }
  translate();
}
function updateMask(){
  maskSize=mask.some(x=>x>0)?1:0;
  q('clear').disabled=!maskSize;
  q('undo').disabled=!historyStack.length;
}
function remember(){
  if(historyStack.length>=Math.min(14,Math.max(1,Math.floor(16000000/pixels))))historyStack.shift();
  historyStack.push(mask.slice());
  q('undo').disabled=false;
}
function point(e) {
  const box=img.getBoundingClientRect();
  return {x:cap((e.clientX-box.left)/box.width)*W,y:cap((e.clientY-box.top)/box.height)*H};
}
function radius(){return Math.max(1,+q('radius').value*Math.min(W,H)/100);}
function position(p){
  const c=q('cursor').style;
  c.display=mode==='off'?'none':'block';
  c.width=radius()*200/W+'%';c.height=radius()*200/H+'%';
  c.left=100*p.x/W+'%';c.top=100*p.y/H+'%';
}
function stroke(from,to){
  const r=radius(), x0=Math.max(0,Math.floor(Math.min(from.x,to.x)-r)),y0=Math.max(0,Math.floor(Math.min(from.y,to.y)-r));
  const x1=Math.min(W,Math.ceil(Math.max(from.x,to.x)+r)), y1=Math.min(H,Math.ceil(Math.max(from.y,to.y)+r));
  const vx=to.x-from.x,vy=to.y-from.y,vv=vx*vx+vy*vy||1;
  for(let y=y0;y<y1;y++) for(let x=x0;x<x1;x++) {
    const px=x+.5-from.x,py=y+.5-from.y, t=cap((px*vx+py*vy)/vv);
    const d2=(px-vx*t)**2+(py-vy*t)**2;
    if(d2>=r*r)continue;
    const a=cap((1-d2/(r*r))*1.55),amount=Math.round(255*a*a*(3-2*a));
    const i=y*W+x;
    mask[i]=mode==='erase'?Math.min(mask[i],255-amount):Math.max(mask[i],amount);
  }
  if(x1>x0&&y1>y0)redraw(x0,y0,x1,y1);
}
function download(blob,name){
  const a=document.createElement('a'),url=URL.createObjectURL(blob);
  a.href=url;a.download=name;document.body.append(a);a.click();a.remove();
  setTimeout(()=>URL.revokeObjectURL(url),4000);
}
function currentRecipe(){
  return {format:'forge-grade/1',source:db.source,gain:weights(s,false),paint:weights(s,true),
          mask:maskSize?bytes64(mask):null,settings:s};
}
function validateGrade(x,plate) {
  if(!x || x.format!=='forge-grade/1'||x.source!==plate.source)throw Error('origin');
  const n=plate.phases.length,count=plate.width*plate.height;
  const state=x.settings, {colors,values,pick,look,shape}=state||{};
  if(!Array.isArray(colors)||colors.length!==4||!colors.every(c=>typeof c==='string'&&/^#[a-f0-9]{6}$/i.test(c))||
     !Array.isArray(values)||values.length!==5||!values.every((v,i)=>Number.isFinite(v)&&v>=(i===4?-3:0)&&v<=(i===4?3:4))||
     !Number.isInteger(look)||look< -1||look>=palette.length||!Number.isInteger(pick)||pick<0||pick>=n||
     typeof shape!=='string'||!Object.hasOwn(names,shape))throw Error('settings');
  if(x.mask!==null && (typeof x.mask!=='string' || x.mask.length!==Math.ceil(count/3)*4))throw Error('mask');
  const fresh=x.mask===null?new Uint8Array(count):decode(x.mask);
  if(fresh.length!==count)throw Error('mask');
  for(const [key,local] of [['gain',false],['paint',true]]) {
    const expected=weights(state,local,plate);
    if(!Array.isArray(x[key])||x[key].length!==n)throw Error('gains');
    for(let i=0;i<n;i++) {
      const row=x[key][i];
      if(!Array.isArray(row)||row.length!==4||!row.every((v,g)=>Array.isArray(v)&&v.length===3&&
        v.every((z,c)=>Number.isFinite(z)&&z>=0&&z<=1024&&Math.abs(expected[i][g][c]-z)<1e-8)))throw Error('gain mismatch');
    }
  }
  return {state:{colors,values,shape,pick,look},fresh};
}
function loadGrade({state,fresh}){
  historyStack.length=0;
  s=state;mask.set(fresh);mode='off';
  updateMask();refreshControls();schedule();
  set('message',L('Grade restored.','Ustawienia i maska wczytane.'));
}
async function load(file) {
  try {
    if(!file || file.size>2*pixels+1048576)throw Error('size');
    const before=db;
    const x=JSON.parse(await file.text());
    if(before===db && !working)loadGrade(validateGrade(x,db));
  } catch {
    set('message',L('Choose a grade saved in this negative’s editor.','Wybierz ustawienia zapisane w edytorze tego negatywu.'));
  }
}

function status(message,failed=false) {
  q('notice').hidden=!message;
  q('notice').classList.toggle('error',failed);
  set('notice',message);
}
function lock(on){
  working=on;
  q('sheet').inert=on;
  for(const id of ['bundle','openPrint','selectPrint','lang'])q(id).disabled=on;
}
function begin(action){
  lock(true);
  let percent=-1;
  status(action+'…');
  return ratio=>{
    const value=Math.round(100*ratio);
    if(percent!==value)status(action+'… '+value+'%');
    percent=value;
  };
}
async function openPicture(file) {
  if(working || !file)return;
  const progress=begin(L('Checking light layers','Sprawdzam warstwy światła'));
  document.documentElement.dataset.ready='loading';
  try {
    const decoded=await LightPrint.open(file,progress);
    const grade=decoded.grade?validateGrade(decoded.grade,decoded.db):null;
    activate(decoded,grade);
    status('');
  } catch (e) {
    status(e.message==='plain'
      ?L('This looks like a flat image. Choose a Live or Master PNG saved by Forge.',
         'Ten plik nie ma warstw Forge. Wybierz oryginalny plik Live PNG lub Master PNG.')
      :e.message==='browser'
        ?L('Open this file locally in a current desktop browser.','Otwórz plik lokalnie w aktualnej przeglądarce.')
        :L('Could not verify this exposure. Check the original file.','Nie udało się potwierdzić poprawności danych. Sprawdź oryginalny plik.'));
  } finally {
    q('notice').classList.toggle('error',!q('notice').hidden);
    lock(false);
    document.documentElement.dataset.ready=String(ready);
  }
}
async function savePrint(){
  if(!ready||working)return;
  updateMask();flush();showReference(false);
  const grade=currentRecipe();
  begin(L('Saving an editable PNG','Zapisuję PNG z warstwami'));
  try{
    validateGrade(grade,db);
    const blob=await LightPrint.write(packet,img,grade);
    download(blob,'forge-'+db.frame+(db.stage?'-stage':'')+(db.master?'-master':db.compact?'-compact':'-live')+'.png');
    status('');
    set('message',L('Edited PNG ready. Open it again to keep working on the same exposure.',
                    'PNG jest gotowy. Otwórz go ponownie, żeby wrócić do ustawień i maski.'));
  }catch{
    status(L('Could not save this exposure.','Nie udało się zapisać obrazu z warstwami.'),true);
  }finally{lock(false);}
}
async function precision(format) {
  if(!ready||working||!db.master)return;
  updateMask();flush();showReference(false);
  const progress=begin(L('Rebuilding and verifying the negative','Odtwarzam i sprawdzam negatyw'));
  try{
    const original=await LightPrint.restore(packet,progress);
    const data=format==='fneg'?new Blob([original],{type:'application/octet-stream'}):
      LightPrint.pfm(db,LightPrint.develop(db,original,currentRecipe(),mask));
    download(data,'forge-'+db.frame+'.'+format);
    status('');
    set('message',L('Original samples verified. SHA-256 matches.','Oryginalne dane potwierdzone. Suma SHA-256 jest zgodna.'));
  }catch{
    status(L('Could not restore a verified Master. Check the file or use the Python reader.',
             'Nie udało się potwierdzić negatywu. Sprawdź plik lub użyj czytnika w Pythonie.'),true);
  }finally{lock(false);}
}

function bind(){
  q('lang').onclick=()=>{pl=!pl;translate();};
  q('reset').onclick=()=>{
    if(!ready)return;
    historyStack.length=0;mask.fill(0);updateMask();mode='off';s.pick=M;choose(0);
  };
  q('shape').onchange=()=>{
    s.shape=q('shape').value;s.look=-1;refreshControls();schedule();
  };
  for(let b of q('modes').children)b.onclick=()=>{mode=b.dataset.mode;refreshControls();};
  q('radius').oninput=refreshControls;
  q('undo').onclick=()=>{if(historyStack.length){mask.set(historyStack.pop());updateMask();redraw();}};
  q('clear').onclick=()=>{if(maskSize){remember();mask.fill(0);updateMask();redraw();}};
  img.onpointerdown=e=>{
    if(!ready||holding||mode==='off'||e.button!==0||paint)return;
    e.preventDefault();flush();remember();
    img.setPointerCapture(e.pointerId);
    const p=point(e);paint={pointer:e.pointerId,p};position(p);stroke(p,p);
  };
  img.onpointermove=e=>{
    if(!ready||mode==='off'||holding)return;
    const p=point(e);position(p);
    if(paint&&paint.pointer===e.pointerId){
      stroke(paint.p,p);paint.p=p;
    }
  };
  img.onpointerleave=()=>{q('cursor').style.display='none';};
  img.onlostpointercapture=img.onpointerup=img.onpointercancel=e=>{
    if(paint&&paint.pointer===e.pointerId){paint=null;updateMask();}
    if(e.pointerType!=='mouse')q('cursor').style.display='none';
  };
  const button=q('hold');
  button.onpointerdown=e=>{if(ready){button.setPointerCapture(e.pointerId);showReference(true);}};
  button.onpointerup=button.onlostpointercapture=button.onpointercancel=()=>showReference(false);
  button.oncontextmenu=e=>e.preventDefault();
  addEventListener('keydown',e=>{
    if(!ready||working||e.altKey||e.ctrlKey||e.metaKey||e.repeat)return;
    if(e.code==='Space'&&(e.target===document.body||e.target===button||e.target===img)){
      e.preventDefault();showReference(true);
    }
    if(e.code==='Enter'&&e.target===button){e.preventDefault();showReference(true);}
  });
  addEventListener('keyup',e=>{if((e.code==='Space'||e.code==='Enter')&&holding)showReference(false);});
  addEventListener('blur',()=>{if(holding)showReference(false);});
  q('png').onclick=()=>{
    if(!ready)return;
    flush();showReference(false);
    img.toBlob(blob=>{if(blob)download(blob,'forge-'+db.frame+'.png');},'image/png');
  };
  q('save').onclick=()=>{
    if(!ready)return;
    updateMask();
    download(new Blob([JSON.stringify(currentRecipe())],{type:'application/json'}),'forge-'+db.frame+'.json');
  };
  q('load').onclick=()=>{if(ready)q('file').click();};
  q('file').onchange=e=>{const file=e.target.files[0];if(file)load(file);e.target.value='';};
}
function activate(decoded,grade) {
  if(recompose)cancelAnimationFrame(recompose);
  ready=false;holding=false;paint=null;neutralReady=false;recompose=0;
  q('over').hidden=true;pressed(q('hold'),false);
  packet=decoded;db=decoded.db;raw=decoded.raw;
  W=db.width;H=db.height;N=db.phases.length;M=N>>1;D=N*12;pixels=W*H;
  start=db.phases[M].time;
  s={...original,colors:original.colors.slice(),values:original.values.slice(),pick:M};
  mode='off';maskSize=0;mask=new Uint8Array(pixels);
  historyStack.length=0;thumbs.length=0;controls.length=0;looks.length=0;
  basis=null;shapeKey='';pinKey='';
  for(const name of ['shape','sliders','phases','looks'])q(name).replaceChildren();
  img.width=W;img.height=H;
  q('kind').classList.toggle('master',db.master);
  set('kind',(db.master?'MASTER':db.compact?'COMPACT':'LIVE')+(db.stage?' · 3D':''));
  q('scene').hidden=!db.stage;
  set('bundleLabel',db.master?'Master PNG':db.compact?'Compact PNG':'Live PNG');
  q('kind').title=db.compact?L('First, middle and last preview samples preserved. Others approximate.',
                               'Pierwsza, środkowa i ostatnia faza podglądu zachowane. Pozostałe są przybliżone.'):'';
  set('message','');
  q('welcome').hidden=true;
  q('bundle').hidden=q('sheet').hidden=q('footer').hidden=false;
  q('exact').hidden=!db.master;
  field=new Float32Array(pixels*3);pin=new Float32Array(pixels*3);
  saved=ctx.createImageData(W,H);
  construct();
  thumbs.forEach((b,i)=>makeThumb(b.firstChild,i));
  ready=true;display();
  if(grade){loadGrade(grade);flush();}
  q('busy').hidden=true;
}

function boot(){
  bind();translate();
  q('openPrint').onclick=q('selectPrint').onclick=()=>q('picture').click();
  q('picture').onchange=e=>{const file=e.target.files[0];e.target.value='';openPicture(file);};
  q('restore').onclick=()=>precision('fneg');
  q('pfm').onclick=()=>precision('pfm');
  q('bundle').onclick=savePrint;
  q('scene').onclick=async()=>{
    if(!ready||working||!packet.scene)return;
    begin(L('Checking 3D scene','Sprawdzam scenę 3D'));
    try{
      const data=await LightPrint.extract(packet);
      download(new Blob([data],{type:'application/octet-stream'}),'forge-'+db.frame+'.forge');
      status('');
      set('message',L('Original 3D scene verified. Save the lighting grade separately as JSON.',
                      'Scena 3D sprawdzona. Ustawienia światła możesz osobno zapisać jako JSON.'));
    }catch{
      status(L('Scene verification failed. Check the original file.',
               'Weryfikacja sceny nie powiodła się. Sprawdź oryginalny plik.'),true);
    }finally{lock(false);}
  };
  addEventListener('dragover',e=>{e.preventDefault();document.body.classList.add('drag');});
  addEventListener('dragleave',e=>{if(!e.relatedTarget)document.body.classList.remove('drag');});
  addEventListener('drop',e=>{
    e.preventDefault();document.body.classList.remove('drag');
    const file=e.dataTransfer.files[0];
    if(file && ready && !working && file.name.toLowerCase().endsWith('.json'))load(file);
    else openPicture(file);
  });
  const embedded=JSON.parse(q('data').textContent);
  q('data').remove();
  if(embedded)openPicture(new Blob([decode(embedded)],{type:'image/png'}));
}
boot();
