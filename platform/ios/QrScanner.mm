// SPDX-License-Identifier: GPL-3.0-or-later
#include "platform/AudioPlatform.h"
#import <AVFoundation/AVFoundation.h>
#import <UIKit/UIKit.h>

// Full-screen QR scanner for the code shown by the PC. Frames are only examined for QR codes; nothing is
// recorded, stored or sent.
@interface AwScanner : UIViewController <AVCaptureMetadataOutputObjectsDelegate>
@property(nonatomic, copy) void (^found)(NSString*);
@end
@implementation AwScanner {
    AVCaptureSession* _session;
    AVCaptureDevice* _camera;
    AVCaptureVideoPreviewLayer* _preview;
    CAShapeLayer* _shade;
    CAShapeLayer* _corners;
    dispatch_queue_t _queue;
    UILabel *_heading, *_hint;
    UIButton *_close, *_torch, *_settings;
    BOOL _done;
}
- (UIStatusBarStyle)preferredStatusBarStyle {
    return UIStatusBarStyleLightContent;
}
- (UIButton*)roundButton:(NSString*)symbol label:(NSString*)label action:(SEL)action {
    UIButton* b = [UIButton buttonWithType:UIButtonTypeSystem];
    UIImageSymbolConfiguration* size =
        [UIImageSymbolConfiguration configurationWithPointSize:19 weight:UIImageSymbolWeightSemibold];
    [b setImage:[UIImage systemImageNamed:symbol withConfiguration:size] forState:UIControlStateNormal];
    b.tintColor = UIColor.whiteColor;
    b.backgroundColor = [UIColor colorWithWhite:0.15 alpha:0.75];
    b.layer.cornerRadius = 24;
    b.accessibilityLabel = label;
    [b addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:b];
    return b;
}
- (UILabel*)labelWithFont:(UIFont*)font {
    UILabel* l = [UILabel new];
    l.font = font;
    l.textColor = UIColor.whiteColor;
    l.textAlignment = NSTextAlignmentCenter;
    l.numberOfLines = 0;
    [self.view addSubview:l];
    return l;
}
- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    _queue = dispatch_queue_create("ai.rlab.audiowire.scanner", DISPATCH_QUEUE_SERIAL);
    _shade = [CAShapeLayer layer];
    _shade.fillRule = kCAFillRuleEvenOdd;
    _shade.fillColor = [UIColor colorWithWhite:0 alpha:0.55].CGColor;
    [self.view.layer addSublayer:_shade];
    _corners = [CAShapeLayer layer];
    _corners.fillColor = UIColor.clearColor.CGColor;
    _corners.strokeColor = [UIColor colorWithRed:0.37 green:0.88 blue:0.72 alpha:1].CGColor;
    _corners.lineWidth = 5;
    _corners.lineCap = kCALineCapRound;
    [self.view.layer addSublayer:_corners];
    _heading = [self labelWithFont:[UIFont systemFontOfSize:24 weight:UIFontWeightBold]];
    _heading.text = @"Scan the code on your PC";
    _hint = [self labelWithFont:[UIFont systemFontOfSize:16]];
    _hint.text = @"Open AudioWire on your PC and point your iPhone at the QR code.";
    _close = [self roundButton:@"xmark" label:@"Close" action:@selector(closeTapped)];
    _torch = [self roundButton:@"flashlight.off.fill" label:@"Flashlight" action:@selector(torchTapped)];
    _torch.hidden = YES;
    _settings = [UIButton buttonWithType:UIButtonTypeSystem];
    [_settings setTitle:@"Open iPhone Settings" forState:UIControlStateNormal];
    [_settings setTitleColor:UIColor.blackColor forState:UIControlStateNormal];
    _settings.titleLabel.font = [UIFont systemFontOfSize:17 weight:UIFontWeightSemibold];
    _settings.backgroundColor = [UIColor colorWithRed:0.37 green:0.88 blue:0.72 alpha:1];
    _settings.layer.cornerRadius = 16;
    _settings.hidden = YES;
    [_settings addTarget:self
                  action:@selector(settingsTapped)
        forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:_settings];

    switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo]) {
    case AVAuthorizationStatusAuthorized:
        [self startCamera];
        break;
    case AVAuthorizationStatusNotDetermined: {
        __weak AwScanner* weak = self;
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo
                                 completionHandler:^(BOOL granted) {
                                   dispatch_async(dispatch_get_main_queue(), ^{
                                     if (granted)
                                         [weak startCamera];
                                     else
                                         [weak showDenied];
                                   });
                                 }];
        break;
    }
    default:
        [self showDenied];
    }
}
- (void)showDenied {
    _heading.text = @"Camera access is off";
    _hint.text = @"Allow the camera for AudioWire in iPhone Settings, or close this and type the code instead.";
    _settings.hidden = NO;
    [self.view setNeedsLayout];
}
- (void)showUnavailable {
    _heading.text = @"The camera isn't available";
    _hint.text = @"Close this and type the code shown on your PC instead.";
    [self.view setNeedsLayout];
}
- (void)startCamera {
    _camera = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
    AVCaptureDeviceInput* input = _camera ? [AVCaptureDeviceInput deviceInputWithDevice:_camera
                                                                                  error:nil]
                                          : nil;
    AVCaptureSession* session = [AVCaptureSession new];
    // AudioWire owns the audio session; scanning must not interrupt sound or the microphone.
    session.automaticallyConfiguresApplicationAudioSession = NO;
    AVCaptureMetadataOutput* output = [AVCaptureMetadataOutput new];
    if (!input || ![session canAddInput:input] || ![session canAddOutput:output]) {
        [self showUnavailable];
        return;
    }
    [session addInput:input];
    [session addOutput:output];
    if (![output.availableMetadataObjectTypes containsObject:AVMetadataObjectTypeQRCode]) {
        [self showUnavailable];
        return;
    }
    [output setMetadataObjectsDelegate:self queue:dispatch_get_main_queue()];
    output.metadataObjectTypes = @[ AVMetadataObjectTypeQRCode ];
    _session = session;
    _preview = [AVCaptureVideoPreviewLayer layerWithSession:session];
    _preview.videoGravity = AVLayerVideoGravityResizeAspectFill;
    [self.view.layer insertSublayer:_preview atIndex:0];
    _torch.hidden = !_camera.hasTorch;
    [self.view setNeedsLayout];
    dispatch_async(_queue, ^{
      [session startRunning];
    });
}
- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    const CGRect bounds = self.view.bounds;
    const UIEdgeInsets safe = self.view.safeAreaInsets;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _preview.frame = bounds;
    const CGFloat side = MIN(280, MIN(bounds.size.width - 80, bounds.size.height - 320));
    const CGRect hole = CGRectMake(CGRectGetMidX(bounds) - side / 2, CGRectGetMidY(bounds) - side / 2, side, side);
    UIBezierPath* shade = [UIBezierPath bezierPathWithRect:bounds];
    [shade appendPath:[UIBezierPath bezierPathWithRoundedRect:hole cornerRadius:28]];
    _shade.frame = bounds;
    _shade.path = shade.CGPath;
    _shade.hidden = _session == nil;
    UIBezierPath* corners = [UIBezierPath bezierPath];
    const CGFloat r = 28, arm = 26;
    for (int i = 0; i < 4; ++i) {
        const CGFloat x = i == 0 || i == 3 ? CGRectGetMinX(hole) : CGRectGetMaxX(hole),
                      y = i < 2 ? CGRectGetMinY(hole) : CGRectGetMaxY(hole), dx = i == 0 || i == 3 ? 1 : -1,
                      dy = i < 2 ? 1 : -1;
        [corners moveToPoint:CGPointMake(x, y + dy * (r + arm))];
        [corners addLineToPoint:CGPointMake(x, y + dy * r)];
        [corners addQuadCurveToPoint:CGPointMake(x + dx * r, y) controlPoint:CGPointMake(x, y)];
        [corners addLineToPoint:CGPointMake(x + dx * (r + arm), y)];
    }
    _corners.frame = bounds;
    _corners.path = corners.CGPath;
    _corners.hidden = _session == nil;
    [CATransaction commit];
    const CGFloat width = MIN(bounds.size.width - 48, 420), left = CGRectGetMidX(bounds) - width / 2;
    _close.frame = CGRectMake(safe.left + 20, safe.top + 12, 48, 48);
    _torch.frame = CGRectMake(bounds.size.width - safe.right - 68, safe.top + 12, 48, 48);
    const CGSize heading = [_heading sizeThatFits:CGSizeMake(width, CGFLOAT_MAX)];
    const CGFloat headingY = MAX(safe.top + 72, CGRectGetMinY(hole) - heading.height - 32);
    _heading.frame = CGRectMake(left, headingY, width, heading.height);
    const CGSize hint = [_hint sizeThatFits:CGSizeMake(width, CGFLOAT_MAX)];
    const CGFloat hintY = _session ? CGRectGetMaxY(hole) + 32 : CGRectGetMaxY(_heading.frame) + 14;
    _hint.frame = CGRectMake(left, hintY, width, hint.height);
    _settings.frame = CGRectMake(left, CGRectGetMaxY(_hint.frame) + 28, width, 54);
}
- (UIInterfaceOrientationMask)supportedInterfaceOrientations {
    return UIInterfaceOrientationMaskPortrait;
}
- (void)captureOutput:(AVCaptureOutput*)output
    didOutputMetadataObjects:(NSArray<__kindof AVMetadataObject*>*)objects
              fromConnection:(AVCaptureConnection*)connection {
    for (AVMetadataObject* object in objects) {
        if (_done || ![object isKindOfClass:[AVMetadataMachineReadableCodeObject class]])
            continue;
        NSString* value = ((AVMetadataMachineReadableCodeObject*)object).stringValue;
        if (![value.lowercaseString hasPrefix:@"audiowire://pair?"]) {
            if (value)
                _hint.text = @"That isn't an AudioWire code. Use the one in the AudioWire window on your PC.";
            [self.view setNeedsLayout];
            continue;
        }
        _done = YES;
        [[UINotificationFeedbackGenerator new] notificationOccurred:UINotificationFeedbackTypeSuccess];
        void (^found)(NSString*) = _found;
        [self dismissViewControllerAnimated:YES
                                 completion:^{
                                   if (found)
                                       found(value);
                                 }];
        return;
    }
}
- (void)viewDidDisappear:(BOOL)animated {
    [super viewDidDisappear:animated];
    AVCaptureSession* session = _session;
    if (session)
        dispatch_async(_queue, ^{
          [session stopRunning];
        });
}
- (void)closeTapped {
    _done = YES;
    [self dismissViewControllerAnimated:YES completion:nil];
}
- (void)torchTapped {
    if (![_camera lockForConfiguration:nil])
        return;
    const BOOL on = _camera.torchMode != AVCaptureTorchModeOn;
    if ([_camera isTorchModeSupported:on ? AVCaptureTorchModeOn : AVCaptureTorchModeOff])
        _camera.torchMode = on ? AVCaptureTorchModeOn : AVCaptureTorchModeOff;
    [_camera unlockForConfiguration];
    UIImageSymbolConfiguration* size =
        [UIImageSymbolConfiguration configurationWithPointSize:19 weight:UIImageSymbolWeightSemibold];
    [_torch setImage:[UIImage systemImageNamed:on ? @"flashlight.on.fill" : @"flashlight.off.fill"
                             withConfiguration:size]
            forState:UIControlStateNormal];
}
- (void)settingsTapped {
    aw::openPermissionSettings();
}
@end
namespace aw {
void scanPairingCode(void* nativeView, std::function<void(std::string)> found) {
    UIView* view = (__bridge UIView*)nativeView;
    UIViewController* host = view.window.rootViewController;
    while (host.presentedViewController)
        host = host.presentedViewController;
    if (!host || [host isKindOfClass:[AwScanner class]])
        return;
    AwScanner* scanner = [AwScanner new];
    scanner.modalPresentationStyle = UIModalPresentationFullScreen;
    scanner.found = ^(NSString* link) {
      found(link.UTF8String);
    };
    [host presentViewController:scanner animated:YES completion:nil];
}
ScreenInsets screenInsets(void* nativeView) {
    UIView* view = (__bridge UIView*)nativeView;
    const UIEdgeInsets i = view.window ? view.window.safeAreaInsets : view.safeAreaInsets;
    return {(int)ceil(i.top), (int)ceil(i.left), (int)ceil(i.bottom), (int)ceil(i.right)};
}
} // namespace aw
