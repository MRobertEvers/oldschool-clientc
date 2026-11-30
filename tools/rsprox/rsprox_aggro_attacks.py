#!/usr/bin/env python3
# Unprovoked attacks on the recorder, per npc type, across transcripts.
#   OUT=attacks.json python3 tools/rsprox/rsprox_aggro_attacks.py <transcript>...
# JSON: {npc_type: [[session, distance, recorder combat level, tick, [x, z, level]], ...]}
# Written for docs/rsprox-analysis/missing_content_audit (2026-11-28); join the
# result against our huntmode/huntrange to find monsters that should hunt.
# An event: an npc faces the recorder (facing player= / face_pathingentity player=)
# with no op from the recorder on it in the previous 50 ticks, and within 8 ticks
# the same npc plays a seq on a tick (or the one before) the recorder takes a [hit].
import re, sys, glob, os, collections, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rsprox_aggro as RA
NPC = RA.NPC; PL = RA.PL; OP = RA.OP; STAT = RA.STAT
def scan(path):
    local=None; tick=0; me=None; stats={}; pos={}; typ={}; prov={}; cur=None; inme=False
    faces={}  # idx -> (tick, dist, cb, provoked)
    seqs=collections.defaultdict(set); hits=set(); act=None
    activity=None
    for line in open(path, errors='replace'):
        if local is None:
            m=re.match(r'local player index: (\d+)', line)
            if m: local=int(m.group(1))
            continue
        m=re.match(r'^\[(\d+)\]', line)
        if m: tick=int(m.group(1)); cur=None; inme=False; continue
        s=STAT.search(line)
        if s:
            xp=int(s.group(3).replace(',',''))
            if xp>0 or s.group(1) not in stats: stats[s.group(1)]=RA.base(xp) if xp>0 else (10 if s.group(1)=='hitpoints' else 1)
            continue
        o=OP.search(line)
        if o and line.startswith('    ['): prov[int(o.group(2))]=tick; continue
        n=NPC.search(line)
        if n and re.match(r'\s+\[(walk|idle|run|add|del|teleport|crawl|telejump)\] npc', line):
            idx=int(n.group(1)); typ[idx]=n.group(2)
            pos[idx]=(int(n.group(7)),int(n.group(8)),int(n.group(9))) if n.group(7) else (int(n.group(4)),int(n.group(5)),int(n.group(6)))
            cur=idx; inme=False; continue
        if re.match(r'\s+\[(walk|idle|run|teleport|crawl|telejump)\] player', line):
            pm=PL.search(line); cur=None
            inme = pm is not None and int(pm.group(1))==local
            if inme:
                me=(int(pm.group(5)),int(pm.group(6)),int(pm.group(7))) if pm.group(5) else (int(pm.group(2)),int(pm.group(3)),int(pm.group(4)))
            continue
        if inme and '[hit]' in line and 'value=' in line: hits.add(tick); continue
        if cur is not None and ('[facing] player=' in line or '[face_pathingentity] player=' in line):
            fm=PL.search(line)
            if fm and int(fm.group(1))==local and cur not in faces and me:
                x,z,l=pos[cur]; pv=prov.get(cur)
                faces[cur]=(tick, max(abs(x-me[0]),abs(z-me[1])), RA.cb(stats), pv is not None and tick-pv<50, (x,z,l))
            continue
        if cur is not None and '[sequence] id=' in line and 'id=-1' not in line:
            seqs[cur].add(tick)
    out=[]
    for idx,(t,d,c,p,where) in faces.items():
        if p: continue
        attacked = any(((st in hits) or (st+1 in hits) or (st+2 in hits)) for st in seqs[idx] if t<=st<=t+8)
        if attacked: out.append((typ[idx], d, c, t, where))
    return out
if __name__=='__main__':
    files=sys.argv[1:]
    agg=collections.defaultdict(list)
    for f in files:
        try:
            for (ty,d,c,t,w) in scan(f): agg[ty].append((os.path.basename(f),d,c,t,w))
        except Exception as e:
            print('ERR',f,e,file=sys.stderr)
    json.dump(agg, open(os.environ.get('OUT','/dev/stdout'),'w'))
