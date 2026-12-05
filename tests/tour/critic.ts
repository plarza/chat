// The critic: a reviewer that didn't build what it reviews. Each stop's screenshots go to a fresh
// Claude, with critic.md as its brief (what the owner has sent back before), and it answers with
// what's broken, wrong, or could be better. The builder's own opinion of its work never counts.
//
//   bun tests/tour/critic.ts [dir] [stop filter]   (dir: tests/.tour; writes critiques.json there)
//
// Stops already reviewed in critiques.json at the same screenshots are skipped, so it resumes.

import { createHash } from 'node:crypto';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import type { Critique, Report } from './sheet.ts';

const dir = process.argv[2] ?? new URL('../.tour', import.meta.url).pathname;
const only = process.argv[3];
const brief = readFileSync(new URL('critic.md', import.meta.url), 'utf8');
const file = `${dir}/critiques.json`;
const done: (Critique & { hash: string })[] = existsSync(file) ? JSON.parse(readFileSync(file, 'utf8')) : [];

const jobs: { platform: string; stop: string; kind: string; shots: string[]; expect: string[]; hash: string }[] = [];
for (const platform of ['ios', 'web']) {
	if (!existsSync(`${dir}/${platform}/report.json`)) continue;
	const report: Report = JSON.parse(readFileSync(`${dir}/${platform}/report.json`, 'utf8'));
	const expects: Record<string, string[]> = existsSync(`${dir}/${platform}/expect.json`) ? JSON.parse(readFileSync(`${dir}/${platform}/expect.json`, 'utf8')) : {};
	for (const stop of new Set(report.entries.map((e) => e.name))) {
		if (only && !stop.includes(only)) continue;
		const entries = report.entries.filter((e) => e.name === stop);
		const shots = entries.map((e) => `${dir}/${platform}/${e.name}-${e.theme}.png`).filter(existsSync);
		const hash = createHash('sha256').update(shots.map((s) => readFileSync(s).toString('base64')).join()).digest('hex').slice(0, 16);
		if (done.some((d) => d.platform === platform && d.stop === stop && d.hash === hash)) continue;
		jobs.push({ platform, stop, kind: entries[0].kind, shots, expect: expects[stop] ?? [], hash });
	}
}
console.log(`${jobs.length} stops to review`);

async function review(job: (typeof jobs)[number]) {
	const prompt = `${brief}

## This stop

Platform: ${job.platform === 'ios' ? 'iPhone (iOS 27, Liquid Glass)' : 'the web'}
Stop: ${job.stop} (a ${job.kind})
${job.expect.length ? `Should show: ${job.expect.join('; ')}` : ''}

Read each of these screenshots with the Read tool, all of them, before answering:
${job.shots.map((s) => `- ${s}`).join('\n')}`;
	for (let attempt = 0; attempt < 3; attempt++) {
		const p = Bun.spawn(['claude', '-p', prompt, '--model', 'claude-opus-5-5', '--allowedTools', 'Read', '--settings', '{"disableAllHooks":true}', '--output-format', 'json'], { stdout: 'pipe', stderr: 'pipe' });
		const out = await new Response(p.stdout).text();
		await p.exited;
		try {
			const text: string = JSON.parse(out).result;
			const json = JSON.parse(text.slice(text.indexOf('{'), text.lastIndexOf('}') + 1));
			return { platform: job.platform, stop: job.stop, hash: job.hash, verdict: json.verdict, issues: json.issues ?? [] };
		} catch {
			console.log(`${job.platform} ${job.stop}: unreadable answer, again: ${out.slice(0, 300)}`);
		}
	}
	return { platform: job.platform, stop: job.stop, hash: job.hash, verdict: 'fail' as const, issues: [{ severity: 'broken' as const, where: '', what: 'the critic gave no answer', fix: 'run it again' }] };
}

// Twelve at a time, saved as each finishes.
let next = 0;
await Promise.all(
	Array.from({ length: 12 }, async () => {
		while (next < jobs.length) {
			const job = jobs[next++];
			const c = await review(job);
			const i = done.findIndex((d) => d.platform === c.platform && d.stop === c.stop);
			if (i >= 0) done[i] = c;
			else done.push(c);
			writeFileSync(file, JSON.stringify(done, null, 2));
			console.log(`${c.platform} ${c.stop}: ${c.verdict} (${c.issues.length})`);
		}
	})
);
// The contact sheet, with what the critic said beside each stop.
await Bun.spawn(['bun', new URL('sheet.ts', import.meta.url).pathname], { stdout: 'ignore' }).exited;
const failed = done.filter((d) => d.verdict === 'fail');
console.log(failed.length ? `${failed.length} stops failed review` : 'every stop passed review');
process.exit(failed.length ? 1 : 0);
