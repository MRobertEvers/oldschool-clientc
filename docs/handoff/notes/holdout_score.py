import csv, sys, glob, os, re
key = {}
for r in csv.DictReader(open('organize_private/holdout_key.tsv', encoding='utf-8'), delimiter='\t'):
    key[(r['batch'], r['type'], r['name'])] = (r['home_folder'], r['home_file'])
def norm(f):
    f = f.strip().strip('/')
    m = re.match(r'areas/(?:area_)?(.+)$', f)
    return 'areas/' + m.group(1) if m else f
tot = ok = 0; rows = []
for b in sys.argv[1:]:
    p = f'organize/answers/{b}.tsv'
    if not os.path.exists(p): print('missing', p); continue
    ans = {}
    for r in csv.DictReader(open(p, encoding='utf-8'), delimiter='\t'):
        ans[(r['type'], r['name'])] = (r['home_folder'], r.get('home_file',''), r.get('confidence',''), r.get('reason',''))
    for (kb, t, n), (hf, hfile) in key.items():
        if kb != b: continue
        a = ans.get((t, n))
        tot += 1
        good = a is not None and norm(a[0]) == norm(hf)
        ok += good
        rows.append((b, n, hf, a[0] if a else 'MISSING', a[2] if a else '', a[3] if a else '', 'OK' if good else 'DIFF'))
for r in rows: print('\t'.join(r))
print(f'agreement {ok}/{tot}')
