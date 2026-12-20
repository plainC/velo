# SPDX-License-Identifier: CC-BY-4.0
# Copyright (c) 2026 Jukka-Pekka Iivonen
import re, os, sys, collections
SD=__import__('os').environ.get('VELO_STDLIB','src/velo/lang/stdlib')
ranges=collections.defaultdict(list)
for f in os.listdir(SD):
    if not f.endswith('.velo'): continue
    L=open(os.path.join(SD,f)).read().split('\n')
    st=[]
    for i,l in enumerate(L,1):
        m=re.match(r'\s*(?:async\s+)?(?:task|def)\s+([A-Za-z_][A-Za-z0-9_]*)',l)
        if m: st.append((i,m.group(1)))
    for k,(i,n) in enumerate(st):
        e=st[k+1][0] if k+1<len(st) else len(L)+1
        ranges[n].append((f[:-5],i,e))
std=set(f[:-5] for f in os.listdir(SD) if f.endswith('.velo'))
def norm(path):
    if path.startswith('MAIN:'): path=path[5:]
    if '/cases/' in path: return ('corpus', path.split('/')[-1])
    if '/velo-scratch/' in path: path=path.split('/',5)[-1]
    m=re.sub(r'[<>]','',path)
    if m in std or m.startswith('src/velo/lang/stdlib/'): return ('stdlib', m.split('/')[-1].replace('.velo',''))
    return ('corpus', m)
rows=set()
# Two inputs: the committed ATTRIBUTED tsvs (a '#' header; 8 columns:
# bucket module line door kind used_after origin decl), or the probe's raw
# 7-column logs (VELO_MUTPROBE_LOG; ephemeral, see the design doc).
for fn in sys.argv[1:]:
  lines=open(fn).read().split('\n')
  if lines and lines[0].startswith('#'):
    for l in lines[1:]:
      f=l.split('\t')
      if len(f)==8:
        rows.add((f[0],f[1],int(f[2]),f[3],f[4],f[5],f[6],f[7]))
    continue
  for l in lines:
    f=l.rstrip('\n').split('\t')
    if len(f)<7: continue
    b,m=norm(f[0]); line=int(f[1]); decl=f[6]
    if b=='corpus':
        for (sf,s,e) in ranges.get(decl,[]):
            if s<=line<e: b,m='stdlib',sf; break
    rows.add((b,m,line,f[2],f[3],f[4],f[5],decl))
REM={'L':'mut-at-origin','P':'mut-param','S':'mut-self','C':'copy','F':'copy'}
def remedy(r):
    door,kind=r[3],r[4]
    if door=='4d': return 'mut-self(decl)'
    if door=='5': return 'deepcopy'
    rem=REM.get(kind,'?')
    if rem=='copy' and door.endswith('n'): rem='deepcopy'
    return rem
EAGER={'1','1n','2','2n','3','3d','4','5','7','4d'}
LAZY={'1L','2L','3','3d','4','5','7','4d'}
for name,doors in (('EAGER',EAGER),('LAZY',LAZY)):
    print('==',name)
    for b in ('corpus','stdlib'):
        sel=[r for r in rows if r[0]==b and r[3] in doors]
        progs=set(r[1] for r in sel)
        print(' ',b,'sites',len(sel),'programs/modules',len(progs))
        c=collections.Counter(r[3] for r in sel); print('   by door',dict(sorted(c.items())))
        if name=='EAGER':
            c=collections.Counter(remedy(r) for r in sel); print('   by remedy (sites)',dict(sorted(c.items())))
            pc=collections.defaultdict(set)
            for r in sel: pc[remedy(r)].add(r[1])
            print('   by remedy (programs)',{k:len(v) for k,v in sorted(pc.items())})
r=[x for x in rows if x[3]=='R']
for b in ('corpus','stdlib'):
    c=collections.Counter(x[4] for x in r if x[0]==b); print('R',b,dict(c))
print('== EDIT UNITS (eager doors; one edit per distinct declaration to change)')
for b in ('corpus','stdlib'):
    sel=[r for r in rows if r[0]==b and r[3] in EAGER]
    units=collections.defaultdict(set)
    for r in sel:
        rem=remedy(r)
        if rem=='mut-self(decl)': units[rem].add((r[1],r[2]))
        elif rem in ('mut-at-origin','mut-param','mut-self'): units[rem].add((r[1],r[7],r[6]))
        else: units[rem].add((r[1],r[2]))
    print(' ',b,{k:len(v) for k,v in sorted(units.items())})
    lz=[r for r in rows if r[0]==b and r[3] in LAZY]
    u=set()
    for r in lz:
        if r[3]=='4d': u.add((r[1],r[2]))
        elif r[3] in ('1L','2L','3','4'): u.add((r[1],r[7],r[6]))
        else: u.add((r[1],r[2]))
    print('   lazy total edit units',len(u))
import os as _os
if _os.environ.get('DUMP'):
    with open(_os.environ['DUMP'],'w') as fh:
        fh.write('# bucket\tmodule\tline\tdoor\torigin_kind\torigin_used_after\torigin\tdecl\n')
        for r in sorted(rows): fh.write('\t'.join(map(str,r))+'\n')
