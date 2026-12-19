// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#import <MetalKit/MetalKit.h>
#import <QuartzCore/CAMetalLayer.h>
#import <dispatch/dispatch.h>
#import <TargetConditionals.h>
#import <UIKit/UIKit.h>

#include <cstddef>
#include <cstdint>

#if !TARGET_OS_IOS || TARGET_OS_SIMULATOR || TARGET_OS_MACCATALYST || !defined(__arm64__)
#error "AEIOSMetalProbe is for an arm64 iPhoneOS device SDK only."
#endif

namespace {

constexpr std::size_t kPixelRowBytes = 256;
constexpr MTLClearColor kProbeColor{0.125, 0.50, 0.75, 1.0};

bool PixelMatches(const std::uint8_t* pixel) {
    const auto close = [](int actual, int expected) {
        return actual >= expected - 2 && actual <= expected + 2;
    };
    // BGRA8Unorm, not sRGB: compare the values written into the actual drawable.
    return pixel && close(pixel[0], 191) && close(pixel[1], 128) &&
           close(pixel[2], 32) && pixel[3] == 255;
}

} // namespace

@interface ProbeController : UIViewController <MTKViewDelegate>
@end

@implementation ProbeController {
    id<MTLCommandQueue> _queue;
    BOOL _submitted;
    BOOL _readbackOK;
    BOOL _presented;
}

- (void)loadView {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    _queue = [device newCommandQueue];
    if (!_queue) {
        NSLog(@"AE_IOS_METAL_PROBE_FAILED no Metal device or command queue");
        self.view = [[UIView alloc] init];
        return;
    }
    MTKView* view = [[MTKView alloc] initWithFrame:CGRectZero device:device];
    view.framebufferOnly = NO; // Read the rendered drawable back before presentation.
    view.colorPixelFormat = MTLPixelFormatBGRA8Unorm;
    view.clearColor = kProbeColor;
    view.delegate = self;
    self.view = view;
}

- (void)reportIfVerified {
    if (_readbackOK && _presented) {
        NSLog(@"AE_IOS_METAL_DRAWABLE_OK");
    }
}

- (void)mtkView:(MTKView*)view drawableSizeWillChange:(CGSize)size {
    (void)view;
    (void)size;
}

- (void)drawInMTKView:(MTKView*)view {
    if (_submitted || view.window == nil || view.drawableSize.width < 1 || view.drawableSize.height < 1) {
        return;
    }
    MTLRenderPassDescriptor* pass = view.currentRenderPassDescriptor;
    id<CAMetalDrawable> drawable = view.currentDrawable;
    if (!pass || !drawable) {
        return; // No drawable yet, e.g. during foreground/size transitions.
    }

    _submitted = YES;
    id<MTLCommandBuffer> commands = [_queue commandBuffer];
    id<MTLBuffer> readback = [view.device newBufferWithLength:kPixelRowBytes options:MTLResourceStorageModeShared];
    if (!commands || !readback) {
        NSLog(@"AE_IOS_METAL_PROBE_FAILED no command buffer or readback buffer");
        view.paused = YES;
        return;
    }
    pass.colorAttachments[0].loadAction = MTLLoadActionClear;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    pass.colorAttachments[0].clearColor = kProbeColor;
    id<MTLRenderCommandEncoder> render = [commands renderCommandEncoderWithDescriptor:pass];
    if (!render) {
        NSLog(@"AE_IOS_METAL_PROBE_FAILED no render encoder");
        view.paused = YES;
        return;
    }
    [render endEncoding];
    id<MTLBlitCommandEncoder> copy = [commands blitCommandEncoder];
    if (!copy) {
        NSLog(@"AE_IOS_METAL_PROBE_FAILED no blit encoder");
        view.paused = YES;
        return;
    }
    const id<MTLTexture> texture = drawable.texture;
    [copy copyFromTexture:texture sourceSlice:0 sourceLevel:0
             sourceOrigin:MTLOriginMake(texture.width / 2, texture.height / 2, 0)
               sourceSize:MTLSizeMake(1, 1, 1) toBuffer:readback destinationOffset:0
        destinationBytesPerRow:kPixelRowBytes destinationBytesPerImage:0];
    [copy endEncoding];

    [drawable addPresentedHandler:^(id<MTLDrawable> presented) {
        const BOOL displayed = presented.presentedTime > 0.0;
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!displayed) {
                NSLog(@"AE_IOS_METAL_PROBE_FAILED drawable was not displayed");
                return;
            }
            self->_presented = YES;
            [self reportIfVerified];
        });
    }];
    [commands addCompletedHandler:^(id<MTLCommandBuffer> finished) {
        const BOOL matched = finished.status == MTLCommandBufferStatusCompleted &&
            PixelMatches(static_cast<const std::uint8_t*>(readback.contents));
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!matched) {
                NSLog(@"AE_IOS_METAL_PROBE_FAILED command/readback verification failed: %@", finished.error);
                return;
            }
            self->_readbackOK = YES;
            [self reportIfVerified];
        });
    }];
    [commands presentDrawable:drawable];
    [commands commit];
    view.paused = YES; // Keep the presented frame; this probe is not an engine/render loop.
}

@end

@interface ProbeSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow* window;
@end

@implementation ProbeSceneDelegate

- (void)scene:(UIScene*)scene willConnectToSession:(UISceneSession*)session
      options:(UISceneConnectionOptions*)options {
    (void)session;
    (void)options;
    if (![scene isKindOfClass:[UIWindowScene class]]) {
        return;
    }
    self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene*)scene];
    self.window.rootViewController = [[ProbeController alloc] init];
    [self.window makeKeyAndVisible];
}

@end

@interface ProbeAppDelegate : UIResponder <UIApplicationDelegate>
@end
@implementation ProbeAppDelegate
@end

int main(int argc, char** argv) {
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass([ProbeAppDelegate class]));
    }
}
