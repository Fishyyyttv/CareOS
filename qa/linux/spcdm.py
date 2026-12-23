# Spotify's second start, with the module for protected music that the first one fetched: for desk/spcdm.txt.
import urllib.request,os,time,subprocess,signal
t0=time.time()
def note(*a): print("DT",round(time.time()-t0,1),*a,flush=True)
C=os.path.expanduser("~/.cache/spotify/WidevineCdm")
def run():
    p=subprocess.Popen(["/usr/local/bin/spotify","--remote-debugging-port=9222","--remote-allow-origins=*"],stdout=2,stderr=2,start_new_session=True); return p
def pids():
    r=[]
    for d in os.listdir("/proc"):
        if d.isdigit():
            try:
                if b"spotify" in open("/proc/"+d+"/cmdline","rb").read().split(b"\0")[0]: r.append(int(d))
            except OSError: pass
    return r
sp=run()
while time.time()-t0<50 and not os.path.exists(C+"/latest-component-updated-widevine-cdm"): time.sleep(1)
note("module",os.path.exists(C) and os.listdir(C)); time.sleep(3)
for sig in (signal.SIGTERM,signal.SIGKILL):
    for q in pids():
        try: os.kill(q,sig)
        except OSError: pass
    time.sleep(2)
note("ended",sp.poll(),"left",pids()); sp=run(); time.sleep(8); note("again",sp.poll())
exec(urllib.request.urlopen("http://10.0.2.100/py/spdt").read().decode())
note("still",sp.poll())
