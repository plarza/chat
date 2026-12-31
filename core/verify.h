// Verifying a device of ours, or another person: with emoji both sides compare (SAS), or a code one shows and the other scans. One flow is one request
// and what comes of it. What a flow sends goes out with the machine's posts.
#pragma once

#include "machine.h"

typedef enum {
  FLOW_ASKING,     // we asked, and nobody has answered
  FLOW_ASKED,      // they did
  FLOW_READY,      // either may show a code or start comparing
  FLOW_COMPARING,  // starting, or keys on their way
  FLOW_EMOJI,      // to be compared
  FLOW_SCANNED,    // they scanned ours: is it them?
  FLOW_WAITING,    // for them to say they're done
  FLOW_DONE,
  FLOW_CANCELLED,
} FlowStep;

struct Flow {
  AzaStr id, user, device, name, room;  // from malloc; `device` none until one answers, `room` none: device to device
  bool ours;                            // we asked
  FlowStep step;
  uint64_t began, last;                 // ticks
  Texts methods;                        // theirs
  Texts asked;                          // our devices that were asked
  const char *why;                      // it was cancelled
  // Comparing.
  bool started, accepted, has_key, confirmed, theirs_good;  // `started`: we did; `accepted`: they went along
  Pair sas;
  uint8_t shared[32], their_key[32], commitment[32];
  char *start;                          // the content that began it, as it was signed for
  uint8_t bytes[6];
  bool trust_device, trust_identity;    // what their MACs cover
  uint8_t about_device[32], about_identity[32];  // the keys that were compared
  // Codes.
  AzaBuf code;                          // ours, to be shown
  uint8_t secret[16];
  bool finished, they_done;
};

Flow *flow_ask(Machine *m, Problem *p);                                    // our other devices
Flow *flow_ask_in(Machine *m, AzaStr user, AzaStr room, AzaStr event);     // somebody, with an event that was sent
AzaStr flow_request(Machine *m, AzaArena *arena, AzaStr user);             // the content of that event
Flow *flow_waiting(Machine *m);                                            // one that asks us, not answered yet
Flow *flow_named(Machine *m, AzaStr id);
void flow_accept(Machine *m, Flow *f);
bool flow_compare(Machine *m, Flow *f, Problem *p);
void flow_match(Machine *m, Flow *f, bool same);
bool flow_scan(Machine *m, Flow *f, AzaStr code, Problem *p);
void flow_scanned(Machine *m, Flow *f);                                    // it was them
void flow_cancel(Machine *m, Flow *f, const char *code);
AzaStr flow_json(AzaArena *arena, Machine *m, const Flow *f);              // as the screens are shown it; NULL: none
