import os,re,json,glob,csv,collections,pickle
B=os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
def load_all():
    rows=[]
    for f in sorted(glob.glob(B+'/answers/[0-9]*.tsv')):
        if 'proposals' in f: continue
        n=os.path.basename(f)[:4]
        for i,l in enumerate(open(f,encoding='utf8').read().split('\n')):
            if i==0 or not l.strip(): continue
            p=l.split('\t')+['']*7
            rows.append(dict(file=n,type=p[0],id=p[1],name=p[2],home=p[3],hfile=p[4],conf=p[5],reason=p[6]))
    return rows
