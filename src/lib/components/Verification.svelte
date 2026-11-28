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
			error = "Couldn't open the camera.";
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

	const isSelf = $derived(
		flow.step === 'requesting' ? !flow.userId : flow.step === 'incoming' ? flow.request.senderId === session.value.userId : true
	);
</script>

{#if open}
	<Dialog title={isSelf ? 'Verify device' : 'Verify user'} onclose={close} width={460}>
		<div class="min-h-40">
			{#if flow.step === 'requesting'}
				<div class="flex flex-col items-center gap-4 py-6 text-center">
					<span class="icon-[lucide--smartphone] size-12 text-accent"></span>
					<p class="text-muted">{flow.userId ? `Waiting for ${shortName(flow.userId)} to accept…` : 'Open another signed-in device and accept the request.'}</p>
					<span class="icon-[lucide--loader-circle] size-5 animate-spin text-subtle"></span>
				</div>
			{:else if flow.step === 'incoming'}
				<div class="flex flex-col items-center gap-2 py-4 text-center">
					<span class="icon-[lucide--shield-question] size-12 text-accent"></span>
					<p class="font-semibold">{flow.request.senderId === session.value.userId ? 'Another device wants to verify' : `${flow.request.senderName ?? shortName(flow.request.senderId)} wants to verify`}</p>
					<p class="text-sm text-muted">{flow.request.deviceName ?? 'Unknown device'} · {flow.request.deviceId}</p>
					<div class="mt-4 flex gap-2">
						<button class="btn-soft" onclick={close}>Decline</button>
						<button class="btn-primary" disabled={busy} onclick={() => run(() => sdk.acceptVerification())}>Accept</button>
					</div>
				</div>
			{:else if flow.step === 'ready'}
				{#if scanning}
					<div class="space-y-3">
						<!-- svelte-ignore a11y_media_has_caption -->
						<video bind:this={video} class="aspect-square w-full rounded-lg bg-black object-cover" playsinline muted></video>
						<button class="btn-ghost w-full" onclick={stopScan}>Cancel scan</button>
					</div>
				{:else}
					<div class="space-y-4">
						{#if qr}
							<div class="flex flex-col items-center gap-3">
								<p class="text-center text-sm text-muted">Scan this code with your other device.</p>
								<svg viewBox="0 0 {qr.size} {qr.size}" class="size-56 rounded-lg bg-white p-2" shape-rendering="crispEdges" role="img" aria-label="Verification QR code">
									<path d={qr.path} fill="#000" />
								</svg>
							</div>
							<div class="flex items-center gap-3 text-xs text-subtle"><span class="h-px flex-1 bg-line"></span>or<span class="h-px flex-1 bg-line"></span></div>
						{/if}
						<div class="grid gap-2">
							<button class="btn-primary" disabled={busy} onclick={() => run(() => sdk.startSas())}>
								<span class="icon-[lucide--smile] size-4"></span> Compare emoji
							</button>
							{#if canScan}
								<button class="btn-soft" onclick={startScan}><span class="icon-[lucide--scan-line] size-4"></span> Scan their QR code</button>
							{/if}
						</div>
					</div>
				{/if}
			{:else if flow.step === 'sas'}
				{#if flow.emojis}
					<p class="mb-4 text-center text-sm text-muted">Confirm these emoji appear on the other device, in the same order.</p>
					<div class="grid grid-cols-4 gap-2 sm:grid-cols-7">
						{#each flow.emojis as e, i (i)}
							<div class="flex flex-col items-center gap-1 rounded-lg bg-raised py-2.5">
								<span class="text-3xl leading-none">{e.symbol}</span>
								<span class="text-center text-[11px] text-muted">{e.description}</span>
							</div>
						{/each}
					</div>
				{:else if flow.decimals}
					<p class="mb-4 text-center text-sm text-muted">Confirm these numbers appear on the other device.</p>
					<p class="text-center font-mono text-3xl tracking-widest">{flow.decimals.join(' ')}</p>
				{:else}
					<div class="grid place-items-center py-10"><span class="icon-[lucide--loader-circle] size-6 animate-spin text-subtle"></span></div>
				{/if}
				{#if flow.emojis || flow.decimals}
					<div class="mt-5 flex justify-center gap-2">
						<button class="btn-soft" disabled={busy} onclick={() => run(() => sdk.confirmSas(false))}>They don't match</button>
						<button class="btn-primary" disabled={busy} onclick={() => run(() => sdk.confirmSas(true))}>They match</button>
					</div>
				{/if}
			{:else if flow.step === 'qrScanned'}
				<div class="flex flex-col items-center gap-3 py-4 text-center">
					<span class="icon-[lucide--scan-line] size-12 text-accent"></span>
					<p>Does the other device show a confirmation?</p>
					<div class="mt-2 flex gap-2">
						<button class="btn-soft" onclick={close}>No</button>
						<button class="btn-primary" disabled={busy} onclick={() => run(() => sdk.confirmQr())}>Yes</button>
					</div>
				</div>
			{:else if flow.step === 'waiting'}
				<div class="flex flex-col items-center gap-3 py-8 text-center text-muted">
					<span class="icon-[lucide--loader-circle] size-6 animate-spin"></span>
					<p>Waiting for the other device…</p>
				</div>
			{:else if flow.step === 'done'}
				<div class="flex flex-col items-center gap-3 py-6 text-center">
					<span class="icon-[lucide--shield-check] size-14 text-success"></span>
					<p class="font-semibold">Verified</p>
					<button class="btn-primary mt-2" onclick={close}>Done</button>
				</div>
			{:else if flow.step === 'cancelled' || flow.step === 'failed'}
				<div class="flex flex-col items-center gap-3 py-6 text-center">
					<span class="icon-[lucide--shield-x] size-14 text-danger"></span>
					<p class="font-semibold">{flow.step === 'cancelled' ? 'Verification cancelled' : 'Verification failed'}</p>
					{#if flow.reason}<p class="text-sm text-muted">{flow.reason}</p>{/if}
					<button class="btn-soft mt-2" onclick={close}>Close</button>
				</div>
			{/if}
			{#if error}<p class="mt-4 rounded-md bg-danger/10 px-3 py-2 text-sm text-danger">{error}</p>{/if}
		</div>
	</Dialog>
{/if}
