# Which processes come and go: page.sh hands it over. The kinds of Chromium's helpers, how long each lived, and the memory.
import os,time
t0=time.time(); seen={}; end=t0+75
while time.time()<end:
    now=set()
    for d in os.listdir("/proc"):
        if not d.isdigit(): continue
        now.add(d)
        try: c=open("/proc/"+d+"/cmdline","rb").read().replace(b"\0",b" ").decode("latin1")
        except OSError: continue
        if d not in seen or seen[d][1]!=c: seen[d]=(time.time()-t0,c); print("W",round(time.time()-t0,1),"+",d,"utility "+c.split("--utility-sub-type=")[1].split()[0] if "--utility-sub-type=" in c else "--type="+c.split("--type=")[1].split()[0] if "--type=" in c else c[:70],flush=True)
    for d in list(seen):
        if d not in now: print("W",round(time.time()-t0,1),"-",d,"lived",round(time.time()-t0-seen[d][0],1),flush=True); del seen[d]
    time.sleep(.3)
print("W",[l.strip() for l in open("/proc/meminfo") if l[:4] in("MemT","MemF","MemA")])
