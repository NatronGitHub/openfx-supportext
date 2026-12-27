// The Metal device of functional_gpu_runtime (gpu_runtime_device.h): the system's default device, a new queue,
// and shared buffers that the test reads back once a later command buffer of the queue has completed; a shared event
// that a command buffer waits for holds the queue, and an object that answers a command buffer's status and error
// stands for a failed or a queued one.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <cstring>
#include <string>

#include "gpu_runtime_device.h"

// a command buffer as the layer sees it, its status and its error: failed, or committed and not yet run
@interface SxFakeCommandBuffer : NSObject
@property (readonly) MTLCommandBufferStatus status;
@property (readonly, strong) NSError* error;
- (instancetype)initFailed:(BOOL)failed;
@end

@implementation SxFakeCommandBuffer
- (instancetype)initFailed:(BOOL)failed
{
    if ( (self = [super init]) ) {
        _status = failed ? MTLCommandBufferStatusError : MTLCommandBufferStatusCommitted;
        _error = failed ? [NSError errorWithDomain:MTLCommandBufferErrorDomain code:MTLCommandBufferErrorInternal userInfo:nil] : nil;
    }

    return self;
}
@end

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
    void* otherQueue() override { return nullptr; }
    bool gpu() override { return true; }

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

    std::string driverVersion() override
    {
        // operatingSystemVersion, not operatingSystemVersionString, which Apple documents as human-readable and
        // localized, "not appropriate for parsing"
        const NSOperatingSystemVersion v = [[NSProcessInfo processInfo] operatingSystemVersion];

        return "macOS " + std::to_string(v.majorVersion) + "." + std::to_string(v.minorVersion) + "." +
               std::to_string(v.patchVersion);
    }

    // a command buffer that waits for a shared event: the queue's later command buffers start after it (Metal has no
    // rule against releasing objects while a command buffer waits, so the hold lasts until openGate(); factor unused)
    void* holdQueue(int /*factor*/) override
    {
        id<MTLSharedEvent> gate = [_device newSharedEvent];
        id<MTLCommandBuffer> cb = [_queue commandBuffer];
        [cb encodeWaitForEvent:gate value:1];
        [cb commit];

        return (__bridge_retained void*)gate;
    }

    bool held(void* gate) override { return ( (__bridge id<MTLSharedEvent>)gate ).signaledValue < 1; }

    void openGate(void* gate) override
    {
        id<MTLSharedEvent> e = (__bridge_transfer id<MTLSharedEvent>)gate;
        e.signaledValue = 1;
    }

    void* fakeSubmission(bool failed,
                         std::string* logKey) override
    {
        SxFakeCommandBuffer* cb = [[SxFakeCommandBuffer alloc] initFailed:failed];
        if (failed) {
            // the key of the layer's log, from the error's full description (ofxsGPUMetal.mm, describe())
            *logKey = std::string("metal-exec ") + [[cb.error description] UTF8String];
        }

        return (__bridge_retained void*)cb;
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
