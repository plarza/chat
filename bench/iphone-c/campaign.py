#!/usr/bin/env python3
"""campaign.py: every turn of the comparison, one after the other (turn.sh). Each turn is a pair, and the pairs alternate: old new, new old. One that was measured with the
Mac's load above 64 at either end is taken again, both of it. What is done is kept in bench/.data/iphone-c/done, so that it can be stopped and gone on with."""
import glob, json, os, subprocess, time
os.chdir(os.path.dirname(os.path.abspath(__file__)))
A, B = 'old,new', 'new,old'
plan = [(f'{k}{i}', k, o) for k, i, o in [('start', 0, B), ('tour', 0, A), ('tour', 1, B), ('start', 1, A), ('tour', 2, A), ('rest-list', 0, B), ('rest-chat', 0, A)]]   # a start installs both first
done = open('../.data/iphone-c/done').read().split() if os.path.exists('../.data/iphone-c/done') else []
def load(): return os.getloadavg()[0]
for name, kind, order in plan:
    if name in done: continue
    for attempt in range(8):
        while load() > 48: time.sleep(16)
        before = set(glob.glob('../.data/iphone-c/*.json'))
        r = subprocess.run(['./turn.sh', f'{kind}:{order}'], capture_output=True, text=True)
        new = sorted(set(glob.glob('../.data/iphone-c/*.json')) - before)
        loads = [max(json.load(open(f))['load']) for f in new]
        good = r.returncode == 0 and len(new) == 2 and max(loads) <= 64
        print(time.strftime('%H:%M'), name, order, 'load', [round(l) for l in loads], 'kept' if good else f'again ({r.returncode}) {r.stdout[-300:]!r}', flush=True)
        if good: break
        for f in new:
            for g in glob.glob(f[:-5] + '.*') : os.remove(g)
    else: print('given up:', name, flush=True); continue
    open('../.data/iphone-c/done', 'a').write(name + '\n')
print('all of it', flush=True)
