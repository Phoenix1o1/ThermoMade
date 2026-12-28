// TermoMade base — the built-in web page (served at / unless /www/index.html exists on the SD card).
// Plain HTML + JS, no external files (no internet). Old Android WebView: no ?. ?? .finally().
// Status/info lines come from the base (status_text.cpp), identical to the touch screen.
// Test it on a PC with tools/web_mock/mock_server.py (serves this page with a fake API).
#pragma once

static const char kWebPage[] = R"HTML(<!doctype html>
<html lang="it"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>TermoMade</title>
<style>
:root{--bg:#111;--card:#1d1f23;--fg:#f2f2f2;--dim:#9aa0a6;--acc:#ff9f1a;--teal:#0d98a8;--red:#c62828;--btn:#2c3038}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--fg);font:16px system-ui,sans-serif}
main{max-width:520px;margin:0 auto;padding:12px 16px 40px}
h1{font-size:18px;margin:4px 0 12px;display:flex;justify-content:space-between}
.card{background:var(--card);border-radius:12px;padding:14px;margin-bottom:12px}
.stale .card{opacity:.45}
.row{display:flex;gap:8px;align-items:center;justify-content:space-between;flex-wrap:wrap}
.big{font-size:64px;font-weight:700;line-height:1}
.hot{color:var(--acc)} .dim{color:var(--dim);font-size:14px}
button{background:var(--btn);color:var(--fg);border:0;border-radius:10px;padding:14px 10px;font:600 16px system-ui;flex:1;min-width:72px}
button.on{background:var(--teal)} button.warn{background:var(--red)} button.acc{background:var(--acc);color:#111}
button:disabled{opacity:.4}
button.sq{flex:0 0 64px;font-size:28px;padding:8px}
.sp{font-size:36px;font-weight:700}
#banner,#conn{border-radius:10px;padding:10px;margin-bottom:12px;display:none;background:var(--red)}
#banner.sim{background:#7a1f8a} #banner.action{background:var(--teal)} #conn{background:#555} #conn.bad{background:var(--red)}
#banner button{display:block;width:100%;margin-top:8px;background:#fff;color:#111}
#advice{color:#7cc4ff}
details{background:var(--card);border-radius:12px;padding:10px 14px;margin-bottom:12px}
details details{background:#26292e;margin:8px 0}
summary{font-weight:600;padding:6px 0;cursor:pointer}
table{width:100%;border-collapse:collapse}
td{padding:6px 2px;border-top:1px solid #33363c;font-size:14px;overflow-wrap:anywhere}
td:last-child{text-align:right;white-space:nowrap}
a{color:#7cc4ff}
input,select{background:#0c0d0f;color:var(--fg);border:1px solid #444;border-radius:8px;padding:8px;font-size:15px;width:96px}
textarea{width:100%;height:110px;background:#0c0d0f;color:var(--fg);border:1px solid #444;border-radius:8px;font:12px monospace}
input.w{width:215px;color-scheme:dark}
input.ok{border-color:#2e7d32} input.bad{border-color:var(--red)}
label{display:flex;justify-content:space-between;align-items:center;gap:8px;padding:6px 0;font-size:15px}
pre,.pre{white-space:pre-wrap;font-size:13px;color:var(--dim);margin:0}
#off{flex:0 0 auto;min-width:64px;padding:8px 12px;font-size:14px}
#hr button{min-width:0;padding:8px 0;font-size:14px}
#graph{width:100%;height:auto;display:block;margin-top:8px}
.lg{display:inline-block;width:14px;height:4px;vertical-align:middle;margin:0 4px 0 10px}
#toast{position:fixed;left:50%;bottom:20px;transform:translateX(-50%);background:#333;padding:10px 16px;border-radius:10px;display:none;max-width:90%;z-index:9}
#toast.bad{background:var(--red)}
#ask{position:fixed;top:0;left:0;right:0;bottom:0;background:rgba(0,0,0,.7);display:none;align-items:center;justify-content:center;z-index:8;padding:16px}
#ask .card{max-width:420px}
</style></head><body><main>
<h1><span id="mode">TermoMade</span><span id="clock">--:--</span></h1>
<div id="conn"></div>
<div id="banner"><span id="btxt"></span><button id="resume" onclick="cmd('window_resume')">Riprendi il riscaldamento</button></div>
<div class="card">
 <div class="row">
  <div><div class="big" id="t">--.-°</div><div class="dim"><span id="held"></span> <span id="rh"></span></div></div>
  <div style="text-align:right"><div class="dim" id="splabel">Impostata</div><div class="sp" id="sp">--°</div>
   <div class="row" style="justify-content:flex-end;margin-top:6px">
    <button class="sq" onclick="adj(-0.5)">−</button><button class="sq" onclick="adj(0.5)">+</button></div></div>
 </div>
 <p id="status" style="margin:12px 0 2px"></p><div id="advice"></div>
</div>
<div class="card"><div class="row">
 <button id="m0" onclick="cmd('mode',0)">AUTO</button><button id="m1" onclick="cmd('mode',1)">GIORNO</button>
 <button id="m2" onclick="cmd('mode',2)">NOTTE</button><button id="m3" onclick="away()">VIA</button>
 <button id="off" onclick="off()">OFF</button>
</div></div>
<div class="card">
 <div class="row" id="hr"></div>
 <svg id="graph" viewBox="0 0 480 220"></svg>
 <div class="dim"><span class="lg" style="background:var(--fg)"></span>stanza<span class="lg" style="background:var(--acc)"></span>impostata<span class="lg" style="background:#e53935;height:8px"></span>valvola aperta</div>
</div>
<div class="card"><div class="row">
 <span class="dim" id="today"></span>
 <button onclick="cmd('boost',60)" style="flex:0 0 auto">Boost 60'</button>
 <button onclick="cmd('stop')" style="flex:0 0 auto">Stop</button>
</div></div>

<details id="retd"><summary>Ritorno programmato</summary>
 <p class="dim" id="rettxt"></p>
 <label>Torno il <input type="datetime-local" id="retat" class="w"></label>
 <label>Inizia a scaldare (ore prima) <input type="number" id="retlead" min="1" max="48"></label>
 <div class="row"><button onclick="setRet()">VIA fino a questa data</button><button id="retoff" onclick="cmd('return_off',undefined,null,1)">Annulla ritorno</button></div>
 <p class="dim">La casa resta su VIA e si scalda in tempo, a impulsi. Funziona anche senza Internet.</p>
</details>

<details id="cfg"><summary>Impostazioni</summary>
 <label>Profilo riscaldamento <select id="prof" onchange="cmd('profile',this.value,null,1)" style="width:150px">
  <option value="0">Eco</option><option value="1">Bilanciato</option><option value="2">Prestazioni</option>
  <option value="-1" disabled>personalizzato</option></select></label>
 <p class="dim" style="margin:0 0 8px"><b>Eco</b>: solo impulsi, costa meno, scalda piano. <b>Bilanciato</b>: valvola aperta se
 mancano più di 1,5 °C, impulsi quando è vicino. <b>Prestazioni</b>: il più veloce, costa di più.</p>
 <label>Giorno (comfort) dalle <input type="time" id="sd"></label>
 <label>Notte dalle <input type="time" id="sn"></label>
 <div class="row"><button onclick="sched()">Applica orario a tutti i giorni</button></div>
 <hr style="border-color:#33363c">
 <label>Spegnimento schermo (s) <input type="number" id="st" min="10" max="255"></label>
 <label>Luminosità massima <input type="number" id="sx" min="10" max="255"></label>
 <label>Luminosità al buio <input type="number" id="sm" min="1" max="255"></label>
 <label>Luminosità automatica <select id="sa"><option value="1">sì</option><option value="0">no</option></select></label>
 <div class="row"><button onclick="applyScreen()">Applica schermo</button>
  <button onclick="cmd('save',undefined,null,1)">Salva adesso</button></div>

 <details><summary>LED di stato</summary>
  <p class="dim" id="ledstate"></p>
  <label>LED acceso <select id="len"><option value="1">sì</option><option value="0">no</option></select></label>
  <label>Luminosità (1–255) <input type="number" id="lbr" min="1" max="255"></label>
  <label>Battito: uno ogni (ms) <input type="number" id="lper" min="200" step="100"></label>
  <label>Durata del lampo (ms) <input type="number" id="lpul" min="10" step="10"></label>
  <label>Respiro lento a riposo <select id="lidle"><option value="1">sì</option><option value="0">no</option></select></label>
  <label>Più debole al buio <select id="ldim"><option value="1">sì</option><option value="0">no</option></select></label>
  <div class="row"><button onclick="applyLed()">Applica LED</button></div>
 </details>

 <details><summary>Risparmio energetico</summary>
  <label>CPU lenta a schermo spento <select id="peco"><option value="1">sì</option><option value="0">no</option></select></label>
  <label>Potenza Wi-Fi (dBm, 2–19,5) <input type="number" id="ptx" min="2" max="19.5" step="0.5"></label>
  <p class="dim">Meno potenza = meno calore e consumo, ma il telefono deve stare più vicino.</p>
  <p class="dim" id="pinfo"></p>
  <div class="row"><button onclick="applyPower()">Applica</button></div>
 </details>

 <details><summary>Sensore stanza</summary>
  <p id="nodeinfo" class="dim pre"></p>
  <div class="row"><button id="pair" onclick="cmd('pair')">Accoppia sensore (60 s)</button></div>
  <p class="dim">I sensori non hanno una pagina propria: parlano solo con il termostato. Per accoppiare: premi qui, poi
  accendi o resetta il sensore entro 60 s. La correzione del sensore stanza è il parametro <b>room_offset_c</b>.</p>
  <p class="dim"><b>Aggiorna sensore</b>: prima abilita gli aggiornamenti sul termostato (MANUTENZIONE → AGGIORNA BASE), poi carica in
  <b>/fw</b> (sezione “File e aggiornamenti”) il file del sensore, per esempio <b>heltec8_sht31.bin</b>. Il sensore lo
  scarica dal termostato da solo.</p>
  <div class="row"><button id="otabtn" onclick="nodeOta()">Aggiorna sensore</button></div>
 </details>

 <details id="net"><summary>Rete (Internet)</summary>
  <p id="nettxt"></p><p class="dim pre" id="netinfo"></p>
  <div class="row"><button id="neton" onclick="netSet({a:S.net=='off'||S.net=='held'?'on':'off'})">Accendi rete</button></div>
  <hr style="border-color:#33363c">
  <label>Rete Wi-Fi <select id="wslot" onchange="wfill()"><option value="0">1</option><option value="1">2</option><option value="2">3</option></select></label>
  <label>Nome <input id="wssid" class="w" maxlength="32" autocapitalize="off"></label>
  <label>Password <input id="wpass" class="w" type="password" maxlength="63" autocomplete="off"></label>
  <div class="row"><button onclick="netSet({a:'wifi',slot:$('wslot').value,ssid:$('wssid').value,pass:$('wpass').value})">Salva Wi-Fi</button></div>
  <hr style="border-color:#33363c">
  <p class="dim">Server: incolla qui il testo creato sul server (tmctl.py, file <b>thermostat.txt</b>).</p>
  <textarea id="vtext" spellcheck="false"></textarea>
  <div class="row"><button onclick="netSet({a:'vps',text:$('vtext').value})">Salva server</button></div>
  <label>Solo indirizzo <input id="vhost" class="w" maxlength="64" autocapitalize="off"></label>
  <label>Porta <input id="vport" type="number" min="1" max="65535"></label>
  <div class="row"><button onclick="netSet({a:'host',host:$('vhost').value.trim(),port:$('vport').value})">Cambia indirizzo</button></div>
 </details>

 <details id="files"><summary>File e aggiornamenti</summary>
  <p class="dim" id="otastate"></p>
  <label>Cartella <select id="fdir" onchange="loadFiles()" style="width:120px"><option>/log</option><option>/fw</option><option>/www</option></select></label>
  <table id="flist"></table>
  <hr style="border-color:#33363c">
  <label>Carica in <select id="udir" style="width:120px"><option value="fw">/fw</option><option value="www">/www</option></select></label>
  <input type="file" id="uf" style="width:100%">
  <div class="row" style="margin-top:8px"><button id="ubtn" onclick="upload()">Carica sulla scheda SD</button></div>
  <p id="umsg" class="dim"></p>
  <p class="dim">/www/index.html sostituisce questa pagina (<a href="/?builtin=1">pagina interna</a>).</p>
  <div class="row"><button id="sdbtn" onclick="fwSd()">Aggiorna termostato dalla scheda SD</button></div>
  <p class="dim">Usa /fw/base_cyd.bin. Oppure manda direttamente il <b>firmware.bin</b> della base (non quello del sensore).
  La valvola si chiude e il termostato riparte; pausa di 5 minuti dopo il riavvio.</p>
  <input type="file" id="fw" accept=".bin" style="width:100%">
  <div class="row" style="margin-top:8px"><button id="fwbtn" onclick="update()">Aggiorna termostato da questo file</button></div>
  <p id="fwmsg" class="dim"></p>
 </details>

 <details><summary>Azzera apprendimento</summary>
  <p class="dim" id="learn"></p>
  <div class="row"><button onclick="resetL(1)">Apertura senza sensori</button>
   <button onclick="resetL(2)">Correzione sensore interno</button><button id="rl4" onclick="resetL(4)">Giornata tipo</button></div>
 </details>

 <details id="adv"><summary>Parametri avanzati (tutti)</summary>
  <p class="dim">Ogni modifica vale subito ed è salvata dopo 10 s. I valori fuori scala sono corretti dal termostato.</p>
  <table id="ptab"></table>
 </details>
 <details><summary>Diagnostica</summary><pre id="diag"></pre></details>
</details>
</main>
<div id="ask"><div class="card"><p id="askq"></p><div class="row"><button onclick="askDo(0)">No</button>
 <button class="warn" onclick="askDo(1)">Sì</button></div></div></div>
<div id="toast"></div>
<script>
let S=null,offArm=0,timeSent=0,filled=false,fails=0,busy=false,spPend=0,spUntil=0,askFn=null;
const $=id=>document.getElementById(id);
function tf(u,o,ms){o=o||{};let t=0;if(window.AbortController){const c=new AbortController();o.signal=c.signal;t=setTimeout(()=>c.abort(),ms||6000)}
 return fetch(u,o).then(r=>{clearTimeout(t);return r},e=>{clearTimeout(t);throw e})}
function toast(m,bad){const t=$('toast');t.textContent=m;t.className=bad?'bad':'';t.style.display='block';
 clearTimeout(toast.h);toast.h=setTimeout(()=>{t.style.display='none'},3500)}
function ask(q,fn){askFn=fn;$('askq').textContent=q;$('ask').style.display='flex'}
function askDo(y){$('ask').style.display='none';if(y&&askFn)askFn();askFn=null}
const post=(u,o)=>tf(u,{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams(o)})
 .then(r=>r.json()).catch(()=>({ok:false,msg:'nessuna risposta dal termostato'}));
const said=r=>r.msg=='queued'||!r.msg?'Fatto':r.msg;
function cmd(c,v,more,say){return post('/api/cmd',Object.assign({c:c},v===undefined?{}:{v:v},more||{})).then(r=>{
 if(!r.ok)toast('Non riuscito: '+(r.msg||'errore'),1);else if(say)toast(said(r));setTimeout(poll,400);return r})}
const LL=[0,0.1,0.2,0.3];let limpUntil=0,limpPend=0;
function limpShown(s){return Date.now()<limpUntil?limpPend:s.limp_level>=0?Math.min(s.limp_level,s.limp_max):s.u}
function spShown(s){return Date.now()<spUntil?spPend:s.sp}
function adj(d){if(!S)return;if(S.limp){const c=limpShown(S);let n=c;
 if(d>0){const f=LL.find(l=>l>c+0.005&&l<=S.limp_max+1e-9);if(f!==undefined)n=f}else LL.forEach(l=>{if(l<c-0.005)n=l});
 if(n==c)return;limpPend=n;limpUntil=Date.now()+2500;render();cmd('limp',n);return}
 if(!S.heating)return;const hi=S.mode==3?12:25,v=Math.min(hi,Math.max(5,Math.round((spShown(S)+d)*2)/2));
 spPend=v;spUntil=Date.now()+4000;render();cmd('sp',v).then(r=>{if(!r.ok)spUntil=0})}
function away(){if(S&&(S.mode==3||S.mode==4))cmd('arrive');else cmd('mode',3)}
function off(){if(S&&S.mode==4)return;if(Date.now()<offArm){offArm=0;cmd('mode',4)}else{offArm=Date.now()+3000;render()}}
const p2=n=>String(n).padStart(2,'0');
const mmss=s=>Math.floor(s/60)+':'+p2(s%60);
const hm=m=>p2(Math.floor(m/60))+':'+p2(m%60);
const mins=t=>{const a=t.split(':');return a.length==2?(+a[0])*60+(+a[1]):NaN};
const yn=b=>b?'sì':'no';
const LEDS={off:'spento',idle:'a riposo',waiting:'in attesa',heating:'riscalda',window:'finestra aperta',warning:'avviso',fault:'guasto'};
function nodeText(s){if(!s.node)return'Nessun sensore accoppiato';const n=s.node_info;
 let t='Temperatura '+(s.t_room==null?'nessun dato':s.t_room.toFixed(1)+' °C')+(s.rh==null?'':', umidità '+s.rh.toFixed(0)+'%')+
  '\nUltimo dato '+(s.node_age_s<0?'mai':s.node_age_s+' s fa')+', segnale '+s.rssi+' dBm';
 if(n){t+='\nFirmware '+n.fw+', batteria '+(n.bat_pct==null?'non misurata':n.bat_pct+'%'+(n.bat_mv==null?'':' ('+(n.bat_mv/1000).toFixed(2)+' V)'))+
  (n.low_bat?' — SCARICA, ricaricare':'')+'\nErrori di lettura: '+n.err_total+' in tutto'+(n.err_streak?', '+n.err_streak+' di fila':'')+
  (n.sensor_err?' — SENSORE GUASTO':'')+'\nOrologio del sensore: '+(n.rtc?'ok':'assente')}
 return t}
function render(){const s=S;if(!s)return;
 const names=['AUTO','GIORNO','NOTTE','VIA','SPENTO'];let m=names[s.mode];
 if(s.boost)m='BOOST '+Math.ceil(s.boost_left_s/60)+"'";
 else if(s.arrival)m='ARRIVO '+Math.ceil(s.arrival_left_s/60)+"'";
 else if(s.mode==0)m='AUTO · '+(s.period==0?'Giorno':'Notte')+(s.preheat?' (pre)':s.override?' (modif.)':'');
 $('mode').textContent=m;
 $('clock').textContent=s.time_valid?p2(s.hh)+':'+p2(s.mm):'--:--';
 $('t').textContent=(s.t==null?'--.-':s.t.toFixed(1))+'°';$('t').className='big'+(s.valve?' hot':'');
 $('held').textContent=s.held&&s.t!=null?'(stima)':'';
 $('rh').textContent=s.rh==null?'':'Umid. '+s.rh.toFixed(0)+'%';
 $('splabel').textContent=s.limp?(s.limp_level>=0?'Manuale':s.limp_profile?'Giornata tipo':'Stima')+' (senza sensore)':'Impostata';
 if(s.limp){const u=limpShown(s);$('sp').textContent=u<=0?'OFF':Math.round(u*100)+'%'}
 else{if(Date.now()<spUntil&&Math.abs(s.sp-spPend)<0.01)spUntil=0;$('sp').textContent=s.heating?spShown(s).toFixed(1)+'°':'--'}
 $('status').textContent=s.status_txt||'';$('status').className={accent:'hot',dim:'dim'}[s.status_tone]||'';
 const it=s.info_tone,ix=s.info_txt||'',ban=!!ix&&(it=='alarm'||it=='sim'||it=='action')||s.window;
 $('btxt').textContent=it=='action'||(s.window&&!ix)?'Finestra aperta? Il riscaldamento è in pausa.':
  it=='sim'?ix+' (prova al banco: stanza finta)':ix;
 $('banner').style.display=ban?'block':'none';$('banner').className=it||'';$('resume').style.display=s.window?'block':'none';
 $('advice').textContent=ban?'':ix;
 for(let i=0;i<3;i++)$('m'+i).className=s.mode==i?'on':'';
 const arr=s.mode==3||s.mode==4;$('m3').textContent=arr?'ARRIVO':'VIA';$('m3').className=arr?'acc':'';
 const armed=Date.now()<offArm;$('off').textContent=armed?'Sicuro?':'OFF';$('off').className=(armed||s.mode==4)?'warn':'';
 $('today').textContent='Oggi: valvola aperta '+Math.round(s.billed_s/60)+' min, '+s.pulses+' impulsi';
 const L=s.led||{};
 $('ledstate').textContent='Adesso il LED indica: '+(LEDS[L.state]||'-');
 $('pinfo').textContent='CPU '+s.cpu_mhz+' MHz, chip '+(s.chip_c==null?'-':s.chip_c.toFixed(0)+' °C')+', Wi-Fi '+s.tx_dbm+' dBm';
 $('nodeinfo').textContent=nodeText(s);
 $('pair').className=s.pairing?'on':'';$('pair').textContent=s.pairing?'Accoppiamento aperto…':'Accoppia sensore (60 s)';
 const win=s.ota_left_s>0;['otabtn','ubtn','sdbtn','fwbtn'].forEach(i=>{$(i).disabled=!win});
 $('otastate').textContent=win?'Caricamenti e aggiornamenti abilitati ancora per '+Math.ceil(s.ota_left_s/60)+' min':
  'Caricamenti e aggiornamenti bloccati: sul termostato premi MANUTENZIONE → AGGIORNA BASE (resta aperto 10 minuti).';
 $('learn').textContent='Il termostato impara da solo: quanto aprire senza sensori, la correzione del suo sensore interno ('+
  (s.offset==null?'-':s.offset.toFixed(2)+' °C')+') e la giornata tipo ('+s.profile_slots+' mezz’ore su 48). Azzera solo se qualcosa è cambiato (es. sensore spostato).';
 $('rettxt').textContent=s.ret_at?(s.ret_on?'Sto già scaldando per il ritorno di ':'Ritorno: ')+new Date(s.ret_at*1000).toLocaleString('it-IT',{weekday:'long',day:'numeric',month:'long',hour:'2-digit',minute:'2-digit'}):'Nessun ritorno programmato.';
 $('retoff').disabled=!s.ret_at;
 if(document.activeElement!=$('prof'))$('prof').value=s.profile;
 if(!filled)fill();
 $('diag').textContent=`T ${s.t} (${s.src}${s.held?', stima':''})  stanza ${s.t_room}  CYD ${s.t_base} (corr ${s.offset})
sp ${s.sp}  u ${s.u}  P ${s.p}  I ${s.i}
valvola ${s.valve?'APERTA':'chiusa'} (${s.reason})  prossima ${s.next_s}s  blocco ${s.lock_s}s  relè ${s.relay?'ON':'off'}
allarmi 0x${s.alarms.toString(16)}  umidità ${s.humidity}  rugiada ${s.dew}  luce ${s.light}%
finestra ${s.window?s.window_left_s+' s':'no'}  giornata tipo ${s.profile_slots}/48${s.limp_profile?' (in uso)':''}
nodo ${s.node?s.node_age_s+' s fa, '+s.rssi+' dBm':'NON accoppiato'}  SD ${s.sd?'ok':'NO'}
chip ${s.chip_c} °C  CPU ${s.cpu_mhz} MHz  eco ${s.eco_cpu}  Wi-Fi ${s.tx_dbm} dBm  LED ${L.state}
fw ${s.fw}  acceso da ${Math.floor(s.uptime_s/3600)}h${Math.floor(s.uptime_s%3600/60)}m  reset ${s.reset}`}
const RN={saved:'Salvato','bad address':'Indirizzo non valido','bad host':'Indirizzo non valido','bad network name':'Nome della rete non valido',
 'password: 8 to 63 characters':'Password: da 8 a 63 caratteri','certificate missing':'Manca il certificato: incolla tutto il testo','storage full':'Memoria piena'};
let N=null,netFilled=false;
function wfill(){if(N){$('wssid').value=N['w'+$('wslot').value];$('wpass').value='';$('wpass').placeholder=$('wssid').value?'salvata':''}}
function netLoad(){tf('/api/net').then(r=>r.json()).then(n=>{N=n;$('nettxt').textContent=n.txt;
 $('netinfo').textContent=(n.ssid?'Wi-Fi '+n.ssid+', '+n.rssi+' dBm, canale '+n.ch+'\n':'')+'Server '+(n.host?n.host+':'+n.port:'non impostato')+(n.host&&!n.ready?' (mancano accesso o certificato)':'')+
  (n.sent_kb?'\nRegistro inviato: '+n.sent_kb+' kB':'')+(n.err?'\nUltimo problema: '+n.err:'')+'\nMemoria libera '+kb(n.heap)+' (minimo '+kb(n.heap_min)+', blocco '+kb(n.heap_big)+')';
 $('neton').textContent=n.state=='off'||n.state=='held'?'Accendi rete':'Spegni rete';
 if(!netFilled){netFilled=true;wfill();$('vhost').value=n.host;$('vport').value=n.port}}).catch(()=>{})}
function netSet(o){post('/api/net',o).then(r=>{toast(RN[r.msg]||r.msg||'Fatto',!r.ok);if(r.ok){netFilled=false;if(o.a=='vps')$('vtext').value='';setTimeout(netLoad,700)}})}
const dl=d=>d.getFullYear()+'-'+p2(d.getMonth()+1)+'-'+p2(d.getDate())+'T'+p2(d.getHours())+':'+p2(d.getMinutes());
function setRet(){const v=$('retat').value,t=v?Math.floor(new Date(v).getTime()/1000):0;
 if(!t||t*1000<=Date.now()){toast('Scegli una data futura',1);return}cmd('return',t,{v2:$('retlead').value},1)}
function fillRet(){if(!S)return;const d=S.ret_at?new Date(S.ret_at*1000):new Date(Date.now()+864e5*(((5-new Date().getDay()+7)%7)||7));
 if(!S.ret_at)d.setHours(18,0,0,0);$('retat').value=dl(d);$('retlead').value=S.ret_lead}
function fill(){const s=S;if(!s)return;filled=true;const L=s.led||{};
 if(s.sched_day>=0)$('sd').value=hm(s.sched_day);if(s.sched_night>=0)$('sn').value=hm(s.sched_night);
 $('st').value=s.scr_timeout;$('sx').value=s.scr_max;$('sm').value=s.scr_min;$('sa').value=s.scr_auto;
 $('len').value=L.en?1:0;$('lbr').value=L.br;$('lper').value=L.per;$('lpul').value=L.pul;$('lidle').value=L.idle?1:0;$('ldim').value=L.dim?1:0;
 $('peco').value=s.eco_cpu?1:0;$('ptx').value=s.tx_dbm}
function syncTime(s){ // the phone is the best clock: set it when unknown or more than 30 s off
 const now=Math.floor(Date.now()/1000);
 if(Date.now()-timeSent>60000&&(!s.time_valid||Math.abs(s.unix-now)>30)){timeSent=Date.now();cmd('time',now)}}
function conn(t,bad){const c=$('conn');c.textContent=t;c.style.display=t?'block':'none';c.className=bad?'bad':'';document.body.className=bad?'stale':''}
function poll(){if(busy)return;busy=true;
 tf('/api/status',{},5000).then(r=>{if(r.status==503){conn('Il termostato si sta avviando…');return null}return r.json()})
 .then(s=>{if(!s)return;fails=0;S=s;conn('');render();syncTime(s)})
 .catch(()=>{if(++fails>=2)conn('Termostato non raggiungibile: il telefono è collegato al Wi-Fi TermoMade?',1)})
 .then(()=>{busy=false})}
function sendFile(url,field,f,out,btn){const d=new FormData();d.append(field,f,f.name);$(btn).disabled=true;$(out).textContent='Invio in corso… non chiudere la pagina';
 return tf(url,{method:'POST',body:d},300000).then(r=>r.json()).catch(()=>({ok:false,msg:'errore di collegamento'})).then(r=>{$(btn).disabled=false;return r})}
function update(){const f=$('fw').files[0];if(!f){toast('Scegli un file',1);return}
 sendFile('/api/update','fw',f,'fwmsg','fwbtn').then(r=>{$('fwmsg').textContent=r.ok?'Fatto: il termostato si riavvia':
  (r.msg||'').indexOf('update not enabled')==0?'Non abilitato: sul termostato premi MANUTENZIONE → AGGIORNA BASE':'Errore: firmware precedente mantenuto ('+r.msg+')'})}
function upload(){const f=$('uf').files[0];if(!f){toast('Scegli un file',1);return}
 if(!/^[A-Za-z0-9_.-]+$/.test(f.name)){toast('Nome del file: solo lettere, numeri e _ . -',1);return}
 const d=$('udir').value;sendFile('/api/upload?dir='+d,'file',f,'umsg','ubtn').then(r=>{$('umsg').textContent=r.ok?'Caricato in /'+d+': '+f.name:'Rifiutato: '+r.msg;
  if(r.ok){$('fdir').value='/'+d;loadFiles()}})}
function fwSd(){ask('Aggiornare il termostato con /fw/base_cyd.bin della scheda SD? La valvola si chiude e il termostato riparte.',()=>cmd('fw_sd',undefined,null,1))}
function nodeOta(){ask('Aggiornare il sensore stanza con il file in /fw? Per qualche minuto il sensore non manda dati.',()=>cmd('node_ota',undefined,null,1))}
const RL={1:'quanto aprire la valvola senza sensori',2:'la correzione del sensore interno del termostato',4:'la giornata tipo'};
function resetL(b){ask('Azzerare '+RL[b]+'? Il termostato la impara di nuovo da capo.',()=>cmd('reset_learning',b,null,1))}
function sched(){const a=mins($('sd').value),b=mins($('sn').value);if(isNaN(a)||isNaN(b)||a==b){toast('Orari non validi',1);return}cmd('sched',a,{v2:b},1)}
function applyScreen(){cmd('screen',$('st').value,{v2:$('sx').value,v3:$('sm').value,v4:$('sa').value},1)}
function applyLed(){cmd('led',undefined,{en:$('len').value,br:$('lbr').value,per:$('lper').value,pul:$('lpul').value,idle:$('lidle').value,dim:$('ldim').value},1)}
function applyPower(){cmd('power',undefined,{eco:$('peco').value,tx:$('ptx').value},1)}
const kb=n=>n<1024?n+' B':n<1048576?(n/1024).toFixed(0)+' kB':(n/1048576).toFixed(1)+' MB';
function loadFiles(){const d=$('fdir').value,t=$('flist');t.innerHTML='<tr><td>Caricamento…</td></tr>';
 tf('/api/files?dir='+encodeURIComponent(d)).then(r=>r.json()).then(j=>{t.innerHTML='';
  const fs=(j.files||[]).filter(f=>!f.dir).sort((a,b)=>a.name<b.name?1:a.name>b.name?-1:0);
  if(!fs.length)t.innerHTML='<tr><td class="dim">Nessun file</td></tr>';
  fs.forEach(f=>{const r=t.insertRow(),a=document.createElement('a');a.href='/api/file?path='+encodeURIComponent(d+'/'+f.name);
   a.download=f.name;a.textContent=f.name;r.insertCell().appendChild(a);r.insertCell().textContent=kb(f.size)})})
 .catch(()=>{t.innerHTML='<tr><td>Elenco non disponibile (scheda SD?)</td></tr>'})}
function loadParams(){tf('/api/params').then(r=>r.json()).then(ps=>{const t=$('ptab');t.innerHTML='';
 ps.forEach(p=>{const tr=t.insertRow();tr.insertCell().innerHTML=(p.label||p.name)+' <span class="dim">'+p.name+(p.unit?' ['+p.unit+']':'')+'</span>';
  const i=document.createElement('input');i.type='number';i.step=p.kind?1:p.step;i.value=p.value;
  i.onchange=()=>post('/api/set',{name:p.name,value:i.value}).then(r=>{i.className=r.ok?'ok':'bad';toast((r.ok?p.name+': ':'Non riuscito: ')+said(r),!r.ok);setTimeout(loadParams,1500)});
  tr.insertCell().appendChild(i)})}).catch(()=>{toast('Parametri non disponibili',1)})}
[].forEach.call(document.querySelectorAll('details'),d=>d.addEventListener('toggle',()=>{if(!d.open)return;if(d.id=='cfg')fill(); // refill the forms from the base only when Impostazioni opens
 if(d.id=='retd')fillRet();if(d.id=='net'){netFilled=false;netLoad()}
 if(d.id=='adv')loadParams();if(d.id=='files')loadFiles()}));
let hH=6;
[1,3,6,12,24,48].forEach(h=>{const b=document.createElement('button');b.textContent=h+'h';b.id='h'+h;b.onclick=()=>{hH=h;graph()};$('hr').appendChild(b)});
function graph(){[1,3,6,12,24,48].forEach(h=>$('h'+h).className=h==hH?'on':'');
 tf('/api/history?h='+hH).then(r=>r.json()).then(d=>{
 const X0=34,X1=474,Y0=8,Y1=178,n=d.t.length,W=X1-X0,g=$('graph');let lo=1e9,hi=-1e9;
 d.t.concat(d.sp).forEach(v=>{if(v!==null){lo=Math.min(lo,v);hi=Math.max(hi,v)}});
 let a=hi>=lo?Math.floor(lo-0.3):15,b=hi>=lo?Math.ceil(hi+0.3):22;if(b-a<3){a-=Math.floor((3-(b-a))/2);b=a+3}
 const st=b-a<=6?1:b-a<=12?2:5,yp=v=>Y1-(v-a)*(Y1-Y0)/(b-a),xp=i=>X0+(i+0.5)*W/n;let h='';
 for(let c=a;c<=b;c++)if(((c%st)+st)%st==0)h+=`<line x1="${X0}" x2="${X1}" y1="${yp(c)}" y2="${yp(c)}" stroke="#333"/><text x="${X0-4}" y="${yp(c)+4}" fill="#9aa0a6" font-size="12" text-anchor="end">${c}</text>`;
 for(let k=0;k<=3;k++){const x=X0+W*k/3,ago=hH*3600*(3-k)/3;let l='adesso';
  if(k<3){if(d.now){const t=new Date((d.now-ago)*1000);l=p2(t.getHours())+':'+p2(t.getMinutes())}else l=ago%3600?'-'+ago/60+' min':'-'+ago/3600+' h'}
  h+=`<line x1="${x}" x2="${x}" y1="${Y0}" y2="${Y1}" stroke="#333"/><text x="${x}" y="212" fill="#9aa0a6" font-size="12" text-anchor="${k==0?'start':k==3?'end':'middle'}">${l}</text>`}
 d.v.forEach((v,i)=>{if(v>0){const hh=Math.max(1,v*10/100);h+=`<rect x="${X0+i*W/n}" y="${192-hh}" width="${Math.max(1,W/n)}" height="${hh}" fill="#e53935"/>`}});
 let p='',q='';for(let i=0;i<n;i++){const s=d.sp[i];if(s===null){p+=' ';continue}p+=(i&&d.sp[i-1]!==null?'L'+xp(i)+' '+yp(d.sp[i-1])+' L':'M')+xp(i)+' '+yp(s)+' '}
 for(let i=0;i<n;i++){const t=d.t[i];if(t===null)continue;q+=(i&&d.t[i-1]!==null?'L':'M')+xp(i)+' '+yp(t)+' '}
 h+=`<path d="${p}" stroke="#ff9f1a" stroke-width="2" fill="none"/><path d="${q}" stroke="#f2f2f2" stroke-width="2.5" fill="none" stroke-linejoin="round"/>`;
 if(!d.t.some(v=>v!==null))h+='<text x="254" y="100" fill="#f2f2f2" font-size="15" text-anchor="middle">Dati in raccolta: un punto ogni 2 minuti</text>';
 g.innerHTML=h}).catch(()=>{})}
graph();setInterval(graph,60000);
setInterval(()=>{if($('net').open&&$('cfg').open)netLoad()},4000);
poll();setInterval(poll,2000);setInterval(render,500);
</script></body></html>
)HTML";
