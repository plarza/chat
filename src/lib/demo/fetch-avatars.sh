#!/bin/sh
# The demo's avatars: Unsplash photos (by way of Picsum) with no people in them, 256px square.
set -eu
cd "$(dirname "$0")/img"
while read -r name id; do
	curl -sfL -o "$name.jpg" "https://picsum.photos/id/$id/256/256"
	sips -s format png "$name.jpg" --out "$name.png" >/dev/null && rm "$name.jpg"
done <<LIST
jules 1024
mira 1079
tobi 1084
val 1069
nadia 903
dex 1060
oskar 237
fern 582
kai 981
ollie 1025
agora 1073
manifold 949
quanta 901
reading 24
category 431
paradoxes 1048
mind 959
math 893
proofs 403
numbers 1078
topology 1053
quantum 56
cosmology 1022
statmech 425
LIST
