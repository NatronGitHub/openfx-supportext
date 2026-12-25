// The Metal device of functional_gpu_runtime (gpu_runtime_device.h): the system's default device, a new queue,
// and shared buffers that the test reads back once a later command buffer of the queue has completed.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <cstring>

#include "gpu_runtime_device.h"

namespace SxGPU {
namespace {
class MetalDevice
    : public Device
{
public:
    MetalDevice(id<MTLDevice> device,
                id<MTLCommandQueue> queue)
        : _device(device)
        , _queue(queue)
    {
    }

    OFX::GPUApiEnum api() const override { return OFX::GPUApiEnum::eGPUApiMetal; }
    void* queue() override { return (__bridge void*)_queue; }
    void* outOfOrderQueue() override { return nullptr; }

    void* newBuffer(std::size_t bytes,
                    const void* init) override
    {
        id<MTLBuffer> b = init ? [_device newBufferWithBytes:init length:bytes options:MTLResourceStorageModeShared]
                               : [_device newBufferWithLength:bytes options:MTLResourceStorageModeShared];

        return (__bridge_retained void*)b; // the test owns it until release()
    }

    void read(void* buffer,
              std::size_t bytes,
              void* out) override
    {
        // the command buffers of a queue run in order: once this one completes, the render's have
        id<MTLCommandBuffer> cb = [_queue commandBuffer];
        [cb commit];
        [cb waitUntilCompleted];
        std::memcpy(out, [(__bridge id<MTLBuffer>)buffer contents], bytes);
    }

    void release(void* buffer) override
    {
        CFRelease(buffer); // the reference that newBuffer() retained
    }

private:
    id<MTLDevice> _device;
    id<MTLCommandQueue> _queue;
};
} // namespace

std::unique_ptr<Device>
openDevice(std::string* why)
{
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (!device) {
        *why = "no Metal device";

        return nullptr;
    }
    id<MTLCommandQueue> queue = [device newCommandQueue];
    if (!queue) {
        *why = "no Metal command queue";

        return nullptr;
    }

    return std::unique_ptr<Device>( new MetalDevice(device, queue) );
}
} // namespace SxGPU
