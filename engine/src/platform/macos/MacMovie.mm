// Movie recording (AVFoundation) and the user's save folders.
//
// Frames go GPU -> encoder without touching the CPU: the writer's pixel-buffer pool hands out
// IOSurface-backed BGRA buffers, the app copies each finished frame into one on the GPU, and once
// the GPU is done the buffer is appended to an HEVC track, which the hardware encodes.

#import <AVFoundation/AVFoundation.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include "platform/Platform.h"

#include <atomic>
#include <ctime>
#include <mutex>
#include <unordered_map>

namespace sc::platform {

std::string userFolder(UserFolder folder) {
    @autoreleasepool {
        NSSearchPathDirectory d = folder == UserFolder::Movies ? NSMoviesDirectory : NSPicturesDirectory;
        NSURL* base = [[NSFileManager defaultManager] URLsForDirectory:d inDomains:NSUserDomainMask].firstObject;
        if (!base) return ".";
        NSURL* dir = [base URLByAppendingPathComponent:@"Stellar Cartography" isDirectory:YES];
        [[NSFileManager defaultManager] createDirectoryAtURL:dir withIntermediateDirectories:YES attributes:nil error:nil];
        return dir.path.UTF8String;
    }
}

std::string timestampForFileName() {
    std::time_t t = std::time(nullptr);
    std::tm local{};
    localtime_r(&t, &local);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H-%M-%S", &local);
    return buf;
}

namespace {

class MacMovieWriter final : public MovieWriter {
public:
    MacMovieWriter(AVAssetWriter* w, AVAssetWriterInput* in, AVAssetWriterInputPixelBufferAdaptor* a, uint32_t width,
                   uint32_t height)
        : writer(w), input(in), adaptor(a), w_(width), h_(height),
          queue(dispatch_queue_create("sc.movie", DISPATCH_QUEUE_SERIAL)) {}

    ~MacMovieWriter() override {
        std::string ignored;
        if (!finished) finish(ignored);
    }

    uint32_t width() const override { return w_; }
    uint32_t height() const override { return h_; }

    Frame beginFrame() override {
        std::lock_guard<std::mutex> lock(mutex);
        if (finished || held.size() >= kMaxInFlight || !adaptor.pixelBufferPool) return {};
        CVPixelBufferRef pb = nullptr;
        if (CVPixelBufferPoolCreatePixelBuffer(nullptr, adaptor.pixelBufferPool, &pb) != kCVReturnSuccess || !pb)
            return {};
        IOSurfaceRef surface = CVPixelBufferGetIOSurface(pb);
        if (!surface) {
            CVPixelBufferRelease(pb);
            return {};
        }
        Frame f{surface, ++nextId};
        held[f.id] = pb;
        return f;
    }

    void endFrame(const Frame& f, double seconds) override {
        CVPixelBufferRef pb = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto it = held.find(f.id);
            if (it == held.end()) return;
            pb = it->second;
            held.erase(it);
        }
        dispatch_async(queue, ^{
          if (seconds >= 0 && seconds > lastSeconds && input.readyForMoreMediaData &&
              writer.status == AVAssetWriterStatusWriting) {
              if (!started) {
                  [writer startSessionAtSourceTime:CMTimeMakeWithSeconds(seconds, 60000)];
                  started = true;
              }
              if ([adaptor appendPixelBuffer:pb withPresentationTime:CMTimeMakeWithSeconds(seconds, 60000)]) {
                  lastSeconds = seconds;
                  ++written;
              }
          }
          CVPixelBufferRelease(pb);
        });
    }

    bool finish(std::string& error) override {
        if (finished) return true;
        finished = true;
        dispatch_sync(queue, ^{});  // every appended frame is in
        {
            std::lock_guard<std::mutex> lock(mutex);
            for (auto& [id, pb] : held) CVPixelBufferRelease(pb);  // frames never filled
            held.clear();
        }
        if (!started) {  // no frame: no movie
            [writer cancelWriting];
            [[NSFileManager defaultManager] removeItemAtURL:writer.outputURL error:nil];
            error = "no frames were recorded";
            return false;
        }
        [input markAsFinished];
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [writer finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(done); }];
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        if (writer.status != AVAssetWriterStatusCompleted) {
            error = writer.error ? writer.error.localizedDescription.UTF8String : "the movie could not be written";
            return false;
        }
        return true;
    }

    uint64_t framesWritten() const override { return written.load(); }

private:
    static constexpr size_t kMaxInFlight = 6;  // frames copied but not yet appended
    AVAssetWriter* writer;
    AVAssetWriterInput* input;
    AVAssetWriterInputPixelBufferAdaptor* adaptor;
    uint32_t w_, h_;
    dispatch_queue_t queue;
    std::mutex mutex;
    std::unordered_map<uint64_t, CVPixelBufferRef> held;
    uint64_t nextId = 0;
    double lastSeconds = -1.0;  // touched only on queue
    bool started = false;       // touched only on queue (and in finish, after draining it)
    bool finished = false;
    std::atomic<uint64_t> written{0};
};

}  // namespace

std::unique_ptr<MovieWriter> MovieWriter::create(const std::string& path, uint32_t width, uint32_t height,
                                                 std::string& error) {
    @autoreleasepool {
        width &= ~1u;
        height &= ~1u;
        if (width < 16 || height < 16) {
            error = "the window is too small to record";
            return nullptr;
        }
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
        [[NSFileManager defaultManager] removeItemAtURL:url error:nil];
        NSError* err = nil;
        AVAssetWriter* writer = [[AVAssetWriter alloc] initWithURL:url fileType:AVFileTypeQuickTimeMovie error:&err];
        if (!writer) {
            error = err ? err.localizedDescription.UTF8String : "cannot create the movie file";
            return nullptr;
        }
        // HEVC at constant quality (a star field is fine detail, which a fixed bit rate would
        // smear), tagged as HD video's colours (BT.709), as the sRGB frames are near enough.
        NSDictionary* settings = @{
            AVVideoCodecKey : AVVideoCodecTypeHEVC,
            AVVideoWidthKey : @(width),
            AVVideoHeightKey : @(height),
            AVVideoCompressionPropertiesKey : @{
                AVVideoQualityKey : @0.85,
                AVVideoExpectedSourceFrameRateKey : @60,
            },
            AVVideoColorPropertiesKey : @{
                AVVideoColorPrimariesKey : AVVideoColorPrimaries_ITU_R_709_2,
                AVVideoTransferFunctionKey : AVVideoTransferFunction_ITU_R_709_2,
                AVVideoYCbCrMatrixKey : AVVideoYCbCrMatrix_ITU_R_709_2,
            },
        };
        AVAssetWriterInput* input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo
                                                                       outputSettings:settings];
        input.expectsMediaDataInRealTime = YES;
        NSDictionary* buffers = @{
            (id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
            (id)kCVPixelBufferWidthKey : @(width),
            (id)kCVPixelBufferHeightKey : @(height),
            (id)kCVPixelBufferIOSurfacePropertiesKey : @{},
            (id)kCVPixelBufferMetalCompatibilityKey : @YES,
        };
        AVAssetWriterInputPixelBufferAdaptor* adaptor =
            [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:input
                                                                             sourcePixelBufferAttributes:buffers];
        if (![writer canAddInput:input]) {
            error = "the encoder refused HEVC at this size";
            return nullptr;
        }
        [writer addInput:input];
        if (![writer startWriting]) {
            error = writer.error ? writer.error.localizedDescription.UTF8String : "cannot start the movie";
            return nullptr;
        }
        return std::make_unique<MacMovieWriter>(writer, input, adaptor, width, height);
    }
}

}  // namespace sc::platform
