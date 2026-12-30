// Photos, files and the camera. What is picked is moved to a folder of ours, never read: a video can be larger than the memory there is.
#import "here.h"
#define Rect AzRect
#include "photo.h"
#undef Rect
#import <AVFoundation/AVFoundation.h>
#import <ImageIO/ImageIO.h>
#import <Photos/Photos.h>
#import <PhotosUI/PhotosUI.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <objc/runtime.h>

typedef void (*Each)(void *of, const char *path, const char *name, bool last);

// Several that are read at once are given on in the order they were picked in, each as soon as those before it are there.
@interface Picked_ : NSObject
@property(nonatomic) Each each;
@property(nonatomic) void *of;
@property(nonatomic) NSUInteger next;
@property(nonatomic, strong) NSMutableArray *files, *names;   // a file: NSURL, @"" one that can't be read, NSNull still on its way
@end
@implementation Picked_
- (instancetype)initWithCount:(NSUInteger)n each:(Each)each of:(void *)of {
  if (!(self = [super init])) return nil;
  _each = each, _of = of;
  _files = [NSMutableArray array], _names = [NSMutableArray array];
  for (NSUInteger i = 0; i < n; i++) [_files addObject:NSNull.null], [_names addObject:@""];
  return self;
}
- (void)have:(NSURL *)file called:(NSString *)name at:(NSUInteger)i {   // from any thread
  with_lock(^{
    self.files[i] = file ?: (id) @"";
    self.names[i] = name;
    for (; self.next < self.files.count && self.files[self.next] != NSNull.null; self.next++) {
      id f = self.files[self.next];
      self.each(self.of, [f isKindOfClass:NSURL.class] ? [f fileSystemRepresentation] : NULL, [self.names[self.next] UTF8String], self.next + 1 == self.files.count);
    }
  });
}
@end
static void none(Each each, void *of) { with_lock(^{ each(of, NULL, NULL, true); }); }   // given up: neither a file nor a name

// Whoever waits for a picker. It is answered once, also when the picker is only pulled down, which not every one of them says itself.
@interface Hand_ : NSObject <UIAdaptivePresentationControllerDelegate>
@property(nonatomic) Each each;
@property(nonatomic) void *of;
@property(nonatomic) bool over;
@end
@implementation Hand_
- (bool)first {
  bool was = self.over;
  self.over = true;
  return !was;
}
- (void)presentationControllerDidDismiss:(UIPresentationController *)c {
  if ([self first]) none(self.each, self.of);
}
@end
static void show(UIViewController *v, Hand_ *d, Each each, void *of) {
  d.each = each, d.of = of;
  objc_setAssociatedObject(v, "hand", d, OBJC_ASSOCIATION_RETAIN);   // for as long as it is there
  v.presentationController.delegate = d;
  app_present(v);
}

// ---- the photo library, as the system shows it: it needs no right to it

static NSString *type_in(NSItemProvider *p) {
  UTType *any = [p hasItemConformingToTypeIdentifier:UTTypeMovie.identifier] ? UTTypeMovie : UTTypeImage;
  for (NSString *t in p.registeredTypeIdentifiers) if ([[UTType typeWithIdentifier:t] conformsToType:any]) return t;
  return any.identifier;
}
static NSString *with_kind(NSString *name, NSString *kind) { return !name.pathExtension.length && kind.length ? [name stringByAppendingPathExtension:kind] : name; }

@interface Photos_ : Hand_ <PHPickerViewControllerDelegate>
@end
@implementation Photos_
- (void)picker:(PHPickerViewController *)v didFinishPicking:(NSArray<PHPickerResult *> *)all {
  if (![self first]) return;
  [v dismissViewControllerAnimated:YES completion:nil];
  if (!all.count) return none(self.each, self.of);
  Picked_ *picked = [[Picked_ alloc] initWithCount:all.count each:self.each of:self.of];
  [all enumerateObjectsUsingBlock:^(PHPickerResult *r, NSUInteger i, BOOL *stop) {
    NSItemProvider *p = r.itemProvider;
    NSString *type = type_in(p), *kind = [UTType typeWithIdentifier:type].preferredFilenameExtension;
    NSString *plain = p.suggestedName ?: [p hasItemConformingToTypeIdentifier:UTTypeMovie.identifier] ? @"video" : @"photo";
    [p loadFileRepresentationForTypeIdentifier:type completionHandler:^(NSURL *file, NSError *error) {   // it is there until this returns
      NSString *name = with_kind(plain, file.pathExtension.length ? file.pathExtension : kind);
      [picked have:file ? own(file, name) : nil called:name at:i];
    }];
  }];
}
@end

static void photos(int most, PHPickerFilter *filter, Each each, void *of) {
  on_main(^{
    PHPickerConfiguration *c = [PHPickerConfiguration new];
    c.selectionLimit = most;
    c.filter = filter;
    c.selection = PHPickerConfigurationSelectionOrdered;
    c.preferredAssetRepresentationMode = PHPickerConfigurationAssetRepresentationModeCurrent;   // as it is: nothing is made anew, and nobody waits for it
    PHPickerViewController *v = [[PHPickerViewController alloc] initWithConfiguration:c];
    Photos_ *d = [Photos_ new];
    v.delegate = d;
    show(v, d, each, of);
  });
}
void host_pick_photos(int most, Each each, void *of) { photos(most, [PHPickerFilter anyFilterMatchingSubfilters:@[PHPickerFilter.imagesFilter, PHPickerFilter.videosFilter]], each, of); }

typedef struct { void (*got)(void *, const char *); void *of; } One;
static void one_picked(void *of, const char *path, const char *name, bool last) {
  One *o = of;
  if (!path && name) say_problem("Couldn’t read that photo");
  o->got(o->of, path);
  free(o);
}
void host_pick_picture(void (*got)(void *, const char *), void *of) {
  One *o = malloc(sizeof *o);
  *o = (One){got, of};
  photos(1, PHPickerFilter.imagesFilter, one_picked, o);
}

// ---- files

@interface Files_ : Hand_ <UIDocumentPickerDelegate>
@end
@implementation Files_
- (void)documentPicker:(UIDocumentPickerViewController *)v didPickDocumentsAtURLs:(NSArray<NSURL *> *)all {
  if (![self first]) return;
  if (!all.count) return none(self.each, self.of);
  Picked_ *picked = [[Picked_ alloc] initWithCount:all.count each:self.each of:self.of];
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    [all enumerateObjectsUsingBlock:^(NSURL *f, NSUInteger i, BOOL *stop) { [picked have:own(f, f.lastPathComponent) called:f.lastPathComponent at:i]; }];
  });
}
- (void)documentPickerWasCancelled:(UIDocumentPickerViewController *)v {
  if ([self first]) none(self.each, self.of);
}
@end
void host_pick_files(Each each, void *of) {
  on_main(^{
    UIDocumentPickerViewController *v = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[UTTypeItem] asCopy:YES];   // copies are ours to move
    v.allowsMultipleSelection = YES;
    Files_ *d = [Files_ new];
    v.delegate = d;
    show(v, d, each, of);
  });
}

// ---- the last photos

static int may_read(PHAuthorizationStatus s) { return s == PHAuthorizationStatusNotDetermined ? -1 : s == PHAuthorizationStatusAuthorized || s == PHAuthorizationStatusLimited; }

void host_recent_photos(int most, void (*got)(void *, const char *const *, int), void *of) {
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    int may = may_read([PHPhotoLibrary authorizationStatusForAccessLevel:PHAccessLevelReadWrite]);
    if (may <= 0) return with_lock(^{ got(of, NULL, may); });
    PHFetchOptions *o = [PHFetchOptions new];
    o.sortDescriptors = @[[NSSortDescriptor sortDescriptorWithKey:@"creationDate" ascending:NO]];
    o.predicate = [NSPredicate predicateWithFormat:@"mediaType = %d OR mediaType = %d", PHAssetMediaTypeImage, PHAssetMediaTypeVideo];
    o.fetchLimit = (NSUInteger)most;
    PHFetchResult<PHAsset *> *all = [PHAsset fetchAssetsWithOptions:o];
    const char **ids = calloc(all.count + 1, sizeof *ids);
    NSMutableArray<NSString *> *names = [NSMutableArray array];
    for (PHAsset *a in all) ids[names.count] = a.localIdentifier.UTF8String, [names addObject:a.localIdentifier];
    with_lock(^{ got(of, ids, (int)names.count); });
    free(ids);
  });
}
void host_ask_photos(void (*may)(void *, bool), void *of) {
  [PHPhotoLibrary requestAuthorizationForAccessLevel:PHAccessLevelReadWrite handler:^(PHAuthorizationStatus s) { with_lock(^{ may(of, may_read(s) > 0); }); }];
}

void host_take_recent(const char *id, void (*got)(void *, const char *, const char *), void *of) {
  NSString *which = words(id) ?: @"";
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    PHAsset *a = [PHAsset fetchAssetsWithLocalIdentifiers:@[which] options:nil].firstObject;
    bool video = a.mediaType == PHAssetMediaTypeVideo;
    PHAssetResource *whole = nil, *edited = nil;
    for (PHAssetResource *r in a ? [PHAssetResource assetResourcesForAsset:a] : @[]) {
      if (r.type == (video ? PHAssetResourceTypeVideo : PHAssetResourceTypePhoto)) whole = r;
      if (r.type == (video ? PHAssetResourceTypeFullSizeVideo : PHAssetResourceTypeFullSizePhoto)) edited = r;   // called FullSizeRender, all of them
    }
    PHAssetResource *r = edited ?: whole;
    NSString *kind = [UTType typeWithIdentifier:r.uniformTypeIdentifier ?: @""].preferredFilenameExtension ?: r.filename.pathExtension;
    NSString *name = whole && !edited ? whole.filename : with_kind(whole.filename.stringByDeletingPathExtension ?: (video ? @"video" : @"photo"), kind);
    NSURL *to = r ? own_place(name) : nil;
    if (!to) return with_lock(^{ got(of, NULL, name.UTF8String); });
    PHAssetResourceRequestOptions *o = [PHAssetResourceRequestOptions new];
    o.networkAccessAllowed = YES;                             // it may only be in iCloud
    [PHAssetResourceManager.defaultManager writeDataForAssetResource:r toFile:to options:o completionHandler:^(NSError *error) {
      with_lock(^{ got(of, error ? NULL : to.fileSystemRepresentation, name.UTF8String); });
    }];
  });
}

// ---- the camera

@interface Camera_ : NSObject <UIImagePickerControllerDelegate, UINavigationControllerDelegate>
@property(nonatomic) void (*got)(void *, const char *, const char *);
@property(nonatomic) void *of;
@end
@implementation Camera_
- (void)have:(NSURL *)file { with_lock(^{ self.got(self.of, file.fileSystemRepresentation, file.lastPathComponent.UTF8String); }); }
- (void)imagePickerController:(UIImagePickerController *)v didFinishPickingMediaWithInfo:(NSDictionary<UIImagePickerControllerInfoKey, id> *)info {
  [v dismissViewControllerAnimated:YES completion:nil];
  NSURL *film = info[UIImagePickerControllerMediaURL];
  UIImage *shot = info[UIImagePickerControllerOriginalImage];
  NSDictionary *about = info[UIImagePickerControllerMediaMetadata];
  NSDateFormatter *f = [NSDateFormatter new];
  f.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
  f.dateFormat = @"yyyyMMdd_HHmmss";
  NSString *name = [(film ? @"VID_" : @"IMG_") stringByAppendingString:[f stringFromDate:NSDate.date]];
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    if (film) return [self have:own(film, with_kind(name, film.pathExtension))];
    NSURL *to = shot.CGImage ? own_place([name stringByAppendingPathExtension:@"heic"]) : nil;
    CGImageDestinationRef d = to ? CGImageDestinationCreateWithURL((__bridge CFURLRef)to, (__bridge CFStringRef)UTTypeHEIC.identifier, 1, NULL) : NULL;
    if (!d) return [self have:nil];
    NSMutableDictionary *how = [NSMutableDictionary dictionaryWithDictionary:about ?: @{}];   // when and with what, and which way up; where, it doesn't know
    how[(__bridge id)kCGImageDestinationLossyCompressionQuality] = @.9;
    CGImageDestinationAddImage(d, shot.CGImage, (__bridge CFDictionaryRef)how);
    bool ok = CGImageDestinationFinalize(d);
    CFRelease(d);
    [self have:ok ? to : nil];
  });
}
- (void)imagePickerControllerDidCancel:(UIImagePickerController *)v {
  [v dismissViewControllerAnimated:YES completion:nil];
  with_lock(^{ self.got(self.of, NULL, NULL); });
}
@end
void host_camera(void (*got)(void *, const char *, const char *), void *of) {
  on_main(^{
    AVAuthorizationStatus may = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
    if (may == AVAuthorizationStatusDenied || may == AVAuthorizationStatusRestricted || ![UIImagePickerController isSourceTypeAvailable:UIImagePickerControllerSourceTypeCamera]) {
      return with_lock(^{
        say_problem(may == AVAuthorizationStatusDenied ? "Allow Chat to use the camera in Settings" : "There is no camera to use");
        got(of, NULL, NULL);
      });
    }
    UIImagePickerController *v = [UIImagePickerController new];
    v.sourceType = UIImagePickerControllerSourceTypeCamera;
    v.mediaTypes = @[UTTypeImage.identifier, UTTypeMovie.identifier];
    v.videoQuality = UIImagePickerControllerQualityTypeHigh;
    v.modalPresentationStyle = UIModalPresentationFullScreen;
    Camera_ *d = [Camera_ new];
    d.got = got, d.of = of;
    v.delegate = d;
    objc_setAssociatedObject(v, "delegate", d, OBJC_ASSOCIATION_RETAIN);
    app_present(v);
  });
}
