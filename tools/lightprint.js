// SPDX-License-Identifier: MIT
// FGP1 and FGP2. Keep the master strips on disk until a full reconstruction is requested.
'use strict';
const LightPrint = (() => {
  const magic = [137,80,78,71,13,10,26,10];
  const crcTable = Uint32Array.from({length:256},(_,i)=>{
    for(let b=0;b<8;b++) i=(i>>>1)^((i&1)?0xedb88320:0);
    return i;
  });
  const encoder = new TextEncoder();
  const hex = a => Array.from(a,v=>v.toString(16).padStart(2,'0')).join('');
  const word = x => x.toString(16).padStart(8,'0');
  const view = bytes => new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength);
  const bytes = async (file,a,b) => new Uint8Array(await file.slice(a,b).arrayBuffer());
  function ensure(valid, reason) { if(!valid)throw Error(reason); }
  function crc(data) {
    let v=0xffffffff;
    for(let i=0;i<data.length;i++) v=crcTable[(v^data[i])&255]^(v>>>8);
    return (v^0xffffffff)>>>0;
  }
  async function digest(data) {
    ensure(globalThis.crypto?.subtle,'browser');
    return hex(new Uint8Array(await crypto.subtle.digest('SHA-256',data)));
  }
  function chunk(name,data) {
    const out=new Uint8Array(data.length+12),lens=view(out);
    lens.setUint32(0,data.length);
    out.set(encoder.encode(name),4);
    out.set(data,8);
    lens.setUint32(out.length-4,crc(out.subarray(4,-4)));
    return out;
  }
  async function inflate(data,limit,exact=true) {
    const reader=new Blob([data]).stream().pipeThrough(new DecompressionStream('deflate')).getReader();
    const out=new Uint8Array(limit);
    let used=0;
    try {
      for(;;) {
        const {value,done}=await reader.read();
        if(done)break;
        ensure(used+value.length<=limit,'expansion');
        out.set(value,used);used+=value.length;
      }
    } finally { await reader.cancel(); }
    ensure(!exact || used===limit,'incomplete');
    return out.subarray(0,used);
  }
  function scan(file, first=8) {
    let at=first, count=0;
    return async () => {
      const start=at;
      ensure(++count<=12288 && start+12<=file.size,'structure');
      const len=view(await bytes(file,start,start+4)).getUint32(0);
      at=start+12+len;
      ensure(len<=33554432 && at<=file.size,'size');
      const entry=await bytes(file,start+4,at);
      const kind=String.fromCharCode(...entry.subarray(0,4));
      ensure(crc(entry.subarray(0,-4))===view(entry).getUint32(len+4),'crc');
      return {kind,start,end:at,body:entry.subarray(4,-4)};
    };
  }
  // Geometry is data only. Decode at most 64 MiB from nonoverlapping backward references.
  async function unpackStage(data) {
    const v=view(data);
    let at=0, cursor=0;
    function take(n) {
      ensure(at+n<=data.length,'stage length');
      const p=at;at+=n;return p;
    }
    const u=()=>v.getUint32(take(4),true);
    ensure(u()===0x31534746,'stage tag');
    const length=u(), checksum=u(), count=u();
    ensure(length>0 && length<=64*1024*1024 && !(length%4) && count>0 && count<=30,'stage header');
    const expected=hex(data.slice(take(32),at));
    const bytes=new Uint8Array(length), out=view(bytes);
    for(let s=0;s<count;s++){
      const n=u(), lanes=u(), back=u(), entries=u();
      ensure(n && cursor+n<=length/4 && (!back||(back>=n && back<=cursor)),'stage span');
      if(!lanes){
        ensure(!entries && !back,'stage literal');
        bytes.set(data.subarray(take(4*n),at),4*cursor);
      }else{
        ensure((lanes===4||lanes===8) && !(n%lanes) && entries<=65536,'stage lanes');
        if(!entries) {
          ensure(back,'stage copy');
          bytes.copyWithin(4*cursor,4*(cursor-back),4*(cursor-back+n));
        }else{
          const start=take(entries*32), blocks=Math.ceil(n/8), ids=take(2*blocks);
          const offsets=new Uint32Array(blocks);
          for(let k=0;k<blocks;k++){
            const item=v.getUint16(ids+2*k,true);
            ensure(item<entries,'stage token');
            offsets[k]=start+32*item;
          }
          const get=i=>data[offsets[i>>>5]+(i&31)];
          for(let i=n*4;i<blocks*32;i++) ensure(get(i)===0,'stage padding');
          const rows=n/lanes;
          for(let lane=0;lane<lanes;lane++){
            let sum=0;
            for(let j=0;j<rows;j++){
              const i=j+lane*rows, tag=get(i)|(get(i+n)<<8)|(get(i+2*n)<<16)|(get(i+3*n)<<24);
              sum=(sum+((tag>>>1)^-(tag&1)))>>>0;
              const p=4*(cursor+j*lanes+lane);
              out.setUint32(p,sum+(back?out.getUint32(p-4*back,true):0),true);
            }
          }
        }
      }
      cursor+=n;
    }
    ensure(cursor*4===length && at===data.length && crc(bytes)===checksum,'stage crc');
    ensure(await digest(bytes)===expected,'stage digest');
    return bytes;
  }
  function metadata(data,w,h) {
    const v=view(data),u=i=>v.getUint32(i,true),f=i=>v.getFloat32(i,true);
    ensure(v.byteLength>=136,'header');
    const compact=u(0)===0x32504746;
    ensure((compact && [0,2].includes(u(4))) || (u(0)===0x31504746 && u(4)<=3),'version');
    ensure(String.fromCharCode(...data.subarray(72,80))==='FGENEG1\n','negative');
    const master=!!(u(4)&1), stage=!!(u(4)&2), source=hex(data.subarray(8,40)), hash=hex(data.subarray(40,72));
    const samples=u(88),n=u(92),frame=u(96),fps=u(100),duration=f(112);
    ensure(w===u(80) && h===u(84) && u(128)===3 && u(132)===4 && !(u(104)&u(108)),'header');
    ensure(!compact || n>=5,'compact grid');
    ensure([1,3,5,7,9].includes(n) && samples>=n && samples<=4096 && fps>=1 && fps<=1000,'samples');
    ensure(w*h*12*n<=80*1024*1024 && v.byteLength===136+8*n+(master?1024:0),'size');
    ensure(duration>=0 && duration<=1 && [116,120,124].every(i=>Math.abs(f(i))<=1e6),'camera');
    const poses=[];
    for(let i=0;i<n;i++) {
      const step=((i+1)>>1)*(i%2?-1:1),count=u(136+8*i),time=f(140+8*i);
      ensure(count>0 && Number.isFinite(time),'phase');
      poses.push({step,samples:count,time,index:i});
    }
    ensure(poses.reduce((s,p)=>s+p.samples,0)===samples,'counts');
    const phases=poses.slice().sort((a,b)=>a.step-b.step);
    return {width:w,height:h,samples,frame,fps,duration,source,hash,master,stage,compact,poses,phases,
            saturation:f(116),gain:f(120),bloom:f(124),lamps:[word(u(104)),word(u(108))],
            log:Math.log1p(27*1024)};
  }
  function undoPrediction(data,raw,w,n,group) {
    const stride=n*3,rowSize=w*stride;
    for(let row=0;row<data.length;row+=rowSize){
      for(let j=row+stride;j<row+rowSize;j++) data[j]+=data[j-stride];
    }
    for(let j=0,k=group*3;j<data.length;j+=3,k+=12){
      const g=data[j+1];
      raw[k]=data[j]+g;raw[k+1]=g;raw[k+2]=data[j+2]+g;
    }
  }
  // Three protected time samples in pixel order. The other instants are
  // paired, stored as a spatially predicted sum and a signed YCoCg difference.
  function undoCompact(data,raw,w,h,n,group) {
    const keys=[0,n>>1,n-1],sides=[];
    for(let i=0;i<n;i++)if(!keys.includes(i))sides.push(i);
    const pixels=w*h, pairs=sides.length>>1, base=pixels*9;
    const stride=pixels*pairs, tail=base+3*stride;
    const clip=x=>x<0?0:x>255?255:x;
    const signed=x=>((x>>1)^-(x&1))*6;
    for(let j=0;j<pixels;j++) {
      const row=j%w===0, out=j*n*12+3*group;
      for(let k=0;k<3;k++){
        const i=j*9+k*3, t=out+keys[k]*12;
        if(!row)for(let c=0;c<3;c++)data[i+c]+=data[i+c-9];
        raw[t]=data[i]+data[i+1];raw[t+1]=data[i+1];raw[t+2]=data[i+2]+data[i+1];
      }
      for(let k=0;k<pairs;k++){
        const i=base+k*pixels+j, z=tail+k*pixels+j;
        const a=out+sides[2*k]*12, b=out+sides[2*k+1]*12;
        ensure(data[z]<=86 && data[z+stride]<=86 && data[z+2*stride]<=86,'temporal code');
        const co=signed(data[z]), y=signed(data[z+stride]), cg=signed(data[z+2*stride]);
        if(!row)for(let c=0;c<3;c++)data[i+c*stride]+=data[i+c*stride-1];
        for(let c=0;c<3;c++){
          const total=3*((data[i+c*stride]+(c===1?0:data[i+stride]))&255);
          ensure(total<=510,'temporal sum');
          const delta=c===1?y+cg:(c===0?y-cg+co:y-cg-co);
          const first=(total-delta+1)>>1;
          raw[a+c]=clip(first);raw[b+c]=clip(total-first);
        }
      }
    }
  }
  function strip(rec,i,layer,y,rows){
    const v=view(rec.body);
    ensure(rec.kind==='fgRX' && rec.body.length>16 && v.getUint32(0,true)===i &&
           v.getUint32(4,true)===layer && v.getUint32(8,true)===y && v.getUint32(12,true)===rows,'strip');
  }
  async function open(file,onProgress) {
    ensure(file && file.size<=512*1024*1024,'size');
    const signature=await bytes(file,0,8);
    ensure(magic.every((v,i)=>signature[i]===v),'plain');
    const next=scan(file), first=await next(), header=view(first.body);
    ensure(first.kind==='IHDR' && header.byteLength===13,'png');
    const w=header.getUint32(0), h=header.getUint32(4);
    ensure(w>0 && h>0 && w<=16384 && h<=16384 && w*h*12<=80*1024*1024,'size');
    ensure(first.body[8]===8 && [2,6].includes(first.body[9]) && first.body.slice(10).every(x=>!x),'png');
    let idat=0, started=false, closed=false, item=await next();
    while(item.kind!=='fgHD') {
      ensure(item.kind!=='IEND','plain');
      if(item.kind==='IDAT'){
        ensure(!closed,'nonconsecutive PNG data');
        started=true;
        idat+=item.body.length;
        ensure(idat<=33554432,'size');
      }else{
        ensure(/^[a-z][A-Za-z][A-Z][A-Za-z]$/.test(item.kind) && !['fgPV','fgPQ','fgRX','fgED','fgSC'].includes(item.kind),'cover');
        closed=started;
      }
      item=await next();
    }
    ensure(idat,'cover');
    const start=item.start, head=item.body, db=metadata(head,w,h), n=db.phases.length;
    const raw=new Uint8Array(w*h*n*12);
    for(let group=0;group<4;group++){
      item=await next();
      ensure(item.kind===(db.compact?'fgPQ':'fgPV') && item.body[0]===group,'layer');
      const data=await inflate(item.body.subarray(1),raw.length/4);
      if(db.compact)undoCompact(data,raw,w,h,n,group);
      else undoPrediction(data,raw,w,n,group);
      onProgress(item.end/file.size);
    }
    ensure(await digest(raw)===db.hash,'hash');
    let scene=null;
    if(db.stage){
      item=await next();
      ensure(item.kind==='fgSC','missing scene');
      // The PNG CRC was checked by scan(). Hold only a file slice while grading.
      ensure(item.body.length>=48 && view(item.body).getUint32(0,true)===0x31534746,'stage tag');
      scene=file.slice(item.start+8,item.end-4);
    }
    const core=file.slice(start,item.end);
    item=await next();
    let grade=null;
    if(item.kind==='fgED') {
      const json=await inflate(item.body,1048576+2*w*h,false);
      grade=JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(json));
      ensure(grade && grade.format==='forge-grade/1' && grade.source===db.source,'grade');
      item=await next();
    }
    const detailStart=item.start;
    if(db.master) {
      for(let i=0;i<n;i++) for(let y=0;y<h;y+=64) {
        for(const layer of [1,2,3,0]) {
          strip(item,i,layer,y,Math.min(64,h-y));
          item=await next();
        }
        onProgress(item.end/file.size);
      }
    }
    ensure(item.kind==='IEND' && item.body.length===0 && item.end===file.size,'end');
    return {db,raw,head,core,grade,scene,details:file.slice(detailStart,item.start)};
  }
  async function write(packet,canvas,grade) {
    const body=encoder.encode(JSON.stringify(grade));
    ensure(body.length<=1048576+canvas.width*canvas.height*2,'grade');
    const cover=await new Promise(resolve=>canvas.toBlob(resolve,'image/png'));
    ensure(cover && cover.size>=45,'canvas');
    const stream=new Blob([body]).stream().pipeThrough(new CompressionStream('deflate'));
    const record=chunk('fgED',new Uint8Array(await new Response(stream).arrayBuffer()));
    const end=await bytes(cover,cover.size-12,cover.size);
    ensure(chunk('IEND',new Uint8Array()).every((v,i)=>end[i]===v),'browser');
    return new Blob([cover.slice(0,-12),packet.core,record,packet.details,end],{type:'image/png'});
  }
  function layers(bytes,db,index) {
    const count=db.width*db.height*3;
    const pos=72+index*(8+count*16);
    return Array.from({length:4},(_,j)=>new Float32Array(bytes.buffer,pos+j*count*4,count));
  }
  async function restore(packet,onProgress) {
    const {db,head,raw,details}=packet;
    const {width:w,height:h,poses,source}=db;
    const n=poses.length, count=w*h*3;
    ensure(db.master && new Uint8Array(new Uint16Array([1]).buffer)[0]===1,'endian');
    const next=scan(details,0);
    const result=new Uint8Array(72+n*(8+count*16));
    result.set(head.subarray(72,136));
    result.set(encoder.encode('FGENEND\n'),result.length-8);
    const table=view(head.subarray(136+8*n));
    const total=new Float32Array(count);
    for(const phase of poses) {
      const i=phase.index, at=64+i*(8+count*16);
      result.set(head.subarray(136+i*8,144+i*8),at);
      const arrays=layers(result,db,i);
      const lookup=Float32Array.from({length:256},(_,j)=>table.getFloat32(j*4,true)*phase.samples);
      const first=(phase.step+(n>>1))*12;
      for(let y=0;y<h;y+=64) {
        const rows=Math.min(64,h-y),size=3*w*rows;
        for(const layer of [1,2,3,0]) {
          const rec=await next();
          strip(rec,i,layer,y,rows);
          const unzipped=await inflate(rec.body.subarray(16),size*4);
          const target=arrays[layer].subarray(3*y*w,3*y*w+size);
          const bits=new Uint32Array(target.buffer,target.byteOffset,size);
          for(let j=0,k=y*w*3,p=y*w*12*n+first+3*((layer+3)%4);j<size;j+=3,p+=12*n){
            for(let c=0;c<3;c++,k++) {
              const x=j+c, guess=lookup[raw[p+c]];
              target[x]=layer?guess:total[k]+guess;
              const folded=unzipped[x]|(unzipped[x+size]<<8)|(unzipped[x+2*size]<<16)|(unzipped[x+3*size]<<24);
              bits[x]+=(folded>>>1)^-(folded&1);
              const exact=target[x];
              ensure(Number.isFinite(exact),'float');
              total[k]=layer?total[k]+exact:exact;
            }
          }
        }
        onProgress((i+Math.min(1,(y+rows)/h))/(n+.25));
      }
    }
    ensure(await digest(result)===source,'master');
    onProgress(1);
    return result;
  }
  // Apply edits in scene-linear space. Subtract the preceding cumulative sum in capture order,
  // then accumulate *changes* in chronological order, matching the Python reference.
  function develop(db,negative,grade,mask) {
    const n=db.poses.length, count=3*db.width*db.height;
    const all=db.poses.map(p=>layers(negative,db,p.index));
    const value=Float64Array.from(all[n-1][0]);
    for(let i=0;i<n;i++) {
      const index=db.phases[i].index, [sum,a,b,e]=all[index];
      const prev=index?all[index-1][0]:null;
      const g=grade.gain[i],t=grade.paint[i];
      for(let j=0;j<count;j+=3){
        const m=mask[j/3]/255;
        for(let c=0;c<3;c++){
          const k=j+c;
          const rest=sum[k]-(prev?prev[k]:0)-a[k]-b[k]-e[k];
          value[k]+=a[k]*(g[0][c]+m*(t[0][c]-g[0][c])-1);
          value[k]+=b[k]*(g[1][c]+m*(t[1][c]-g[1][c])-1);
          value[k]+=e[k]*(g[2][c]+m*(t[2][c]-g[2][c])-1);
          value[k]+=rest*(g[3][c]+m*(t[3][c]-g[3][c])-1);
        }
      }
    }
    const neutral=grade.gain.flat(2).every(v=>v===1) && (!grade.mask || grade.paint.flat(2).every(v=>v===1));
    const rgb=new Float32Array(count);
    for(let i=0;i<count;i++){
      rgb[i]=(neutral?all[n-1][0][i]:Math.max(value[i],0))/db.samples;
      ensure(Number.isFinite(rgb[i]),'float');
    }
    return rgb;
  }
  function pfm(db,rgb) {
    const header=encoder.encode('PF\n'+db.width+' '+db.height+'\n-1.0\n');
    const step=db.width*3,reverse=new Float32Array(rgb.length);
    for(let i=0;i<rgb.length;i+=step) reverse.set(rgb.subarray(i,i+step),rgb.length-step-i);
    return new Blob([header,reverse],{type:'application/octet-stream'});
  }
  async function extract(packet) {
    ensure(packet.scene && packet.scene.size<=33554432,'scene');
    return unpackStage(new Uint8Array(await packet.scene.arrayBuffer()));
  }
  return {open,write,restore,develop,pfm,extract};
})();
