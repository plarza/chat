#!/bin/sh
# Before a turn ends: if the app's screens changed since the tour last ran, the work isn't checked.
# Blocks once (stop_hook_active lets the next stop through, so it can never loop), saying why.
cd "$(git rev-parse --show-toplevel)" || exit 0
input=$(cat)
case "$input" in *'"stop_hook_active":true'*|*'"stop_hook_active": true'*) exit 0 ;; esac
report=tests/.tour/ios/report.json
changed=$({ git diff --name-only HEAD; git diff --name-only --cached; git diff --name-only '@{upstream}...HEAD' 2>/dev/null; } |
  sort -u | grep -E '^(ios/Chat/(UI|Matrix)/|src/lib/(components|client|worker)/|src/routes/)' )
[ -z "$changed" ] && exit 0
newest=0
for f in $changed; do [ -f "$f" ] && t=$(stat -f %m "$f") && [ "$t" -gt "$newest" ] && newest=$t; done
ran=0; [ -f "$report" ] && ran=$(stat -f %m "$report")
[ "$ran" -ge "$newest" ] && exit 0
printf '{"decision":"block","reason":"Screens changed since the tour last ran (%s). Run `bun test tests/tour.test.ts` (TOUR_ONLY=<stop> while iterating) and `bun tests/tour/critic.ts`, and look at tests/.tour/index.html, before saying anything about how they look or work. If it cannot run, say so plainly instead of saying it was checked."}\n' "$(echo $changed | tr '\n' ' ' | cut -c1-200)"
