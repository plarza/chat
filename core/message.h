// What a message says: its Markdown, as Matrix's content.
#pragma once

#include "../.deps/protocol/c/base/json.h"

// Markdown to HTML, a single paragraph without its <p>.
void message_render(AzaBuf *out, AzaStr text);
bool message_html_tag(AzaStr s, size_t at);  // a whole tag and nothing after it on its line

// A message's HTML; false when it's sent as it is, or when its Markdown changes nothing. `emotes` is {shortcode: mxc://…}.
bool message_html(AzaBuf *out, AzaStr body, bool plain, const AzaJson *emotes);
// {userIds, room} as Matrix's m.mentions.
void message_mentions(AzaJsonOut *out, const AzaJson *of);
// A message's content, with its keys in order. `kind`: "notice", "emote", or anything else for text. `mentions` NULL: no one was picked, which
// is said; a null: nothing is said, and servers look for names in the text.
void message_content(AzaJsonOut *out, AzaStr body, AzaStr kind, const AzaJson *mentions, bool plain, const AzaJson *emotes);
// The content an OutgoingMessage (protocol.ts) describes.
void message_of(AzaJsonOut *out, const AzaJson *message);
