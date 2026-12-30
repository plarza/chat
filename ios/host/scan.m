// The camera, for a QR code: another device shows one to be verified with. Over the whole screen, for as long as it takes to find one.
#import "here.h"
#include "qr_read.h"
#import <AVFoundation/AVFoundation.h>
#import <CoreImage/CoreImage.h>

typedef void (*Got)(void *of, const void *bytes, size_t length);

@interface Eye_ : UIView
@end
@implementation Eye_
+ (Class)layerClass { return AVCaptureVideoPreviewLayer.class; }
@end

@interface Scan_ : UIViewController <AVCaptureMetadataOutputObjectsDelegate>
@property(nonatomic) Got got;
@property(nonatomic) void *of;
@end
@implementation Scan_ {
  AVCaptureSession *_session;
  dispatch_queue_t _camera;                                   // starting it takes a while
  CAShapeLayer *_frame;
  UILabel *_hint;
  bool _over;
}

- (void)ends:(NSData *)found {                                // once
  if (_over) return;
  _over = true;
  AVCaptureSession *s = _session;
  if (_camera) dispatch_async(_camera, ^{ [s stopRunning]; });
  Got got = self.got;
  void *of = self.of;
  [self dismissViewControllerAnimated:YES completion:nil];
  with_lock(^{
    if (found) az_felt(AZ_DONE);
    got(of, found.bytes, found.length);
  });
}

- (bool)begin {
  AVCaptureDevice *eye = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
  AVCaptureDeviceInput *in = eye ? [AVCaptureDeviceInput deviceInputWithDevice:eye error:NULL] : nil;
  AVCaptureMetadataOutput *out = [AVCaptureMetadataOutput new];
  _session = [AVCaptureSession new];
  if (!in || ![_session canAddInput:in] || ![_session canAddOutput:out]) return false;
  [_session addInput:in];
  [_session addOutput:out];
  if (![out.availableMetadataObjectTypes containsObject:AVMetadataObjectTypeQRCode]) return false;
  [out setMetadataObjectsDelegate:self queue:dispatch_get_main_queue()];
  out.metadataObjectTypes = @[AVMetadataObjectTypeQRCode];
  // A code on a screen beside the phone is near: far off is not looked for first.
  if ([eye lockForConfiguration:NULL]) {
    if (eye.autoFocusRangeRestrictionSupported) eye.autoFocusRangeRestriction = AVCaptureAutoFocusRangeRestrictionNear;
    [eye unlockForConfiguration];
  }
  ((AVCaptureVideoPreviewLayer *)self.view.layer).session = _session;
  ((AVCaptureVideoPreviewLayer *)self.view.layer).videoGravity = AVLayerVideoGravityResizeAspectFill;
  _camera = dispatch_queue_create("camera", DISPATCH_QUEUE_SERIAL);
  AVCaptureSession *s = _session;
  dispatch_async(_camera, ^{ [s startRunning]; });
  return true;
}

- (void)loadView { self.view = [Eye_ new]; }
- (void)viewDidLoad {
  [super viewDidLoad];
  self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;   // it lies over a picture
  self.view.backgroundColor = UIColor.blackColor;
  _frame = [CAShapeLayer layer];
  _frame.fillColor = nil;
  _frame.strokeColor = UIColor.whiteColor.CGColor;
  _frame.lineWidth = 4;
  _frame.lineCap = kCALineCapRound;
  [self.view.layer addSublayer:_frame];

  _hint = [UILabel new];
  _hint.text = @"Point the camera at the code on your other device";
  _hint.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
  _hint.adjustsFontForContentSizeCategory = YES;
  _hint.textColor = UIColor.whiteColor;
  _hint.textAlignment = NSTextAlignmentCenter;
  _hint.numberOfLines = 0;
  _hint.layer.shadowOpacity = .5;
  _hint.layer.shadowOffset = CGSizeZero;
  _hint.layer.shadowRadius = 8;

  UIButtonConfiguration *look = [UIButtonConfiguration glassButtonConfiguration];
  look.image = [UIImage systemImageNamed:@"xmark"];
  look.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
  __weak Scan_ *me = self;
  UIButton *close = [UIButton buttonWithConfiguration:look primaryAction:[UIAction actionWithHandler:^(UIAction *a) { [me ends:nil]; }]];
  close.accessibilityLabel = @"Close";
  for (UIView *v in @[_hint, close]) v.translatesAutoresizingMaskIntoConstraints = NO, [self.view addSubview:v];
  UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
  [NSLayoutConstraint activateConstraints:@[
    [close.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:16], [close.topAnchor constraintEqualToAnchor:safe.topAnchor constant:4],
    [close.widthAnchor constraintEqualToConstant:44], [close.heightAnchor constraintEqualToConstant:44],
    [_hint.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:32], [_hint.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-32],
    [_hint.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:-32],
  ]];
}
// Four corners in the middle of the screen: where to hold it. It is found anywhere.
- (void)viewDidLayoutSubviews {
  [super viewDidLayoutSubviews];
  CGSize s = self.view.bounds.size;
  CGFloat side = MIN(s.width, s.height) * .64, x = (s.width - side) / 2, y = (s.height - side) / 2, r = 26, arm = 40;
  CGMutablePathRef p = CGPathCreateMutable();
  for (int i = 0; i < 4; i++) {
    CGAffineTransform t = CGAffineTransformMake(i & 1 ? -1 : 1, 0, 0, i & 2 ? -1 : 1, i & 1 ? x + side : x, i & 2 ? y + side : y);
    CGPathMoveToPoint(p, &t, 0, arm);
    CGPathAddArcToPoint(p, &t, 0, 0, r, 0, r);
    CGPathAddLineToPoint(p, &t, arm, 0);
  }
  _frame.path = p;
  CGPathRelease(p);
}
- (BOOL)accessibilityPerformEscape {
  [self ends:nil];
  return YES;
}
- (void)viewDidAppear:(BOOL)animated {
  [super viewDidAppear:animated];
  UIAccessibilityPostNotification(UIAccessibilityScreenChangedNotification, _hint);
}

- (void)captureOutput:(AVCaptureOutput *)o didOutputMetadataObjects:(NSArray<AVMetadataObject *> *)all fromConnection:(AVCaptureConnection *)c {
  for (AVMetadataObject *one in all) {
    if (![one isKindOfClass:AVMetadataMachineReadableCodeObject.class]) continue;
    AVMetadataMachineReadableCodeObject *code = (id)one;
    if (![code.descriptor isKindOfClass:CIQRCodeDescriptor.class]) continue;
    CIQRCodeDescriptor *d = (id)code.descriptor;
    uint8_t bytes[4096];                                      // the largest there is holds 2953
    size_t n = qr_read(d.errorCorrectedPayload.bytes, d.errorCorrectedPayload.length, (int)d.symbolVersion, bytes, sizeof bytes);
    if (n) return [self ends:[NSData dataWithBytes:bytes length:n]];
  }
}
@end

void host_scan(Got got, void *of) {
  void (^no)(const char *) = ^(const char *why) {
    with_lock(^{
      say_problem(why);
      got(of, NULL, 0);
    });
  };
  [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo completionHandler:^(BOOL may) {
    on_main(^{
      if (!may) return no("Allow Chat to use the camera in Settings");
      Scan_ *v = [Scan_ new];
      v.got = got, v.of = of;
      v.modalPresentationStyle = UIModalPresentationFullScreen;
      [v loadViewIfNeeded];
      if (![v begin]) return no("There is no camera to use");
      app_present(v);
    });
  }];
}
