#!/bin/bash
# pictures.sh RUN…: what the screen showed during a tour's throws and its twelve chats, one row each, in bench/.data/iphone-c/checks.png. For looking at before a number is believed.
cd "$(dirname "$0")"; D=../.data/iphone-c; rm -f $D/c-*.png
for r; do for k in open throw tour; do
  S=$(python3 -c "import json,sys;print([e for e in json.load(open('$D/$r.json'))['events'] if e['what']=='$k'][0]['from'])"); case $k in tour) by=3.2;; throw) by=0.9;; *) by=0.05;; esac
  bun check.ts $r $S $by > /dev/null; magick $D/check.png -resize 50% $D/c-$r-$k.png; done; done
magick $D/c-*.png -append $D/checks.png; rm -f $D/c-*.png
