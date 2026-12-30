// Chat in the share sheet, and the chats it suggests there: leaves what is shared for the app and opens that, where it stands in the message, ready to be written with
// and sent. It never opens the store.
#import "inbox.h"
#import <Intents/Intents.h>
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

@interface ShareController : UIViewController
@end

@implementation ShareController {
  bool _begun, _over;
  Shared *_shared;
  NSArray<NSItemProvider *> *_all;
  NSUInteger _at;
  NSMutableArray<NSString *> *_words, *_files;
  UIProgressView *_bar;
}

- (void)viewDidLoad {
  [super viewDidLoad];
  self.view.backgroundColor = UIColor.systemBackgroundColor;
  // Mostly the app is there before anything could be seen here. A video that has yet to come from iCloud is worth saying how far it is.
  _bar = [[UIProgressView alloc] initWithProgressViewStyle:UIProgressViewStyleDefault];
  _bar.alpha = 0;
  _bar.translatesAutoresizingMaskIntoConstraints = NO;
  _bar.accessibilityLabel = @"Getting what you shared";
  [self.view addSubview:_bar];
  [NSLayoutConstraint activateConstraints:@[
    [_bar.centerYAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.centerYAnchor],
    [_bar.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:64], [_bar.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-64],
  ]];
}

- (void)viewDidAppear:(BOOL)animated {
  [super viewDidAppear:animated];
  if (_begun) return;
  _begun = true;
  __weak ShareController *me = self;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 512 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ [me slow]; });
  NSMutableArray *all = [NSMutableArray array];
  for (NSExtensionItem *i in self.extensionContext.inputItems) [all addObjectsFromArray:i.attachments ?: @[]];
  _all = all;
  _words = [NSMutableArray array], _files = [NSMutableArray array];
  _shared = [Shared new];
  INIntent *i = self.extensionContext.intent;
  if ([i isKindOfClass:INSendMessageIntent.class]) _shared.room = ((INSendMessageIntent *)i).conversationIdentifier;
  _shared.date = NSDate.date;
  _shared.folder = inbox_folder();
  if (_shared.folder) [self next];
  else [self broken];
}
- (void)slow {
  if (!_over) [UIView animateWithDuration:.25 animations:^{ self->_bar.alpha = 1; }];
}

// ---- one after the other: an extension has little memory

- (void)next {                                                // on the main thread
  if (_at == _all.count) return [self hand];
  NSItemProvider *p = _all[_at++];
  bool file = [p hasItemConformingToTypeIdentifier:UTTypeFileURL.identifier];
  // A link or plain text goes into the message; anything else is a file.
  if ([p hasItemConformingToTypeIdentifier:UTTypeURL.identifier] && !file && ![p hasItemConformingToTypeIdentifier:UTTypeImage.identifier] && ![p hasItemConformingToTypeIdentifier:UTTypeMovie.identifier]) {
    [p loadObjectOfClass:NSURL.class completionHandler:^(NSURL *url, NSError *error) { [self say:url.absoluteString]; }];
  } else if ([p canLoadObjectOfClass:NSString.class] && !p.suggestedName && !file) {
    [p loadObjectOfClass:NSString.class completionHandler:^(NSString *text, NSError *error) { [self say:text]; }];
  } else [self take:p];
}
- (void)say:(NSString *)text {                                // from any thread
  dispatch_async(dispatch_get_main_queue(), ^{
    if (!text) return [self broken];
    [self->_words addObject:text];
    [self next];
  });
}
- (void)took:(NSString *)name {
  dispatch_async(dispatch_get_main_queue(), ^{
    if (!name) return [self broken];
    [self->_files addObject:name];
    [self next];
  });
}

// Moved into the folder, never read into memory.
- (void)take:(NSItemProvider *)p {
  NSArray<NSString *> *types = p.registeredTypeIdentifiers;
  NSString *type = types.firstObject ?: UTTypeData.identifier;
  for (NSString *t in types) {                                // the file's own type, rather than the link to it that some apps list first
    UTType *u = [UTType typeWithIdentifier:t];
    if ([u conformsToType:UTTypeData] && ![u conformsToType:UTTypeURL]) {
      type = t;
      break;
    }
  }
  NSUInteger number = _files.count + 1;                       // two can have the same name
  NSURL *folder = _shared.folder;
  _bar.observedProgress = [p loadFileRepresentationForTypeIdentifier:type completionHandler:^(NSURL *file, NSError *error) {
    if (!file) return [self draw:p number:number];
    NSString *name = p.suggestedName ?: file.lastPathComponent;
    if (!name.pathExtension.length && file.pathExtension.length) name = [name stringByAppendingPathExtension:file.pathExtension];
    name = [NSString stringWithFormat:@"%lu-%@", (unsigned long)number, [name stringByReplacingOccurrencesOfString:@"/" withString:@"-"]];
    NSURL *to = [folder URLByAppendingPathComponent:name];
    NSFileManager *m = NSFileManager.defaultManager;
    if ([m moveItemAtURL:file toURL:to error:NULL] || [m copyItemAtURL:file toURL:to error:NULL]) [self took:name];
    else [self draw:p number:number];
  }];
}
// A screenshot that wasn't saved yet is only an image in memory, with no file behind it.
- (void)draw:(NSItemProvider *)p number:(NSUInteger)number {
  if (![p canLoadObjectOfClass:UIImage.class]) return [self took:nil];
  NSURL *folder = _shared.folder;
  [p loadObjectOfClass:UIImage.class completionHandler:^(UIImage *image, NSError *error) {
    NSString *name = [NSString stringWithFormat:@"%lu-photo.png", (unsigned long)number];
    NSData *png = image ? UIImagePNGRepresentation(image) : nil;
    [self took:[png writeToURL:[folder URLByAppendingPathComponent:name] options:0 error:NULL] ? name : nil];
  }];
}

// ---- over to the app

- (void)hand {
  _shared.text = [_words componentsJoinedByString:@"\n"];
  _shared.files = _files;
  if ((!_shared.text.length && !_files.count) || !inbox_finish(_shared)) return [self broken];
  // Extensions have no call for it: the app they run in is up the responder chain. If it can't be opened from here, what is shared waits for it.
  UIResponder *r = self;
  while (r && ![r isKindOfClass:UIApplication.class]) r = r.nextResponder;
  if (!r) return [self fail:@"Open Chat to finish sending."];
  [(UIApplication *)r openURL:INBOX options:@{} completionHandler:^(BOOL ok) {
    if (!ok) return [self fail:@"Open Chat to finish sending."];
    self->_over = true;
    [self.extensionContext completeRequestReturningItems:nil completionHandler:nil];
  }];
}
- (void)broken {
  if (_shared.folder) [NSFileManager.defaultManager removeItemAtURL:_shared.folder error:NULL];
  [self fail:@"Chat couldn’t read what you shared."];
}
- (void)fail:(NSString *)what {
  _over = true;
  _bar.hidden = YES;
  UIAlertController *a = [UIAlertController alertControllerWithTitle:nil message:what preferredStyle:UIAlertControllerStyleAlert];
  [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) { [self.extensionContext completeRequestReturningItems:nil completionHandler:nil]; }]];
  [self presentViewController:a animated:YES completion:nil];
}
@end
