import os,bisect
os.chdir(os.path.expanduser("~/mi-pk/OSRS-Content/osrs-content"))
for l in ("pack/torirs/script.packsources","pack/torirs_extras/script.packsources"):
    raw=open(l,newline='').read(); lines=raw.split('\n')
    moved=[x.replace('/replaces/','/') for x in lines if '/replaces/' in x and not x.startswith('//')]
    keep=[x for x in lines if '/replaces/' not in x or x.startswith('//')]
    first=next(i for i,x in enumerate(keep) if x and not x.startswith('//'))
    body=[x for x in keep[first:] if x]
    print(l,len(moved),"comments in body",sum(x.startswith('//') for x in body),"sorted",body==sorted(body), [x for x in keep if 'replaces' in x])
    for m in moved:
        assert m not in body; bisect.insort(body,m)
    open(l,'w',newline='').write('\n'.join(keep[:first]+body)+'\n')
