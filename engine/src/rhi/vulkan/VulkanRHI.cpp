// Vulkan implementation of the RHI (Linux). Mirrors MetalRHI.mm; where Metal does something for
// us, this does it by hand:
//
// - Binding: Metal binds buffers and textures per stage by slot, and samplers live in the shader.
//   Here one pipeline layout serves every pipeline: a push-descriptor set with a binding per slot
//   (see kBind* and shaders/vulkan/Common.glsl), the samplers pushed with them. Slots not set read as null
//   descriptors (VK_EXT_robustness2), as an unbound Metal slot that the shader does not read.
//   Bindings reset at each render pass, as a Metal encoder's do.
// - setBytes: a per-frame ring of host-visible memory, bound as a storage buffer.
// - Clip space: Metal's NDC y points up; Vulkan's down. Every viewport is flipped (negative
//   height), so the shaders' clip-space conventions stay Metal's.
// - Image layouts: tracked per texture. A texture the shaders read rests in SHADER_READ_ONLY
//   between uses (a render pass ends by returning it there), since a texture cannot change layout
//   inside a pass.
// - Lifetimes: Metal retains what a command buffer uses; Vulkan does not. Destroyed resources are
//   retired against the timeline value of the newest command list that could use them and freed
//   once the GPU passes it.
// - Frames in flight: a timeline semaphore counts submitted command lists; beginCommandList waits
//   for the one submitted kMaxFramesInFlight lists ago.

#include <vulkan/vulkan.h>

#include <X11/Xlib.h>
#include <vulkan/vulkan_xlib.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "rhi/RHI.h"

namespace sc::rhi {
namespace {

constexpr uint32_t kMaxFramesInFlight = 3;
constexpr uint32_t kSlots = 4;                        // per stage and kind (Metal slots 0..3)
constexpr uint32_t kBindVertexBuffers = 0;            // + slot
constexpr uint32_t kBindFragmentBuffers = kSlots;     // + slot
constexpr uint32_t kBindFragmentTextures = 2 * kSlots;  // + slot
constexpr uint32_t kPushedBindings = 3 * kSlots;
constexpr uint32_t kBindSamplers = kPushedBindings;  // the samplers follow (Common.glsl's 12..)
constexpr uint32_t kSamplers = 6;
constexpr size_t kRingChunk = 4u << 20;               // setBytes memory per chunk

const char* resultName(VkResult r) {
    switch (r) {
        case VK_SUCCESS: return "VK_SUCCESS";
        case VK_NOT_READY: return "VK_NOT_READY";
        case VK_TIMEOUT: return "VK_TIMEOUT";
        case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
        case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
        case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
        case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
        case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
        case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
        case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
        case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
        case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
        case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
        default: return "VkResult error";
    }
}

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string(what) + ": " + resultName(r) + " (" + std::to_string(int(r)) + ")");
}
#define VK_CHECK(call) check((call), #call)

VkFormat toVk(PixelFormat f) {
    switch (f) {
        case PixelFormat::R8Unorm: return VK_FORMAT_R8_UNORM;
        case PixelFormat::BGRA8Unorm: return VK_FORMAT_B8G8R8A8_UNORM;
        case PixelFormat::BGRA8Unorm_sRGB: return VK_FORMAT_B8G8R8A8_SRGB;
        case PixelFormat::RGBA16Float: return VK_FORMAT_R16G16B16A16_SFLOAT;
        case PixelFormat::Depth32Float: return VK_FORMAT_D32_SFLOAT;
        case PixelFormat::Undefined: break;
    }
    return VK_FORMAT_UNDEFINED;
}

uint32_t bytesPerPixel(PixelFormat f) {
    switch (f) {
        case PixelFormat::R8Unorm: return 1;
        case PixelFormat::BGRA8Unorm:
        case PixelFormat::BGRA8Unorm_sRGB:
        case PixelFormat::Depth32Float: return 4;
        case PixelFormat::RGBA16Float: return 8;
        case PixelFormat::Undefined: break;
    }
    return 0;
}

VkPrimitiveTopology toVk(PrimitiveTopology t) {
    switch (t) {
        case PrimitiveTopology::Point: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
        case PrimitiveTopology::Line: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        case PrimitiveTopology::LineStrip: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
        case PrimitiveTopology::Triangle: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        case PrimitiveTopology::TriangleStrip: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    }
    return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

class VulkanDevice;

// ---- resources ------------------------------------------------------------------------------

class VulkanBuffer final : public Buffer {
public:
    VulkanBuffer(VulkanDevice& dev, VkBuffer b, VkDeviceMemory m, size_t size, void* mapped)
        : dev(dev), buffer(b), memory(m), size_(size), mapped_(mapped) {}
    ~VulkanBuffer() override;
    size_t size() const override { return size_; }
    void* mapped() override { return mapped_; }

    VulkanDevice& dev;
    VkBuffer buffer;
    VkDeviceMemory memory;
    size_t size_;
    void* mapped_;
};

class VulkanTexture final : public Texture {
public:
    ~VulkanTexture() override;
    uint32_t width() const override { return w; }
    uint32_t height() const override { return h; }
    PixelFormat format() const override { return fmt; }

    bool isDepth() const { return fmt == PixelFormat::Depth32Float; }
    VkImageAspectFlags aspect() const { return isDepth() ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT; }
    // Where it waits between uses.
    VkImageLayout restLayout() const {
        if (isDepth()) return VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        return (usage & TextureUsage::ShaderRead) ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                                                  : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }

    VulkanDevice* dev = nullptr;  // nullptr: a swapchain image (the swapchain owns it)
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;        // every mip level: for sampling
    VkImageView attachView = VK_NULL_HANDLE;  // level 0: for rendering into
    uint32_t w = 0, h = 0, d = 1, mipLevels = 1;
    PixelFormat fmt = PixelFormat::Undefined;
    uint32_t usage = 0;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;  // as of the last command recorded
};

class VulkanRenderPipeline final : public RenderPipeline {
public:
    VulkanRenderPipeline(VulkanDevice& dev, VkPipeline p) : dev(dev), pipeline(p) {}
    ~VulkanRenderPipeline() override;
    VulkanDevice& dev;
    VkPipeline pipeline;
};

// Records a layout change (and a full memory barrier) for every mip level of a texture.
void transition(VkCommandBuffer cb, VulkanTexture* t, VkImageLayout to) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = t->layout;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = t->image;
    b.subresourceRange = {t->aspect(), 0, t->mipLevels, 0, 1};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cb, &dep);
    t->layout = to;
}

// One mip level's layout change (the levels of a mip chain being built).
void transitionLevel(VkCommandBuffer cb, VulkanTexture* t, uint32_t level, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = t->image;
    b.subresourceRange = {t->aspect(), level, 1, 0, 1};
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cb, &dep);
}

// Fills levels 1.. from level 0 by successive linear blits, leaving the texture in its rest layout.
void recordMipmaps(VkCommandBuffer cb, VulkanTexture* t) {
    if (t->mipLevels <= 1) {
        transition(cb, t, t->restLayout());
        return;
    }
    transition(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    int32_t w = int32_t(t->w), h = int32_t(t->h), d = int32_t(t->d);
    for (uint32_t level = 1; level < t->mipLevels; ++level) {
        transitionLevel(cb, t, level - 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        const int32_t nw = std::max(1, w / 2), nh = std::max(1, h / 2), nd = std::max(1, d / 2);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
        blit.srcOffsets[1] = {w, h, d};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        blit.dstOffsets[1] = {nw, nh, nd};
        vkCmdBlitImage(cb, t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &blit, VK_FILTER_LINEAR);
        w = nw, h = nh, d = nd;
    }
    // Levels 0..n-2 are TRANSFER_SRC, the last TRANSFER_DST.
    const VkImageLayout rest = t->restLayout();
    for (uint32_t level = 0; level + 1 < t->mipLevels; ++level)
        transitionLevel(cb, t, level, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rest);
    transitionLevel(cb, t, t->mipLevels - 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, rest);
    t->layout = rest;
}

// ---- swapchain ------------------------------------------------------------------------------

class VulkanSwapchain final : public Swapchain {
public:
    VulkanSwapchain(VulkanDevice& dev, VkSurfaceKHR surface, const SwapchainDesc& d);
    ~VulkanSwapchain() override;
    Texture* acquireNextImage() override;
    void resize(uint32_t w, uint32_t h) override {
        if (w == wantW && h == wantH) return;
        wantW = w, wantH = h;
        dirty = true;
    }
    uint32_t width() const override { return wantW; }
    uint32_t height() const override { return wantH; }
    PixelFormat format() const override { return fmt; }
    void setCopyable(bool) override {}  // its images can always be copied from (when the surface allows)

    void recreate();
    void destroyImages();

    VulkanDevice& dev;
    VkSurfaceKHR surface;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    PixelFormat fmt;
    bool vsync;
    uint32_t wantW, wantH;
    bool dirty = true;
    std::vector<std::unique_ptr<VulkanTexture>> images;
    std::vector<VkSemaphore> renderDone;  // per image: signalled by the submit that presents it
    // Acquire semaphores, used round robin; each may be reused once the submit that waited on
    // it has completed (its timeline value).
    std::vector<VkSemaphore> acquired;
    std::vector<uint64_t> acquiredUse;
    uint32_t nextAcquire = 0;
    uint32_t current = UINT32_MAX;            // the image acquired and not yet presented
    VkSemaphore currentAcquired = VK_NULL_HANDLE;
    size_t currentAcquiredIndex = 0;
};

// ---- command list ---------------------------------------------------------------------------

struct RingChunk {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint8_t* mapped = nullptr;
    size_t size = 0;
};

// What one of the kMaxFramesInFlight command lists in flight owns.
struct Frame {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkQueryPool queries = VK_NULL_HANDLE;
    bool timed = false;   // its queries hold a completed list's times
    uint64_t value = 0;   // timeline value of the last list submitted from it
    std::vector<RingChunk> ring;
    size_t ringChunk = 0, ringOffset = 0;
};

class VulkanCommandList final : public CommandList {
public:
    VulkanCommandList(VulkanDevice& dev, Frame& frame);
    ~VulkanCommandList() override {
        if (!committed) commit();
    }

    void beginRenderPass(const RenderPassDesc& d) override;
    void endRenderPass() override;
    void setViewport(float x, float y, float w, float h) override;
    void setPipeline(RenderPipeline* p) override;
    void setBuffer(ShaderStage stage, uint32_t slot, Buffer* b, size_t offset) override;
    void setBytes(ShaderStage stage, uint32_t slot, const void* data, size_t size) override;
    void setTexture(ShaderStage stage, uint32_t slot, Texture* t) override;
    void draw(PrimitiveTopology topo, uint32_t count, uint32_t first, uint32_t instances) override;
    void drawIndexed(PrimitiveTopology topo, uint32_t count, Buffer* indices, size_t offset) override;
    void generateMipmaps(Texture* t) override;
    void copyTexture(Texture* src, Texture* dst) override;
    void onCompleted(std::function<void()> fn) override { completions.push_back(std::move(fn)); }
    void present(Swapchain* s) override;
    void commit() override;
    void waitUntilCompleted() override;

private:
    void resetBindings();
    void flushBindings();
    VkDescriptorBufferInfo& bufferSlot(ShaderStage stage, uint32_t slot);

    VulkanDevice& dev;
    Frame& frame;
    VkCommandBuffer cb;
    bool inPass = false;
    VulkanTexture* colorTarget = nullptr;
    VkDescriptorBufferInfo buffers[2 * kSlots]{};
    VkDescriptorImageInfo images[kSlots]{};
    bool bindingsDirty = true;
    VulkanSwapchain* presenting = nullptr;
    std::vector<std::function<void()>> completions;
    uint64_t value = 0;
    bool committed = false;
};

// ---- device ---------------------------------------------------------------------------------

class VulkanDevice final : public Device {
public:
    VulkanDevice();
    ~VulkanDevice() override;

    Backend backend() const override { return Backend::Vulkan; }
    std::string name() const override { return props.deviceName; }

    void loadShaderLibrary(const std::string& path) override;
    std::unique_ptr<Buffer> createBuffer(const BufferDesc& desc) override;
    std::unique_ptr<Texture> createTexture(const TextureDesc& desc) override;
    std::unique_ptr<RenderPipeline> createRenderPipeline(const RenderPipelineDesc& desc) override;
    std::unique_ptr<Swapchain> createSwapchain(const SwapchainDesc& desc) override;
    std::unique_ptr<Texture> createTextureFromSurface(void*, uint32_t, uint32_t, PixelFormat) override {
        throw std::runtime_error("textures over shared OS surfaces are not supported by the Vulkan backend yet");
    }
    std::unique_ptr<CommandList> beginCommandList() override;
    double lastGpuMilliseconds() const override { return gpuMs.load(); }
    void waitIdle() override;
    void uploadTexture(Texture* texture, const void* src, size_t bytesPerRow) override;
    void readTexture(Texture* texture, void* dst, size_t bytesPerRow) override;

    // Destroys a resource once the GPU is done with every command list that may use it.
    void retire(std::function<void()> destroy);
    // Frees what the GPU has finished with (all: everything, once the device is idle).
    void collectRetired(bool all = false);
    // Submits a recorded command list; returns its timeline value.
    uint64_t submit(VkCommandBuffer cb, VulkanSwapchain* presenting, std::vector<std::function<void()>> completions);
    void waitValue(uint64_t value);
    // Records and runs a one-off command buffer, waiting for it.
    void immediate(const std::function<void(VkCommandBuffer)>& record);
    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags want) const;
    VkDeviceMemory allocate(const VkMemoryRequirements& req, VkMemoryPropertyFlags want);
    RingChunk createRingChunk(size_t size);
    VkShaderModule shaderModule(const std::string& entry);

    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties props{};
    VkPhysicalDeviceMemoryProperties memProps{};
    VkDevice device = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;
    VkQueue queue = VK_NULL_HANDLE;
    std::mutex queueMutex;
    PFN_vkCmdPushDescriptorSetKHR pushDescriptorSet = nullptr;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    std::vector<VkSampler> samplers;
    std::vector<VkDescriptorImageInfo> samplerInfos;  // pushed at bindings kBindSamplers..
    size_t storageAlign = 16;
    float timestampPeriodNs = 0;  // 0: no timestamps on this queue

    VkSemaphore timeline = VK_NULL_HANDLE;
    std::atomic<uint64_t> submitted{0};
    std::atomic<int> openLists{0};
    Frame frames[kMaxFramesInFlight];
    uint32_t frameIndex = 0;
    std::atomic<double> gpuMs{0.0};

    std::mutex retiredMutex;
    std::vector<std::pair<uint64_t, std::function<void()>>> retired;

    std::mutex immediateMutex;
    VkCommandPool immediatePool = VK_NULL_HANDLE;
    VkFence immediateFence = VK_NULL_HANDLE;

    std::string shaderDir;
    std::unordered_map<std::string, VkShaderModule> modules;

    // Runs onCompleted callbacks as the GPU passes their command lists.
    std::thread completer;
    std::mutex completionMutex;
    std::condition_variable completionCv;
    std::deque<std::pair<uint64_t, std::vector<std::function<void()>>>> completionQueue;
    bool stopping = false;
};

VulkanBuffer::~VulkanBuffer() {
    VkDevice device = dev.device;
    VkBuffer b = buffer;
    VkDeviceMemory m = memory;
    dev.retire([device, b, m] {
        vkDestroyBuffer(device, b, nullptr);
        vkFreeMemory(device, m, nullptr);
    });
}

VulkanTexture::~VulkanTexture() {
    if (!dev) return;  // a swapchain image: the swapchain destroys its views
    VkDevice device = dev->device;
    VkImage i = image;
    VkDeviceMemory m = memory;
    VkImageView v = view, a = attachView;
    dev->retire([device, i, m, v, a] {
        if (a) vkDestroyImageView(device, a, nullptr);
        if (v) vkDestroyImageView(device, v, nullptr);
        vkDestroyImage(device, i, nullptr);
        vkFreeMemory(device, m, nullptr);
    });
}

VulkanRenderPipeline::~VulkanRenderPipeline() {
    VkDevice device = dev.device;
    VkPipeline p = pipeline;
    dev.retire([device, p] { vkDestroyPipeline(device, p, nullptr); });
}

VKAPI_ATTR VkBool32 VKAPI_CALL debugMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
                                            const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
        std::fprintf(stderr, "vulkan: %s\n", data->pMessage);
    return VK_FALSE;
}

bool hasExtension(const std::vector<VkExtensionProperties>& list, const char* name) {
    return std::any_of(list.begin(), list.end(), [&](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, name) == 0; });
}

VulkanDevice::VulkanDevice() {
    // SC_VK_VALIDATION=1: the Khronos validation layer, its messages on stderr.
    const char* v = std::getenv("SC_VK_VALIDATION");
    const bool validation = v && std::atoi(v) != 0;

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Stellar Cartography";
    app.pEngineName = "Stellar Cartography";
    app.apiVersion = VK_API_VERSION_1_3;
    std::vector<const char*> instanceExtensions = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XLIB_SURFACE_EXTENSION_NAME};
    std::vector<const char*> layers;
    if (validation) {
        instanceExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        layers.push_back("VK_LAYER_KHRONOS_validation");
    }
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = uint32_t(instanceExtensions.size());
    ici.ppEnabledExtensionNames = instanceExtensions.data();
    ici.enabledLayerCount = uint32_t(layers.size());
    ici.ppEnabledLayerNames = layers.data();
    VK_CHECK(vkCreateInstance(&ici, nullptr, &instance));
    if (validation) {
        VkDebugUtilsMessengerCreateInfoEXT mci{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        mci.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        mci.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                          VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        mci.pfnUserCallback = debugMessage;
        auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        if (create) VK_CHECK(create(instance, &mci, nullptr, &messenger));
    }

    // The GPU: a discrete one first; SC_GPU=text picks the first whose name contains it.
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(instance, &count, devices.data());
    const char* wanted = std::getenv("SC_GPU");
    const char* required[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME, VK_EXT_ROBUSTNESS_2_EXTENSION_NAME};
    int best = -1, bestScore = -1;
    std::string rejected;
    for (size_t i = 0; i < devices.size(); ++i) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(devices[i], &p);
        uint32_t n = 0;
        vkEnumerateDeviceExtensionProperties(devices[i], nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> exts(n);
        vkEnumerateDeviceExtensionProperties(devices[i], nullptr, &n, exts.data());
        bool ok = p.apiVersion >= VK_API_VERSION_1_3;
        for (const char* e : required) ok = ok && hasExtension(exts, e);
        if (!ok) {
            rejected += std::string(" ") + p.deviceName + " (needs Vulkan 1.3, push descriptors and robustness2);";
            continue;
        }
        int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
        if (wanted && std::strstr(p.deviceName, wanted)) score = 100;
        if (score > bestScore) best = int(i), bestScore = score;
    }
    if (best < 0) throw std::runtime_error("no suitable Vulkan GPU:" + rejected);
    physical = devices[size_t(best)];
    vkGetPhysicalDeviceProperties(physical, &props);
    vkGetPhysicalDeviceMemoryProperties(physical, &memProps);
    storageAlign = std::max<size_t>(16, props.limits.minStorageBufferOffsetAlignment);

    uint32_t qn = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &qn, nullptr);
    std::vector<VkQueueFamilyProperties> qprops(qn);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &qn, qprops.data());
    queueFamily = UINT32_MAX;
    for (uint32_t i = 0; i < qn; ++i)
        if (qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            queueFamily = i;
            break;
        }
    if (queueFamily == UINT32_MAX) throw std::runtime_error(std::string("no graphics queue on ") + props.deviceName);
    if (qprops[queueFamily].timestampValidBits > 0) timestampPeriodNs = props.limits.timestampPeriod;

    VkPhysicalDeviceFeatures supported;
    vkGetPhysicalDeviceFeatures(physical, &supported);
    VkPhysicalDeviceRobustness2FeaturesEXT robust{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT};
    robust.nullDescriptor = VK_TRUE;
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    f13.pNext = &robust;
    f13.dynamicRendering = VK_TRUE;
    f13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    f12.pNext = &f13;
    f12.timelineSemaphore = VK_TRUE;
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    features.pNext = &f12;
    features.features.largePoints = supported.largePoints;  // star tree cells are points up to 511 px
    features.features.samplerAnisotropy = supported.samplerAnisotropy;

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = queueFamily;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &features;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = uint32_t(std::size(required));
    dci.ppEnabledExtensionNames = required;
    VK_CHECK(vkCreateDevice(physical, &dci, nullptr, &device));
    vkGetDeviceQueue(device, queueFamily, 0, &queue);
    pushDescriptorSet = reinterpret_cast<PFN_vkCmdPushDescriptorSetKHR>(vkGetDeviceProcAddr(device, "vkCmdPushDescriptorSetKHR"));
    if (!pushDescriptorSet) throw std::runtime_error("vkCmdPushDescriptorSetKHR is missing");

    // Samplers, in the order of shaders/vulkan/Common.glsl's bindings 12.. (Metal's constexpr samplers).
    auto sampler = [&](VkSamplerAddressMode u, VkSamplerAddressMode v, bool mips, float anisotropy, bool border) {
        VkSamplerCreateInfo s{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        s.magFilter = s.minFilter = VK_FILTER_LINEAR;
        s.mipmapMode = mips ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
        s.addressModeU = u;
        s.addressModeV = s.addressModeW = v;
        s.maxLod = mips ? VK_LOD_CLAMP_NONE : 0.0f;  // no mip filter: the top level only, as Metal's
        if (anisotropy > 1.0f && features.features.samplerAnisotropy) {
            s.anisotropyEnable = VK_TRUE;
            s.maxAnisotropy = std::min(anisotropy, props.limits.maxSamplerAnisotropy);
        }
        if (border) s.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
        VkSampler out;
        VK_CHECK(vkCreateSampler(device, &s, nullptr, &out));
        samplers.push_back(out);
    };
    const auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, repeat = VK_SAMPLER_ADDRESS_MODE_REPEAT,
               border = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    sampler(clamp, clamp, false, 1, false);     // 12 sLinearClamp
    sampler(clamp, clamp, true, 1, false);      // 13 sLinearMipClamp
    sampler(repeat, repeat, true, 1, false);    // 14 sLinearMipRepeat
    sampler(repeat, repeat, true, 4, false);    // 15 sMap
    sampler(repeat, clamp, true, 8, false);     // 16 sDome
    sampler(border, border, true, 8, true);     // 17 sCard

    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (uint32_t i = 0; i < kPushedBindings; ++i) {
        VkDescriptorSetLayoutBinding b{};
        b.binding = i;
        b.descriptorCount = 1;
        b.descriptorType = i < kBindFragmentTextures ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        b.stageFlags = i < kBindFragmentBuffers ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings.push_back(b);
    }
    // The samplers are pushed with every flush rather than baked in as immutable samplers: the
    // NVIDIA driver (595) ignored immutable samplers in this push-descriptor layout and sampled
    // with nearest filtering, which showed bright stars' bloom as blocks.
    if (samplers.size() != kSamplers) throw std::logic_error("sampler count does not match kSamplers");
    for (VkSampler smp : samplers) samplerInfos.push_back({smp, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED});
    for (uint32_t i = 0; i < samplers.size(); ++i) {
        VkDescriptorSetLayoutBinding b{};
        b.binding = kBindSamplers + i;
        b.descriptorCount = 1;
        b.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings.push_back(b);
    }
    VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
    lci.bindingCount = uint32_t(bindings.size());
    lci.pBindings = bindings.data();
    VK_CHECK(vkCreateDescriptorSetLayout(device, &lci, nullptr, &setLayout));
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &setLayout;
    VK_CHECK(vkCreatePipelineLayout(device, &plci, nullptr, &pipelineLayout));

    VkSemaphoreTypeCreateInfo tci{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    tci.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    sci.pNext = &tci;
    VK_CHECK(vkCreateSemaphore(device, &sci, nullptr, &timeline));

    for (Frame& f : frames) {
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pci.queueFamilyIndex = queueFamily;
        VK_CHECK(vkCreateCommandPool(device, &pci, nullptr, &f.pool));
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = f.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(device, &ai, &f.cb));
        if (timestampPeriodNs > 0) {
            VkQueryPoolCreateInfo qpi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            qpi.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qpi.queryCount = 2;
            VK_CHECK(vkCreateQueryPool(device, &qpi, nullptr, &f.queries));
        }
    }
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = queueFamily;
    VK_CHECK(vkCreateCommandPool(device, &pci, nullptr, &immediatePool));
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VK_CHECK(vkCreateFence(device, &fci, nullptr, &immediateFence));

    completer = std::thread([this] {
        for (;;) {
            std::pair<uint64_t, std::vector<std::function<void()>>> item;
            {
                std::unique_lock lock(completionMutex);
                completionCv.wait(lock, [this] { return stopping || !completionQueue.empty(); });
                if (completionQueue.empty()) return;  // stopping, nothing left
                item = std::move(completionQueue.front());
                completionQueue.pop_front();
            }
            waitValue(item.first);
            for (auto& fn : item.second) fn();
        }
    });
}

VulkanDevice::~VulkanDevice() {
    waitIdle();
    {
        std::lock_guard lock(completionMutex);
        stopping = true;
    }
    completionCv.notify_all();
    if (completer.joinable()) completer.join();
    collectRetired(true);  // idle: nothing is in flight
    for (Frame& f : frames) {
        for (RingChunk& c : f.ring) {
            vkDestroyBuffer(device, c.buffer, nullptr);
            vkFreeMemory(device, c.memory, nullptr);
        }
        if (f.queries) vkDestroyQueryPool(device, f.queries, nullptr);
        vkDestroyCommandPool(device, f.pool, nullptr);
    }
    vkDestroyCommandPool(device, immediatePool, nullptr);
    vkDestroyFence(device, immediateFence, nullptr);
    vkDestroySemaphore(device, timeline, nullptr);
    for (auto& [name, m] : modules) vkDestroyShaderModule(device, m, nullptr);
    vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
    vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
    for (VkSampler s : samplers) vkDestroySampler(device, s, nullptr);
    vkDestroyDevice(device, nullptr);
    if (messenger) {
        auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroy) destroy(instance, messenger, nullptr);
    }
    vkDestroyInstance(instance, nullptr);
}

void VulkanDevice::retire(std::function<void()> destroy) {
    // Any command list open now is submitted with a value at most this.
    const uint64_t value = submitted.load() + uint64_t(std::max(1, openLists.load()));
    std::lock_guard lock(retiredMutex);
    retired.emplace_back(value, std::move(destroy));
}

void VulkanDevice::collectRetired(bool all) {
    uint64_t done = UINT64_MAX;
    if (!all) vkGetSemaphoreCounterValue(device, timeline, &done);
    std::vector<std::function<void()>> now;
    {
        std::lock_guard lock(retiredMutex);
        auto it = std::stable_partition(retired.begin(), retired.end(), [done](const auto& r) { return r.first > done; });
        for (auto j = it; j != retired.end(); ++j) now.push_back(std::move(j->second));
        retired.erase(it, retired.end());
    }
    for (auto& fn : now) fn();
}

void VulkanDevice::waitValue(uint64_t value) {
    if (value == 0) return;
    VkSemaphoreWaitInfo wi{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &timeline;
    wi.pValues = &value;
    VK_CHECK(vkWaitSemaphores(device, &wi, UINT64_MAX));
}

void VulkanDevice::waitIdle() {
    waitValue(submitted.load());
    {
        std::lock_guard lock(queueMutex);
        vkQueueWaitIdle(queue);  // presents too
    }
    collectRetired();
}

uint32_t VulkanDevice::memoryType(uint32_t bits, VkMemoryPropertyFlags want) const {
    for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

VkDeviceMemory VulkanDevice::allocate(const VkMemoryRequirements& req, VkMemoryPropertyFlags want) {
    uint32_t type = memoryType(req.memoryTypeBits, want);
    if (type == UINT32_MAX && (want & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        type = memoryType(req.memoryTypeBits, want & ~VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == UINT32_MAX) throw std::runtime_error("no suitable Vulkan memory type");
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    VkDeviceMemory memory;
    VK_CHECK(vkAllocateMemory(device, &ai, nullptr, &memory));
    return memory;
}

void VulkanDevice::immediate(const std::function<void(VkCommandBuffer)>& record) {
    std::lock_guard lock(immediateMutex);
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = immediatePool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cb;
    VK_CHECK(vkAllocateCommandBuffers(device, &ai, &cb));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cb, &bi));
    record(cb);
    VK_CHECK(vkEndCommandBuffer(cb));
    VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cbi.commandBuffer = cb;
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.commandBufferInfoCount = 1;
    si.pCommandBufferInfos = &cbi;
    {
        std::lock_guard qlock(queueMutex);
        VK_CHECK(vkQueueSubmit2(queue, 1, &si, immediateFence));
    }
    VK_CHECK(vkWaitForFences(device, 1, &immediateFence, VK_TRUE, UINT64_MAX));
    vkResetFences(device, 1, &immediateFence);
    vkFreeCommandBuffers(device, immediatePool, 1, &cb);
}

void VulkanDevice::loadShaderLibrary(const std::string& path) {
    if (!std::filesystem::is_directory(path) || !std::filesystem::exists(path + "/fullscreenVertex.spv"))
        throw std::runtime_error("failed to load shader library " + path + ": not a directory of SPIR-V shaders");
    shaderDir = path;
}

VkShaderModule VulkanDevice::shaderModule(const std::string& entry) {
    if (auto it = modules.find(entry); it != modules.end()) return it->second;
    if (shaderDir.empty()) throw std::runtime_error("createRenderPipeline: no shader library loaded");
    const std::string file = shaderDir + "/" + entry + ".spv";
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("shader entry point missing: " + entry + " (" + file + ")");
    std::vector<char> code((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (code.empty() || code.size() % 4) throw std::runtime_error("not a SPIR-V file: " + file);
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = code.size();
    ci.pCode = reinterpret_cast<const uint32_t*>(code.data());
    VkShaderModule m;
    VK_CHECK(vkCreateShaderModule(device, &ci, nullptr, &m));
    modules.emplace(entry, m);
    return m;
}

std::unique_ptr<Buffer> VulkanDevice::createBuffer(const BufferDesc& d) {
    const bool cpu = d.memory == MemoryUsage::CpuToGpu;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = std::max<size_t>(d.size, 4);
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VkBuffer buffer;
    VK_CHECK(vkCreateBuffer(device, &bci, nullptr, &buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, buffer, &req);
    VkDeviceMemory memory;
    try {
        memory = allocate(req, cpu ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                   : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    } catch (const std::exception& e) {
        vkDestroyBuffer(device, buffer, nullptr);
        throw std::runtime_error("buffer allocation failed: " + d.debugName + ": " + e.what());
    }
    VK_CHECK(vkBindBufferMemory(device, buffer, memory, 0));
    void* mapped = nullptr;
    if (cpu) {
        VK_CHECK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapped));
        if (d.initialData) std::memcpy(mapped, d.initialData, d.size);
    } else if (d.initialData) {
        auto staging = createBuffer({.size = d.size, .memory = MemoryUsage::CpuToGpu, .initialData = d.initialData,
                                     .debugName = d.debugName + " (staging)"});
        VkBuffer src = static_cast<VulkanBuffer*>(staging.get())->buffer;
        immediate([&](VkCommandBuffer cb) {
            VkBufferCopy region{0, 0, d.size};
            vkCmdCopyBuffer(cb, src, buffer, 1, &region);
        });
    }
    return std::make_unique<VulkanBuffer>(*this, buffer, memory, d.size, mapped);
}

std::unique_ptr<Texture> VulkanDevice::createTexture(const TextureDesc& d) {
    auto t = std::make_unique<VulkanTexture>();
    t->dev = this;
    t->w = d.width, t->h = d.height, t->d = std::max(1u, d.depth);
    t->fmt = d.format;
    t->usage = d.usage;
    if (d.mipmapped) {
        uint32_t m = std::max({t->w, t->h, t->d}), levels = 1;
        while (m > 1) m >>= 1, ++levels;
        t->mipLevels = levels;
    }
    const bool depth = t->isDepth();
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = t->d > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    ici.format = toVk(d.format);
    ici.extent = {t->w, t->h, t->d};
    ici.mipLevels = t->mipLevels;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    if (depth) {
        ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    } else {
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (d.usage & TextureUsage::RenderTarget) ici.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (d.usage & TextureUsage::ShaderWrite) ici.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    }
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK_CHECK(vkCreateImage(device, &ici, nullptr, &t->image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, t->image, &req);
    try {
        t->memory = allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    } catch (const std::exception& e) {
        vkDestroyImage(device, t->image, nullptr);
        t->dev = nullptr;
        throw std::runtime_error("texture allocation failed: " + d.debugName + ": " + e.what());
    }
    VK_CHECK(vkBindImageMemory(device, t->image, t->memory, 0));

    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = t->image;
    vci.viewType = t->d > 1 ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    vci.format = ici.format;
    vci.subresourceRange = {t->aspect(), 0, t->mipLevels, 0, 1};
    VK_CHECK(vkCreateImageView(device, &vci, nullptr, &t->view));
    if ((d.usage & TextureUsage::RenderTarget) || depth) {
        vci.subresourceRange.levelCount = 1;
        VK_CHECK(vkCreateImageView(device, &vci, nullptr, &t->attachView));
    }
    // A texture the shaders read must be readable before anything writes it (it may be bound
    // empty); one they do not read is laid out by its first render pass.
    if (!depth && (d.usage & TextureUsage::ShaderRead)) immediate([&](VkCommandBuffer cb) { transition(cb, t.get(), t->restLayout()); });
    return t;
}

std::unique_ptr<RenderPipeline> VulkanDevice::createRenderPipeline(const RenderPipelineDesc& d) {
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = shaderModule(d.vertexEntry);
    stages[0].pName = "main";
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = shaderModule(d.fragmentEntry);
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    // The draw call gives the topology (dynamic state); the pipeline fixes its class.
    assembly.topology = d.topology == PrimitiveTopology::Point                                         ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST
                        : (d.topology == PrimitiveTopology::Line || d.topology == PrimitiveTopology::LineStrip) ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST
                                                                                                         : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    if (d.depthFormat != PixelFormat::Undefined) {
        depth.depthTestEnable = VK_TRUE;
        depth.depthCompareOp = d.depthTest ? VK_COMPARE_OP_LESS : VK_COMPARE_OP_ALWAYS;
        depth.depthWriteEnable = d.depthWrite ? VK_TRUE : VK_FALSE;
    }
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (d.blend != BlendMode::Opaque) {
        blend.blendEnable = VK_TRUE;
        blend.colorBlendOp = blend.alphaBlendOp = VK_BLEND_OP_ADD;
        switch (d.blend) {
            case BlendMode::Additive:
                blend.srcColorBlendFactor = blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                break;
            case BlendMode::Occlude:
                blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
                blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
                blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                break;
            case BlendMode::PremultipliedAlpha:
                blend.srcColorBlendFactor = blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
                blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                break;
            default:  // Alpha
                blend.srcColorBlendFactor = blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
                blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                break;
        }
    }
    VkPipelineColorBlendStateCreateInfo blendState{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blendState.attachmentCount = 1;
    blendState.pAttachments = &blend;
    const VkDynamicState dynamics[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = uint32_t(std::size(dynamics));
    dynamic.pDynamicStates = dynamics;

    const VkFormat colorFormat = toVk(d.colorFormat);
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &colorFormat;
    rendering.depthAttachmentFormat = toVk(d.depthFormat);

    VkGraphicsPipelineCreateInfo pci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pci.pNext = &rendering;
    pci.stageCount = 2;
    pci.pStages = stages;
    pci.pVertexInputState = &vertexInput;
    pci.pInputAssemblyState = &assembly;
    pci.pViewportState = &viewport;
    pci.pRasterizationState = &raster;
    pci.pMultisampleState = &multisample;
    pci.pDepthStencilState = &depth;
    pci.pColorBlendState = &blendState;
    pci.pDynamicState = &dynamic;
    pci.layout = pipelineLayout;
    VkPipeline pipeline;
    const VkResult r = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pci, nullptr, &pipeline);
    if (r != VK_SUCCESS) throw std::runtime_error("pipeline " + d.debugName + ": " + resultName(r));
    return std::make_unique<VulkanRenderPipeline>(*this, pipeline);
}

std::unique_ptr<Swapchain> VulkanDevice::createSwapchain(const SwapchainDesc& d) {
    const auto* xs = static_cast<const XlibSurface*>(d.nativeSurface);
    if (!xs || !xs->display) throw std::runtime_error("createSwapchain: no X11 window");
    VkXlibSurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR};
    sci.dpy = static_cast<Display*>(xs->display);
    sci.window = xs->window;
    VkSurfaceKHR surface;
    VK_CHECK(vkCreateXlibSurfaceKHR(instance, &sci, nullptr, &surface));
    VkBool32 supported = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(physical, queueFamily, surface, &supported);
    if (!supported) {
        vkDestroySurfaceKHR(instance, surface, nullptr);
        throw std::runtime_error(std::string(props.deviceName) + " cannot present to this window");
    }
    return std::make_unique<VulkanSwapchain>(*this, surface, d);
}

RingChunk VulkanDevice::createRingChunk(size_t size) {
    RingChunk c;
    c.size = size;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    VK_CHECK(vkCreateBuffer(device, &bci, nullptr, &c.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, c.buffer, &req);
    c.memory = allocate(req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VK_CHECK(vkBindBufferMemory(device, c.buffer, c.memory, 0));
    void* p;
    VK_CHECK(vkMapMemory(device, c.memory, 0, VK_WHOLE_SIZE, 0, &p));
    c.mapped = static_cast<uint8_t*>(p);
    return c;
}

std::unique_ptr<CommandList> VulkanDevice::beginCommandList() {
    Frame& f = frames[frameIndex];
    frameIndex = (frameIndex + 1) % kMaxFramesInFlight;
    waitValue(f.value);  // the list last submitted from this slot is done
    if (f.timed && f.queries) {
        uint64_t t[2];
        if (vkGetQueryPoolResults(device, f.queries, 0, 2, sizeof t, t, sizeof t[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && t[1] > t[0])
            gpuMs.store(double(t[1] - t[0]) * timestampPeriodNs * 1e-6);
    }
    f.timed = false;
    collectRetired();
    VK_CHECK(vkResetCommandPool(device, f.pool, 0));
    f.ringChunk = 0, f.ringOffset = 0;
    ++openLists;
    return std::make_unique<VulkanCommandList>(*this, f);
}

uint64_t VulkanDevice::submit(VkCommandBuffer cb, VulkanSwapchain* presenting, std::vector<std::function<void()>> completions) {
    std::lock_guard lock(queueMutex);
    const uint64_t value = submitted.load() + 1;

    VkCommandBufferSubmitInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cbi.commandBuffer = cb;
    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    VkSemaphoreSubmitInfo signals[2]{};
    signals[0].sType = signals[1].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signals[0].semaphore = timeline;
    signals[0].value = value;
    signals[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.commandBufferInfoCount = 1;
    si.pCommandBufferInfos = &cbi;
    si.signalSemaphoreInfoCount = 1;
    si.pSignalSemaphoreInfos = signals;
    if (presenting) {
        wait.semaphore = presenting->currentAcquired;
        wait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        si.waitSemaphoreInfoCount = 1;
        si.pWaitSemaphoreInfos = &wait;
        signals[1].semaphore = presenting->renderDone[presenting->current];
        signals[1].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        si.signalSemaphoreInfoCount = 2;
        presenting->acquiredUse[presenting->currentAcquiredIndex] = value;
    }
    VK_CHECK(vkQueueSubmit2(queue, 1, &si, VK_NULL_HANDLE));
    submitted.store(value);

    if (presenting) {
        VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &presenting->renderDone[presenting->current];
        pi.swapchainCount = 1;
        pi.pSwapchains = &presenting->swapchain;
        pi.pImageIndices = &presenting->current;
        const VkResult r = vkQueuePresentKHR(queue, &pi);
        if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) presenting->dirty = true;
        else if (r != VK_SUCCESS) check(r, "vkQueuePresentKHR");
        presenting->current = UINT32_MAX;
        presenting->currentAcquired = VK_NULL_HANDLE;
    }
    if (!completions.empty()) {
        {
            std::lock_guard clock(completionMutex);
            completionQueue.emplace_back(value, std::move(completions));
        }
        completionCv.notify_one();
    }
    return value;
}

void VulkanDevice::uploadTexture(Texture* texture, const void* src, size_t bytesPerRow) {
    auto* t = static_cast<VulkanTexture*>(texture);
    const size_t bytes = bytesPerRow * t->h * t->d;
    auto staging = createBuffer({.size = bytes, .memory = MemoryUsage::CpuToGpu, .initialData = src, .debugName = "upload"});
    VkBuffer buf = static_cast<VulkanBuffer*>(staging.get())->buffer;
    immediate([&](VkCommandBuffer cb) {
        transition(cb, t, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy region{};
        region.bufferRowLength = uint32_t(bytesPerRow / bytesPerPixel(t->fmt));
        region.bufferImageHeight = t->h;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {t->w, t->h, t->d};
        vkCmdCopyBufferToImage(cb, buf, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        recordMipmaps(cb, t);  // or just back to its rest layout when it has one level
    });
}

void VulkanDevice::readTexture(Texture* texture, void* dst, size_t bytesPerRow) {
    auto* t = static_cast<VulkanTexture*>(texture);
    const size_t bytes = bytesPerRow * t->h;
    auto staging = createBuffer({.size = bytes, .memory = MemoryUsage::CpuToGpu, .debugName = "readback"});
    auto* sb = static_cast<VulkanBuffer*>(staging.get());
    immediate([&](VkCommandBuffer cb) {
        const VkImageLayout rest = t->layout == VK_IMAGE_LAYOUT_UNDEFINED ? t->restLayout() : t->layout;
        transition(cb, t, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy region{};
        region.bufferRowLength = uint32_t(bytesPerRow / bytesPerPixel(t->fmt));
        region.bufferImageHeight = t->h;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {t->w, t->h, 1};
        vkCmdCopyImageToBuffer(cb, t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sb->buffer, 1, &region);
        transition(cb, t, rest);
    });
    std::memcpy(dst, sb->mapped(), bytes);
}

// ---- swapchain ------------------------------------------------------------------------------

VulkanSwapchain::VulkanSwapchain(VulkanDevice& dev, VkSurfaceKHR surface, const SwapchainDesc& d)
    : dev(dev), surface(surface), fmt(d.format), vsync(d.vsync), wantW(d.width), wantH(d.height) {
    recreate();
}

VulkanSwapchain::~VulkanSwapchain() {
    dev.waitIdle();
    destroyImages();
    for (VkSemaphore s : acquired) vkDestroySemaphore(dev.device, s, nullptr);
    if (swapchain) vkDestroySwapchainKHR(dev.device, swapchain, nullptr);
    vkDestroySurfaceKHR(dev.instance, surface, nullptr);
}

void VulkanSwapchain::destroyImages() {
    for (auto& img : images) vkDestroyImageView(dev.device, img->attachView, nullptr);
    images.clear();
    for (VkSemaphore s : renderDone) vkDestroySemaphore(dev.device, s, nullptr);
    renderDone.clear();
}

void VulkanSwapchain::recreate() {
    dev.waitIdle();
    VkSurfaceCapabilitiesKHR caps;
    VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev.physical, surface, &caps));
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width = std::clamp(wantW, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(wantH, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (extent.width == 0 || extent.height == 0) return;  // minimised: try again later

    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(dev.physical, surface, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(n);
    vkGetPhysicalDeviceSurfaceFormatsKHR(dev.physical, surface, &n, formats.data());
    const VkFormat want = toVk(fmt);
    auto it = std::find_if(formats.begin(), formats.end(), [&](const VkSurfaceFormatKHR& f) {
        return f.format == want && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    });
    if (it == formats.end()) throw std::runtime_error("the window cannot show the swapchain's pixel format");

    vkGetPhysicalDeviceSurfacePresentModesKHR(dev.physical, surface, &n, nullptr);
    std::vector<VkPresentModeKHR> modes(n);
    vkGetPhysicalDeviceSurfacePresentModesKHR(dev.physical, surface, &n, modes.data());
    auto has = [&](VkPresentModeKHR m) { return std::find(modes.begin(), modes.end(), m) != modes.end(); };
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;  // vsync; always available
    if (!vsync) mode = has(VK_PRESENT_MODE_MAILBOX_KHR) ? VK_PRESENT_MODE_MAILBOX_KHR
                       : has(VK_PRESENT_MODE_IMMEDIATE_KHR) ? VK_PRESENT_MODE_IMMEDIATE_KHR
                                                            : VK_PRESENT_MODE_FIFO_KHR;

    uint32_t imageCount = std::max(caps.minImageCount, 3u);
    if (caps.maxImageCount > 0) imageCount = std::min(imageCount, caps.maxImageCount);
    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = surface;
    ci.minImageCount = imageCount;
    ci.imageFormat = it->format;
    ci.imageColorSpace = it->colorSpace;
    ci.imageExtent = extent;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    ci.presentMode = mode;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = swapchain;
    VkSwapchainKHR fresh;
    VK_CHECK(vkCreateSwapchainKHR(dev.device, &ci, nullptr, &fresh));
    destroyImages();
    if (swapchain) vkDestroySwapchainKHR(dev.device, swapchain, nullptr);
    swapchain = fresh;

    vkGetSwapchainImagesKHR(dev.device, swapchain, &n, nullptr);
    std::vector<VkImage> vkImages(n);
    vkGetSwapchainImagesKHR(dev.device, swapchain, &n, vkImages.data());
    VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (VkImage image : vkImages) {
        auto t = std::make_unique<VulkanTexture>();
        t->image = image;
        t->w = extent.width, t->h = extent.height;
        t->fmt = fmt;
        t->usage = TextureUsage::RenderTarget;
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = it->format;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VK_CHECK(vkCreateImageView(dev.device, &vci, nullptr, &t->attachView));
        images.push_back(std::move(t));
        VkSemaphore s;
        VK_CHECK(vkCreateSemaphore(dev.device, &sci, nullptr, &s));
        renderDone.push_back(s);
    }
    while (acquired.size() < images.size() + 1) {
        VkSemaphore s;
        VK_CHECK(vkCreateSemaphore(dev.device, &sci, nullptr, &s));
        acquired.push_back(s);
        acquiredUse.push_back(0);
    }
    dirty = false;
}

Texture* VulkanSwapchain::acquireNextImage() {
    if (dirty) recreate();
    if (dirty || !swapchain) return nullptr;  // minimised
    const size_t k = nextAcquire;
    nextAcquire = uint32_t((nextAcquire + 1) % acquired.size());
    dev.waitValue(acquiredUse[k]);  // the submit that last waited on it is done
    uint32_t index = 0;
    const VkResult r = vkAcquireNextImageKHR(dev.device, swapchain, UINT64_MAX, acquired[k], VK_NULL_HANDLE, &index);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        dirty = true;
        return nullptr;
    }
    if (r == VK_SUBOPTIMAL_KHR) dirty = true;  // usable now; rebuilt after this frame
    else check(r, "vkAcquireNextImageKHR");
    current = index;
    currentAcquired = acquired[k];
    currentAcquiredIndex = k;
    images[index]->layout = VK_IMAGE_LAYOUT_UNDEFINED;  // contents are undefined after acquire
    return images[index].get();
}

// ---- command list ---------------------------------------------------------------------------

VulkanCommandList::VulkanCommandList(VulkanDevice& dev, Frame& frame) : dev(dev), frame(frame), cb(frame.cb) {
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cb, &bi));
    if (frame.queries) {
        vkCmdResetQueryPool(cb, frame.queries, 0, 2);
        vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_NONE, frame.queries, 0);
    }
    resetBindings();
}

void VulkanCommandList::resetBindings() {
    for (auto& b : buffers) b = {VK_NULL_HANDLE, 0, VK_WHOLE_SIZE};
    for (auto& i : images) i = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    bindingsDirty = true;
}

void VulkanCommandList::flushBindings() {
    if (!bindingsDirty) return;
    VkWriteDescriptorSet writes[kPushedBindings + kSamplers]{};
    for (uint32_t i = 0; i < kPushedBindings; ++i) {
        VkWriteDescriptorSet& w = writes[i];
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstBinding = i;
        w.descriptorCount = 1;
        if (i < kBindFragmentTextures) {
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w.pBufferInfo = &buffers[i];
        } else {
            w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            w.pImageInfo = &images[i - kBindFragmentTextures];
        }
    }
    for (uint32_t i = 0; i < kSamplers; ++i) {
        VkWriteDescriptorSet& w = writes[kPushedBindings + i];
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstBinding = kBindSamplers + i;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        w.pImageInfo = &dev.samplerInfos[i];
    }
    dev.pushDescriptorSet(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, dev.pipelineLayout, 0, kPushedBindings + kSamplers, writes);
    bindingsDirty = false;
}

void VulkanCommandList::beginRenderPass(const RenderPassDesc& d) {
    auto* color = static_cast<VulkanTexture*>(d.colorTarget);
    auto* depth = static_cast<VulkanTexture*>(d.depthTarget);
    // A load of an image never written yet (a fresh swapchain image) reads undefined contents,
    // as Metal's would.
    transition(cb, color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = color->attachView;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = d.load == LoadOp::Clear ? VK_ATTACHMENT_LOAD_OP_CLEAR
                : d.load == LoadOp::Load ? VK_ATTACHMENT_LOAD_OP_LOAD
                                         : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    ca.clearValue.color = {{d.clear.r, d.clear.g, d.clear.b, d.clear.a}};
    VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {color->w, color->h}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    if (depth) {
        depth->layout = VK_IMAGE_LAYOUT_UNDEFINED;  // cleared, never kept (RenderPassDesc)
        transition(cb, depth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        da.imageView = depth->attachView;
        da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        da.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        da.clearValue.depthStencil = {1.0f, 0};
        ri.pDepthAttachment = &da;
    }
    vkCmdBeginRendering(cb, &ri);
    inPass = true;
    colorTarget = color;
    setViewport(0, 0, float(color->w), float(color->h));
    const VkRect2D scissor{{0, 0}, {color->w, color->h}};
    vkCmdSetScissor(cb, 0, 1, &scissor);
    resetBindings();
}

void VulkanCommandList::endRenderPass() {
    if (!inPass) return;
    vkCmdEndRendering(cb);
    inPass = false;
    // Back to where it rests, so later passes can sample it.
    if (colorTarget->layout != colorTarget->restLayout()) transition(cb, colorTarget, colorTarget->restLayout());
    colorTarget = nullptr;
}

void VulkanCommandList::setViewport(float x, float y, float w, float h) {
    // Flipped: y up in clip space, as Metal's.
    const VkViewport vp{x, y + h, w, -h, 0.0f, 1.0f};
    vkCmdSetViewport(cb, 0, 1, &vp);
}

void VulkanCommandList::setPipeline(RenderPipeline* p) {
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, static_cast<VulkanRenderPipeline*>(p)->pipeline);
}

VkDescriptorBufferInfo& VulkanCommandList::bufferSlot(ShaderStage stage, uint32_t slot) {
    if (slot >= kSlots) throw std::runtime_error("buffer slot " + std::to_string(slot) + " is beyond the Vulkan backend's slots");
    return buffers[(stage == ShaderStage::Vertex ? kBindVertexBuffers : kBindFragmentBuffers) + slot];
}

void VulkanCommandList::setBuffer(ShaderStage stage, uint32_t slot, Buffer* b, size_t offset) {
    auto* vb = static_cast<VulkanBuffer*>(b);
    if (offset % dev.storageAlign != 0) {
        // Storage buffers bind at aligned offsets only; copy what follows into the ring instead.
        if (!vb->mapped_) throw std::runtime_error("setBuffer: unaligned offset into a GPU-only buffer");
        setBytes(stage, slot, static_cast<uint8_t*>(vb->mapped_) + offset, std::min<size_t>(vb->size_ - offset, 64 * 1024));
        return;
    }
    bufferSlot(stage, slot) = {vb->buffer, offset, VK_WHOLE_SIZE};
    bindingsDirty = true;
}

void VulkanCommandList::setBytes(ShaderStage stage, uint32_t slot, const void* data, size_t size) {
    const size_t aligned = (size + dev.storageAlign - 1) / dev.storageAlign * dev.storageAlign;
    if (frame.ringChunk < frame.ring.size() && frame.ringOffset + aligned > frame.ring[frame.ringChunk].size)
        ++frame.ringChunk, frame.ringOffset = 0;
    if (frame.ringChunk == frame.ring.size()) frame.ring.push_back(dev.createRingChunk(std::max(kRingChunk, aligned)));
    RingChunk& c = frame.ring[frame.ringChunk];
    std::memcpy(c.mapped + frame.ringOffset, data, size);
    bufferSlot(stage, slot) = {c.buffer, frame.ringOffset, size};
    frame.ringOffset += aligned;
    bindingsDirty = true;
}

void VulkanCommandList::setTexture(ShaderStage stage, uint32_t slot, Texture* t) {
    if (stage != ShaderStage::Fragment || slot >= kSlots)
        throw std::runtime_error("the Vulkan backend binds fragment-stage textures in slots 0..3 only");
    auto* vt = static_cast<VulkanTexture*>(t);
    images[slot] = {VK_NULL_HANDLE, vt->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    bindingsDirty = true;
}

void VulkanCommandList::draw(PrimitiveTopology topo, uint32_t count, uint32_t first, uint32_t instances) {
    flushBindings();
    vkCmdSetPrimitiveTopology(cb, toVk(topo));
    vkCmdDraw(cb, count, instances, first, 0);
}

void VulkanCommandList::drawIndexed(PrimitiveTopology topo, uint32_t count, Buffer* indices, size_t offset) {
    flushBindings();
    vkCmdSetPrimitiveTopology(cb, toVk(topo));
    vkCmdBindIndexBuffer(cb, static_cast<VulkanBuffer*>(indices)->buffer, offset, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(cb, count, 1, 0, 0, 0);
}

void VulkanCommandList::generateMipmaps(Texture* t) { recordMipmaps(cb, static_cast<VulkanTexture*>(t)); }

void VulkanCommandList::copyTexture(Texture* src, Texture* dst) {
    auto* s = static_cast<VulkanTexture*>(src);
    auto* d = static_cast<VulkanTexture*>(dst);
    const VkImageLayout sRest = s->layout, dRest = d->restLayout();
    transition(cb, s, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    d->layout = VK_IMAGE_LAYOUT_UNDEFINED;  // overwritten whole
    transition(cb, d, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageCopy region{};
    region.srcSubresource = region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {d->w, d->h, 1};
    vkCmdCopyImage(cb, s->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    transition(cb, s, sRest == VK_IMAGE_LAYOUT_UNDEFINED ? s->restLayout() : sRest);
    transition(cb, d, dRest);
}

void VulkanCommandList::present(Swapchain* s) {
    auto* sc = static_cast<VulkanSwapchain*>(s);
    if (sc->current == UINT32_MAX) return;  // nothing acquired
    transition(cb, sc->images[sc->current].get(), VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    presenting = sc;
}

void VulkanCommandList::commit() {
    if (committed) return;
    committed = true;
    if (inPass) endRenderPass();
    if (frame.queries) {
        vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, frame.queries, 1);
        frame.timed = true;
    }
    VK_CHECK(vkEndCommandBuffer(cb));
    value = dev.submit(cb, presenting, std::move(completions));
    frame.value = value;
    --dev.openLists;
}

void VulkanCommandList::waitUntilCompleted() { dev.waitValue(value); }

}  // namespace

std::unique_ptr<Device> createVulkanDevice() { return std::make_unique<VulkanDevice>(); }

}  // namespace sc::rhi
