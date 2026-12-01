import sys, subprocess, bisect
lib=sys.argv[1]
out=subprocess.run(['nm','-D','--defined-only','-C',lib],capture_output=True,text=True).stdout.splitlines()
syms=[]
for l in out:
    parts=l.split(' ',2)
    if len(parts)==3 and parts[1] in 'TtWw': syms.append((int(parts[0],16),parts[2]))
syms.sort()
addrs=[a for a,_ in syms]
for x in sys.argv[2:]:
    v=int(x,16); i=bisect.bisect_right(addrs,v)-1
    print(x, syms[i][1] if i>=0 else '?', '+0x%x'%(v-syms[i][0]) if i>=0 else '')
