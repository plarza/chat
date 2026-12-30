// What a test sees of, and says to, the host that stands in for a phone's (host.m).
#pragma once
extern char host_did[4096];                                   // "open https://…\ncopy …\n": each host_ function that was called, but for those that only answer
extern const char *host_gives[16];                            // paths the pickers, the camera and the last photos give, each time a copy; NULL among them: one that can't be read
extern int host_gives_count;                                  // 0: given up
extern bool host_signs_there;                                 // the sign-in page is asked for, as a browser would, and where it leads is what comes back
extern const char *host_scans, *host_signs, *host_colors;     // a QR code's bytes; where the sign-in page comes back to; a colour. NULL: given up
extern size_t host_scans_length;                              // of a code with a 0 in it; 0: it is a text
extern int host_may;                                          // the right to notify, and to the photos: 1, 0, or -1: not asked yet
extern double host_left;                                      // seconds in the background
void host_forget_all(void);                                   // host_did is empty again
void host_settle(void);                                       // returns once all that was asked is answered. Not with the lock
extern bool host_television;                                  // there is one to play a video on
