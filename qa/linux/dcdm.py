# What a conversation shows, piece by piece, in Discord's own page, for desk/dcdm.txt; qa/linux/page.sh hands it over.
import sys,re
sys.argv=[sys.argv[0],"0"]
import urllib.request
src=urllib.request.urlopen("http://10.0.2.100/py/dtf").read().decode().split('J="""')[0]; exec(src)
w.s.settimeout(60)
def ev(name,js):
    n=w.send("Runtime.evaluate",expression="(async()=>{"+js+"})()",awaitPromise=True,returnByValue=True,userGesture=True)
    try:
        while True:
            m=w.get()
            if m.get("id")==n: break
            if m.get("method")=="Inspector.targetCrashed": say("CRASHED in",name); sys.exit()
    except Exception as e: say("GONE in",name,repr(e)[:80]); sys.exit()
    r=m.get("result",{}); say(name, str(r.get("result",{}).get("value"))[:200], str(r.get("exceptionDetails",{}).get("exception",{}).get("description",""))[:200])
w.send("Inspector.enable"); time.sleep(12)
W="const wait=ms=>new Promise(r=>setTimeout(r,ms));const D=document.createElement('div');D.style='position:fixed;inset:0;z-index:99999;background:#333;color:#fff;overflow:auto;font:16px sans-serif';document.body.append(D);const paint=()=>new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r)));"
CV="const mk=async(w,h,t)=>{const c=document.createElement('canvas');c.width=w;c.height=h;const x=c.getContext('2d');for(let i=0;i<40;i++){x.fillStyle='hsl('+i*9+' 80% 50%)';x.fillRect(Math.random()*w,Math.random()*h,w/4,h/4)}return new Promise(r=>c.toBlob(r,t))};"
S=[("agent","return navigator.userAgent"),
("latin",W+"D.textContent='hello '.repeat(400);await paint();return D.scrollHeight"),
("emoji",W+"D.textContent='😀😂❤️👍🏽👨‍👩‍👧🏳️‍🌈🇺🇸 '.repeat(60);await paint();await wait(500);return D.scrollHeight"),
("scripts",W+"D.textContent='漢字 かな 한국어 العربية עברית हिन्दी ไทย தமிழ் ქართული አማርኛ ᚠᚢ 𝓯𝓪𝓷𝓬𝔂 ｗｉｄｅ ꧁༺ ༻꧂ \\u{1F6D8} \\u{E000}'.repeat(20);await paint();await wait(1500);return D.scrollHeight"),
("editor",W+"D.innerHTML='<div contenteditable role=textbox spellcheck=true style=\"min-height:80px\"></div>';const e=D.firstChild;e.focus();document.execCommand('insertText',false,'helo wrold this is a tset');await paint();await wait(1500);return e.textContent"),
("pictures",W+CV+"for(const t of ['image/png','image/jpeg','image/webp'])for(let i=0;i<8;i++){const im=new Image();im.width=300;im.src=URL.createObjectURL(await mk(1600,1200,t));D.append(im);await im.decode()}await paint();return D.children.length"),
("bitmaps",W+CV+"let n=0;for(let i=0;i<20;i++){const b=await createImageBitmap(await mk(800,600,'image/png'));n+=b.width}return n"),
("svg",W+"D.innerHTML='<svg width=300 height=300><defs><filter id=f><feGaussianBlur stdDeviation=8 /></filter><mask id=m><circle cx=150 cy=150 r=100 fill=white /></mask></defs><rect width=300 height=300 fill=red mask=url(#m) filter=url(#f) /></svg>'.repeat(20);await paint();return 1"),
("animations",W+"for(let i=0;i<60;i++){const d=document.createElement('div');d.style='width:40px;height:40px;background:red;display:inline-block;backdrop-filter:blur(4px);will-change:transform';D.append(d);d.animate([{transform:'none'},{transform:'rotate(360deg)'}],{duration:500,iterations:4})}await wait(2500);return 1"),
("sound","const a=new AudioContext();const o=a.createOscillator();const g=a.createGain();g.gain.value=.01;o.connect(g).connect(a.destination);o.start();await new Promise(r=>setTimeout(r,1500));const s=a.state+' '+a.currentTime+' '+a.outputLatency;o.stop();return s"),
("worklet","const a=new AudioContext();await a.audioWorklet.addModule(URL.createObjectURL(new Blob(['registerProcessor(\"p\",class extends AudioWorkletProcessor{process(){return true}})'],{type:'text/javascript'})));const n=new AudioWorkletNode(a,'p');n.connect(a.destination);await new Promise(r=>setTimeout(r,800));return a.state"),
("video","const c=document.createElement('canvas');c.width=640;c.height=360;const x=c.getContext('2d');const s=c.captureStream(30);const m=new MediaRecorder(s,{mimeType:'video/webm;codecs=vp8'});const p=[];m.ondataavailable=e=>p.push(e.data);m.start();for(let i=0;i<40;i++){x.fillStyle='hsl('+i*9+' 80% 50%)';x.fillRect(0,0,640,360);await new Promise(r=>setTimeout(r,33))}await new Promise(r=>{m.onstop=r;m.stop()});const v=document.createElement('video');v.muted=true;v.src=URL.createObjectURL(new Blob(p));document.body.append(v);await v.play();await new Promise(r=>v.onended=r);return v.videoWidth+' '+p.length"),
("wasm","const b=new Uint8Array([0,97,115,109,1,0,0,0,1,4,1,96,0,0,3,2,1,0,5,3,1,0,1,7,5,1,1,102,0,0,10,5,1,3,0,0,11]);const m=[];for(let i=0;i<30;i++){const x=await WebAssembly.instantiate(b);m.push(x);try{x.instance.exports.f()}catch(e){}}const q=[];for(let i=0;i<20;i++)q.push(new WebAssembly.Memory({initial:256,maximum:4096}));return q.length+' '+m.length"),
("workers","const u=URL.createObjectURL(new Blob(['onmessage=e=>{let a=[];for(let i=0;i<2e5;i++)a.push({i});postMessage(a.length)}']));const r=await Promise.all([...Array(12)].map(()=>new Promise(r=>{const k=new Worker(u);k.onmessage=e=>{r(e.data);k.terminate()};k.postMessage(1)})));return r.length"),
("rtc","const a=new RTCPeerConnection(),b=new RTCPeerConnection();a.onicecandidate=e=>e.candidate&&b.addIceCandidate(e.candidate);b.onicecandidate=e=>e.candidate&&a.addIceCandidate(e.candidate);const d=a.createDataChannel('x');await a.setLocalDescription(await a.createOffer());await b.setRemoteDescription(a.localDescription);await b.setLocalDescription(await b.createAnswer());await a.setRemoteDescription(b.localDescription);await new Promise(r=>setTimeout(r,2500));return a.connectionState"),
("heap","const k=[];for(let i=0;i<60;i++)k.push(Array.from({length:1e5},(_, j)=>({j,s:'x'+j})));return k.length+' '+Math.round(performance.memory.usedJSHeapSize/1e6)+' MB'"),
("buffers","const k=[];for(let i=0;i<300;i++){const a=new Uint8Array(4e6);a[i]=1;k.push(a)}return k.length"),
("popout",W+"D.innerHTML='<dialog style=\"width:300px\"><input type=color><select><option>a<option>b</select><textarea spellcheck=true>teh qick</textarea></dialog>';D.firstChild.showModal();D.querySelector('textarea').focus();await wait(1000);return 1"),
("clipboard","try{await navigator.clipboard.writeText('x')}catch(e){return ''+e}return 1"),
("notification","return Notification.permission+(()=>{try{new Notification('a',{body:'b'});return ' shown'}catch(e){return ''+e}})()"),
("gpu","const c=document.createElement('canvas');return ['webgl','webgl2'].map(t=>!!c.getContext(t)).join()+' '+!!navigator.gpu"),
("devices","const d=await navigator.mediaDevices.enumerateDevices();return d.map(x=>x.kind+':'+x.label).join()"),
("intl","return new Date().toLocaleString()+' '+Intl.DateTimeFormat().resolvedOptions().timeZone+' '+new Intl.RelativeTimeFormat('en').format(-1,'day')")]
for n,j in S: ev(n,j)
say("all shown")
