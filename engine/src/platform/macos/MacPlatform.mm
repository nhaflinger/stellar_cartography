#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#include <mach-o/dyld.h>

#include <climits>
#include <cstdlib>
#include <vector>

#include "platform/Platform.h"

extern "C" void* objc_autoreleasePoolPush(void);
extern "C" void objc_autoreleasePoolPop(void* pool);

namespace sc::platform {

std::string executableDirectory() {
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> buf(size + 1);
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return ".";
    char resolved[PATH_MAX];
    std::string path = realpath(buf.data(), resolved) ? resolved : buf.data();
    auto slash = path.find_last_of('/');
    return slash == std::string::npos ? "." : path.substr(0, slash);
}

bool writePNG(const std::string& path, uint32_t width, uint32_t height, const uint8_t* bgra, size_t bytesPerRow) {
    @autoreleasepool {
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CFDataRef data = CFDataCreate(nullptr, bgra, (CFIndex)(bytesPerRow * height));
        CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
        CGImageRef image = CGImageCreate(width, height, 8, 32, bytesPerRow, cs,
                                         (CGBitmapInfo)kCGBitmapByteOrder32Little | (CGBitmapInfo)kCGImageAlphaNoneSkipFirst, provider,
                                         nullptr, false, kCGRenderingIntentDefault);
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
        CGImageDestinationRef dest =
            CGImageDestinationCreateWithURL((__bridge CFURLRef)url, CFSTR("public.png"), 1, nullptr);
        bool ok = false;
        if (dest && image) {
            CGImageDestinationAddImage(dest, image, nullptr);
            ok = CGImageDestinationFinalize(dest);
        }
        if (dest) CFRelease(dest);
        if (image) CGImageRelease(image);
        CGDataProviderRelease(provider);
        CFRelease(data);
        CGColorSpaceRelease(cs);
        return ok;
    }
}

FrameScope::FrameScope() : token_(objc_autoreleasePoolPush()) {}
FrameScope::~FrameScope() { objc_autoreleasePoolPop(token_); }

}  // namespace sc::platform
