# jr.py IMAGE [clear]: the last commit in the disk's CareOS journal, and what replaying it would change
import sys,struct,subprocess
img=sys.argv[1]; name=sys.argv[2]; clear=len(sys.argv)>3
bl=[]
out=subprocess.run(['debugfs','-R','blocks /'+name,img],capture_output=True,text=True).stdout.split()
bl=[int(x) for x in out if x.isdigit()]
f=open(img,'r+b' if clear else 'rb'); rd=lambda b:(f.seek(b*4096),f.read(4096))[1]
import os
# 'blocks' lists indirect blocks too: take the logical map
st=subprocess.run(['debugfs']+sum([['-R','bmap /%s 0'%name]],[])+[img],capture_output=True,text=True).stdout.strip()
def bmap(n):
    r=subprocess.run(['debugfs','-f','/dev/stdin',img],input='\n'.join('bmap /%s %d'%(name,i) for i in n),capture_output=True,text=True).stdout
    return [int(l) for l in r.splitlines() if l.strip().isdigit()]
h=[rd(b) for b in bmap([0,1])]; best=None
for d in h:
    if struct.unpack_from('<Q',d)[0]==0x324C4A4572614321:
        q=struct.unpack_from('<Q',d,8)[0]; best=(q,d) if not best or q>best[0] else best
if not best: print('no commit in the journal')
else:
    n=struct.unpack_from('<I',best[1],32)[0]; lists=(n+1023)//1024; m=bmap(range(2,2+lists+n)); to=[]
    for k in range(lists): to+=struct.unpack('<1024I',rd(m[k]))
    diff=[to[k] for k in range(n) if rd(m[lists+k])!=rd(to[k])]
    print('last commit',best[0],'has',n,'blocks; replaying it would change',len(diff),'of them:',diff[:12])
if clear:
    for b in bmap([0,1]): f.seek(b*4096); f.write(b'\0'*4096)
    print('cleared')
