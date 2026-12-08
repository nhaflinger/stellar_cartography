// Metal implementation of the RHI. Compiled as Objective-C++ with ARC.

#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>
#include <stdexcept>

#include "rhi/RHI.h"

namespace sc::rhi {
namespace {

constexpr long kMaxFramesInFlight = 3;

MTLPixelFormat toMTL(PixelFormat f) {
    switch (f) {
        case PixelFormat::R8Unorm: return MTLPixelFormatR8Unorm;
        case PixelFormat::BGRA8Unorm: return MTLPixelFormatBGRA8Unorm;
        case PixelFormat::BGRA8Unorm_sRGB: return MTLPixelFormatBGRA8Unorm_sRGB;
        case PixelFormat::RGBA16Float: return MTLPixelFormatRGBA16Float;
        case PixelFormat::Depth32Float: return MTLPixelFormatDepth32Float;
        case PixelFormat::Undefined: break;
    }
    return MTLPixelFormatInvalid;
}

MTLPrimitiveType toMTL(PrimitiveTopology t) {
    switch (t) {
        case PrimitiveTopology::Point: return MTLPrimitiveTypePoint;
        case PrimitiveTopology::Line: return MTLPrimitiveTypeLine;
        case PrimitiveTopology::LineStrip: return MTLPrimitiveTypeLineStrip;
        case PrimitiveTopology::Triangle: return MTLPrimitiveTypeTriangle;
        case PrimitiveTopology::TriangleStrip: return MTLPrimitiveTypeTriangleStrip;
    }
    return MTLPrimitiveTypeTriangle;
}

NSString* ns(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()]; }

class MetalBuffer final : public Buffer {
public:
    MetalBuffer(id<MTLBuffer> b, bool cpuVisible) : buffer(b), cpuVisible(cpuVisible) {}
    size_t size() const override { return buffer.length; }
    void* mapped() override { return cpuVisible ? buffer.contents : nullptr; }
    id<MTLBuffer> buffer;
    bool cpuVisible;
};

class MetalTexture final : public Texture {
public:
    MetalTexture() = default;
    MetalTexture(id<MTLTexture> t, PixelFormat f) : texture(t), fmt(f) {}
    uint32_t width() const override { return (uint32_t)texture.width; }
    uint32_t height() const override { return (uint32_t)texture.height; }
    PixelFormat format() const override { return fmt; }
    id<MTLTexture> texture;
    PixelFormat fmt = PixelFormat::Undefined;
};

class MetalRenderPipeline final : public RenderPipeline {
public:
    MetalRenderPipeline(id<MTLRenderPipelineState> s, id<MTLDepthStencilState> d) : state(s), depth(d) {}
    id<MTLRenderPipelineState> state;
    id<MTLDepthStencilState> depth;  // nil: no depth target
};

class MetalSwapchain final : public Swapchain {
public:
    MetalSwapchain(CAMetalLayer* l, PixelFormat f) : layer(l), fmt(f) {}
    Texture* acquireNextImage() override {
        drawable = [layer nextDrawable];
        if (!drawable) return nullptr;
        current.texture = drawable.texture;
        current.fmt = fmt;
        return &current;
    }
    void resize(uint32_t w, uint32_t h) override { layer.drawableSize = CGSizeMake(w, h); }
    void setCopyable(bool copyable) override { layer.framebufferOnly = !copyable; }
    uint32_t width() const override { return (uint32_t)layer.drawableSize.width; }
    uint32_t height() const override { return (uint32_t)layer.drawableSize.height; }
    PixelFormat format() const override { return fmt; }

    CAMetalLayer* layer;
    id<CAMetalDrawable> drawable;
    MetalTexture current;
    PixelFormat fmt;
};

class MetalCommandList final : public CommandList {
public:
    MetalCommandList(id<MTLCommandBuffer> cb, dispatch_semaphore_t sem, std::atomic<double>* gpuMs)
        : cb(cb), sem(sem), gpuMs(gpuMs) {}
    ~MetalCommandList() override {
        if (!committed) commit();  // keep the frame semaphore balanced
    }

    void beginRenderPass(const RenderPassDesc& d) override {
        MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = static_cast<MetalTexture*>(d.colorTarget)->texture;
        rp.colorAttachments[0].loadAction = d.load == LoadOp::Clear  ? MTLLoadActionClear
                                            : d.load == LoadOp::Load ? MTLLoadActionLoad
                                                                     : MTLLoadActionDontCare;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        rp.colorAttachments[0].clearColor = MTLClearColorMake(d.clear.r, d.clear.g, d.clear.b, d.clear.a);
        if (d.depthTarget) {
            rp.depthAttachment.texture = static_cast<MetalTexture*>(d.depthTarget)->texture;
            rp.depthAttachment.loadAction = MTLLoadActionClear;
            rp.depthAttachment.storeAction = MTLStoreActionDontCare;
            rp.depthAttachment.clearDepth = 1.0;
        }
        enc = [cb renderCommandEncoderWithDescriptor:rp];
        if (d.label) enc.label = [NSString stringWithUTF8String:d.label];
    }
    void endRenderPass() override {
        [enc endEncoding];
        enc = nil;
    }
    void generateMipmaps(Texture* t) override {
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        [blit generateMipmapsForTexture:static_cast<MetalTexture*>(t)->texture];
        [blit endEncoding];
    }
    void copyTexture(Texture* src, Texture* dst) override {
        id<MTLTexture> s = static_cast<MetalTexture*>(src)->texture, d = static_cast<MetalTexture*>(dst)->texture;
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        [blit copyFromTexture:s sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:MTLSizeMake(std::min(s.width, d.width), std::min(s.height, d.height), 1)
                    toTexture:d destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
        [blit endEncoding];
    }
    void onCompleted(std::function<void()> fn) override { completed.push_back(std::move(fn)); }
    void setViewport(float x, float y, float w, float h) override {
        [enc setViewport:(MTLViewport){x, y, w, h, 0.0, 1.0}];
    }
    void setPipeline(RenderPipeline* p) override {
        auto* mp = static_cast<MetalRenderPipeline*>(p);
        [enc setRenderPipelineState:mp->state];
        if (mp->depth) [enc setDepthStencilState:mp->depth];
    }
    void setBuffer(ShaderStage stage, uint32_t slot, Buffer* b, size_t offset) override {
        id<MTLBuffer> mb = static_cast<MetalBuffer*>(b)->buffer;
        if (stage == ShaderStage::Vertex) [enc setVertexBuffer:mb offset:offset atIndex:slot];
        else [enc setFragmentBuffer:mb offset:offset atIndex:slot];
    }
    void setBytes(ShaderStage stage, uint32_t slot, const void* data, size_t size) override {
        if (stage == ShaderStage::Vertex) [enc setVertexBytes:data length:size atIndex:slot];
        else [enc setFragmentBytes:data length:size atIndex:slot];
    }
    void setTexture(ShaderStage stage, uint32_t slot, Texture* t) override {
        id<MTLTexture> mt = static_cast<MetalTexture*>(t)->texture;
        if (stage == ShaderStage::Vertex) [enc setVertexTexture:mt atIndex:slot];
        else [enc setFragmentTexture:mt atIndex:slot];
    }
    void draw(PrimitiveTopology topo, uint32_t count, uint32_t first, uint32_t instances) override {
        [enc drawPrimitives:toMTL(topo) vertexStart:first vertexCount:count instanceCount:instances];
    }
    void drawIndexed(PrimitiveTopology topo, uint32_t count, Buffer* indices, size_t offset) override {
        [enc drawIndexedPrimitives:toMTL(topo)
                        indexCount:count
                         indexType:MTLIndexTypeUInt32
                       indexBuffer:static_cast<MetalBuffer*>(indices)->buffer
                 indexBufferOffset:offset];
    }
    void present(Swapchain* s) override {
        auto* ms = static_cast<MetalSwapchain*>(s);
        if (ms->drawable) [cb presentDrawable:ms->drawable];
        ms->drawable = nil;
    }
    void commit() override {
        if (committed) return;
        committed = true;
        if (enc) {
            [enc endEncoding];
            enc = nil;
        }
        dispatch_semaphore_t s = sem;
        std::atomic<double>* ms = gpuMs;
        auto fns = std::make_shared<std::vector<std::function<void()>>>(std::move(completed));
        [cb addCompletedHandler:^(id<MTLCommandBuffer> done) {
          if (ms && done.GPUEndTime > done.GPUStartTime) ms->store((done.GPUEndTime - done.GPUStartTime) * 1000.0);
          for (auto& fn : *fns) fn();
          dispatch_semaphore_signal(s);
        }];
        [cb commit];
    }
    void waitUntilCompleted() override { [cb waitUntilCompleted]; }

private:
    id<MTLCommandBuffer> cb;
    id<MTLRenderCommandEncoder> enc;
    dispatch_semaphore_t sem;
    std::atomic<double>* gpuMs = nullptr;
    std::vector<std::function<void()>> completed;
    bool committed = false;
};

class MetalDevice final : public Device {
public:
    MetalDevice() {
        device = MTLCreateSystemDefaultDevice();
        if (!device) throw std::runtime_error("no Metal device available");
        queue = [device newCommandQueue];
        frameSem = dispatch_semaphore_create(kMaxFramesInFlight);
    }
    ~MetalDevice() override { waitIdle(); }

    Backend backend() const override { return Backend::Metal; }
    std::string name() const override { return device.name.UTF8String; }

    void loadShaderLibrary(const std::string& path) override {
        NSError* err = nil;
        library = [device newLibraryWithURL:[NSURL fileURLWithPath:ns(path)] error:&err];
        if (!library)
            throw std::runtime_error("failed to load shader library " + path + ": " +
                                     err.localizedDescription.UTF8String);
    }

    std::unique_ptr<Buffer> createBuffer(const BufferDesc& d) override {
        id<MTLBuffer> b;
        bool cpu = d.memory == MemoryUsage::CpuToGpu;
        if (cpu) {
            b = d.initialData ? [device newBufferWithBytes:d.initialData length:d.size options:MTLResourceStorageModeShared]
                              : [device newBufferWithLength:d.size options:MTLResourceStorageModeShared];
        } else {
            b = [device newBufferWithLength:d.size options:MTLResourceStorageModePrivate];
            if (b && d.initialData) {
                id<MTLBuffer> staging = [device newBufferWithBytes:d.initialData
                                                            length:d.size
                                                           options:MTLResourceStorageModeShared];
                id<MTLCommandBuffer> cb = [queue commandBuffer];
                id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
                [blit copyFromBuffer:staging sourceOffset:0 toBuffer:b destinationOffset:0 size:d.size];
                [blit endEncoding];
                [cb commit];
                [cb waitUntilCompleted];
            }
        }
        if (!b) throw std::runtime_error("buffer allocation failed: " + d.debugName);
        if (!d.debugName.empty()) b.label = ns(d.debugName);
        return std::make_unique<MetalBuffer>(b, cpu);
    }

    std::unique_ptr<Texture> createTexture(const TextureDesc& d) override {
        MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:toMTL(d.format)
                                                                                      width:d.width
                                                                                     height:d.height
                                                                                  mipmapped:d.mipmapped ? YES : NO];
        if (d.depth > 1) {
            td.textureType = MTLTextureType3D;
            td.depth = d.depth;
            if (d.mipmapped) {
                uint32_t m = std::max({d.width, d.height, d.depth}), levels = 1;
                while (m > 1) m >>= 1, ++levels;
                td.mipmapLevelCount = levels;
            }
        }
        MTLTextureUsage usage = 0;
        if (d.usage & TextureUsage::ShaderRead) usage |= MTLTextureUsageShaderRead;
        if (d.usage & TextureUsage::ShaderWrite) usage |= MTLTextureUsageShaderWrite;
        if (d.usage & TextureUsage::RenderTarget) usage |= MTLTextureUsageRenderTarget;
        td.usage = usage;
        td.storageMode = MTLStorageModePrivate;
        id<MTLTexture> t = [device newTextureWithDescriptor:td];
        if (!t) throw std::runtime_error("texture allocation failed: " + d.debugName);
        if (!d.debugName.empty()) t.label = ns(d.debugName);
        return std::make_unique<MetalTexture>(t, d.format);
    }

    std::unique_ptr<RenderPipeline> createRenderPipeline(const RenderPipelineDesc& d) override {
        if (!library) throw std::runtime_error("createRenderPipeline: no shader library loaded");
        id<MTLFunction> vf = [library newFunctionWithName:ns(d.vertexEntry)];
        id<MTLFunction> ff = [library newFunctionWithName:ns(d.fragmentEntry)];
        if (!vf || !ff)
            throw std::runtime_error("shader entry point missing: " + d.vertexEntry + " / " + d.fragmentEntry);

        MTLRenderPipelineDescriptor* pd = [MTLRenderPipelineDescriptor new];
        pd.label = ns(d.debugName);
        pd.vertexFunction = vf;
        pd.fragmentFunction = ff;
        MTLRenderPipelineColorAttachmentDescriptor* ca = pd.colorAttachments[0];
        ca.pixelFormat = toMTL(d.colorFormat);
        if (d.blend != BlendMode::Opaque) {
            ca.blendingEnabled = YES;
            ca.rgbBlendOperation = ca.alphaBlendOperation = MTLBlendOperationAdd;
            if (d.blend == BlendMode::Additive) {
                ca.sourceRGBBlendFactor = ca.sourceAlphaBlendFactor = MTLBlendFactorOne;
                ca.destinationRGBBlendFactor = ca.destinationAlphaBlendFactor = MTLBlendFactorOne;
            } else if (d.blend == BlendMode::Occlude) {
                ca.sourceRGBBlendFactor = MTLBlendFactorOne;
                ca.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
                ca.sourceAlphaBlendFactor = MTLBlendFactorZero;
                ca.destinationAlphaBlendFactor = MTLBlendFactorOne;
            } else if (d.blend == BlendMode::PremultipliedAlpha) {
                ca.sourceRGBBlendFactor = ca.sourceAlphaBlendFactor = MTLBlendFactorOne;
                ca.destinationRGBBlendFactor = ca.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
            } else {
                ca.sourceRGBBlendFactor = ca.sourceAlphaBlendFactor = MTLBlendFactorSourceAlpha;
                ca.destinationRGBBlendFactor = ca.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
            }
        }
        if (d.topology == PrimitiveTopology::Point) pd.inputPrimitiveTopology = MTLPrimitiveTopologyClassPoint;
        id<MTLDepthStencilState> depth = nil;
        if (d.depthFormat != PixelFormat::Undefined) {
            pd.depthAttachmentPixelFormat = toMTL(d.depthFormat);
            MTLDepthStencilDescriptor* dd = [MTLDepthStencilDescriptor new];
            dd.depthCompareFunction = d.depthTest ? MTLCompareFunctionLess : MTLCompareFunctionAlways;
            dd.depthWriteEnabled = d.depthWrite ? YES : NO;
            depth = [device newDepthStencilStateWithDescriptor:dd];
        }

        NSError* err = nil;
        id<MTLRenderPipelineState> state = [device newRenderPipelineStateWithDescriptor:pd error:&err];
        if (!state)
            throw std::runtime_error("pipeline " + d.debugName + ": " + err.localizedDescription.UTF8String);
        return std::make_unique<MetalRenderPipeline>(state, depth);
    }

    std::unique_ptr<Swapchain> createSwapchain(const SwapchainDesc& d) override {
        CAMetalLayer* layer = (__bridge CAMetalLayer*)d.nativeSurface;
        layer.device = device;
        layer.pixelFormat = toMTL(d.format);
        layer.framebufferOnly = YES;
        layer.drawableSize = CGSizeMake(d.width, d.height);
        layer.displaySyncEnabled = d.vsync;
        layer.maximumDrawableCount = 3;
        return std::make_unique<MetalSwapchain>(layer, d.format);
    }

    std::unique_ptr<Texture> createTextureFromSurface(void* surface, uint32_t w, uint32_t h, PixelFormat f) override {
        MTLTextureDescriptor* td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:toMTL(f)
                                                                                      width:w
                                                                                     height:h
                                                                                  mipmapped:NO];
        td.usage = MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget;
        td.storageMode = device.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged;
        id<MTLTexture> t = [device newTextureWithDescriptor:td iosurface:(IOSurfaceRef)surface plane:0];
        if (!t) throw std::runtime_error("texture over a shared surface failed");
        return std::make_unique<MetalTexture>(t, f);
    }

    std::unique_ptr<CommandList> beginCommandList() override {
        dispatch_semaphore_wait(frameSem, DISPATCH_TIME_FOREVER);
        return std::make_unique<MetalCommandList>([queue commandBuffer], frameSem, &gpuMs);
    }
    double lastGpuMilliseconds() const override { return gpuMs.load(); }

    void waitIdle() override {
        id<MTLCommandBuffer> cb = [queue commandBuffer];
        [cb commit];
        [cb waitUntilCompleted];
    }

    void uploadTexture(Texture* t, const void* src, size_t bytesPerRow) override {
        auto* mt = static_cast<MetalTexture*>(t);
        const size_t depth = mt->texture.depth;
        const size_t image = bytesPerRow * mt->height();
        id<MTLBuffer> staging = [device newBufferWithBytes:src length:image * depth options:MTLResourceStorageModeShared];
        id<MTLCommandBuffer> cb = [queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        [blit copyFromBuffer:staging
                   sourceOffset:0
              sourceBytesPerRow:bytesPerRow
            sourceBytesPerImage:image
                     sourceSize:MTLSizeMake(mt->width(), mt->height(), depth)
                      toTexture:mt->texture
               destinationSlice:0
               destinationLevel:0
              destinationOrigin:MTLOriginMake(0, 0, 0)];
        if (mt->texture.mipmapLevelCount > 1) [blit generateMipmapsForTexture:mt->texture];
        [blit endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
    }

    void readTexture(Texture* t, void* dst, size_t bytesPerRow) override {
        auto* mt = static_cast<MetalTexture*>(t);
        size_t size = bytesPerRow * mt->height();
        id<MTLBuffer> buf = [device newBufferWithLength:size options:MTLResourceStorageModeShared];
        id<MTLCommandBuffer> cb = [queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        [blit copyFromTexture:mt->texture
                         sourceSlice:0
                         sourceLevel:0
                        sourceOrigin:MTLOriginMake(0, 0, 0)
                          sourceSize:MTLSizeMake(mt->width(), mt->height(), 1)
                            toBuffer:buf
                   destinationOffset:0
              destinationBytesPerRow:bytesPerRow
            destinationBytesPerImage:size];
        [blit endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        std::memcpy(dst, buf.contents, size);
    }

private:
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    id<MTLLibrary> library;
    dispatch_semaphore_t frameSem;
    std::atomic<double> gpuMs{0.0};
};

}  // namespace

std::unique_ptr<Device> createMetalDevice() { return std::make_unique<MetalDevice>(); }

}  // namespace sc::rhi
