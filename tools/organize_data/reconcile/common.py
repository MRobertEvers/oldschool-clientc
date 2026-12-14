import os,json,glob,re,collections
B=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
def load_answers():
    rows=[]
    for f in sorted(glob.glob(B+'/answers/[0-9]*.tsv')):
        if 'proposals' in f: continue
        for i,l in enumerate(open(f,encoding='utf8').read().split('\n')):
            if i==0 or not l.strip(): continue
            p=l.split('\t')
            while len(p)<7:p.append('')
            rows.append(dict(file=os.path.basename(f)[:4],type=p[0],id=p[1],name=p[2],home=p[3],hfile=p[4],conf=p[5],reason=p[6]))
    return rows
def stem(n): return n.split('_')[0]
def load_desc(pred=None):
    out={}
    for l in open(B+'/descriptors.jsonl',encoding='utf8'):
        if pred is None or pred(l):
            j=json.loads(l); out[(j['t'],str(j['id']))]=j
    return out
import pickle
def valid_folders():
    tax=open(B+'/taxonomy.md',encoding='utf8').read()
    v=set(re.findall(r'^\| ([^ |]+) \|',tax,re.M))
    for l in open(B+'/answers/_folders.tsv',encoding='utf8'): v.add(l.split('\t')[0])
    props={}
    for f in glob.glob(B+'/answers/*.proposals.tsv'):
        for l in open(f,encoding='utf8'):
            p=l.rstrip('\n').split('\t')
            if p[0] and p[0]!='folder': props.setdefault(p[0],[]).append((os.path.basename(f)[:4],p[1] if len(p)>1 else ''))
    return v,props
def fmap():
    m={}
    for i,l in enumerate(open(B+'/folder_map.tsv',encoding='utf8')):
        p=l.rstrip('\n').split('\t')
        if i: m[p[0]]=p[1]
    return m
def canon(f): return re.sub(r'^areas/area_','areas/',f)
def to_ours(lh,fm,v):
    """returns (ours_folder or None, kind) kind: ok/aspect/none"""
    if lh.startswith('shop') or lh in('doors','ladders_stairs','ladders+stairs','npc','_unpack','unpack') : return None,'aspect'
    m=fm.get(lh,lh)
    if m in v: return m,'ok'
    for alt in (m, re.sub(r'^areas/area_','areas/',m), re.sub(r'^areas/','areas/area_',m)):
        if alt in v: return alt,'ok'
    return None,'none'
