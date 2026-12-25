// Motion-capture helpers for judging anti-aliasing IN MOTION (2026-12-03).
//
// Screenshots are hundreds of ms apart; TAA problems (stair-steps that crawl,
// trails, shimmer) only show on CONSECUTIVE frames. The render worker can hand
// back the next N rendered frames (`{type: 'capture'}`, renderer/web/worker.js);
// these helpers drive that from the page console (or chrome-devtools'
// evaluate_script) and lay frames out 1:1 in an overlay to screenshot.
//
// Load in the running game (dev server, which serves dist/ only): paste this
// file into the console, or `cp tools/motion-capture.js dist/` and
//     (0, eval)(await (await fetch('/motion-capture.js')).text())
// Then, e.g.:
//     await __tap('Space'); await new Promise(r => setTimeout(r, 6000));   // start a round
//     __hold('KeyD', 1500);                     // move while capturing
//     await __grab(8);                          // 8 consecutive frames → __frames
//     await __sheet(1200, 440, 700, 540, 4);    // crop x,y,w,h (canvas px), 4 columns, 1:1
//     __unsheet();
// Debug views and live tuning:
//     __dbg(5)   reactive mask   __dbg(3) history length   __dbg(12) blend weight (raw)
//     __dbg(4)   rejection       __dbg(13) motion edge (raw)  __dbg(0) off
//     __tuneSet({ clip_alpha: 1, reject_soften: 0 })   // any TaaTuning field by name
//
// What these views showed on 2026-12-03 (fixed): the dreidel body shader was
// TAA-reactive (it reads the frame clock), and the renderer's default motion
// tuning kept no history on anything moving (both fixed since).
(() => {
const sleep=ms=>new Promise(r=>setTimeout(r,ms));
const R=()=>window.__awsm.renderer;
window.__ready=async()=>{ for(let i=0;i<60;i++){ if (window.__awsm?.report?.summary?.gpuMs) return true; await sleep(1000);} return false };
window.__tuneSet=(o)=>{for(const [k,v] of Object.entries(o)) R().postMessage({type:'taa-tune', key:k, value:v})};
window.__dbg=(v)=>R().postMessage({type:'taa-debug', view:v});
const key=(t,code)=>window.dispatchEvent(new KeyboardEvent(t,{code,key:code==='Space'?' ':code==='Escape'?'Escape':code.replace('Key','').toLowerCase(),bubbles:true}));
window.__key=key; window.__tap=async(code)=>{key('keydown',code); await sleep(70); key('keyup',code)};
window.__hold=async(code,ms)=>{key('keydown',code); await sleep(ms); key('keyup',code)};
window.__frames=[];
let hooked=false;
window.__grab=async(n)=>{ if(!hooked){ hooked=true; R().addEventListener('message',(e)=>{ if(e.data?.type==='capture') window.__frames.push(e.data) }); }
  window.__frames=[]; R().postMessage({type:'capture', frames:n}); for(let i=0;i<200 && window.__frames.length<n;i++) await sleep(25); return window.__frames.map(f=>Math.round(f.time)) };
window.__unsheet=()=>{ const o=document.getElementById('capsheet'); if(o) o.remove(); document.querySelectorAll('[data-hid]').forEach(e=>{ e.style.visibility = e.dataset.hid==='-'?'':e.dataset.hid; delete e.dataset.hid }) };
window.__sheet=async(x,y,w,h,cols,scale=1,frames=null)=>{ window.__unsheet(); const fr=frames||window.__frames; const rows=Math.ceil(fr.length/cols); const W=Math.round(cols*(w*scale+4)), H=Math.round(rows*(h*scale+4)); const c=document.createElement('canvas'); c.width=W; c.height=H; const g=c.getContext('2d'); g.fillStyle='#000'; g.fillRect(0,0,W,H); g.imageSmoothingEnabled=scale<1; fr.forEach((f,i)=>{ g.drawImage(f.bitmap,x,y,w,h,(i%cols)*(w*scale+4),Math.floor(i/cols)*(h*scale+4),w*scale,h*scale) });
  const img=document.createElement('img'); img.id='capsheet'; img.src=c.toDataURL(); await img.decode();
  img.setAttribute('style', `position:fixed!important;left:0!important;top:0!important;width:${W/2}px!important;height:${H/2}px!important;max-width:none!important;max-height:none!important;margin:0!important;padding:0!important;border:0!important;z-index:2147483647!important;image-rendering:pixelated`);
  img.popover='manual'; document.body.appendChild(img); img.showPopover();
  document.querySelectorAll('body *:not(#capsheet)').forEach(e=>{ if(!e.dataset.hid){ e.dataset.hid=e.style.visibility||'-'; e.style.visibility='hidden'} }); img.style.visibility='visible'; return [W,H] };
})();
