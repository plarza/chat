// Rendering helpers: message HTML, links, times, sizes.

import DOMPurify from 'dompurify';

// Tags and attributes the Matrix spec allows in `formatted_body`.
const TAGS = [
	'font', 'del', 'h1', 'h2', 'h3', 'h4', 'h5', 'h6', 'blockquote', 'p', 'a', 'ul', 'ol', 'sup', 'sub', 'li',
	'b', 'i', 'u', 'strong', 'em', 's', 'strike', 'code', 'hr', 'br', 'div', 'table', 'thead', 'tbody', 'tr',
	'th', 'td', 'caption', 'pre', 'span', 'img', 'details', 'summary'
];
const ATTRS = ['href', 'target', 'rel', 'color', 'data-mx-bg-color', 'data-mx-color', 'data-mx-spoiler', 'data-mx-emoticon',
	'data-mx-maths', 'data-mxc', 'data-user', 'data-room', 'alt', 'title', 'height', 'width', 'start', 'class'];

const purify = DOMPurify();
// Inline images are mxc:// only, loaded through authenticated media. Move the source aside before
// sanitizing, which would drop it as an unknown URL scheme.
purify.addHook('beforeSanitizeAttributes', (node) => {
	if (node.tagName !== 'IMG') return;
	const src = node.getAttribute('src') ?? '';
	node.removeAttribute('src');
	if (src.startsWith('mxc://')) node.setAttribute('data-mxc', src);
});
purify.addHook('afterSanitizeAttributes', (node) => {
	if (node.tagName === 'A') {
		const href = node.getAttribute('href') ?? '';
		const permalink = parsePermalink(href);
		if (permalink?.kind === 'user') {
			node.setAttribute('data-user', permalink.id);
			node.classList.add('pill');
			node.removeAttribute('target');
		} else if (permalink?.kind === 'room') {
			node.setAttribute('data-room', permalink.id);
			node.classList.add('pill');
		} else if (permalink?.kind === 'event') {
			node.setAttribute('data-room', permalink.id);
			node.setAttribute('data-event', permalink.eventId!);
			node.removeAttribute('target');
		} else if (!/^(https?|mailto|matrix):/i.test(href)) {
			node.removeAttribute('href');
		} else {
			node.setAttribute('target', '_blank');
			node.setAttribute('rel', 'noreferrer noopener');
		}
	}
	// Inline images were given their mxc:// source before sanitizing; anything else goes.
	if (node.tagName === 'IMG' && !node.getAttribute('data-mxc')) node.remove();
	if (node.hasAttribute('class')) {
		const keep = [...node.classList].filter((c) => c.startsWith('language-') || c === 'pill');
		node.setAttribute('class', keep.join(' '));
	}
	for (const attr of ['data-mx-color', 'data-mx-bg-color', 'color']) {
		const v = node.getAttribute(attr);
		if (v && /^#[0-9a-f]{3,8}$/i.test(v)) {
			(node as HTMLElement).style[attr === 'data-mx-bg-color' ? 'backgroundColor' : 'color'] = v;
		}
	}
});

export function sanitize(html: string): string {
	// Drop reply fallbacks: replies are shown from the relation instead.
	html = html.replace(/<mx-reply>[\s\S]*?<\/mx-reply>/gi, '');
	// data-mxc holds an mxc:// URI, which DOMPurify would otherwise reject as an unknown scheme.
	return purify.sanitize(html, { ALLOWED_TAGS: TAGS, ALLOWED_ATTR: [...ATTRS, 'style', 'src'], ALLOW_DATA_ATTR: false, ADD_URI_SAFE_ATTR: ['data-mxc'] });
}

const escapes: Record<string, string> = { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' };
const escape = (s: string) => s.replace(/[&<>"']/g, (c) => escapes[c]);

const URL_RE = /\bhttps?:\/\/[^\s<]+[^\s<.,:;"')\]!?]/gi;

/** Plain text to HTML: escaped, with links. */
export function linkify(text: string): string {
	let out = '';
	let last = 0;
	for (const m of text.matchAll(URL_RE)) {
		out += escape(text.slice(last, m.index));
		const url = m[0];
		const p = parsePermalink(url);
		if (p?.kind === 'user') out += `<a class="pill" data-user="${escape(p.id)}">${escape(p.id)}</a>`;
		else if (p?.kind === 'event') out += `<a href="${escape(url)}" data-room="${escape(p.id)}" data-event="${escape(p.eventId!)}">${escape(url)}</a>`;
		else out += `<a href="${escape(url)}" target="_blank" rel="noreferrer noopener">${escape(url)}</a>`;
		last = m.index! + url.length;
	}
	return out + escape(text.slice(last));
}

/** Strip reply fallback lines ("> <@a:b> …") from a plain-text body. */
export function stripReplyFallback(body: string): string {
	if (!body.startsWith('> ')) return body;
	const lines = body.split('\n');
	let i = 0;
	while (i < lines.length && lines[i].startsWith('> ')) i++;
	if (lines[i] === '') i++;
	return lines.slice(i).join('\n');
}

function parsePermalink(href: string): { kind: 'user' | 'room' | 'event'; id: string; eventId?: string } | undefined {
	const m = href.match(/^https:\/\/matrix\.to\/#\/([^?]+)/);
	if (!m) return;
	let id: string, eventId: string | undefined;
	try {
		[id, eventId] = m[1].split('/', 2).map(decodeURIComponent);
	} catch {
		return;
	}
	if (eventId && !eventId.startsWith('$')) return id.startsWith('!') || id.startsWith('#') ? { kind: 'room', id } : undefined;
	if (id.startsWith('@')) return { kind: 'user', id };
	if (id.startsWith('!') || id.startsWith('#')) return { kind: eventId ? 'event' : 'room', id, eventId };
	return undefined;
}

const timeFmt = new Intl.DateTimeFormat(undefined, { hour: 'numeric', minute: '2-digit' });
const dayFmt = new Intl.DateTimeFormat(undefined, { weekday: 'long', month: 'long', day: 'numeric' });
const dayYearFmt = new Intl.DateTimeFormat(undefined, { weekday: 'long', month: 'long', day: 'numeric', year: 'numeric' });
const fullFmt = new Intl.DateTimeFormat(undefined, { dateStyle: 'full', timeStyle: 'short' });
const shortDateFmt = new Intl.DateTimeFormat(undefined, { month: 'numeric', day: 'numeric', year: '2-digit' });

export const time = (ts: number) => timeFmt.format(ts);
export const fullTime = (ts: number) => fullFmt.format(ts);

export function day(ts: number): string {
	const d = new Date(ts);
	const today = new Date();
	const yesterday = new Date(Date.now() - 864e5);
	if (d.toDateString() === today.toDateString()) return 'Today';
	if (d.toDateString() === yesterday.toDateString()) return 'Yesterday';
	return (d.getFullYear() === today.getFullYear() ? dayFmt : dayYearFmt).format(d);
}

const monthFmt = new Intl.DateTimeFormat(undefined, { month: 'long', year: 'numeric' });
/** What the scrollbar says while it's dragged. */
export const month = (ts: number) => monthFmt.format(ts);

/** "Today at 3:04 PM" / "Yesterday at…" / "12/3/26 3:04 PM" — for message headers. */
export function stamp(ts: number): string {
	const label = day(ts);
	if (label === 'Today' || label === 'Yesterday') return `${label} at ${time(ts)}`;
	return `${shortDateFmt.format(ts)} ${time(ts)}`;
}

export function bytes(n?: number): string {
	if (n === undefined) return '';
	if (n < 1024) return `${n} B`;
	if (n < 1024 ** 2) return `${(n / 1024).toFixed(n < 10240 ? 1 : 0)} KB`;
	if (n < 1024 ** 3) return `${(n / 1024 ** 2).toFixed(1)} MB`;
	return `${(n / 1024 ** 3).toFixed(1)} GB`;
}

export function duration(ms?: number): string {
	if (!ms) return '';
	const s = Math.round(ms / 1000);
	return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')}`;
}

const weekdayFmt = new Intl.DateTimeFormat(undefined, { weekday: 'short' });
const monthDayFmt = new Intl.DateTimeFormat(undefined, { month: 'short', day: 'numeric' });

/** Compact time for lists: the time today, the weekday this week, else the date. */
export function short(ts: number): string {
	const d = new Date(ts);
	const now = new Date();
	if (d.toDateString() === now.toDateString()) return time(ts);
	if (d.toDateString() === new Date(now.getTime() - 864e5).toDateString()) return 'Yesterday';
	if (now.getTime() - ts < 6 * 864e5) return weekdayFmt.format(d);
	return d.getFullYear() === now.getFullYear() ? monthDayFmt.format(d) : shortDateFmt.format(d);
}
