// BattCtrl, Version 2.1.0, Stand 2026-12-30
// SPDX-License-Identifier: MIT
// Weboberflaeche des BattCtrl.  Eine feste Seite; Daten kommen per /api/state (JSON),
// Aenderungen gehen per /api/set?schluessel=wert.  Keine externen Bibliotheken.
#pragma once

const char PAGE_HTML[] = R"BCPAGE(<!DOCTYPE html>
<html lang="de"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Smart Sunny Backup Meter Box</title>
<style>
:root{--bg:#f3f4f6;--card:#fff;--tx:#16202b;--mu:#647183;--ln:#dde2e8;--ac:#0b6bcb;--ok:#1a8f4c;--bad:#c62828;--warn:#b26a00;--c1:#a85f00;--c2:#1a8f4c;--c3:#7a4fc4}
@media(prefers-color-scheme:dark){:root{--bg:#12161c;--card:#1b222b;--tx:#e8edf2;--mu:#93a0b0;--ln:#2c3642;--ac:#4da3ff;--ok:#44c27a;--bad:#ff6b6b;--warn:#f0a83a;--c1:#f0a83a;--c2:#44c27a;--c3:#b693f5}}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--tx);font:15px/1.4 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
header{display:flex;align-items:center;gap:12px;flex-wrap:wrap;padding:12px 16px;max-width:1280px;margin:auto}
h1{font-size:19px;margin:0;font-weight:650}
h2{font-size:13px;margin:0 0 10px;color:var(--mu);font-weight:600;text-transform:uppercase;letter-spacing:.05em}
main{display:grid;gap:12px;padding:0 16px 24px;grid-template-columns:repeat(auto-fit,minmax(300px,1fr));max-width:1280px;margin:auto}
.card{background:var(--card);border:1px solid var(--ln);border-radius:12px;padding:14px}
.wide{grid-column:1/-1}
.tiles{display:grid;gap:12px;grid-template-columns:repeat(auto-fit,minmax(150px,1fr))}
.tile .l{color:var(--mu);font-size:13px}
.tile .v{font-size:27px;font-weight:650;font-variant-numeric:tabular-nums;white-space:nowrap}
.tile .s{font-size:13px;color:var(--mu);min-height:18px}
.k1{color:var(--c1)}.k2{color:var(--c2)}.k3{color:var(--c3)}.bad{color:var(--bad)}
.badge{display:inline-flex;align-items:center;gap:6px;padding:3px 10px;border-radius:99px;border:1px solid var(--ln);font-size:13px;white-space:nowrap}
.dot{width:9px;height:9px;border-radius:50%;background:var(--mu)}
.dot.ok{background:var(--ok)}.dot.bad{background:var(--bad)}
.badges{display:flex;gap:8px;flex-wrap:wrap}
.row{display:flex;align-items:center;justify-content:space-between;gap:10px;padding:7px 0;border-top:1px solid var(--ln)}
.row:first-of-type{border-top:0}
.row .n{flex:1;min-width:0}
.row small{display:block;color:var(--mu)}
button{font:inherit;color:inherit;background:var(--card);border:1px solid var(--ln);border-radius:8px;padding:6px 12px;cursor:pointer}
button:hover{border-color:var(--ac)}
button.pri{background:var(--ac);border-color:var(--ac);color:#fff}
.seg{display:inline-flex;border:1px solid var(--ln);border-radius:9px;overflow:hidden}
.seg button{border:0;border-radius:0;border-left:1px solid var(--ln)}
.seg button:first-child{border-left:0}
.seg button.on{background:var(--ac);color:#fff}
.step{display:inline-flex;align-items:center;gap:6px}
.step button{width:34px;height:34px;padding:0;font-size:19px;line-height:1}
.step .val{min-width:84px;text-align:center;font-variant-numeric:tabular-nums;border:1px dashed var(--ln);border-radius:8px;padding:6px 4px;cursor:pointer}
.step .val.chg{border-color:var(--warn);color:var(--warn)}
.sw{position:relative;width:46px;height:26px;flex:none}
.sw input{opacity:0;width:100%;height:100%;margin:0;position:absolute;cursor:pointer;z-index:1}
.sw span{position:absolute;inset:0;background:var(--ln);border-radius:99px;transition:.15s}
.sw span:before{content:"";position:absolute;width:20px;height:20px;left:3px;top:3px;background:#fff;border-radius:50%;transition:.15s;box-shadow:0 1px 2px #0005}
.sw input:checked+span{background:var(--ac)}
.sw input:checked+span:before{transform:translateX(20px)}
.alert{display:none;align-items:center;gap:12px;flex-wrap:wrap;margin:0 16px 12px;padding:12px 16px;border-radius:12px;background:var(--warn);color:#fff;font-weight:600;max-width:1248px}
.alert button{background:#fff;color:#16202b;border-color:#fff}
@media(min-width:1280px){.alert{margin-left:auto;margin-right:auto}}
.note{padding:8px 12px;border-radius:8px;border:1px solid var(--warn);color:var(--warn);margin-top:10px;display:none}
.legend{display:flex;gap:14px;flex-wrap:wrap;font-size:13px;margin-bottom:6px}
.legend i{display:inline-block;width:14px;height:3px;vertical-align:middle;margin-right:5px}
canvas{width:100%;height:260px;display:block}
table{border-collapse:collapse;width:100%;font-variant-numeric:tabular-nums}
td{padding:4px 0;border-top:1px solid var(--ln)}td:last-child{text-align:right}
tr:first-child td{border-top:0}
dialog{border:1px solid var(--ln);border-radius:12px;background:var(--card);color:var(--tx);padding:18px;min-width:270px}
dialog::backdrop{background:#0007}
dialog input{font:inherit;width:100%;padding:8px;margin:10px 0;border:1px solid var(--ln);border-radius:8px;background:var(--bg);color:var(--tx)}
.acts{display:flex;gap:8px;justify-content:flex-end;flex-wrap:wrap}
</style></head><body>
<header><h1>Smart Sunny Backup Meter Box</h1><div class="badges" id="badges"></div><span style="flex:1"></span><span class="badge" id="conn"><span class="dot"></span>verbinde…</span></header>
<div class="alert" id="adaptBar"><span style="flex:1" id="adaptTxt"></span><button id="btnAdaptStop">Abbrechen</button></div>
<main>
<section class="card wide"><div class="tiles">
<div class="tile"><div class="l">Netz</div><div class="v" id="tGrid">–</div><div class="s" id="sGrid"></div></div>
<div class="tile"><div class="l">Batterie</div><div class="v" id="tBatt">–</div><div class="s" id="sBatt"></div></div>
<div class="tile"><div class="l">Ladezustand</div><div class="v" id="tSoc">–</div><div class="s" id="sSoc"></div></div>
<div class="tile"><div class="l">Psbu an SBU</div><div class="v" id="tPsbu">–</div><div class="s" id="sPsbu"></div></div>
<div class="tile"><div class="l">Betrieb</div><div class="v" id="tMode">–</div><div class="s" id="sMode"></div></div>
</div><div class="s" id="state" style="margin-top:10px;color:var(--mu)"></div></section>

<section class="card wide"><div style="display:flex;gap:10px;align-items:center;flex-wrap:wrap;margin-bottom:10px">
<h2 style="margin:0">Verlauf</h2><div class="seg" id="segWin"></div><button id="btnPause">Anhalten</button><button id="btnCsv">CSV speichern</button>
<span id="recInfo" style="color:var(--mu);font-size:13px"></span></div>
<div class="legend"><span><i style="background:var(--c1)"></i>Netz (+ Bezug)</span><span><i style="background:var(--c2)"></i>Batterie (+ Entladen)</span><span><i style="background:var(--c3)"></i>Psbu (+ SBU sieht Einspeisung)</span></div>
<canvas id="chart"></canvas></section>

<section class="card"><h2>Sollwertquelle</h2>
<div class="row"><div class="n">Betriebsart<small>Auto: MQTT, sonst Datei, sonst Hand</small></div><div class="seg" id="segSel"></div></div>
<div class="row"><div class="n">Aktive Quelle</div><b id="src">–</b></div>
<div class="note" id="selNote">Home Assistant wird in dieser Betriebsart ignoriert.</div>
<div class="row"><div class="n">Zeitplan-Datei<small id="fpInfo"></small></div><button id="btnFp">Pfad ...</button><button id="btnRl">Neu laden</button></div>
<div class="row"><div class="n">SoC-Adaption (Balancing)<small id="adaptInfo"></small></div><button id="btnAdapt">Starten ...</button></div>
<h2 style="margin-top:16px">Handbetrieb</h2>
<div class="row"><div class="n">Modus<small>0 Eigenverbrauch · 1 SoC halten · 2 Überschuss ins Netz</small></div><div class="seg" id="segHm"></div></div>
<div class="row"><div class="n">Target power<small>W · Modus 0: &gt; 0 mindestens laden, &lt; 0 Entladen begrenzen · Modus 2: Einspeisegrenze</small></div><div class="step" id="stHt"></div></div>
<div class="row"><div class="n">Max SoC<small>%</small></div><div class="step" id="stHs"></div></div>
<div class="row"><div class="n">Balancer (Handwert)<small id="balInfo"></small></div><label class="sw"><input type="checkbox" id="swHb"><span></span></label></div>
</section>

<section class="card"><h2>Regelparameter</h2><div id="params"></div>
<h2 style="margin-top:16px">Schalter</h2>
<div class="row"><div class="n">Shelly EM als Ersatz<small>wenn kein frischer CAN-Wert vorliegt</small></div><label class="sw"><input type="checkbox" id="swSh"><span></span></label></div>
<div class="row"><div class="n">Debug-Ausgabe per MQTT<small>Regelgrößen bei jedem Regelschritt, wird nicht gespeichert</small></div><label class="sw"><input type="checkbox" id="swDbg"><span></span></label></div>
<div class="row"><div class="n">LED an Pin 5</div><label class="sw"><input type="checkbox" id="swLed"><span></span></label></div>
<div class="acts" style="margin-top:14px"><button id="btnReset">Standardwerte</button><button id="btnSave">Speichern</button></div>
<div class="note" id="dirtyNote">Es gibt ungespeicherte Änderungen. Sie gehen bei einem Neustart verloren.</div>
</section>

<section class="card"><h2>Messwerte</h2><table id="tbl"></table></section>
</main>

<dialog id="dlg"><form method="dialog"><b id="dlgT"></b><div id="dlgH" style="color:var(--mu);font-size:13px"></div>
<input type="number" id="dlgI"><div class="acts"><button value="x">Abbrechen</button><button class="pri" value="ok">Übernehmen</button></div></form></dialog>

<script>
const $=i=>document.getElementById(i);
let meta=[],st=null,dlgCb=null;
// Verlauf: jeder Regelschritt des Arduino, im Browser gesammelt.  H[i]=[Zeit ms, Netz, Batterie, Psbu] oder null (Lücke)
const KEEP=6*3600*5;let H=[],seq=-1,off=null,win=5,frozen=null;const WINS=[1,5,15,60];
const SRC=['Start (warte auf MQTT)','Hand','Zeitplan-Datei','MQTT','SoC-Adaption'];
const dur=x=>{x=Math.max(0,x);return Math.floor(x/3600)+':'+String(Math.floor(x%3600/60)).padStart(2,'0')+' h';};
const W=v=>Math.round(v).toLocaleString('de-DE')+' W';
const N=(v,d)=>Number(v).toLocaleString('de-DE',{minimumFractionDigits:d,maximumFractionDigits:d});

async function api(u){const r=await fetch(u,{cache:'no-store'});if(!r.ok)throw 0;return r.json();}
function send(q){api('/api/set?'+q).then(show).catch(()=>conn(false));}
function conn(ok){$('conn').innerHTML='<span class="dot '+(ok?'ok':'bad')+'"></span>'+(ok?'verbunden':'keine Verbindung');}

function seg(id,labels,cur,key){const e=$(id);e.innerHTML='';labels.forEach((l,i)=>{const b=document.createElement('button');
  b.textContent=l;if(i==cur)b.className='on';b.onclick=()=>send(key+'='+i);e.appendChild(b);});}

function ask(title,hint,val,min,max,step,cb){$('dlgT').textContent=title;$('dlgH').textContent=hint;const i=$('dlgI');
  i.type='number';i.min=min;i.max=max;i.step=step;i.value=val;dlgCb=v=>cb(Number(v));$('dlg').showModal();i.select();}
function askText(title,hint,val,cb){$('dlgT').textContent=title;$('dlgH').textContent=hint;const i=$('dlgI');
  i.type='text';i.removeAttribute('min');i.removeAttribute('max');i.removeAttribute('step');i.value=val;dlgCb=cb;$('dlg').showModal();i.select();}
$('dlg').addEventListener('close',()=>{if($('dlg').returnValue=='ok'&&dlgCb&&$('dlgI').value!=='')dlgCb($('dlgI').value);dlgCb=null;});

function stepper(e,key,title,val,min,max,step,dec,def){const cl=v=>Math.min(max,Math.max(min,v));
  const put=v=>send(key+'='+cl(v).toFixed(dec));e.innerHTML='';
  const m=document.createElement('button');m.textContent='−';m.title='−'+step;m.onclick=()=>put(val-step);
  const p=document.createElement('button');p.textContent='+';p.title='+'+step;p.onclick=()=>put(val+step);
  const v=document.createElement('span');v.className='val'+(def!==null&&Math.abs(val-def)>1e-6?' chg':'');v.textContent=N(val,dec);
  v.title='Wert eingeben';v.onclick=()=>ask(title,'Bereich '+N(min,dec)+' … '+N(max,dec)+(def!==null?' · Standard '+N(def,dec):''),val,min,max,step,put);
  e.append(m,v,p);}

function badge(t,ok){return '<span class="badge"><span class="dot '+(ok?'ok':'bad')+'"></span>'+t+'</span>';}

function show(s){st=s;conn(true);
  const g=-s.grid,b=-s.batt;
  $('tGrid').textContent=s.gridValid?W(Math.abs(g)):'–';$('tGrid').className='v '+(s.gridValid?'k1':'bad');
  $('sGrid').textContent=!s.gridOn?'Netz aus':!s.gridValid?'keine Daten vom Home Manager':g>0?'Bezug':'Einspeisung';
  $('tBatt').textContent=W(Math.abs(b));$('tBatt').className='v k2';
  $('sBatt').textContent=(Math.abs(b)<1?'ruht':b>0?'Entladen':'Laden')+' · '+s.battSrc+(s.battValid?'':' (alt)');
  $('tSoc').textContent=N(s.soc,0)+' %';$('sSoc').textContent=s.adapt?'SoC-Adaption: lädt bis 100 %':'Min '+s.minSoc+' % · Max '+s.maxSoc+' %'+(s.full?' · Laden gesperrt':'')+(s.empty?' · Entladen gesperrt':'');
  $('adaptBar').style.display=s.adapt?'flex':'none';
  if(s.adapt)$('adaptTxt').textContent='SoC-Adaption aktiv · seit '+dur(s.adaptS)+' · SoC '+N(s.soc,0)+' % · '+(s.batt>0?'lädt mit '+W(s.batt):'lädt nicht')+' · endet spätestens in '+dur(s.adaptMaxS-s.adaptS);
  $('adaptInfo').textContent=(s.adapt?'läuft':!s.adaptKnown?'noch kein Abschluss gespeichert':'zuletzt abgeschlossen am '+dmyhm(s.adaptT)+(!s.timeOk?' (Uhrzeit des Arduino unbekannt)':s.adaptAge==0?' (vor weniger als 1 Tag)':' (vor '+s.adaptAge+(s.adaptAge==1?' Tag)':' Tagen)')))+(s.adaptEnd?' · letzter Lauf: '+s.adaptEnd:'');
  $('btnAdapt').style.display=s.adapt?'none':'';
  $('tPsbu').textContent=W(s.psbu);$('tPsbu').className='v k3';$('sPsbu').textContent='Regelabweichung '+W(s.pdiff);
  $('balInfo').textContent='Ausgänge gerade '+(s.bal?'an':'aus')+(s.src==1?'':' · gilt nur, wenn die Handwerte aktiv sind');$('tMode').textContent='Modus '+s.mode;$('sMode').textContent='Target '+W(s.target)+' · Netz-Regellage '+W(Math.abs(s.margin))+(s.margin>0?' Bezug':s.margin<0?' Einspeisung':'')+' · Balancer '+(s.bal?'an':'aus');
  $('state').textContent='Reglerzustand: '+s.stateTxt;
  $('badges').innerHTML=badge('MQTT',s.mqtt)+badge('Home Manager '+N(s.aShm,0)+' s',s.gridValid)+badge('0x305 '+N(s.a305,0)+' s',s.ok305)+(s.seen356?badge('0x356 '+N(s.a356,0)+' s',s.ok356):'')+
    badge('Netz',s.gridOn)+(s.sh?badge('Shelly '+N(s.aSh,0)+' s',s.aSh<10):'')+(s.problem?badge('Störung',false):'')+
    (s.sat==1||s.sat==2?badge('Sättigung '+(s.sat==1?'Laden':'Entladen'),false):'');
  $('fpInfo').textContent=s.fp+' · '+(s.schedErr?'Fehler in Zeile '+s.schedErr:s.schedRows+' Zeilen'+(s.schedActive?', aktiv':', nicht aktiv'));
  seg('segSel',['Auto','Datei','Hand'],s.sel,'sel');$('src').textContent=SRC[s.src];
  $('selNote').style.display=s.sel?'block':'none';
  seg('segHm',['0','1','2'],s.hm,'hm');
  stepper($('stHt'),'ht','Target power [W]',s.ht,-5000,5000,100,0,null);
  stepper($('stHs'),'hs','Max SoC [%]',s.hs,10,100,1,0,null);
  $('swHb').checked=!!s.hb;$('swSh').checked=!!s.sh;$('swDbg').checked=!!s.dbg;$('swLed').checked=!!s.led;
  meta.forEach((m,i)=>stepper($('p_'+m.k),m.k,m.n+(m.u?' ['+m.u+']':''),s.p[i],m.min,m.max,m.st,m.d,m.def));
  $('dirtyNote').style.display=s.dirty?'block':'none';$('btnSave').className=s.dirty?'pri':'';
  const R=[['Batteriespannung',N(s.u,1)+' V'],['Batteriestrom (0x305)',N(s.i,1)+' A'],
    ['Empfangsabstand 0x305 / 0x356',(s.iv305?N(s.iv305,0)+' ms':'–')+' / '+(s.iv356?N(s.iv356,0)+' ms':'–')],
    ['Leistung laut SBU (0x305)',W(Math.abs(s.p305))+(s.p305>0?' Laden':s.p305<0?' Entladen':'')+' · '+N(s.a305,0)+' s alt'],
    ['Laufzeit / Neustart',(s.up<7200?N(s.up/60,0)+' min':s.up<172800?N(s.up/3600,1)+' h':N(s.up/86400,1)+' Tage')+' · Grund: '+s.rr+(s.hang&&s.hang!='-'?' (hing in '+s.hang+')':'')+' · Watchdog-Resets '+s.wdtN+' von '+s.boots+' Starts'+(s.ram>=0?' · freier RAM '+N(s.ram,0)+' B':'')],
    ['Verworfene Batteriewerte',s.rej?s.rej+' seit Start · zuletzt vor '+(s.rejAge<120?N(s.rejAge,0)+' s':s.rejAge<7200?N(s.rejAge/60,0)+' min':N(s.rejAge/3600,1)+' h'):'keine'],
    ['Leistung laut BMS (0x356)',s.seen356?W(Math.abs(s.p356))+(s.p356>0?' Laden':s.p356<0?' Entladen':'')+' · '+N(s.u356,2)+' V, '+N(s.i356,1)+' A · '+N(s.a356,0)+' s alt':'keine Daten'],['Grenzen laut BMS (0x351)',s.ok351?'Laden '+N(s.ccl,1)+' A ≈ '+W(s.cpl)+' bis '+N(s.cvl,1)+' V · Entladen '+N(s.dcl,1)+' A bis '+N(s.dvl,1)+' V':'keine Daten'],['Batterietemperatur',N(s.temp,1)+' °C'],
    ['SOH',s.soh+' %'],['Betriebszustand SBU',s.sbuState],['Fehlernummer SBU',s.err],
    ['BMS-Alarme',s.seen35A?(s.alarms||'keine'):'keine Daten (0x35A)'],['BMS-Warnungen',s.seen35A?(s.warnings||'keine'):'keine Daten (0x35A)'],['Sättigung / SoC-Grenze',s.sat?['','Laden','Entladen','Batterie voll','Batterie leer'][s.sat]+(s.satProbe?' (Prüfphase)':'')+' bei '+W(s.satP)+' · am Netz '+(s.satS>=0?W(s.satS)+' übrig':W(-s.satS)+' zu viel entnommen'):'keine'],['Netzbezug',W(s.draw)],['Einspeisung',W(s.feed)],
    ['Zähler Bezug / Einspeisung',s.kwhDraw+' / '+s.kwhFeed+' kWh'],['Energie geladen',N(s.eIn,3)+' kWh'],['Energie entladen',N(s.eOut,3)+' kWh'],
    ['Alter MQTT-Sollwert',N(s.aMqtt,0)+' s'],['Regeltakt (Home Manager)',s.tick?N(s.tick,0)+' ms':'–'],['Längste Schleifenzeit (10 s)',s.loopMax+' ms'],['Laufzeit',N(s.up/3600,1)+' h']];
  $('tbl').innerHTML=R.map(r=>'<tr><td>'+r[0]+'</td><td>'+r[1]+'</td></tr>').join('');
}

const p2=n=>String(n).padStart(2,'0');
const dmyhm=sec=>{const d=new Date(sec*1000);return p2(d.getUTCDate())+'.'+p2(d.getUTCMonth()+1)+'.'+d.getUTCFullYear()+' '+p2(d.getUTCHours())+':'+p2(d.getUTCMinutes());};
const hms=t=>{const d=new Date(t);return p2(d.getUTCHours())+':'+p2(d.getUTCMinutes())+':'+p2(d.getUTCSeconds());};

function draw(){const c=$('chart'),r=window.devicePixelRatio||1,w=c.clientWidth,h=c.clientHeight;c.width=w*r;c.height=h*r;
  const x=c.getContext('2d');x.scale(r,r);const cs=getComputedStyle(document.documentElement),col=n=>cs.getPropertyValue(n).trim();
  const D=frozen||H;let e=D.length-1;while(e>=0&&!D[e])e--;
  x.font='11px system-ui';x.textBaseline='middle';
  if(e<0){x.fillStyle=col('--mu');x.fillText('warte auf Daten …',50,h/2);return;}
  const t1=D[e][0],t0=t1-win*60000;let a=e;while(a>0&&(!D[a-1]||D[a-1][0]>=t0))a--;
  let mx=500;for(let i=a;i<=e;i++)if(D[i])for(let j=1;j<4;j++)if(Math.abs(D[i][j])>mx)mx=Math.abs(D[i][j]);mx=Math.ceil(mx/500)*500;
  const L=46,B=18,ph=h-B,Y=v=>ph/2-v/mx*(ph/2-8),X=t=>L+(w-L-4)*(t-t0)/(t1-t0);
  x.lineWidth=1;
  [mx,mx/2,0,-mx/2,-mx].forEach(v=>{x.strokeStyle=col('--ln');x.beginPath();x.moveTo(L,Y(v));x.lineTo(w,Y(v));x.stroke();x.fillStyle=col('--mu');x.fillText(v,2,Y(v));});
  x.textAlign='center';for(let k=0;k<=4;k++){const t=t0+(t1-t0)*k/4,px=Math.min(w-28,Math.max(L+26,X(t)));x.fillStyle=col('--mu');x.fillText(hms(t),px,h-7);}
  x.textAlign='left';
  [['--c3',3],['--c2',2],['--c1',1]].forEach(q=>{x.strokeStyle=col(q[0]);x.lineWidth=1.6;x.lineJoin='round';x.beginPath();let pen=false;
    for(let i=a;i<=e;i++){const p=D[i];if(!p){pen=false;continue;}const px=X(p[0]),py=Y(p[q[1]]);pen?x.lineTo(px,py):x.moveTo(px,py);pen=true;}x.stroke();});
}

function info(){const n=H.filter(p=>p).length;let f=H.find(p=>p);
  $('recInfo').textContent=n?n.toLocaleString('de-DE')+' Werte seit '+hms(f[0])+(frozen?' · angehalten, Aufzeichnung läuft weiter':''):'';}

function take(s){
  const o=s.t?s.t*1000-s.ms:Date.now()-new Date().getTimezoneOffset()*60000-s.ms;   // Arduino-Uhr, sonst Browser-Uhr
  if(off===null||Math.abs(o-off)>2000)off=o;
  if(seq>=0&&s.seq-s.s.length>seq&&H.length)H.push(null);                            // Werte verpasst: Lücke
  s.s.forEach(v=>H.push([v[0]+off,-v[1],-v[2],v[3],v[4]]));seq=s.seq;
  if(H.length>KEEP)H.splice(0,H.length-KEEP);
}

function csv(){const Q=['keine','Shelly','0x305','0x356'],rows=['Datum;Uhrzeit;Netz_W (+ Bezug);Batterie_W (+ Entladen);Psbu_W;Quelle Batterie'];
  H.forEach(p=>{if(!p)return;const d=new Date(p[0]);rows.push(p2(d.getUTCDate())+'.'+p2(d.getUTCMonth()+1)+'.'+d.getUTCFullYear()+';'+hms(p[0])+','+String(d.getUTCMilliseconds()).padStart(3,'0')+';'+p[1]+';'+p[2]+';'+p[3]+';'+(Q[p[4]]||''));});
  const f=H.find(p=>p),d=f?new Date(f[0]):new Date(),a=document.createElement('a');
  a.href=URL.createObjectURL(new Blob(['﻿'+rows.join('\r\n')],{type:'text/csv'}));
  a.download='BattCtrl_'+d.getUTCFullYear()+p2(d.getUTCMonth()+1)+p2(d.getUTCDate())+'_'+hms(d.getTime()).replace(/:/g,'')+'.csv';a.click();URL.revokeObjectURL(a.href);}

function winSeg(){const e=$('segWin');e.innerHTML='';WINS.forEach(m=>{const b=document.createElement('button');b.textContent=m+' min';if(m==win)b.className='on';
  b.onclick=()=>{win=m;winSeg();draw();};e.appendChild(b);});}

let busy=false;
async function poll(){if(busy)return;busy=true;try{const s=await api('/api/state?since='+(seq<0?0:seq));show(s);take(s);info();if(!frozen)draw();}catch(e){conn(false);}busy=false;}

async function init(){
  try{meta=(await api('/api/meta')).p;}catch(e){conn(false);setTimeout(init,3000);return;}
  $('params').innerHTML=meta.map(m=>'<div class="row"><div class="n">'+m.n+'<small>'+(m.u||'&nbsp;')+'</small></div><div class="step" id="p_'+m.k+'"></div></div>').join('');
  [['swHb','hb'],['swSh','sh'],['swDbg','dbg'],['swLed','led']].forEach(a=>$(a[0]).onchange=e=>send(a[1]+'='+(e.target.checked?1:0)));
  $('btnSave').onclick=()=>send('save=1');
  $('btnRl').onclick=()=>send('reload=1');
  $('btnAdapt').onclick=()=>{if(confirm('SoC-Adaption starten?\n\nDie Batterie lädt dann durchgehend bis 100 %, auch aus dem Netz. Home Assistant, Zeitplan und Handwerte sind so lange übersteuert.'))send('adapt=1');};
  $('btnAdaptStop').onclick=()=>send('adapt=0');
  $('btnFp').onclick=()=>askText('Pfad der Zeitplan-Datei','Pfad auf dem FTP-Server, beginnt mit /, höchstens 47 Zeichen',st?st.fp:'',v=>send('fp='+encodeURIComponent(v.trim())));
  $('btnReset').onclick=()=>{if(confirm('Alle Regelparameter, Handwerte und die Betriebsart auf Standard zurücksetzen und speichern?'))send('reset=1');};
  winSeg();
  $('btnPause').onclick=()=>{frozen=frozen?null:H.slice();$('btnPause').textContent=frozen?'Weiter':'Anhalten';$('btnPause').className=frozen?'pri':'';info();draw();};
  $('btnCsv').onclick=csv;
  poll();setInterval(poll,1000);window.addEventListener('resize',draw);
}
init();
</script></body></html>
)BCPAGE";
