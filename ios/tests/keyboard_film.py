#!/usr/bin/env python3
"""How far what we draw is from the keyboard, in every frame of a film of a simulator (402 x 874 points):

    tests/keyboard_film.py editor|chat FILM.mp4

`editor` follows the magenta line of the engine's tests/editor_phone.m, `chat` the plus in the bar of a conversation in the
light theme. It says each frame that is more than 3 points off the distance they have at rest: plus is apart, minus is the
keyboard over it, "hidden" is wholly covered. What an app says of itself isn't enough: a frame that is right for its moment
can still be seen later than the keyboard, which the system moves. Record with
`agent-device record start --scope device --hide-touches FILM.mp4`.
"""
import subprocess, tempfile, os
import sys
W,H=402,874
name, film = sys.argv[1:3]
t = [float(x.strip(',\n ')) for x in subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v', '-show_entries', 'frame=pts_time', '-of', 'csv=p=0', film],
                                                     capture_output=True, text=True, check=True).stdout.splitlines() if x.strip(', ')]
f = subprocess.Popen(['ffmpeg', '-v', 'fatal', '-i', film, '-vf', f'scale={W}:{H}:flags=area,format=rgb24', '-fps_mode', 'passthrough', '-f', 'rawvideo', '-'], stdout=subprocess.PIPE).stdout
def p(b,x,y): i=(y*W+x)*3; return b[i],b[i+1],b[i+2]
def grey(c,lo,hi): return lo<=min(c) and max(c)<=hi and max(c)-min(c)<14
rows=[]
for n in range(len(t)):
    b=f.read(W*H*3)
    if len(b)<W*H*3: break
    if name=='editor':
        m=[y for y in range(400,H) if (lambda c:c[0]>95 and c[2]>95 and c[1]<60)(p(b,200,y))]
        bar=m[-1] if m else None
        # the keyboard's edge at x=8: first grey after the ground
        kb=next((y for y in range(500,H-4) if all(grey(p(b,8,y+k),24,75) and max(p(b,8,y+k))-min(p(b,8,y+k))<6 for k in range(4))),None)
        ground=p(b,8,505)==(19,18,27)
        if not ground: continue
    else:
        m=[y for y in range(440,H) if max(p(b,38,y))<110]
        # the plus is a run of 12 to 20 rows, the first above the keyboard
        runs=[]; 
        for y in m:
            if runs and y-runs[-1][1]<=1: runs[-1][1]=y
            else: runs.append([y,y])
        bar=next(((r[0]+r[1])/2 for r in runs if 11<=r[1]-r[0]<=20),None)
        kb=next((y for y in range(440,H-6) if all(200<=p(b,4,y+k)[0]<=233 and p(b,4,y+k)[2]-p(b,4,y+k)[0]>=2 for k in range(6))),None)
    rows.append((t[n],bar,kb))
import collections
rest=collections.Counter(round(k-b_) for _,b_,k in rows if b_ and k).most_common(1)[0][0]
print(name,'at rest',rest,'frames',len(rows))
prev=None; worst=[0,0]
for a,b_,k in rows:
    if (b_,k)==prev: continue
    prev=(b_,k)
    if b_ and k:
        off=(k-b_)-rest
        worst=[min(worst[0],off),max(worst[1],off)]
        if abs(off)>3: print(f'{a:.3f} edge {k} ours {b_:.0f} off {off:+.0f}')
    elif k and not b_ : print(f'{a:.3f} edge {k} ours hidden')
print('worst: keyboard over it',worst[0],', apart',worst[1])
