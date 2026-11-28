# Benchmark

The app's production build, end to end against a real homeserver, in headless Chromium: the first
visit and sign-in, coming back, switching rooms, scrolling back through history, typing, incoming
traffic, sitting idle, and opening each panel. Timings are taken in the page to the frame; CPU and
memory are the browser's own; every SDK crash is counted. It plays a visitor 300 ms away on
7 Mbit/s, one 20 ms away, and (for the UI) a local link.

```sh
# A homeserver to run against, with logins unthrottled (the run signs in each time).
docker run -d --name chat-bench -p 8018:8018 -v chat-bench-db:/var/lib/tuwunel \
  -e TUWUNEL_SERVER_NAME=bench.local -e TUWUNEL_PORT=8018 -e TUWUNEL_ADDRESS=0.0.0.0 \
  -e TUWUNEL_DATABASE_PATH=/var/lib/tuwunel -e TUWUNEL_ALLOW_FEDERATION=false -e 'TUWUNEL_TRUSTED_SERVERS=[]' \
  -e TUWUNEL_ALLOW_REGISTRATION=true -e TUWUNEL_REGISTRATION_TOKEN=bench \
  -e TUWUNEL_RATE_LIMITING__LOGIN__ACCOUNT__PER_SECOND=1000 -e TUWUNEL_RATE_LIMITING__LOGIN__ACCOUNT__BURST_COUNT=100000 \
  -e TUWUNEL_RATE_LIMITING__LOGIN__ADDRESS__PER_SECOND=1000 -e TUWUNEL_RATE_LIMITING__LOGIN__ADDRESS__BURST_COUNT=100000 \
  ghcr.io/matrix-construct/tuwunel:latest

cd bench && bun install && cd ..
bun bench/seed.ts                     # once: ~200 rooms, a 3,000-message room, avatars, unreads

VITE_HOMESERVER=http://localhost:8019 bun run build && bun run compress
node bench/run.ts build after         # → bench/.data/after.json (about 5 minutes)
node bench/compare.ts before after    # the table
```

The app is served on :5390 as the front door serves it (precompressed copies, the same cache
headers), and the homeserver through a proxy on :8019; both share one simulated link.
