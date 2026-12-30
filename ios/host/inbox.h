// What the share sheet hands to the app, through the app group's container: the extension leaves a folder there, the files and then share.json, and the app takes it
// into a message and deletes it. share.json is {"room":…,"text":…,"files":[…],"date":seconds since 2001}, as Swift's JSONEncoder wrote it; without a room when it was
// shared to Chat itself, and the app asks which.
#pragma once
#import <Foundation/Foundation.h>

@interface Shared : NSObject
@property(nonatomic, copy) NSString *room, *text;
@property(nonatomic, copy) NSArray<NSString *> *files;        // their names in the folder, "1-name", in order: two can have the same one
@property(nonatomic, strong) NSDate *date;
@property(nonatomic, strong) NSURL *folder;
@end

#define INBOX [NSURL URLWithString:@"network-aza-chat://share"]   // opens the app on what was shared

NSURL *inbox_folder(void);                                    // a new one; nil: there is nowhere to
bool inbox_finish(Shared *s);                                 // last of all: a folder without share.json isn't finished
NSArray<Shared *> *inbox_waiting(void);                       // oldest first. After an hour it is dropped: turning up in a message that late would be a surprise
NSArray<Shared *> *inbox_new(void);                           // of those, what wasn't given out yet since the app was started
void inbox_back(Shared *s);                                   // nobody could take it: it is new again
void inbox_done(Shared *s);                                   // it is where it belongs
NSString *inbox_name(NSString *kept);                         // without its number
void inbox_discard(void);
extern NSURL *inbox_root;                                     // for tests: elsewhere than in the app group
