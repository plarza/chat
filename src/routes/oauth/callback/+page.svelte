<script lang="ts">
	// The OAuth popup lands here. Hand the callback URL to the tab that started sign-in.
	const channel = new BroadcastChannel('chat-oauth');
	channel.postMessage({ url: location.href });
	channel.close();
	setTimeout(() => window.close(), 50);
</script>

<main class="grid h-full place-items-center text-muted">
	<p>Signed in. You can close this window.</p>
</main>
