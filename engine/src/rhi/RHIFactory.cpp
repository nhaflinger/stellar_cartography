#include "rhi/RHI.h"

#include <stdexcept>

namespace sc::rhi {

#if SC_RHI_METAL
std::unique_ptr<Device> createMetalDevice();
#endif
#if SC_RHI_VULKAN
std::unique_ptr<Device> createVulkanDevice();
#endif

std::unique_ptr<Device> createDevice(Backend backend) {
    switch (backend) {
#if SC_RHI_METAL
        case Backend::Metal: return createMetalDevice();
#endif
#if SC_RHI_VULKAN
        case Backend::Vulkan: return createVulkanDevice();
#endif
        default: break;
    }
    throw std::runtime_error("requested RHI backend is not compiled into this build");
}

Backend defaultBackend() {
#if SC_RHI_METAL
    return Backend::Metal;
#else
    return Backend::Vulkan;
#endif
}

}  // namespace sc::rhi
