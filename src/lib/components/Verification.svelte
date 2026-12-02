<script lang="ts" module>
	import { sdk as api } from '#lib/client/bridge.ts';

	export function verifyDevice() {
		return api.requestVerification();
	}
	export function verifyUser(userId: string) {
		return api.requestVerification(userId);
	}
</script>

<script lang="ts">
	import { encode } from 'uqr';
	import { sdk } from '#lib/client/bridge.ts';
	import { session, shortName, verification } from '#lib/client/state.svelte.ts';
	import Dialog from './Dialog.svelte';

	const flow = $derived(verification.value);
	const open = $derived(flow.step !== 'idle');
	let busy = $state(false);
	let error = $state<string>();
	let scanning = $state(false);
	let video = $state<HTMLVideoElement>();

	const canScan = typeof window !== 'undefined' && 'BarcodeDetector' in window;

	const qr = $derived.by(() => {
		if (flow.step !== 'ready' || !flow.qr) return undefined;
		const code = encode([...flow.qr], { ecc: 'L', border: 2 });
		let path = '';
		code.data.forEach((row, y) => row.forEach((on, x) => on && (path += `M${x} ${y}h1v1h-1z`)));
		return { size: code.size, path };
	});

	async function run(fn: () => Promise<unknown>) {
		busy = true;
		error = undefined;
		try {
			await fn();
		} catch (e) {
			error = (e as Error).message;
		} finally {
			busy = false;
		}
	}

	function close() {
		stopScan();
		if (flow.step === 'done' || flow.step === 'cancelled' || flow.step === 'failed') void sdk.dismissVerification();
		else void sdk.cancelVerification();
		error = undefined;
	}

	// ---- scanning the other device's QR code -------------------------------------------------
	let stream: MediaStream | undefined;
	let raf = 0;

	async function startScan() {
		error = undefined;
		try {
			stream = await navigator.mediaDevices.getUserMedia({ video: { facingMode: 'environment' } });
		} catch {
			error = 'Couldn’t open the camera.';
			return;
		}
		scanning = true;
		await Promise.resolve();
		if (!video) return;
		video.srcObject = stream;
		await video.play();
		const detector = new (window as unknown as { BarcodeDetector: new (o: object) => { detect(v: HTMLVideoElement): Promise<{ rawValue: string }[]> } }).BarcodeDetector({ formats: ['qr_code'] });
		const tick = async () => {
			if (!scanning || !video) return;
			try {
				const [code] = await detector.detect(video);
				if (code) {
					// Verification codes are binary; the detector decodes bytes as Latin-1.
					const bytes = Uint8Array.from(code.rawValue, (c) => c.charCodeAt(0) & 0xff);
					stopScan();
					await run(() => sdk.scanQr(bytes));
					return;
				}
			} catch {}
			raf = requestAnimationFrame(tick);
		};
		raf = requestAnimationFrame(tick);
	}

	function stopScan() {
		scanning = false;
		cancelAnimationFrame(raf);
		stream?.getTracks().forEach((t) => t.stop());
		stream = undefined;
	}

	/** Another of your devices that asked: it's the one this verifies, not this one. */
	let asker = $state<string>();
	$effect(() => {
		if (flow.step === 'incoming' && flow.request.senderId === session.value.userId) asker = flow.request.deviceName ?? flow.request.deviceId;
		else if (flow.step === 'requesting') asker = undefined;
	});
	const isSelf = $derived(
		flow.step === 'requesting' ? !flow.userId : flow.step === 'incoming' ? flow.request.senderId === session.value.userId : true
	);
</script>

{#snippet state(icon: string, tone: 'accent' | 'good' | 'bad', title: string, detail?: string)}
	<div class="flex flex-col items-center pt-2 text-center">
		<span class="grid size-12 place-items-center rounded-full {tone === 'good' ? 'bg-success/12 text-success' : tone === 'bad' ? 'bg-danger/12 text-danger' : 'bg-accent-soft text-accent'}">
			<span class="{icon} size-[22px]"></span>
		</span>
		<p class="mt-3 text-[15px] font-semibold">{title}</p>
		{#if detail}<p class="mt-1 max-w-[300px] text-[13px] leading-snug text-balance text-muted">{detail}</p>{/if}
	</div>
{/snippet}

{#if open}
	<Dialog title={isSelf ? 'Verify device' : 'Verify user'} onclose={close} width={420}>
		<div class="pb-1">
			{#if flow.step === 'requesting'}
				{@render state('icon-[lucide--smartphone]', 'accent', `Waiting for ${flow.userId ? shortName(flow.userId) : 'your other device'}`, flow.userId ? 'They’ll see a request to accept.' : 'Open Chat on a device you’re already signed in on and accept the request.')}
				<div class="mt-5 grid place-items-center"><span class="icon-[lucide--loader-circle] size-5 animate-spin text-subtle"></span></div>
			{:else if flow.step === 'incoming'}
				{@render state(
					'icon-[lucide--shield-question]',
					'accent',
					flow.request.senderId === session.value.userId ? 'Verification request' : `${flow.request.senderName ?? shortName(flow.request.senderId)} wants to verify`,
					`${flow.request.deviceName ?? 'Unknown device'} · ${flow.request.deviceId}`
				)}
				<div class="mt-6 grid grid-cols-2 gap-2">
					<button class="btn-soft btn-lg" onclick={close}>Decline</button>
					<button class="btn-primary btn-lg" disabled={busy} onclick={() => run(() => sdk.acceptVerification())}>Accept</button>
				</div>
			{:else if flow.step === 'ready'}
				{#if scanning}
					<!-- svelte-ignore a11y_media_has_caption -->
					<video bind:this={video} class="aspect-square w-full rounded-[20px] bg-black object-cover" playsinline muted></video>
					<button class="btn-soft btn-lg mt-3 w-full" onclick={stopScan}>Cancel</button>
				{:else}
					{#if qr}
						<div class="grid place-items-center">
							<svg viewBox="0 0 {qr.size} {qr.size}" class="size-52 rounded-[20px] bg-white p-3 shadow-[0_0_0_1px_var(--color-line)]" shape-rendering="crispEdges" role="img" aria-label="Verification QR code">
								<path d={qr.path} fill="#000" />
							</svg>
						</div>
					{/if}
					<div class="mt-5 grid gap-2 {canScan ? 'grid-cols-2' : ''}">
						<button class="btn-primary btn-lg" disabled={busy} onclick={() => run(() => sdk.startSas())}>
							<span class="icon-[lucide--smile] size-4"></span>Compare emoji
						</button>
						{#if canScan}
							<button class="btn-soft btn-lg" onclick={startScan}><span class="icon-[lucide--scan-line] size-4"></span>Scan code</button>
						{/if}
					</div>
				{/if}
			{:else if flow.step === 'sas'}
				{#if flow.emojis || flow.decimals}<p class="mb-4 text-center text-[14px] text-muted text-balance">Check these appear on the other screen, in the same order.</p>{/if}
				{#if flow.emojis}
					<div class="grid grid-cols-4 gap-1.5 sm:grid-cols-7">
						{#each flow.emojis as e, i (i)}
							<div class="flex min-w-0 flex-col items-center gap-1.5 rounded-[14px] bg-sunken px-0.5 py-3">
								<span class="text-[28px] leading-none">{e.symbol}</span>
								<span class="w-full truncate text-center text-[10px] tracking-[-0.01em] text-muted" title={e.description}>{e.description}</span>
							</div>
						{/each}
					</div>
				{:else if flow.decimals}
					<p class="py-4 text-center font-mono text-3xl tracking-[0.2em]">{flow.decimals.join(' ')}</p>
				{:else}
					<div class="grid place-items-center py-10"><span class="icon-[lucide--loader-circle] size-5 animate-spin text-subtle"></span></div>
				{/if}
				{#if flow.emojis || flow.decimals}
					<div class="mt-5 grid grid-cols-2 gap-2">
						<button class="btn-soft btn-lg" disabled={busy} onclick={() => run(() => sdk.confirmSas(false))}>They don’t match</button>
						<button class="btn-primary btn-lg" disabled={busy} onclick={() => run(() => sdk.confirmSas(true))}>They match</button>
					</div>
				{/if}
			{:else if flow.step === 'qrScanned'}
				{@render state('icon-[lucide--scan-line]', 'accent', 'Confirmed on the other device?')}
				<div class="mt-6 grid grid-cols-2 gap-2">
					<button class="btn-soft btn-lg" onclick={close}>No</button>
					<button class="btn-primary btn-lg" disabled={busy} onclick={() => run(() => sdk.confirmQr())}>Yes</button>
				</div>
			{:else if flow.step === 'waiting'}
				<div class="grid place-items-center py-10"><span class="icon-[lucide--loader-circle] size-5 animate-spin text-subtle"></span></div>
			{:else if flow.step === 'done'}
				{@render state('icon-[lucide--check]', 'good', 'Verified', isSelf ? (asker ? `${asker} can now read your encrypted messages.` : 'This device can read your encrypted messages.') : 'You’ll be told if their identity ever changes.')}
				<button class="btn-primary btn-lg mt-6 w-full" onclick={close}>Done</button>
			{:else if flow.step === 'cancelled' || flow.step === 'failed'}
				{@render state('icon-[lucide--x]', 'bad', flow.step === 'cancelled' ? 'Cancelled' : 'Failed', flow.reason)}
				<button class="btn-soft btn-lg mt-6 w-full" onclick={close}>Close</button>
			{/if}
			{#if error}<p class="mt-4 flex items-start gap-1.5 text-[13px] text-danger"><span class="icon-[lucide--circle-alert] mt-px size-3.5 shrink-0"></span>{error}</p>{/if}
		</div>
	</Dialog>
{/if}
