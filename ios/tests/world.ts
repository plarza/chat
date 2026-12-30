// Writes world.json: the web demo's made-up people and chats, for fake.c. bun ios/tests/world.ts
import * as d from '../../src/lib/demo/data';
const { PEOPLE, ONLINE, ROOMS, SPACES } = d as Record<string, any>;
await Bun.write(new URL('world.json', import.meta.url), JSON.stringify({ people: PEOPLE, online: ONLINE, rooms: ROOMS, spaces: SPACES ?? [], dms: (d as any).DMS ?? [] }) + '\n');
