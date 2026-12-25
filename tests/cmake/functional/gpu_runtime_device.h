// The device that functional_gpu_runtime renders on, standing in for the host's (gpu_runtime.cpp): the system's
// default Metal device on Apple's platforms (gpu_runtime_metal.mm), an OpenCL device elsewhere
// (gpu_runtime_opencl.cpp; SX_OPENCL_PLATFORM picks a platform whose name contains it, such as "Portable" for PoCL).
#ifndef SX_GPU_RUNTIME_DEVICE_H
#define SX_GPU_RUNTIME_DEVICE_H

#include <cstddef>
#include <memory>
#include <string>

#include "ofxsGPU.h"

namespace SxGPU {
class Device
{
public:
    virtual ~Device() = default;

    virtual OFX::GPUApiEnum api() const = 0;
    /// the in-order queue that the renders get, as the host passes it (a cl_command_queue, an id<MTLCommandQueue>)
    virtual void* queue() = 0;
    /// an out-of-order queue of the same device, which the layer must refuse; null where the API has none
    virtual void* outOfOrderQueue() = 0;
    /// a buffer of bytes, a copy of init if not null, that the test reads back
    virtual void* newBuffer(std::size_t bytes, const void* init) = 0;
    /// waits for the work queued so far, and copies the buffer into out
    virtual void read(void* buffer, std::size_t bytes, void* out) = 0;
    virtual void release(void* buffer) = 0;
};

/// the device, or null with the reason in *why
std::unique_ptr<Device> openDevice(std::string* why);
} // namespace SxGPU

#endif
