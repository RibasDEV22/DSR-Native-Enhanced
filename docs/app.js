'use strict';
const $=s=>document.querySelector(s);let language='en',release=null;
try{if(localStorage.getItem('dsrne-language')==='pt')language='pt'}catch{}
function updateRelease(){if(!release)return;const size=release.asset?.size;$('#release-info').textContent=release.tag+(size?' · '+(size/1048576).toFixed(1)+' MB':'')+' · Android ARM64';if(release.asset){$('#apk-label').textContent=language==='pt'?'Baixar APK':'Download APK'}else{$('#apk-label').textContent=language==='pt'?'Ver release':'View release'}}
function setLanguage(lang){language=lang;document.documentElement.lang=lang==='pt'?'pt-BR':'en';document.querySelectorAll('[data-en][data-pt]').forEach(el=>{const value=el.dataset[lang];if(el.matches('h1,h2')){el.innerHTML=value}else{el.textContent=value}});document.querySelectorAll('[data-en-alt][data-pt-alt]').forEach(el=>{el.alt=el.dataset[lang+'Alt']});$('#lang').textContent=lang==='en'?'PT':'EN';$('#lang').setAttribute('aria-label',lang==='en'?'Switch to Portuguese':'Mudar para inglês');document.title=lang==='pt'?'Dark Souls: Reforged Mobile — Além do remaster.':'Dark Souls: Reforged Mobile — Beyond the Remaster.';updateRelease();try{localStorage.setItem('dsrne-language',lang)}catch{}}
$('#lang').addEventListener('click',()=>setLanguage(language==='en'?'pt':'en'));setLanguage(language);
const menu=$('#menu'),nav=$('#nav');function closeMenu(){nav.classList.remove('open');menu.setAttribute('aria-expanded','false')}menu.addEventListener('click',()=>{const open=nav.classList.toggle('open');menu.setAttribute('aria-expanded',String(open))});nav.addEventListener('click',e=>{if(e.target.closest('a'))closeMenu()});document.addEventListener('keydown',e=>{if(e.key==='Escape')closeMenu()});
const comparison = $('#comparison-range');
const comparisonImages = $('#comparison-images');
function updateComparison() {
  const value = Number(comparison.value);
  comparisonImages.style.setProperty('--split', value + '%');
  comparisonImages.querySelector('.before').hidden = value < 12;
  comparisonImages.querySelector('.after').hidden = value > 88;
}
comparison.addEventListener('input', updateComparison);
updateComparison();

const dialog=$('#lightbox'),large=$('#large-shot');document.querySelectorAll('.shot').forEach(shot=>shot.addEventListener('click',()=>{large.src=shot.dataset.image;large.alt=shot.querySelector('[data-en][data-pt]').textContent;dialog.showModal()}));dialog.querySelector('button').addEventListener('click',()=>dialog.close());dialog.addEventListener('click',e=>{if(e.target===dialog)dialog.close()});
// The static fallback links stay usable if GitHub API is unavailable or rate limited.
(async()=>{try{const response=await fetch('https://api.github.com/repos/RibasDEV22/Dark-Souls-Reforged-Mobile/releases/latest',{headers:{Accept:'application/vnd.github+json'},signal:AbortSignal.timeout(8000)});if(!response.ok)return;const data=await response.json();if(!data.tag_name||!data.html_url)return;const assets=Array.isArray(data.assets)?data.assets:[];const apks=assets.filter(a=>/\.apk$/i.test(a.name));const asset=apks.find(a=>/arm64|aarch64/i.test(a.name))||apks.find(a=>/reforged|enhanced/i.test(a.name))||apks[0];release={tag:data.tag_name,asset};$('#apk').href=asset?.browser_download_url||data.html_url;$('#release-link').href=data.html_url;updateRelease()}catch{}})();

/* The video is stored as binary parts to keep GitHub uploads manageable. Fetch only on request. */
const video=$('#gameplay .video-frame video'),loadVideo=$('#load-video'),videoStatus=$('#video-status');
loadVideo.addEventListener('click',async()=>{
  loadVideo.disabled=true;
  const status=(en,pt)=>{videoStatus.dataset.en=en;videoStatus.dataset.pt=pt;videoStatus.textContent=language==='pt'?pt:en};
  status('Loading gameplay…','Carregando gameplay…');
  try{
    const parts=await Promise.all(Array.from({length:14},async(_,i)=>{
      const path='assets/video/part-'+String(i).padStart(2,'0')+'.bin';
      const response=await fetch(path);
      if(!response.ok)throw new Error('Video part unavailable');
      const bytes=await response.arrayBuffer();
      if(bytes.byteLength!==(i===13?15294:360000))throw new Error('Incomplete video part');
      return bytes;
    }));
    const blob=new Blob(parts,{type:'video/mp4'});
    if(blob.size!==4695294)throw new Error('Unexpected video size');
    video.src=URL.createObjectURL(blob);video.controls=true;video.load();
    loadVideo.hidden=true;videoStatus.textContent='';delete videoStatus.dataset.en;delete videoStatus.dataset.pt;
    loadVideo.parentElement.hidden=true;
    video.play().catch(()=>{});
  }catch(error){
    status('Could not load video. Try again.','Não foi possível carregar o vídeo. Tente novamente.');
    loadVideo.disabled=false;
  }
});

// Show the separate Phase 3B recording only when its MP4 is actually available.
(async()=>{const v=$('#mimic-video'),pending=$('#mimic-pending');if(!v||!pending)return;const src='assets/playermimic-offline.mp4';try{const r=await fetch(src,{method:'HEAD'});if(!r.ok||!(r.headers.get('content-type')||'').includes('video/'))return;v.src=src;v.hidden=false;v.closest('.mimic-media').hidden=false;pending.hidden=true;v.addEventListener('error',()=>{v.hidden=true;pending.hidden=false;const p=pending.querySelector('p');p.dataset.en='Could not load the recording.';p.dataset.pt='Não foi possível carregar a gravação.';p.textContent=p.dataset[language]});}catch{}})();
