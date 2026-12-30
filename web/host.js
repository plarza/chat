// What the C asks the page for: Chrome's words and dates, its letters in colour, what is kept, and a file system in memory for WASI.
export const files = new Map(), folders = new Set([''])
const encode = s => new TextEncoder().encode(s), INTL = navigator.language
const FORMS = { time: { hour: 'numeric', minute: '2-digit' }, EEE: { weekday: 'short' }, dMMM: { day: 'numeric', month: 'short' }, dMMMyy: { day: 'numeric', month: 'short', year: '2-digit' }, EEEEdMMMM: { weekday: 'long', day: 'numeric', month: 'long' }, dMMMMy: { day: 'numeric', month: 'long', year: 'numeric' }, MMMMy: { month: 'long', year: 'numeric' }, dMMMy: { day: 'numeric', month: 'short', year: 'numeric' } }
const made = {}, IS = [/\p{Alphabetic}/u, /\p{White_Space}/u, /\p{Case_Ignorable}/u, /\p{Cased}/u]
const week = () => { try { return (new Intl.Locale(INTL).getWeekInfo?.() ?? new Intl.Locale(INTL).weekInfo).firstDay % 7 + 1 } catch { return 2 } }

// What a keyboard does by itself in the app; true: it was one of those.
export function key(e, core) {
  const command = /Mac/.test(navigator.userAgent) ? e.metaKey : e.ctrlKey, k = e.key.toLowerCase()
  const which = command && !e.altKey ? k === 'k' ? e.shiftKey ? 2 : 0 : e.shiftKey ? -1 : { f: 1, ',': 3, i: 4 }[k] ?? -1 : e.altKey && !command ? { arrowdown: 5, arrowup: 6 }[k] ?? -1 : -1
  return which >= 0 && !!core.web_shortcut(which)
}

export function host({ core, text, wake }) {
  const memory = () => new Uint8Array(core().memory.buffer), view = () => new DataView(core().memory.buffer)
  const say = (s, to, size) => { const b = encode(s).slice(0, size - 1); memory().set(b, to); memory()[to + b.length] = 0 }
  let paper
  return {
    now: () => performance.now(),
    cf_first: s => { const t = text(s); for (const { segment } of new Intl.Segmenter(INTL).segment(t)) return encode(segment).length; return 0 },
    cf_upper: (s, to, size) => say(text(s).toLocaleUpperCase(), to, size),
    cf_said: (what, to, size) => say(what === 0 ? INTL : what === 1 ? (1.5).toLocaleString(INTL)[1] : [0, 1, 2, 3, 4, 5, 6].map(d => new Date(2023, 0, 1 + d).toLocaleDateString(INTL, { weekday: 'narrow' })).join(' '), to, size),
    cf_week: week, cf_is: (c, which) => +IS[which].test(String.fromCodePoint(c)),
    cf_date: (form, at, to, size) => { const f = text(form); say((made[f] ??= new Intl.DateTimeFormat(INTL, FORMS[f])).format(at * 1000), to, size) },
    emoji_paper: side => { paper = new OffscreenCanvas(side, side).getContext('2d', { willReadFrequently: true }); paper.textAlign = 'center'; paper.textBaseline = 'middle' },
    emoji_one: (s, x, y, size) => { paper.font = `${size * .8}px "Apple Color Emoji", "Noto Color Emoji", "Segoe UI Emoji"`; paper.fillText(text(s), x + size / 2, y + size * .54) },
    emoji_pixels: to => { const d = paper.getImageData(0, 0, paper.canvas.width, paper.canvas.height).data; for (let i = 0; i < d.length; i += 4) { const a = d[i + 3] / 255; d[i] *= a; d[i + 1] *= a; d[i + 2] *= a } memory().set(d, to) },
    picture_kind: () => 0, open: s => window.open(text(s), '_blank', 'noopener'), copy: s => navigator.clipboard.writeText(text(s)).catch(() => {}), share: s => navigator.clipboard.writeText(text(s)).catch(() => {}),
    badge: n => { document.title = n ? `(${n}) Chat` : 'Chat'; navigator.setAppBadge?.(n).catch(() => {}) }, light: which => { document.documentElement.style.colorScheme = ['light dark', 'light', 'dark'][which] },
    device: (to, size) => say(/Mac/.test(navigator.userAgent) ? 'Chat in Chrome on a Mac' : 'Chat in Chrome', to, size), pick: () => {},
    kept: (name, to, size) => { const v = localStorage.getItem('chat.' + text(name)); if (v === null) return -1; say(v, to, size); return encode(v).length },
    keep: (name, v) => v ? localStorage.setItem('chat.' + text(name), text(v)) : localStorage.removeItem('chat.' + text(name)),
  }
}

// ---- WASI, preview 1: as much of it as files in memory need
export function wasi(core) {
  const OK = 0, BAD = 8, NOENT = 44, EXIST = 20, memory = () => new Uint8Array(core().memory.buffer), view = () => new DataView(core().memory.buffer)
  const open = new Map([[3, { folder: '' }]]), clean = p => p.split('/').reduce((all, s) => (s === '..' ? all.pop() : s && s !== '.' && all.push(s), all), []).join('/')
  const path = (fd, at, n) => clean((open.get(fd)?.folder ?? '') + '/' + new TextDecoder().decode(memory().slice(at, at + n)))
  const stat = (at, what, size) => { memory().fill(0, at, at + 64); view().setUint8(at + 16, what); view().setBigUint64(at + 24, 1n, true); view().setBigUint64(at + 32, BigInt(size), true) }
  let next = 4
  const io = (fd, at, n, out, each) => { let all = 0; for (let i = 0; i < n; i++) { const p = view().getUint32(at + i * 8, true), m = view().getUint32(at + i * 8 + 4, true), did = each(p, m); all += did; if (did < m) break } view().setUint32(out, all, true); return OK }
  const calls = {
    fd_prestat_get: (fd, at) => { if (fd !== 3) return BAD; view().setUint8(at, 0); view().setUint32(at + 4, 1, true); return OK },
    fd_prestat_dir_name: (fd, at) => { memory()[at] = 47; return OK },
    fd_fdstat_get: (fd, at) => { const f = open.get(fd); if (!f && fd > 2) return BAD; memory().fill(0, at, at + 24); view().setUint8(at, f?.folder !== undefined ? 3 : fd <= 2 ? 2 : 4); view().setBigUint64(at + 8, ~0n, true); view().setBigUint64(at + 16, ~0n, true); return OK },
    fd_fdstat_set_flags: () => OK,
    path_open: (fd, _, p, n, how, _r, _i, flags, out) => {
      const name = path(fd, p, n), there = files.has(name)
      if (folders.has(name)) { open.set(next, { folder: name }); view().setUint32(out, next++, true); return OK }
      if (how & 2 || (!there && !(how & 1))) return NOENT
      if (there && how & 4) return EXIST
      if (!there || how & 8) files.set(name, new Uint8Array())
      open.set(next, { name, at: 0, append: flags & 1 }); view().setUint32(out, next++, true); return OK
    },
    fd_close: fd => open.delete(fd) ? OK : BAD,
    fd_read: (fd, at, n, out) => { const f = open.get(fd); if (!f?.name) return BAD; return io(fd, at, n, out, (p, m) => { const some = files.get(f.name).subarray(f.at, f.at + m); memory().set(some, p); f.at += some.length; return some.length }) },
    fd_write: (fd, at, n, out) => {
      if (fd <= 2) return io(fd, at, n, out, (p, m) => { const s = new TextDecoder().decode(memory().slice(p, p + m)).trimEnd(); if (s) console.log(s); return m })
      const f = open.get(fd); if (!f?.name) return BAD
      return io(fd, at, n, out, (p, m) => { let d = files.get(f.name) ?? new Uint8Array(); if (f.append) f.at = d.length; if (d.length < f.at + m) { const more = new Uint8Array(f.at + m); more.set(d); d = more } d.set(memory().subarray(p, p + m), f.at); files.set(f.name, d); f.at += m; return m })
    },
    fd_seek: (fd, by, how, out) => { const f = open.get(fd); if (!f?.name) return BAD; f.at = Math.max(0, Number(by) + (how === 0 ? 0 : how === 1 ? f.at : files.get(f.name).length)); view().setBigUint64(out, BigInt(f.at), true); return OK },
    fd_filestat_get: (fd, at) => { const f = open.get(fd); if (!f) return BAD; stat(at, f.name ? 4 : 3, f.name ? files.get(f.name)?.length ?? 0 : 0); return OK },
    path_filestat_get: (fd, _, p, n, at) => { const name = path(fd, p, n); if (files.has(name)) stat(at, 4, files.get(name).length); else if (folders.has(name)) stat(at, 3, 0); else return NOENT; return OK },
    path_create_directory: (fd, p, n) => { const name = path(fd, p, n); if (folders.has(name)) return EXIST; folders.add(name); return OK },
    path_unlink_file: (fd, p, n) => files.delete(path(fd, p, n)) ? OK : NOENT,
    path_remove_directory: (fd, p, n) => folders.delete(path(fd, p, n)) ? OK : NOENT,
    path_rename: (fd, p, n, to, q, m) => { const a = path(fd, p, n), b = path(to, q, m); if (!files.has(a)) return NOENT; files.set(b, files.get(a)); files.delete(a); return OK },
    path_link: () => 63, fd_readdir: (_f, _b, _n, _c, out) => { view().setUint32(out, 0, true); return OK },
    environ_sizes_get: (a, b) => { view().setUint32(a, 0, true); view().setUint32(b, 0, true); return OK }, environ_get: () => OK,
    clock_time_get: (which, _, at) => { view().setBigUint64(at, BigInt(Math.round((which ? performance.now() : Date.now()) * 1e6)), true); return OK },
    random_get: (at, n) => { for (let i = 0; i < n; i += 65536) crypto.getRandomValues(memory().subarray(at + i, at + Math.min(i + 65536, n))); return OK },
    proc_exit: code => { throw Error(`it ended with ${code}`) },
  }
  return calls
}
// Whether the engine has an account: then C is to open it, whatever it kept of it. The key in it opens nothing, the real one is the worker's.
export function account(is) {
  for (const f of ['tmp', 'chat']) folders.add(f)
  if (!is) localStorage.removeItem('chat.account')
  else if (!localStorage.getItem('chat.account')) localStorage.setItem('chat.account', 'k' + JSON.stringify({ folder: 'chat/web', key: 'AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=' }))
}
// The made-up account of the tests.
export async function begin() {
  const names = await fetch('files.json').then(r => r.json())
  await Promise.all(names.map(async n => files.set(n, new Uint8Array(await (await fetch('files/' + n)).arrayBuffer()))))
  for (const f of ['tmp', 'chat']) folders.add(f)
}
