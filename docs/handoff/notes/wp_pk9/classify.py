import re,os,sys
P=sys.argv[1]
T="npc|loc|obj|seq|varp|varbit|enum|struct|param|inv|dbrow|dbtable|spotanim|idk|underlay|overlay|mesanim|hunt|varc|category|mapelement|hitsplat|healthbar|flo|area|walkanim|synth|stat"
pat_all=re.compile(r"all\.(%s)(?![A-Za-z0-9_.])|\"all\.\"|'all\.'|all\.%%s|all\.\{|all\.\$|\"all\.\" *\+"%T)
pat_other=re.compile(r"_unpack|\.generated\.|generated\.(npc|loc|obj)")
files=[l.strip() for l in open(P+'/cand.txt')]
for f in files:
    s=open(f,encoding='utf-8',errors='replace').read().split('\n')
    a=[i+1 for i,l in enumerate(s) if pat_all.search(l) and not re.search(r"all\.\w+\.(compack|order|bin|memberpack|names)",l)]
    o=[i+1 for i,l in enumerate(s) if pat_other.search(l)]
    print("%s\tall:%d\tother:%d\t%s"%(f,len(a),len(o),",".join(map(str,(a+o)[:6]))))
