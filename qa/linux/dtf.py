# A file picked and one dropped, in Discord, seen through its developer interface: /opt/careos-test/dtf.py on the test disk, for desk/dcfile.txt.
import json,os,socket,struct,sys,time,urllib.request,base64
port=9222; t0=time.time()
def say(*a): print("DT", round(time.time()-t0,1), *a, flush=True)
def page():
    for p in json.load(urllib.request.urlopen(f"http://127.0.0.1:{port}/json",timeout=5)):
        if p["type"]=="page" and "discord.com" in p["url"]: return p
class W:
    def __init__(s,url):
        s.s=socket.create_connection(("127.0.0.1",port)); s.n=0; s.b=b""
        s.s.sendall((f"GET /{url.split('/',3)[3]} HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {base64.b64encode(os.urandom(16)).decode()}\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
        while b"\r\n\r\n" not in s.b: s.b+=s.s.recv(4096)
        s.b=s.b.split(b"\r\n\r\n",1)[1]
    def need(s,n):
        while len(s.b)<n:
            d=s.s.recv(65536)
            if not d: raise EOFError
            s.b+=d
        r,s.b=s.b[:n],s.b[n:]; return r
    def send(s,m,**p):
        s.n+=1; d=json.dumps({"id":s.n,"method":m,"params":p}).encode(); h=b"\x81"
        h+=bytes([128|len(d)]) if len(d)<126 else bytes([128|126])+struct.pack(">H",len(d))
        s.s.sendall(h+b"\0\0\0\0"+d); return s.n
    def get(s):
        out=b""
        while True:
            a,b=s.need(2); n=b&127
            if n==126: n=struct.unpack(">H",s.need(2))[0]
            elif n==127: n=struct.unpack(">Q",s.need(8))[0]
            out+=s.need(n)
            if a&128: return json.loads(out)
p=None
while time.time()-t0<100 and not p:
    try: p=page()
    except Exception as e: err=e
    time.sleep(1)
if not p: say("no page",err); sys.exit()
say(p["url"]); w=W(p["webSocketDebuggerUrl"]); w.s.settimeout(3)
J="""(()=>{let i=document.createElement('input');i.type='file';i.multiple=true;const f=l=>[...l].map(x=>x.name.slice(0,10)+' '+x.type+' '+x.size).join(',');
i.onchange=()=>{window.R='picked '+f(i.files)};document.body.append(i);
for(const e of ['dragenter','dragover'])addEventListener(e,x=>{x.preventDefault();x.stopPropagation();x.dataTransfer.dropEffect='copy';window.C=(window.C||'')+e[4]+[...x.dataTransfer.types]+x.dataTransfer.effectAllowed+' '},true);for(const e of ['dragleave','drop'])addEventListener(e,x=>{window.C+=e+' '},true);
addEventListener('drop',x=>{x.preventDefault();x.stopPropagation();window.R='dropped '+f(x.dataTransfer.files)},true);i.click();window.R='asked'})()"""
time.sleep(20); w.send("Runtime.evaluate",expression=J,userGesture=True); last=None; t1=time.time()
while time.time()-t1<int(sys.argv[1]):
    w.send("Runtime.evaluate",expression="window.R+' '+(window.C||'').slice(-90)")
    try: m=w.get()
    except (TimeoutError,socket.timeout): continue
    v=m.get("result",{}).get("result",{}).get("value")
    if v and v!=last: say("R",v); last=v
    time.sleep(.5)
