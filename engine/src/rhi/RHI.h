#pragma once

// Rendering Hardware Interface: the only GPU API the rest of the engine sees.
// Backends: Metal (macOS) and Vulkan (Linux). Planned: CUDA for compute sharing memory through
// Vulkan external-memory interop.
//
// Shaders are referenced by entry-point name; each backend loads its own compiled library
// (Metal: shaders.metallib from shaders/metal/*.metal; Vulkan: a directory of <entry>.spv files from
// the GLSL ports in shaders/vulkan/).

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace sc::rhi {

enum class Backend { Metal, Vulkan };

enum class PixelFormat { Undefined, R8Unorm, BGRA8Unorm, BGRA8Unorm_sRGB, RGBA16Float, Depth32Float };

enum class MemoryUsage {
    CpuToGpu,  // CPU-writable, GPU-readable (uniforms, streaming uploads)
    GpuOnly,   // device-local; initial data is uploaded once
};

namespace TextureUsage {
constexpr uint32_t ShaderRead = 1u << 0;
constexpr uint32_t RenderTarget = 1u << 1;
constexpr uint32_t ShaderWrite = 1u << 2;
}  // namespace TextureUsage

enum class PrimitiveTopology { Point, Line, LineStrip, Triangle, TriangleStrip };
// Occlude: premultiplied colour over what is there (dst * (1 - src alpha) + src), leaving the
// target's alpha untouched (it may hold other data).
enum class BlendMode { Opaque, Additive, Alpha, PremultipliedAlpha, Occlude };
enum class LoadOp { Load, Clear, DontCare };
enum class ShaderStage { Vertex, Fragment };

struct BufferDesc {
    size_t size = 0;
    MemoryUsage memory = MemoryUsage::GpuOnly;
    const void* initialData = nullptr;
    std::string debugName;
};

class Buffer {
public:
    virtual ~Buffer() = default;
    virtual size_t size() const = 0;
    virtual void* mapped() = 0;  // nullptr for GpuOnly buffers
};

struct TextureDesc {
    uint32_t width = 0, height = 0;
    uint32_t depth = 1;       // > 1: a 3D texture
    bool mipmapped = false;   // full mip chain, generated on upload
    PixelFormat format = PixelFormat::Undefined;
    uint32_t usage = TextureUsage::ShaderRead;
    std::string debugName;
};

class Texture {
public:
    virtual ~Texture() = default;
    virtual uint32_t width() const = 0;
    virtual uint32_t height() const = 0;
    virtual PixelFormat format() const = 0;
};

struct RenderPipelineDesc {
    std::string vertexEntry, fragmentEntry;
    PixelFormat colorFormat = PixelFormat::Undefined;
    BlendMode blend = BlendMode::Opaque;
    PrimitiveTopology topology = PrimitiveTopology::Triangle;
    PixelFormat depthFormat = PixelFormat::Undefined;  // set for a pass with a depth target
    bool depthTest = false;   // pass fragments nearer (less) than the stored depth
    bool depthWrite = false;
    std::string debugName;
};

class RenderPipeline {
public:
    virtual ~RenderPipeline() = default;
};

// Linux: the X11 window a swapchain presents to (what Window::nativeSurface returns there).
struct XlibSurface {
    void* display = nullptr;   // Display*
    unsigned long window = 0;  // Window
};

struct SwapchainDesc {
    void* nativeSurface = nullptr;  // macOS: CAMetalLayer*; Linux: XlibSurface*
    uint32_t width = 0, height = 0;
    PixelFormat format = PixelFormat::BGRA8Unorm_sRGB;
    bool vsync = true;
};

class Swapchain {
public:
    virtual ~Swapchain() = default;
    virtual Texture* acquireNextImage() = 0;  // may return nullptr (skip the frame)
    virtual void resize(uint32_t width, uint32_t height) = 0;
    virtual uint32_t width() const = 0;
    virtual uint32_t height() const = 0;
    virtual PixelFormat format() const = 0;
    // Whether its images may be copied from (copyTexture); off by default, which is faster.
    virtual void setCopyable(bool copyable) = 0;
};

struct ClearColor { float r = 0, g = 0, b = 0, a = 1; };

struct RenderPassDesc {
    Texture* colorTarget = nullptr;
    LoadOp load = LoadOp::Clear;
    ClearColor clear;
    Texture* depthTarget = nullptr;  // cleared to 1 (far) and not kept after the pass
    const char* label = nullptr;  // shown in GPU profilers (Instruments, xctrace)
};

class CommandList {
public:
    virtual ~CommandList() = default;
    virtual void beginRenderPass(const RenderPassDesc& desc) = 0;
    virtual void endRenderPass() = 0;
    virtual void setViewport(float x, float y, float width, float height) = 0;
    virtual void setPipeline(RenderPipeline* pipeline) = 0;
    virtual void setBuffer(ShaderStage stage, uint32_t slot, Buffer* buffer, size_t offset = 0) = 0;
    virtual void setBytes(ShaderStage stage, uint32_t slot, const void* data, size_t size) = 0;  // <= 4 KB
    virtual void setTexture(ShaderStage stage, uint32_t slot, Texture* texture) = 0;
    virtual void draw(PrimitiveTopology topology, uint32_t vertexCount, uint32_t firstVertex = 0,
                      uint32_t instanceCount = 1) = 0;
    // Indexed draw: 32-bit indices from indexBuffer; the vertex shader's vertex_id is the index.
    virtual void drawIndexed(PrimitiveTopology topology, uint32_t indexCount, Buffer* indexBuffer,
                             size_t indexOffset = 0) = 0;
    // Fills a mipmapped texture's smaller levels from its first (outside a render pass).
    virtual void generateMipmaps(Texture* texture) = 0;
    // Copies dst's size from src's top-left corner (outside a render pass; same pixel format).
    virtual void copyTexture(Texture* src, Texture* dst) = 0;
    // Runs fn on a GPU-completion thread once this command list's work is done (call before commit).
    virtual void onCompleted(std::function<void()> fn) = 0;
    virtual void present(Swapchain* swapchain) = 0;  // present the image last acquired from it
    virtual void commit() = 0;
    virtual void waitUntilCompleted() = 0;
};

class Device {
public:
    virtual ~Device() = default;
    virtual Backend backend() const = 0;
    virtual std::string name() const = 0;

    // Throws std::runtime_error on failure.
    virtual void loadShaderLibrary(const std::string& path) = 0;
    virtual std::unique_ptr<Buffer> createBuffer(const BufferDesc& desc) = 0;
    virtual std::unique_ptr<Texture> createTexture(const TextureDesc& desc) = 0;
    virtual std::unique_ptr<RenderPipeline> createRenderPipeline(const RenderPipelineDesc& desc) = 0;
    virtual std::unique_ptr<Swapchain> createSwapchain(const SwapchainDesc& desc) = 0;
    // A texture over memory the OS shares between APIs (macOS: an IOSurfaceRef, such as a video
    // frame buffer's), to render or copy into. Throws on failure.
    virtual std::unique_ptr<Texture> createTextureFromSurface(void* surface, uint32_t width, uint32_t height,
                                                              PixelFormat format) = 0;

    // Blocks until a frame slot is free (bounded frames in flight), then opens a command list.
    virtual std::unique_ptr<CommandList> beginCommandList() = 0;
    // GPU execution time of the most recently completed command list, milliseconds (0 if none yet).
    virtual double lastGpuMilliseconds() const { return 0.0; }
    virtual void waitIdle() = 0;

    // Synchronous CPU -> GPU copy of a whole texture (font atlases, lookup tables).
    virtual void uploadTexture(Texture* texture, const void* src, size_t bytesPerRow) = 0;

    // Synchronous GPU -> CPU copy of a whole texture (screenshots, tests).
    virtual void readTexture(Texture* texture, void* dst, size_t bytesPerRow) = 0;
};

std::unique_ptr<Device> createDevice(Backend backend);
// The backend this build has: Metal on macOS, Vulkan on Linux.
Backend defaultBackend();

}  // namespace sc::rhi
