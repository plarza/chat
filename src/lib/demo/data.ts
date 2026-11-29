// The demo's world, shared by the in-browser demo (demo.ts) and the seeded homeserver used for
// screenshots (bench/showcase.ts): three communities, for philosophy, mathematics and physics, a
// reading group, and some DMs. Everyone is made up. Avatars are photos with no people in them (fetch-avatars.sh); the
// pictures in messages are drawn by make-images.swift.

export const SERVER = 'example.org';
/** Who's signed in. */
export const ME = 'kestrel';

export const PEOPLE = {
	kestrel: 'kestrel',
	moth: 'moth',
	achilles: 'achilles was robbed',
	eigenvalerie: 'eigenvalerie',
	noether: 'noether’s ghost',
	teapot: 'russell’s teapot',
	oskar: 'Oskar ✶',
	fennec: 'fennec',
	boltzmann: 'boltzmann brain',
	occam: 'occam’s eraser'
} as const;
export type Who = keyof typeof PEOPLE;
/** Shown as online. */
export const ONLINE: Who[] = ['moth', 'achilles', 'fennec', 'boltzmann'];

export interface Line {
	who: Who;
	/** hh:mm, today unless `daysAgo`. */
	at: string;
	daysAgo?: number;
	text?: string;
	/** A picture from img/, with its pixel size. */
	image?: { file: string; w: number; h: number; caption?: string };
	/** The index (in this room) of the message this replies to. */
	reply?: number;
	reactions?: Partial<Record<string, Who[]>>;
	/** Replies in a thread on this message. */
	thread?: Line[];
	edited?: boolean;
	/** People mentioned (their keys appear in the text as @Name). */
	mentions?: Who[];
}

export interface Room {
	key: string;
	name: string;
	topic?: string;
	/** An image in img/, without .png. */
	avatar?: string;
	members: Who[];
	lines: Line[];
	/** For the demo's list: unread messages, and how many mention you. */
	unread?: { count: number; mentions?: number };
	muted?: boolean;
	pinned?: number[];
	/** Someone typing, in the demo. */
	typing?: Who;
}

export interface Space {
	key: string;
	name: string;
	topic: string;
	avatar: string;
	rooms: string[];
}

const all: Who[] = Object.keys(PEOPLE) as Who[];

export const ROOMS: Room[] = [
	{
		key: 'paradoxes',
		name: 'paradoxes',
		topic: 'Puzzles that break your intuitions, and the people who keep falling for them',
		avatar: 'paradoxes',
		members: all,
		unread: { count: 6, mentions: 1 },
		typing: 'teapot',
		lines: [
			{ who: 'achilles', at: '18:40', daysAgo: 1, text: 'ok, Newcomb’s problem. A predictor has been right 999 of the last 1000 times. Box A has £1,000. Box B has £1M if it predicted you’d take only B, nothing otherwise. One box or two?' },
			{ who: 'moth', at: '18:42', daysAgo: 1, text: 'One box. Empirically the one-boxers walk away rich.', reactions: { '💯': ['fennec', 'oskar'] } },
			{ who: 'teapot', at: '18:44', daysAgo: 1, text: 'The money is already in the box when you choose. Your choice can’t reach back and change it. Taking both strictly dominates.' },
			{ who: 'moth', at: '18:45', daysAgo: 1, text: '“strictly dominates” and yet the two-boxers keep leaving with a thousand quid', reply: 2, reactions: { '😂': ['achilles', 'kestrel', 'boltzmann'] } },
			{
				who: 'eigenvalerie',
				at: '09:12',
				text: 'It all hinges on what “predictor” means. If it predicts by simulating you, then you decide twice, and one of those times you’re the simulation.',
				thread: [
					{ who: 'achilles', at: '09:15', text: 'so you might *be* the simulation right now, and one-boxing is how you pay your real self' },
					{ who: 'teapot', at: '09:17', text: 'that’s either very deep or a very bad pun on sim' },
					{ who: 'eigenvalerie', at: '09:20', text: 'it’s Gibbard and Harper with extra steps, but yes' },
					{ who: 'fennec', at: '09:31', text: 'This is the first argument for one-boxing that doesn’t feel like cheating to me.' }
				]
			},
			{ who: 'kestrel', at: '09:40', text: 'Honest answer: causal and evidential decision theory come apart exactly here, and neither is obviously wrong.' },
			{ who: 'moth', at: '09:41', text: 'coward’s answer 😄', reply: 5, reactions: { '😄': ['achilles', 'fennec'] } },
			{ who: 'kestrel', at: '09:43', text: 'Fine. One box. I’d rather be rich than right.', reactions: { '🤝': ['moth'], '📦': ['eigenvalerie', 'achilles', 'fennec'] } },
			{ who: 'achilles', at: '09:58', text: 'next week: the sleeping beauty problem. come with a number between ⅓ and ½ and be ready to defend it @kestrel', mentions: ['kestrel'] }
		]
	},
	{
		key: 'mind',
		name: 'philosophy-of-mind',
		topic: 'Consciousness, qualia, and whether any of us are home',
		avatar: 'mind',
		members: ['noether', 'fennec', 'occam', 'oskar', 'kestrel', 'moth'],
		unread: { count: 2 },
		lines: [
			{ who: 'fennec', at: '21:05', daysAgo: 1, text: 'Mary knows every physical fact about colour vision but has only ever seen black and white. She walks out and sees a tomato. Does she learn something new?' },
			{ who: 'occam', at: '21:09', daysAgo: 1, text: 'She gains an ability (to recognise and imagine red), not a new fact. Lewis and Nemirow’s ability hypothesis.' },
			{ who: 'fennec', at: '21:11', daysAgo: 1, text: 'That feels like a dodge. “What it’s like to see red” sure seems like a fact.' },
			{ who: 'oskar', at: '21:20', daysAgo: 1, text: 'Dennett’s line: if she really knew *every* physical fact she wouldn’t be surprised at all. We just can’t imagine knowing that much.' },
			{ who: 'fennec', at: '21:22', daysAgo: 1, text: '“You can’t imagine it, so your intuition doesn’t count” is doing a lot of work there.', reactions: { '🎯': ['moth', 'kestrel'] } },
			{ who: 'occam', at: '08:30', text: 'It’s the only move that doesn’t add anything to the ontology.' },
			{ who: 'fennec', at: '08:34', text: 'says the man whose whole personality is a razor 🪒', reactions: { '😂': ['oskar', 'moth', 'kestrel'] } }
		]
	},
	{
		key: 'reading',
		name: 'reading-group',
		topic: 'Thursdays, 7pm. This month: Parfit, Reasons and Persons, part 3',
		avatar: 'reading',
		members: ['noether', 'moth', 'kestrel', 'achilles', 'fennec', 'occam'],
		pinned: [0],
		lines: [
			{ who: 'moth', at: '12:00', daysAgo: 2, text: 'Thursday: Reasons and Persons part 3, ch. 10–12. The teletransporter, the branch line case, and “what matters is not identity”.', reactions: { '📚': ['kestrel', 'fennec', 'achilles'] } },
			{ who: 'achilles', at: '12:14', daysAgo: 2, text: 'the branch line case still makes me feel slightly sick' },
			{ who: 'fennec', at: '12:20', daysAgo: 2, text: 'Same. If the original survives for a few days alongside the copy, it’s suddenly obvious that “I” was always a convenient fiction.' },
			{ who: 'kestrel', at: '12:31', daysAgo: 2, text: 'I’ll bring the bit where he says the view is liberating. “The glass tunnel” passage.' }
		]
	},
	{
		key: 'math-general',
		name: 'general',
		topic: 'Anything mathematical. Pictures encouraged.',
		avatar: 'math',
		members: all,
		unread: { count: 3 },
		lines: [
			{ who: 'oskar', at: '22:02', daysAgo: 1, image: { file: 'mandelbrot.png', w: 1200, h: 800, caption: 'Seahorse Valley, 500 iterations, smooth colouring. 40 lines of Rust.' }, reactions: { '🤩': ['moth', 'fennec', 'boltzmann', 'kestrel'], '🦀': ['teapot'] } },
			{ who: 'noether', at: '22:10', daysAgo: 1, text: 'The boundary has Hausdorff dimension exactly 2. Shishikura, 1998. A curve that thinks it’s a surface.' },
			{ who: 'oskar', at: '22:11', daysAgo: 1, text: 'and nobody knows if it’s locally connected. MLC is still open', reply: 1 },
			{ who: 'boltzmann', at: '10:05', image: { file: 'lorenz.png', w: 1200, h: 900, caption: 'Lorenz attractor, σ=10, ρ=28, β=8/3. Same butterfly, from the physics side.' }, reactions: { '🦋': ['oskar', 'noether', 'achilles'] } }
		]
	},
	{
		key: 'proofs',
		name: 'proofs',
		topic: 'Show your work',
		avatar: 'proofs',
		members: ['teapot', 'oskar', 'eigenvalerie', 'noether', 'kestrel', 'achilles'],
		unread: { count: 4, mentions: 1 },
		lines: [
			{ who: 'teapot', at: '11:20', text: 'Hot take: most people who cite Gödel to argue humans aren’t machines have the theorem backwards.' },
			{ who: 'oskar', at: '11:21', text: 'go on' },
			{ who: 'teapot', at: '11:24', text: 'Incompleteness says any consistent, effectively axiomatised system that can do arithmetic has true sentences it can’t prove. It says nothing about minds unless you already assume yours is consistent, and that you know it is.' },
			{ who: 'eigenvalerie', at: '11:26', text: 'Penrose needs “humans can see the Gödel sentence is true”, which needs us to know our own consistency. Which we definitely don’t. Have you met humans?', reactions: { '😂': ['oskar', 'achilles', 'kestrel'] } },
			{ who: 'oskar', at: '11:29', text: 'And the second theorem: a system that proves its own consistency is inconsistent. So being sure you’re consistent is evidence you aren’t.' },
			{ who: 'noether', at: '11:33', text: 'Löb’s theorem is the funnier one. If a system proves “if I can prove P, then P”, it proves P. Believing in yourself as an axiom.', reactions: { '🤯': ['kestrel', 'teapot'] } },
			{ who: 'achilles', at: '11:36', text: '@kestrel this is your “I’m a very humble person” joke but formal', mentions: ['kestrel'], reactions: { '🙏': ['kestrel'] } }
		]
	},
	{
		key: 'number-theory',
		name: 'number-theory',
		topic: 'Primes, partitions, and the occasional taxicab',
		avatar: 'numbers',
		members: ['oskar', 'moth', 'noether', 'kestrel'],
		lines: [
			{ who: 'oskar', at: '16:40', daysAgo: 3, text: '1729 is the smallest number that’s the sum of two cubes in two different ways. Hardy thought it was a dull number.' },
			{ who: 'moth', at: '16:41', daysAgo: 3, text: '12³ + 1³ = 10³ + 9³. Ramanujan, from a hospital bed, in seconds.', reactions: { '🚕': ['oskar', 'kestrel', 'noether'] } },
			{ who: 'noether', at: '16:50', daysAgo: 3, text: 'Goldbach has been checked up to 4 × 10¹⁸ and still isn’t proved. Numerical evidence that strong and it means almost nothing.' },
			{ who: 'kestrel', at: '16:52', daysAgo: 3, text: 'Mertens’ conjecture held up to 10¹⁴ and is false. Its first counterexample sits somewhere below e^(1.59 × 10⁴⁰) and nobody has found it.' }
		]
	},
	{
		key: 'topology',
		name: 'topology',
		topic: 'Where a coffee mug is a doughnut',
		avatar: 'topology',
		members: ['fennec', 'noether', 'eigenvalerie', 'kestrel'],
		lines: [
			{ who: 'fennec', at: '19:02', daysAgo: 2, text: 'Explain Banach–Tarski to a physicist.' },
			{ who: 'noether', at: '19:05', daysAgo: 2, text: 'You can cut a ball into five pieces and put them back together as two balls, each the size of the first. The pieces aren’t measurable, so “volume” isn’t defined for them.' },
			{ who: 'fennec', at: '19:06', daysAgo: 2, text: 'So it’s a statement about the axiom of choice, not about oranges.' },
			{ who: 'noether', at: '19:08', daysAgo: 2, text: 'Exactly. It’s choice telling you that “every set has a volume” was never on the table.' },
			{ who: 'eigenvalerie', at: '19:15', daysAgo: 2, text: 'What’s an anagram of Banach–Tarski? Banach–Tarski Banach–Tarski.', reactions: { '😂': ['fennec', 'noether', 'kestrel'], '🍊': ['fennec'] } }
		]
	},
	{
		key: 'quantum',
		name: 'quantum',
		topic: 'Interpretations welcome, hand-waving less so',
		avatar: 'quantum',
		members: ['noether', 'boltzmann', 'eigenvalerie', 'kestrel', 'fennec', 'achilles'],
		unread: { count: 5 },
		lines: [
			{ who: 'boltzmann', at: '13:10', image: { file: 'double-slit.png', w: 1200, h: 700, caption: 'Two slits, one photon at a time, 40 minutes of exposure. It still gets me.' }, reactions: { '✨': ['eigenvalerie', 'fennec', 'kestrel'] } },
			{ who: 'boltzmann', at: '13:14', text: 'Genuine question: what does many-worlds buy you that decoherence alone doesn’t?' },
			{ who: 'eigenvalerie', at: '13:18', text: 'Decoherence explains why you never see a superposition. It doesn’t explain why you see *one* outcome. Many-worlds says you don’t: every branch sees one.' },
			{ who: 'boltzmann', at: '13:19', text: 'and then the Born rule has to come from somewhere', reply: 2 },
			{ who: 'eigenvalerie', at: '13:24', text: 'That’s the open wound. Deutsch–Wallace decision theory, Sebens and Carroll’s self-locating uncertainty… none of them convince everyone.' },
			{ who: 'kestrel', at: '13:30', text: 'Copenhagen’s answer is “shut up and calculate” with better tailoring.' },
			{ who: 'boltzmann', at: '13:31', text: 'Mermin would like a word. He coined it and has spent decades saying it wasn’t about Copenhagen.', reply: 5, reactions: { '📎': ['eigenvalerie'] } }
		]
	},
	{
		key: 'cosmology',
		name: 'cosmology',
		topic: 'Big, old, and mostly dark',
		avatar: 'cosmology',
		members: ['noether', 'achilles', 'boltzmann', 'oskar', 'kestrel'],
		lines: [
			{ who: 'achilles', at: '23:12', daysAgo: 1, text: 'Olbers’ paradox: in an infinite, static universe every line of sight ends on a star, so the night sky should be as bright as the Sun. Why is it dark?' },
			{ who: 'boltzmann', at: '23:15', daysAgo: 1, text: 'Finite age and expansion. Light from far enough away hasn’t reached us yet, and what has is redshifted out of the visible.' },
			{ who: 'achilles', at: '23:16', daysAgo: 1, text: 'so a dark sky is evidence the universe had a beginning' },
			{ who: 'oskar', at: '23:20', daysAgo: 1, text: 'One of the cheapest observations in physics, and it rules out a whole cosmology.', reactions: { '🌌': ['achilles', 'boltzmann', 'kestrel'] } }
		]
	},
	{
		key: 'stat-mech',
		name: 'stat-mech',
		topic: 'Entropy, demons, and why the past is different from the future',
		avatar: 'statmech',
		members: ['oskar', 'noether', 'boltzmann', 'kestrel'],
		muted: true,
		lines: [
			{ who: 'oskar', at: '15:02', daysAgo: 4, text: 'Landauer saved the second law from Maxwell’s demon: erasing one bit costs at least kT ln 2. The demon has to forget eventually, and forgetting costs.' },
			{ who: 'noether', at: '15:06', daysAgo: 4, text: 'kT ln 2 at room temperature is about 3 × 10⁻²¹ J. Real chips spend something like a billion times that per operation.' },
			{ who: 'boltzmann', at: '15:09', daysAgo: 4, text: 'which is why reversible computing keeps coming back from the dead' }
		]
	}
];

export const SPACES: Space[] = [
	{ key: 'agora', name: 'Agora', topic: 'Philosophy, argued with friends', avatar: 'agora', rooms: ['paradoxes', 'mind', 'reading'] },
	{ key: 'manifold', name: 'Manifold', topic: 'Mathematics, from proofs to pictures', avatar: 'manifold', rooms: ['math-general', 'proofs', 'number-theory', 'topology'] },
	{ key: 'quanta', name: 'Quanta', topic: 'Physics, small and large', avatar: 'quanta', rooms: ['quantum', 'cosmology', 'stat-mech'] }
];

export interface Dm {
	with: Who;
	lines: Line[];
	unread?: number;
}

export const DMS: Dm[] = [
	{
		with: 'moth',
		unread: 1,
		lines: [
			{ who: 'moth', at: '08:50', text: 'Are you coming Thursday? Branch line case. Oskar is bringing his “I don’t exist” t-shirt.' },
			{ who: 'kestrel', at: '08:52', text: 'Wouldn’t miss it. I’ll bring the grapes this time, since last time Oskar ate them all.' },
			{ who: 'moth', at: '09:05', text: 'He’ll say a different Oskar ate them 😌', reactions: { '😂': ['kestrel'] } }
		]
	},
	{
		with: 'achilles',
		lines: [
			{ who: 'achilles', at: '22:40', daysAgo: 1, text: 'settle something. 0.999… = 1?' },
			{ who: 'kestrel', at: '22:41', daysAgo: 1, text: 'Yes. What’s 1 − 0.999…? There’s no positive real number it could be.' },
			{ who: 'achilles', at: '22:41', daysAgo: 1, text: 'infinitesimals??' },
			{ who: 'kestrel', at: '22:44', daysAgo: 1, text: 'Not in the reals. The hyperreals have them, but even there 0.999… means the limit of 0.9, 0.99, 0.999, and the limit is 1.' },
			{ who: 'achilles', at: '22:45', daysAgo: 1, text: 'you can never actually get there though', reactions: { '🏃': ['kestrel'] } },
			{ who: 'kestrel', at: '22:46', daysAgo: 1, text: 'Says the man who lost a race to a tortoise.' }
		]
	},
	{
		with: 'oskar',
		lines: [
			{ who: 'oskar', at: '17:10', daysAgo: 2, text: 'Is the Mandelbrot post too much for #general? I can move it to #topology' },
			{ who: 'kestrel', at: '17:12', daysAgo: 2, text: 'It’s perfect. Post the Lorenz one too.' }
		]
	},
	{
		with: 'boltzmann',
		lines: [
			{ who: 'boltzmann', at: '14:02', daysAgo: 5, text: 'Got the photon counter working. Double-slit pictures incoming this week.' },
			{ who: 'kestrel', at: '14:10', daysAgo: 5, text: 'Single photons? Then it’s the real thing, not just interference of a classical wave.' }
		]
	}
];

/** An invite waiting in the list. */
export const INVITE = { from: 'noether' as Who, name: 'category-theory-café', topic: 'Arrows, all the way down', avatar: 'category' };
