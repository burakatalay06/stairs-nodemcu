#pragma once
// Yerleşik web kontrol sayfası. Harici kaynak kullanmaz (internet/hub olmadan çalışır).
#include <pgmspace.h>

static const char WEB_UI_HTML[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="tr"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Merdiven LED</title>
<style>
:root{--bg:#111418;--card:#1b2027;--fg:#e8ecf1;--mut:#8a94a3;--acc:#f5b942;--off:#39414d}
*{box-sizing:border-box}body{margin:0;font:16px system-ui,sans-serif;background:var(--bg);color:var(--fg)}
main{max-width:520px;margin:auto;padding:12px}h1{font-size:20px;margin:8px 4px 12px}
.c{background:var(--card);border-radius:14px;padding:14px;margin-bottom:12px}
.c h2{font-size:13px;text-transform:uppercase;letter-spacing:.06em;color:var(--mut);margin:0 0 10px}
.r{display:flex;align-items:center;gap:10px;margin:8px 0}.r label{min-width:84px}
input[type=range]{flex:1;accent-color:var(--acc)}.v{width:42px;text-align:right;color:var(--mut)}
button{border:0;border-radius:10px;padding:10px 12px;font:inherit;background:var(--off);color:var(--fg);cursor:pointer}
button.on{background:var(--acc);color:#111}.g{display:grid;grid-template-columns:repeat(auto-fill,minmax(140px,1fr));gap:8px}
.t{min-width:64px}#st{color:var(--mut);font-size:13px;margin:0 4px 10px}#st.err{color:#ff7a7a}
input[type=number]{width:80px;padding:8px;border-radius:8px;border:0;background:var(--off);color:var(--fg);font:inherit}
small{color:var(--mut)}
</style></head><body><main>
<h1>Merdiven LED</h1><div id="st">Bağlanıyor…</div>

<div class="c"><h2>Tüm Basamaklar</h2>
<div class="r"><button id="pw" class="t">—</button><input id="lv" type="range" min="0" max="100"><span class="v" id="lvv"></span></div>
<div class="r"><button id="fu" class="t">Tam</button><input id="fl" type="range" min="1" max="100"><span class="v" id="flv"></span></div>
<small>Tam: geçici tam parlaklık. Seviyesi animasyonlarda da kullanılır.</small></div>

<div class="c"><h2>Animasyon</h2><div class="g" id="an"></div>
<div class="r"><label>Süre (sn)</label><input id="du" type="number" min="0" max="3600" value="0"><small>0 = varsayılan</small></div>
<div id="as"><small></small></div></div>

<div class="c"><h2>Ezan Vakitleri <small>(Ankara · Diyanet)</small></h2>
<div class="r"><button id="ez" class="t">—</button><span id="ezs"></span></div>
<div id="ezv" class="g"></div>
<div class="r"><label>Önizle</label><span id="ezt"></span></div>
<div class="r"><label>Sabah</label><input id="sof" type="number" min="0" max="90"><small>imsaktan kaç dk sonra okunuyor</small></div>
<small>Vakitte 5 dk boyunca vakit sırası kadar alt basamak yanar: Sabah 1 … Yatsı 5.</small></div>

<div class="c"><h2>Basamaklar <small>(1 = en alt)</small></h2><div id="ls"></div></div>

<div class="c"><h2>Ayarlar</h2>
<div class="r"><button id="rv" class="t">Ters sıra</button><small>Animasyonlar ters yönde gidiyorsa açın.</small></div>
<small id="inf"></small></div>
</main>
<script>
const $=id=>document.getElementById(id);let S=null,busy=0;
function q(p){busy++;return fetch(p,{cache:'no-store'}).then(r=>r.json()).then(j=>{if(j&&j.leds)render(j);return j})
.catch(e=>{st('Karta ulaşılamıyor',1)}).finally(()=>busy--)}
function st(t,e){const s=$('st');s.textContent=t;s.className=e?'err':''}
function tog(b,on,a,c){b.classList.toggle('on',on);b.textContent=on?a:c}
function render(j){S=j;st('Bağlı · v'+j.version+(j.recovery?' · KURTARMA MODU':''));
tog($('pw'),j.power,'Açık','Kapalı');tog($('fu'),j.full,'Tam: Açık','Tam');tog($('rv'),j.reverse,'Ters: Açık','Ters sıra');
if(document.activeElement!==$('lv')){$('lv').value=j.dim}$('lvv').textContent=j.dim+'%';
if(document.activeElement!==$('fl')){$('fl').value=j.fullLevel}$('flv').textContent=j.fullLevel+'%';
document.querySelectorAll('#an button').forEach(b=>b.classList.toggle('on',+b.dataset.id===j.animId&&j.animId>0));
$('as').firstChild.textContent=j.anim?('Oynuyor: '+j.animName+' · '+j.animLeft+' sn kaldı'):'';
tog($('ez'),j.ezan,'Açık','Kapalı');
$('ezs').innerHTML=!j.timeOk?'<small>Saat bekleniyor (internet)</small>':j.ezanActive?('<b>'+j.ezanName+'</b> '+(j.ezanLeft?Math.ceil(j.ezanLeft/60)+' dk ':'')+'<button id="esk">Bitir</button>'):(j.next?'<small>Sıradaki: '+j.next+'</small>':'');
if($('esk'))$('esk').onclick=()=>q('/api/set?ezanSkip=1');
if(document.activeElement!==$('sof'))$('sof').value=j.sabahOfs;
const ls=$('ls');if(!ls.children.length){for(let i=6;i>=1;i--){const d=document.createElement('div');d.className='r';
d.innerHTML='<label>Basamak '+i+'</label><button class="t" data-n="'+i+'">—</button><input type="range" min="0" max="100" data-n="'+i+'"><span class="v"></span>';ls.appendChild(d)}
ls.querySelectorAll('button').forEach(b=>b.onclick=()=>q('/api/led?n='+b.dataset.n+'&on='+(S.leds[b.dataset.n-1][0]?0:1)));
ls.querySelectorAll('input').forEach(r=>{r.oninput=()=>r.nextElementSibling.textContent=r.value+'%';r.onchange=()=>q('/api/led?n='+r.dataset.n+'&on=1&level='+r.value)})}
ls.querySelectorAll('.r').forEach(d=>{const n=+d.querySelector('button').dataset.n,l=j.leds[n-1],r=d.querySelector('input');
tog(d.querySelector('button'),!!l[0],'Açık','Kapalı');if(document.activeElement!==r)r.value=l[1];d.querySelector('.v').textContent=l[1]+'%'})}
$('ez').onclick=()=>q('/api/set?ezan='+(S&&S.ezan?0:1));
$('sof').onchange=()=>q('/api/set?sabahOfs='+(+$('sof').value||0)).then(ezl);
['Sabah','Öğle','İkindi','Akşam','Yatsı'].forEach((n,i)=>{const b=document.createElement('button');b.textContent=(i+1)+' '+n;b.onclick=()=>q('/api/set?ezanTest='+(i+1));$('ezt').appendChild(b)});
function ezl(){fetch('/api/ezan').then(r=>r.json()).then(e=>{$('ezv').innerHTML=e.vakitler.map(v=>'<div><small>'+v.name+'</small> <b>'+v.time+'</b></div>').join('')||'<small>Saat bekleniyor</small>'}).catch(()=>{})}
$('pw').onclick=()=>q('/api/set?power='+(S&&S.power?0:1));
$('fu').onclick=()=>q('/api/set?full='+(S&&S.full?0:1));
$('rv').onclick=()=>q('/api/set?reverse='+(S&&S.reverse?0:1));
$('lv').oninput=()=>$('lvv').textContent=$('lv').value+'%';$('lv').onchange=()=>q('/api/set?power=1&level='+$('lv').value);
$('fl').oninput=()=>$('flv').textContent=$('fl').value+'%';$('fl').onchange=()=>q('/api/set?fullLevel='+$('fl').value);
fetch('/api/anims').then(r=>r.json()).then(a=>{const g=$('an');a.forEach(x=>{const b=document.createElement('button');
b.textContent=x.id?x.name:'Durdur';b.dataset.id=x.id;b.onclick=()=>q('/api/set?anim='+x.id+(x.id?'&dur='+(+$('du').value||0):''));g.appendChild(b)});if(S)render(S)});
function info(){fetch('/api/info').then(r=>r.json()).then(i=>{$('inf').textContent='IP '+i.ip+' · sinyal '+i.rssi+' dBm · açık '+Math.floor(i.uptime/60)+' dk · bellek '+i.heap+' B'}).catch(()=>{})}
function poll(){if(!busy)q('/api/state')}poll();info();setInterval(poll,3000);setInterval(info,30000);ezl();setInterval(ezl,60000);
</script></body></html>)HTML";
