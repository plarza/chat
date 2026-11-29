#!/bin/sh
# The demo's avatars: Unsplash photos (by way of Picsum) with no people in them, 256px square.
set -eu
cd "$(dirname "$0")/img"
while read -r name id; do
	curl -sfL -o "$name.jpg" "https://picsum.photos/id/$id/256/256"
	sips -s format png "$name.jpg" --out "$name.png" >/dev/null && rm "$name.jpg"
done <<LIST
kestrel 1024
moth 1079
achilles 1084
eigenvalerie 1069
noether 903
teapot 1060
oskar 237
fennec 582
boltzmann 981
occam 1025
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
