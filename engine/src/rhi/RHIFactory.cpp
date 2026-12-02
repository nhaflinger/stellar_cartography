#include "rhi/RHI.h"

#include <stdexcept>

namespace sc::rhi {

#if SC_RHI_METAL
std::unique_ptr<Device> createMetalDevice();
#endif

std::unique_ptr<Device> createDevice(Backend backend) {
    switch (backend) {
#if SC_RHI_METAL
        case Backend::Metal: return createMetalDevice();
#endif
        default: break;
    }
    throw std::runtime_error("requested RHI backend is not compiled into this build");
}

}  // namespace sc::rhi
