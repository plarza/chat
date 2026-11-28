// Slash commands the composer understands. Typing `//` sends a literal leading slash.

export interface Command {
	name: string;
	args: string;
	label: string;
	/** Text the command sends. */
	text?: string;
	/** Past tense for the confirmation toast. */
	done?: string;
}

export const COMMANDS: Command[] = [
	{ name: 'me', args: '<action>', label: 'Send an action' },
	{ name: 'shrug', args: '[message]', label: 'Add ¯\\_(ツ)_/¯', text: '¯\\_(ツ)_/¯' },
	{ name: 'tableflip', args: '[message]', label: 'Add (╯°□°)╯︵ ┻━┻', text: '(╯°□°)╯︵ ┻━┻' },
	{ name: 'unflip', args: '[message]', label: 'Add ┬──┬ ノ( ゜-゜ノ)', text: '┬──┬ ノ( ゜-゜ノ)' },
	{ name: 'lenny', args: '[message]', label: 'Add ( ͡° ͜ʖ ͡°)', text: '( ͡° ͜ʖ ͡°)' },
	{ name: 'plain', args: '<message>', label: 'Send without formatting' },
	{ name: 'join', args: '<#room:server>', label: 'Join a room' },
	{ name: 'leave', args: '', label: 'Leave this room' },
	{ name: 'invite', args: '<@user:server>', label: 'Invite someone', done: 'Invited' },
	{ name: 'kick', args: '<@user:server> [reason]', label: 'Remove someone', done: 'Removed' },
	{ name: 'ban', args: '<@user:server> [reason]', label: 'Ban someone', done: 'Banned' },
	{ name: 'ignore', args: '<@user:server>', label: 'Hide everything from someone', done: 'Ignored' },
	{ name: 'unignore', args: '<@user:server>', label: 'Stop ignoring someone', done: 'Stopped ignoring' },
	{ name: 'topic', args: '<topic>', label: 'Set the topic' },
	{ name: 'roomname', args: '<name>', label: 'Rename the room' },
	{ name: 'nick', args: '<name>', label: 'Change your display name' }
];
