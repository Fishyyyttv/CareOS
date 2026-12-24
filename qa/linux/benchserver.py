"""Pages that measure how smoothly a video plays (desk scripts with a "# bench" line); the machine
sees this PC's loopback as 10.0.2.2.  /v?h=720|1080 plays a video and reports every 3 s what
Firefox itself says: pictures shown, dropped, the longest gap; /work keeps one thread 40 % busy.
The videos: benchNNN.webm in the folder given, 10 s at 60 pictures a second.
Usage: benchserver.py FOLDER    (prints "[bench] ..." lines)"""
import http.server, os, re, sys, threading, time, urllib.parse
PORT = 18090
VIDEO = """<!doctype html><title>Video</title><style>body{margin:0;background:#222}video{width:880px;height:495px}</style><video muted autoplay loop src=/bench%s.webm></video><script>
let v=document.querySelector("video"),n=0,last=0,gap=0,raf=0,d0=0,a0=0,p0=0,c0=0,t0=0;
function pic(t){n++;if(last)gap=Math.max(gap,t-last);last=t;v.requestVideoFrameCallback(pic)}v.requestVideoFrameCallback(pic);
function fr(){raf++;requestAnimationFrame(fr)}fr();
setInterval(()=>{let t=performance.now(),q=v.getVideoPlaybackQuality(),s=(t-t0)/1000,p=v.mozPresentedFrames||0,c=v.currentTime,k=c-c0;if(k<0)k+=v.duration;if(t0)fetch(`/r?video ${(n/s).toFixed(1)} a second, longest gap ${gap.toFixed(0)} ms, dropped ${q.droppedVideoFrames-d0}, decoded ${q.totalVideoFrames-a0}, presented ${p-p0}, played ${k.toFixed(2)} of ${s.toFixed(2)} s, animation ${(raf/s).toFixed(1)}`);t0=t;d0=q.droppedVideoFrames;a0=q.totalVideoFrames;p0=p;c0=c;n=gap=raf=0},3000)</script>"""
WORK = """<!doctype html><title>Work</title><h1>works</h1><script>new Worker(URL.createObjectURL(new Blob([`let n=0,t0=Date.now();
setInterval(()=>{let t=performance.now(),x=0;while(performance.now()-t<8)for(let i=0;i<2000;i++)x+=Math.sqrt(i+x),n++;let s=Date.now()-t0;if(s>6000){fetch("http://10.0.2.2:18090/r?work "+(n/s/1000).toFixed(1)+" million a second");n=0;t0=Date.now()}},20)`])))</script>"""
# A beep each second (17 kHz: hardly heard): the page says when the picture that goes with it is shown, and
# the wall clock and the size of the recording then (WAV=FILE) are printed; sync.py puts them together.
SYNC = """<!doctype html><title>Sync</title><style>body{margin:0;background:#222}</style><video loop src=/sync.webm></video><script>
let v=document.querySelector("video"),was=-1;v.volume=+(location.search.slice(1)||1);function pic(t,m){let s=Math.floor(m.mediaTime-FLASH);if(s!=was&&s>=0){was=s;fetch("/s?"+s+" "+(m.mediaTime-FLASH-s).toFixed(3))}v.requestVideoFrameCallback(pic)}
v.requestVideoFrameCallback(pic);v.play().catch(e=>{fetch("/r?play "+e);onclick=()=>v.play()})</script>"""
# A page as rich as the ones people read: many boxes, shadows, pictures, text, a bar that stays, things that move.
RICH = """<!doctype html><title>Rich</title><style>body{margin:0;font:16px sans-serif;background:#f4f5f8}header{position:sticky;top:0;background:#fffd;padding:16px;box-shadow:0 2px 12px #0003;z-index:9}
main{display:grid;grid-template-columns:repeat(4,1fr);gap:18px;padding:18px}.c{background:#fff;border-radius:14px;box-shadow:0 4px 18px #0002;overflow:hidden}.c p{padding:0 14px}.p{height:150px}
.s{width:22px;height:22px;border:4px solid #ccd;border-top-color:#55f;border-radius:50%;animation:t 1s linear infinite;margin:8px}@keyframes t{to{transform:rotate(1turn)}}</style><header><b>Rich page</b> <input id=i></header><main id=m></main><script>
let h="";for(let k=0;k<600;k++)h+=`<div class=c><div class=p style="background:linear-gradient(${k*37%360}deg,hsl(${k*47%360} 70% 60%),hsl(${k*91%360} 70% 40%))"></div><p><b>Card ${k}</b></p><p>${"Words that make a line of text, and then some more. ".repeat(3+k%3)}</p>${k%5?"":"<div class=s></div>"}</div>`;m.innerHTML=h;
let n=0,last=0,gap=0,t0=0,sl=0;function fr(t){n++;if(last){gap=Math.max(gap,t-last);if(t-last>34)sl++}last=t;requestAnimationFrame(fr)}requestAnimationFrame(fr);let lat=[];
i.oninput=e=>{let a=e.timeStamp;requestAnimationFrame(()=>setTimeout(()=>lat.push(performance.now()-a)))};
setInterval(()=>{let t=performance.now(),s=(t-t0)/1000;if(t0)fetch(`/r?rich ${(n/s).toFixed(1)} pictures a second, longest ${gap.toFixed(0)} ms, slow ${sl}, at ${scrollY|0}`+(lat.length?`, key to screen ${(lat.reduce((a,b)=>a+b)/lat.length).toFixed(0)} ms, worst ${Math.max(...lat).toFixed(0)}`:""));t0=t;n=gap=sl=0;lat=[]},2000)</script>"""
def serve(folder, say=lambda l: print(l, flush=True)):
    class Web(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"
        def log_message(self, *_): pass
        def do_GET(self):
            path, _, q = self.path.partition("?"); kind = "text/html"; code = 200; lo = 0; extra = []
            m = re.fullmatch(r"/(?:bench(?:720|1080)|sync)\.webm", path)
            if path == "/r": say("[bench] " + urllib.parse.unquote(q)[:200]); body = b"ok"
            elif path == "/s":
                w = os.environ.get("WAV"); say(f"[bench] sync {time.time():.3f} {os.path.getsize(w) if w and os.path.exists(w) else 0} " + urllib.parse.unquote(q)[:40]); body = b"ok"
            elif path == "/sync": body = SYNC.replace("FLASH", open(os.path.join(folder, "sync.txt")).read().split()[0]).encode()
            elif path == "/v": body = (VIDEO % ("1080" if "1080" in q else "720")).encode()
            elif path == "/rich": body = RICH.encode()
            elif path == "/work": body = WORK.encode()
            elif m:
                body = open(os.path.join(folder, path[1:]), "rb").read(); kind = "video/webm"; size = len(body)
                r = re.match(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
                if r and int(r[1]) < size:
                    lo = int(r[1]); hi = min(int(r[2] or size - 1), size - 1); body = body[lo:hi + 1]; code = 206; extra = [("Content-Range", f"bytes {lo}-{hi}/{size}")]
            else: code = 404; body = b"no"
            self.send_response(code)
            for k, v in [("Content-Type", kind), ("Content-Length", str(len(body))), ("Accept-Ranges", "bytes"), ("Access-Control-Allow-Origin", "*"), *extra]: self.send_header(k, v)
            self.end_headers()
            try: self.wfile.write(body)
            except OSError: pass
    class Srv(http.server.ThreadingHTTPServer):
        daemon_threads = True
        def handle_error(self, *_): pass
    s = Srv(("127.0.0.1", PORT), Web); threading.Thread(target=s.serve_forever, daemon=True).start(); return s
if __name__ == "__main__": serve(sys.argv[1]); threading.Event().wait()
