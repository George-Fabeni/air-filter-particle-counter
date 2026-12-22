// webpage.h — dashboard servido pelo ESP32 (sem dependências externas: funciona offline no modo AP).
#pragma once
#include <pgmspace.h>

const char INDEX_HTML[] PROGMEM = R"rawliteral(<!doctype html>
<html lang="pt-BR"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Purificador</title>
<style>
:root{--bg:#fff;--fg:#1a1d21;--mut:#5f6670;--card:#f2f4f7;--ln:#d5d9df;--c1:#2563eb;--c2:#dc2626;--c3:#059669;--c4:#b45309;--ok:#059669;--wn:#b45309;--bad:#dc2626}
@media(prefers-color-scheme:dark){:root{--bg:#101317;--fg:#e8eaed;--mut:#9aa1ab;--card:#1b1f25;--ln:#38404a;--c1:#60a5fa;--c2:#f87171;--c3:#34d399;--c4:#fbbf24;--ok:#34d399;--wn:#fbbf24;--bad:#f87171}}
*{box-sizing:border-box}
body{margin:0 auto;padding:16px;max-width:900px;background:var(--bg);color:var(--fg);font:15px/1.4 system-ui,-apple-system,Segoe UI,sans-serif}
h1{font-size:20px;margin:0 0 2px}h2{font-size:15px;margin:22px 0 6px}
.sub{color:var(--mut);font-size:13px}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(140px,1fr));gap:10px;margin-top:12px}
.card{background:var(--card);border-radius:10px;padding:10px 12px}
.card b{display:block;font-size:22px;font-weight:600}
.card span{color:var(--mut);font-size:12px}
.big{grid-column:span 2}
.tag{font-size:12px;font-weight:600}
.bar{height:8px;background:var(--ln);border-radius:4px;overflow:hidden;margin-top:6px}
.bar i{display:block;height:100%;background:var(--c1)}
.rng{display:flex;gap:6px;flex-wrap:wrap;margin:14px 0 4px}
button,select,input{font:inherit;color:var(--fg)}
button{background:var(--card);border:1px solid var(--ln);border-radius:8px;padding:6px 12px;cursor:pointer}
button.on{background:var(--c1);border-color:var(--c1);color:#fff}
canvas{width:100%;height:170px;display:block}
.lg{font-size:12px;color:var(--mut);display:flex;gap:12px;flex-wrap:wrap}
.lg i{display:inline-block;width:10px;height:10px;border-radius:50%;margin-right:4px;vertical-align:middle}
details{margin-top:20px;background:var(--card);border-radius:10px;padding:10px 12px}
summary{cursor:pointer;font-weight:600}
label{display:block;margin:10px 0 2px;font-size:13px;color:var(--mut)}
input,select{width:100%;padding:6px 8px;background:var(--bg);border:1px solid var(--ln);border-radius:8px}
.row{display:grid;grid-template-columns:1fr 1fr;gap:10px}
.msg{font-size:13px;margin-top:8px;min-height:18px}
</style></head><body>
<h1>Purificador de ar</h1>
<div class="sub" id="live">conectando…</div>

<div class="grid">
  <div class="card big"><span>PM2.5 (µg/m³)</span><b id="pm25">–</b><span class="tag" id="cat"></span></div>
  <div class="card"><span>PM1.0 / PM10</span><b id="pm110">–</b></div>
  <div class="card"><span>Temperatura</span><b id="t">–</b></div>
  <div class="card"><span>Umidade</span><b id="rh">–</b></div>
  <div class="card"><span>Ventilador</span><b id="fan">–</b><span id="fan2"></span></div>
  <div class="card"><span>Filtro (sujeira estimada)</span><b id="flt">–</b>
    <div class="bar"><i id="fbar" style="width:0"></i></div><span id="flt2"></span></div>
</div>

<div class="rng" id="rng"></div>

<h2>Partículas (µg/m³)</h2>
<div class="lg"><span><i style="background:var(--c3)"></i>PM1.0</span><span><i style="background:var(--c1)"></i>PM2.5</span><span><i style="background:var(--c4)"></i>PM10</span></div>
<canvas id="c_pm"></canvas>
<h2>Temperatura (°C) e umidade (%)</h2>
<div class="lg"><span><i style="background:var(--c2)"></i>Temperatura</span><span><i style="background:var(--c1)"></i>Umidade</span></div>
<canvas id="c_th"></canvas>
<h2>Ventilador (%)</h2><canvas id="c_d"></canvas>

<details><summary>Ajustes</summary>
  <label>Modo</label>
  <select id="s_mode"><option value="1">Automático (pelo PM2.5)</option><option value="0">Manual</option></select>
  <label>Velocidade manual (%)</label><input id="s_man" type="number" min="0" max="100" step="1">
  <div class="row">
    <div><label>PM2.5 mínimo (µg/m³)</label><input id="s_lo" type="number" min="0" step="1"></div>
    <div><label>PM2.5 máximo (µg/m³)</label><input id="s_hi" type="number" min="1" step="1"></div>
  </div>
  <label>Velocidade mínima (%)</label><input id="s_min" type="number" min="10" max="100" step="1">
  <p><button id="save">Salvar</button> <button id="csv">Baixar histórico (CSV, 30 dias)</button></p>
  <div class="msg" id="msg"></div>
  <hr style="border:0;border-top:1px solid var(--ln);margin:14px 0">
  <button id="frst">Troquei o filtro (zerar estimativa)</button>
</details>

<script>
const $=id=>document.getElementById(id);
let hours=24,cfgLoaded=false;
const RANGES=[[1,'1 h'],[6,'6 h'],[24,'24 h'],[168,'7 dias'],[720,'30 dias']];
RANGES.forEach(([h,l])=>{const b=document.createElement('button');b.textContent=l;b.dataset.h=h;
  b.onclick=()=>{hours=h;mark();charts()};$('rng').appendChild(b)});
function mark(){[...$('rng').children].forEach(b=>b.classList.toggle('on',+b.dataset.h===hours))}
mark();

function cat(v){
  if(v<=9)return['Ótimo','--ok'];if(v<=15)return['Bom (dentro da meta OMS 24 h)','--ok'];
  if(v<=35)return['Moderado','--wn'];if(v<=55)return['Ruim para sensíveis','--wn'];return['Ruim','--bad']}

async function status(){
  try{
    const s=await (await fetch('/api/status')).json();
    $('live').textContent=s.pm_ok?'ao vivo':'aguardando o sensor de partículas…';
    $('pm25').textContent=s.pm25;const c=cat(s.pm25);$('cat').textContent=c[0];$('cat').style.color='var('+c[1]+')';
    $('pm110').textContent=s.pm1+' / '+s.pm10;
    $('t').textContent=s.env_ok?s.t.toFixed(1)+' °C':'–';
    $('rh').textContent=s.env_ok?s.rh.toFixed(0)+' %':'–';
    $('fan').textContent=s.duty+' %';$('fan2').textContent=(s.duty>=98?s.rpm+' rpm':'rpm n/d')+' · ~'+s.flow+' m³/h';
    $('flt').textContent=Math.min(s.filter_pct,999).toFixed(0)+' %';
    $('fbar').style.width=Math.min(s.filter_pct,100)+'%';
    $('flt2').textContent=s.filter_g.toFixed(2)+' g · '+s.filter_days.toFixed(0)+' dias ligado';
    if(s.rh>=85&&s.env_ok)$('live').textContent+=' · umidade alta: o PMS5003 tende a superestimar o PM2.5';
    if(!cfgLoaded){cfgLoaded=true;
      $('s_mode').value=s.cfg.auto?1:0;$('s_man').value=s.cfg.manual;$('s_lo').value=s.cfg.lo;$('s_hi').value=s.cfg.hi;$('s_min').value=s.cfg.min}
    if(!s.synced)fetch('/api/time?epoch='+Math.floor(Date.now()/1000),{method:'POST'});
  }catch(e){$('live').textContent='sem conexão com o purificador'}
}

function draw(cv,rows,defs,opt){
  const dpr=window.devicePixelRatio||1,w=cv.clientWidth,h=cv.clientHeight;
  cv.width=w*dpr;cv.height=h*dpr;const g=cv.getContext('2d');g.scale(dpr,dpr);
  const cs=getComputedStyle(document.documentElement),mut=cs.getPropertyValue('--mut'),ln=cs.getPropertyValue('--ln');
  g.font='11px system-ui';g.fillStyle=mut;
  if(rows.length<2){g.fillText('sem dados no período (o histórico só grava depois que o relógio é acertado)',8,20);return}
  const L=42,R=8,T=8,B=20,t0=rows[0][0],t1=rows[rows.length-1][0];
  let lo=1e9,hi=-1e9;
  rows.forEach(r=>defs.forEach(d=>{const v=r[d.i];if(v<lo)lo=v;if(v>hi)hi=v}));
  if(opt&&opt.zero)lo=Math.min(lo,0);
  if(hi-lo<(opt&&opt.min||1)){const m=(hi+lo)/2,hw=(opt&&opt.min||1)/2;lo=m-hw;hi=m+hw}
  const pad=(hi-lo)*.06;if(!(opt&&opt.zero))lo-=pad;hi+=pad;
  const X=t=>L+(t-t0)/(t1-t0||1)*(w-L-R),Y=v=>T+(1-(v-lo)/(hi-lo))*(h-T-B);
  g.strokeStyle=ln;g.lineWidth=1;g.textAlign='right';
  for(let k=0;k<=4;k++){const v=lo+(hi-lo)*k/4,y=Y(v);g.beginPath();g.moveTo(L,y);g.lineTo(w-R,y);g.stroke();
    g.fillText(Math.abs(hi-lo)<10?v.toFixed(1):v.toFixed(0),L-4,y+4)}
  g.textAlign='center';
  for(let k=0;k<=3;k++){const t=t0+(t1-t0)*k/3,d=new Date(t*1000);
    const s=hours<=24?d.toLocaleTimeString('pt-BR',{hour:'2-digit',minute:'2-digit'}):d.toLocaleDateString('pt-BR',{day:'2-digit',month:'2-digit'});
    g.fillText(s,Math.min(Math.max(X(t),L+14),w-R-14),h-5)}
  const step=(t1-t0)/(rows.length-1),gap=step*3+180;
  defs.forEach(d=>{g.strokeStyle=cs.getPropertyValue(d.c);g.lineWidth=1.8;g.beginPath();let pen=false,pt=0;
    rows.forEach(r=>{const x=X(r[0]),y=Y(r[d.i]);if(!pen||r[0]-pt>gap){g.moveTo(x,y);pen=true}else g.lineTo(x,y);pt=r[0]});g.stroke()});
}

let cache=[];
async function charts(){
  try{
    const j=await (await fetch('/api/history?hours='+hours)).json();cache=j.rows;
    // colunas: 0 ts, 1 pm1, 2 pm2.5, 3 pm10, 4 temp, 5 umid, 6 fan
    draw($('c_pm'),cache,[{i:1,c:'--c3'},{i:2,c:'--c1'},{i:3,c:'--c4'}],{zero:1,min:10});
    draw($('c_th'),cache,[{i:4,c:'--c2'},{i:5,c:'--c1'}],{min:4});
    draw($('c_d'),cache,[{i:6,c:'--c4'}],{zero:1,min:20});
  }catch(e){}
}

$('save').onclick=async()=>{
  const q=new URLSearchParams({mode:$('s_mode').value,manual:$('s_man').value,lo:$('s_lo').value,hi:$('s_hi').value,min:$('s_min').value});
  const r=await fetch('/api/set?'+q,{method:'POST'});
  $('msg').textContent=r.ok?'Salvo.':'Valores inválidos: '+await r.text();
};
$('csv').onclick=()=>{location.href='/api/history?hours=720&fmt=csv'};
$('frst').onclick=async()=>{
  if(!confirm('Confirma que o filtro foi trocado? A estimativa de sujeira volta a 0%.'))return;
  await fetch('/api/filter_reset',{method:'POST'});status();
};

status();charts();setInterval(status,5000);setInterval(charts,60000);
addEventListener('resize',()=>{clearTimeout(window._rz);window._rz=setTimeout(charts,200)});
</script></body></html>)rawliteral";
