// The tour's contact sheet: every stop's screenshots side by side (light, dark, and the largest
// text), with what the checks, the audit and the critic found beside each, and the measurements
// that sibling screens are held to. `tests/.tour/index.html`.

import { existsSync, readFileSync, writeFileSync } from 'node:fs';

export interface Finding {
	rule: string;
	message: string;
	element: string;
	frame?: number[][] | null;
}
export interface Entry {
	name: string;
	theme: string;
	kind: string;
	missing: string[];
	findings: Finding[];
	metrics: Record<string, number>;
}
export interface Report {
	entries: Entry[];
	failures: string[];
}
export interface Critique {
	stop: string;
	platform: string;
	verdict: 'pass' | 'fail';
	issues: { severity: 'broken' | 'wrong' | 'polish'; where: string; what: string; fix: string }[];
}

/** Findings people have looked at and accepted, each with why (tests/tour/accepted.json). */
export function accepted(): { platform: string; stop?: string; rule: string; element?: string; message?: string; why: string }[] {
	return JSON.parse(readFileSync(new URL('accepted.json', import.meta.url), 'utf8'));
}

export function isAccepted(platform: string, e: Entry, f: Finding) {
	return accepted().some((a) => a.platform === platform && a.rule === f.rule && (!a.stop || e.name === a.stop) && (!a.element || f.element.includes(a.element)) && (!a.message || f.message.includes(a.message)));
}

/** Sibling screens measured apart: every sheet's content starts the same distance under its top. */
export function siblings(platform: string, r: Report): string[] {
	const out: string[] = [];
	for (const key of ['sheet.top', 'sheet.left']) {
		const sheets = r.entries.filter((e) => e.kind === 'sheet' && e.theme === 'light' && e.metrics[key] !== undefined);
		if (sheets.length < 2) continue;
		// The most common value is the rule; anything more than a point from it is the outlier.
		const counts = new Map<number, number>();
		for (const s of sheets) counts.set(Math.round(s.metrics[key]), (counts.get(Math.round(s.metrics[key])) ?? 0) + 1);
		const mode = [...counts.entries()].sort((a, b) => b[1] - a[1])[0][0];
		for (const s of sheets) {
			const v = s.metrics[key];
			if (Math.abs(v - mode) > 1 && !accepted().some((a) => a.platform === platform && a.rule === `siblings.${key}` && a.stop === s.name))
				out.push(`${platform} ${s.name}: ${key} is ${v.toFixed(1)}pt where the other sheets’ is ${mode}pt`);
		}
	}
	return out;
}

/** Everything that isn't right yet, as lines a test can fail on. */
export function problems(platform: string, r: Report): string[] {
	const out = [...r.failures.map((f) => `${platform} ${f}`)];
	for (const e of r.entries) {
		for (const m of e.missing) out.push(`${platform} ${e.name}-${e.theme}: “${m}” isn’t on screen`);
		// "info." findings are leads for the critic, not failures.
		for (const f of e.findings) if (!f.rule.startsWith('info.') && !isAccepted(platform, e, f)) out.push(`${platform} ${e.name}-${e.theme}: ${f.rule}: ${f.element} ${f.message}`);
	}
	// Sibling measures from the accessibility tree move with whichever element is first exposed, so
	// they're shown on the contact sheet for the critic and the eye, not failed on.
	return out;
}

const esc = (s: string) => s.replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]!);

export function contactSheet(dir: string, platforms: { name: string; report: Report }[], critiques: Critique[] = []) {
	let body = '';
	for (const { name: platform, report } of platforms) {
		const stops = [...new Set(report.entries.map((e) => e.name))];
		const sib = siblings(platform, report);
		body += `<h2>${platform} <small>${stops.length} stops, ${report.entries.length} screenshots</small></h2>`;
		if (sib.length) body += `<ul class="bad">${sib.map((s) => `<li>${esc(s)}</li>`).join('')}</ul>`;
		for (const stop of stops) {
			const entries = report.entries.filter((e) => e.name === stop);
			const crit = critiques.find((c) => c.platform === platform && c.stop === stop);
			const issues = entries.flatMap((e) => [...e.missing.map((m) => `${e.theme}: “${m}” isn’t on screen`), ...e.findings.filter((f) => !isAccepted(platform, e, f)).map((f) => `${e.theme}: ${f.rule}: ${f.element} ${f.message}`)]);
			const ok = !issues.length && (!crit || crit.verdict === 'pass');
			body += `<section class="${ok ? 'ok' : 'no'}"><h3>${esc(stop)} <small>${esc(entries[0].kind)}</small></h3><div class="shots">`;
			for (const e of entries) {
				const file = `${platform}/${e.name}-${e.theme}.png`;
				body += existsSync(`${dir}/${file}`) ? `<figure><a href="${file}"><img loading="lazy" src="${file}"></a><figcaption>${e.theme}</figcaption></figure>` : '';
			}
			body += `</div><div class="notes">`;
			if (issues.length) body += `<h4>Checks</h4><ul>${issues.map((i) => `<li>${esc(i)}</li>`).join('')}</ul>`;
			if (crit) body += `<h4>Critic: ${crit.verdict}</h4><ul>${crit.issues.map((i) => `<li class="${i.severity}"><b>${i.severity}</b> ${esc(i.where)}: ${esc(i.what)} <i>${esc(i.fix)}</i></li>`).join('')}</ul>`;
			const metrics = entries.find((e) => e.theme === 'light')?.metrics ?? {};
			if (Object.keys(metrics).length) body += `<p class="m">${Object.entries(metrics).map(([k, v]) => `${k} ${v.toFixed(1)}`).join(' · ')}</p>`;
			body += `</div></section>`;
		}
	}
	writeFileSync(
		`${dir}/index.html`,
		`<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>Tour</title><style>
:root{color-scheme:light dark;--bg:#fafafa;--fg:#111;--mut:#666;--line:#e3e3e3;--bad:#c0262d;--ok:#1a7f37}
@media (prefers-color-scheme:dark){:root{--bg:#111;--fg:#eee;--mut:#999;--line:#2a2a2a;--bad:#ff6b6b;--ok:#4ac26b}}
body{margin:0 auto;max-width:1500px;padding:24px 16px;font:14px/1.45 system-ui;background:var(--bg);color:var(--fg)}
h2{margin:32px 0 8px}small{color:var(--mut);font-weight:400}
section{display:grid;grid-template-columns:auto 1fr;gap:20px;border-top:1px solid var(--line);padding:20px 0}
section.no h3{color:var(--bad)}section.ok h3::after{content:" ✓";color:var(--ok)}
h3{grid-column:1/-1;margin:0}.shots{display:flex;gap:10px}figure{margin:0}
img{width:220px;border-radius:12px;border:1px solid var(--line);display:block}figcaption{color:var(--mut);font-size:12px;text-align:center;margin-top:4px}
.notes ul{padding-left:18px;margin:4px 0}.notes h4{margin:8px 0 2px}.broken b,.wrong b{color:var(--bad)}.m{color:var(--mut);font:12px ui-monospace,monospace}
ul.bad{color:var(--bad)}
@media (max-width:800px){section{grid-template-columns:1fr}.shots{overflow-x:auto}img{width:160px}}
</style><h1>Tour</h1>${body}`
	);
}

// `bun tests/tour/sheet.ts`: the contact sheet again, from the last tour and the critic's latest.
if (import.meta.main) {
	const dir = new URL('../.tour', import.meta.url).pathname;
	const platforms = ['ios', 'web'].filter((p) => existsSync(`${dir}/${p}/report.json`)).map((name) => ({ name, report: JSON.parse(readFileSync(`${dir}/${name}/report.json`, 'utf8')) as Report }));
	const critiques: Critique[] = existsSync(`${dir}/critiques.json`) ? JSON.parse(readFileSync(`${dir}/critiques.json`, 'utf8')) : [];
	contactSheet(dir, platforms, critiques);
	console.log(`${dir}/index.html`);
}
