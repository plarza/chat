// End-to-end encryption: cross-signing status, recovery (key backup + secret storage),
// identity reset, and device/user verification with emoji or QR codes.

import type { BackupStatus, CryptoState, IdentityReset, RecoveryStatus, VerificationFlow, VerificationStatus } from '#lib/protocol.ts';
import { emit, handle } from './hub';
import { requireClient, whenReady, whenStopped } from './session';
import {
	AuthData,
	BackupState,
	CrossSigningResetAuthType_Tags,
	EnableRecoveryProgress_Tags,
	RecoveryState,
	SessionVerificationData_Tags,
	VerificationState,
	type EnableRecoveryProgress,
	type EncryptionInterface,
	type IdentityResetHandleInterface,
	type SessionVerificationControllerInterface,
	type TaskHandleInterface
} from './sdk';

let encryption: EncryptionInterface | undefined;
let controller: SessionVerificationControllerInterface | undefined;
let handles: TaskHandleInterface[] = [];
let reset: IdentityResetHandleInterface | undefined;

let state: CryptoState = { verification: 'unknown', recovery: 'unknown', backup: 'unknown' };
let flow: VerificationFlow = { step: 'idle' };

const setState = (patch: Partial<CryptoState>) => {
	state = { ...state, ...patch };
	emit('crypto', state);
};
const setFlow = (f: VerificationFlow) => {
	flow = f;
	emit('verification', flow);
};

const verification: Record<number, VerificationStatus> = {
	[VerificationState.Unknown]: 'unknown',
	[VerificationState.Verified]: 'verified',
	[VerificationState.Unverified]: 'unverified'
};
const recovery: Record<number, RecoveryStatus> = {
	[RecoveryState.Unknown]: 'unknown',
	[RecoveryState.Enabled]: 'enabled',
	[RecoveryState.Disabled]: 'disabled',
	[RecoveryState.Incomplete]: 'incomplete'
};
const backup: Record<number, BackupStatus> = {
	[BackupState.Unknown]: 'unknown',
	[BackupState.Creating]: 'creating',
	[BackupState.Enabling]: 'enabling',
	[BackupState.Resuming]: 'resuming',
	[BackupState.Enabled]: 'enabled',
	[BackupState.Downloading]: 'downloading',
	[BackupState.Disabling]: 'disabling'
};

emit('crypto', state);
emit('verification', flow);

whenReady(async (client) => {
	encryption = client.encryption();
	const e = encryption;
	// Whether this device is verified isn't known until the SDK has its keys (the first sync, and
	// more on a slow link): until then it says unverified, and "Verify this device" would show for
	// a device that's verified. Unknown till then.
	let settled = false;
	let verifiedState = e.verificationState();
	setState({
		verification: 'unknown',
		recovery: recovery[e.recoveryState()] ?? 'unknown',
		backup: backup[e.backupState()] ?? 'unknown'
	});
	void e.waitForE2eeInitializationTasks().then(
		() => {
			settled = true;
			if (encryption === e) setState({ verification: verification[verifiedState] ?? 'unknown' });
		},
		() => {}
	);
	handles.push(
		e.verificationStateListener({
			onUpdate: (s: VerificationState) => {
				verifiedState = s;
				if (settled) setState({ verification: verification[s] ?? 'unknown' });
			}
		}),
		e.recoveryStateListener({ onUpdate: (s: RecoveryState) => setState({ recovery: recovery[s] ?? 'unknown' }) }),
		e.backupStateListener({ onUpdate: (s: BackupState) => setState({ backup: backup[s] ?? 'unknown' }) })
	);

	// The controller needs the user's identity, which may take a sync to arrive.
	void (async () => {
		await e.waitForE2eeInitializationTasks();
		try {
			setState({ hasOtherDevices: await e.hasDevicesToVerifyAgainst() });
		} catch {}
		for (let attempt = 0; attempt < 10 && !controller; attempt++) {
			try {
				controller = await client.getSessionVerificationController();
			} catch {
				await new Promise((r) => setTimeout(r, 2000 * (attempt + 1)));
			}
		}
		controller?.setDelegate(delegate);
	})();
});

whenStopped(() => {
	for (const h of handles) h.cancel();
	handles = [];
	controller?.setDelegate(undefined);
	controller = encryption = undefined;
	reset = undefined;
	state = { verification: 'unknown', recovery: 'unknown', backup: 'unknown' };
	emit('crypto', state);
	setFlow({ step: 'idle' });
});

const delegate = {
	didReceiveVerificationRequest(details: {
		senderProfile: { userId: string; displayName?: string };
		flowId: string;
		deviceId: string;
		deviceDisplayName?: string;
	}) {
		// Don't interrupt a flow in progress.
		if (flow.step !== 'idle' && flow.step !== 'done' && flow.step !== 'cancelled' && flow.step !== 'failed') return;
		setFlow({
			step: 'incoming',
			request: {
				flowId: details.flowId,
				senderId: details.senderProfile.userId,
				senderName: details.senderProfile.displayName,
				deviceId: details.deviceId,
				deviceName: details.deviceDisplayName
			}
		});
	},
	didAcceptVerificationRequest() {
		void ready();
	},
	didStartSasVerification() {
		setFlow({ step: 'sas' });
	},
	didScanQrCode() {
		setFlow({ step: 'qrScanned' });
	},
	didReceiveVerificationData(data: { tag: string; inner: any }) {
		if (data.tag === SessionVerificationData_Tags.Emojis) {
			setFlow({
				step: 'sas',
				emojis: data.inner.emojis.map((e: { symbol(): string; description(): string }) => ({ symbol: e.symbol(), description: e.description() }))
			});
		} else {
			setFlow({ step: 'sas', decimals: [...data.inner.values].map(Number) });
		}
	},
	didFail() {
		setFlow({ step: 'failed' });
	},
	didCancel() {
		const info = controller?.requestCancelInfo() ?? controller?.sasCancelInfo();
		setFlow({ step: 'cancelled', reason: info?.cancelledByUs ? undefined : info?.reason });
	},
	didFinish() {
		setFlow({ step: 'done' });
	}
};

/** Both sides are ready: offer emoji, or show our QR code if the other side can scan it. */
async function ready() {
	let qr: Uint8Array | undefined;
	try {
		const bytes = await controller?.generateQrCode();
		if (bytes) qr = new Uint8Array(bytes as ArrayBuffer);
	} catch (e) {
		console.warn('[verification] no QR code', e);
	}
	setFlow({ step: 'ready', qr });
}

function requireController() {
	if (!controller) throw new Error('Encryption not ready');
	return controller;
}

handle('requestVerification', async (userId?: string) => {
	const c = requireController();
	setFlow({ step: 'requesting', userId });
	try {
		if (userId) await c.requestUserVerification(userId);
		else await c.requestDeviceVerification();
	} catch (e) {
		setFlow({ step: 'failed', reason: String(e) });
		throw e;
	}
});

handle('acceptVerification', async () => {
	const c = requireController();
	if (flow.step !== 'incoming') return;
	await c.acknowledgeVerificationRequest(flow.request.senderId, flow.request.flowId);
	await c.acceptVerificationRequest();
	await ready();
});

handle('startSas', async () => {
	setFlow({ step: 'waiting' });
	await requireController().startSasVerification();
});

handle('scanQr', async (data: Uint8Array) => {
	setFlow({ step: 'waiting' });
	await requireController().scanQrCode(data.buffer.slice(data.byteOffset, data.byteOffset + data.byteLength) as never);
});

handle('confirmQr', async () => {
	setFlow({ step: 'waiting' });
	await requireController().confirmQrCode();
});

handle('confirmSas', async (match: boolean) => {
	const c = requireController();
	if (match) {
		setFlow({ step: 'waiting' });
		await c.approveVerification();
	} else {
		await c.declineVerification();
	}
});

handle('cancelVerification', async () => {
	try {
		await controller?.cancelVerification();
	} finally {
		setFlow({ step: 'idle' });
	}
});

handle('dismissVerification', () => setFlow({ step: 'idle' }));

// ---------------------------------------------------------------------------------------------
// Recovery
// ---------------------------------------------------------------------------------------------

function requireEncryption() {
	if (!encryption) throw new Error('Not signed in');
	return encryption;
}

handle('recover', (key: string) => requireEncryption().recover(key.trim()));

handle('enableRecovery', async (passphrase?: string) => {
	const e = requireEncryption();
	const { SecretStorageKey } = await import('./sdk');
	const key = passphrase ? SecretStorageKey.newFromPassphrase(passphrase) : undefined;
	const recoveryKey = await e.enableRecovery(true, key, {
		onUpdate(p: EnableRecoveryProgress) {
			switch (p.tag) {
				case EnableRecoveryProgress_Tags.BackingUp:
					setState({ enabling: { step: 'Backing up keys', done: p.inner.backedUpCount, total: p.inner.totalCount } });
					break;
				case EnableRecoveryProgress_Tags.Done:
					setState({ enabling: undefined });
					break;
				default:
					setState({ enabling: { step: 'Setting up' } });
			}
		}
	});
	setState({ enabling: undefined });
	return recoveryKey;
});

handle('resetRecoveryKey', () => requireEncryption().resetRecoveryKey());

handle('resetIdentity', async (): Promise<IdentityReset | undefined> => {
	reset = await requireEncryption().resetIdentity();
	if (!reset) return undefined;
	const auth = reset.authType();
	if (auth.tag === CrossSigningResetAuthType_Tags.OAuth) {
		return { kind: 'oauth', approvalUrl: auth.inner.info.approvalUrl };
	}
	return { kind: 'password' };
});

handle('confirmIdentityReset', async (a: { password?: string }) => {
	if (!reset) throw new Error('No reset in progress');
	const auth = reset.authType();
	if (auth.tag === CrossSigningResetAuthType_Tags.OAuth) {
		await reset.reset(new AuthData.OAuth({ session: auth.inner.info.session }));
	} else {
		await reset.reset(
			new AuthData.Password({
				passwordDetails: { identifier: requireClient().userId(), password: a.password ?? '', session: auth.inner.info.session }
			})
		);
	}
	reset = undefined;
});

handle('cancelIdentityReset', async () => {
	await reset?.cancel();
	reset = undefined;
});
