// End-to-end encryption: the engine says how this device and account stand (`crypto`) and how a
// verification goes (`verification`); the requests are passed on in rooms.ts.

import { emit } from './hub';
import { whenStopped } from './session';

emit('crypto', { verification: 'unknown', recovery: 'unknown', backup: 'unknown' });
emit('verification', { step: 'idle' });

whenStopped(() => {
	emit('crypto', { verification: 'unknown', recovery: 'unknown', backup: 'unknown' });
	emit('verification', { step: 'idle' });
});
