// The device that functional_gpu_runtime renders on, standing in for the host's (gpu_runtime.cpp): the system's
// default Metal device on Apple's platforms (gpu_runtime_metal.mm), an OpenCL device elsewhere
// (gpu_runtime_opencl.cpp; SX_OPENCL_PLATFORM picks a platform whose name contains it, such as "Portable" for PoCL), or
// a CUDA device in the programs built with the component GPU_CUDA (gpu_runtime_cuda.cpp; SX_CUDA_DEVICE picks one).
#ifndef SX_GPU_RUNTIME_DEVICE_H
#define SX_GPU_RUNTIME_DEVICE_H

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "ofxsGPU.h"

namespace SxGPU {
class Device
{
public:
    virtual ~Device() = default;

    virtual OFX::GPUApiEnum api() const = 0;
    /// the in-order queue that the renders get, as the host passes it (a cl_command_queue, an id<MTLCommandQueue>, a
    /// CUstream)
    virtual void* queue() = 0;
    /// an out-of-order queue of the same device, which the layer must refuse; null where the API has none
    virtual void* outOfOrderQueue() = 0;
    /// another in-order queue of the same context, or device
    virtual void* otherQueue() = 0;
    /// whether orderQueues() is written for this API (not for HIP and SYCL)
    virtual bool canOrderQueues() const { return false; }
    /// queue waits, on the device, for the work that after has so far; false if that fails
    virtual bool orderQueues(void* /*queue*/, void* /*after*/) { return false; }
    /// true for a GPU (OpenCL's CL_DEVICE_TYPE_GPU; every Metal device), false for a CPU device such as PoCL's
    virtual bool gpu() = 0;
    /// a buffer of bytes, a copy of init if not null, that the test reads back
    virtual void* newBuffer(std::size_t bytes, const void* init) = 0;
    /// waits for the work queued so far, and copies the buffer into out
    virtual void read(void* buffer, std::size_t bytes, void* out) = 0;
    virtual void release(void* buffer) = 0;
    /// holds the queue: the work queued after this call waits until the hold ends. On OpenCL, busy kernels hold it,
    /// factor launches calibrated to about 1.5 s each on the device, and the hold ends when they have run (on a GPU
    /// that drives a display, 1.5 s is close to Windows' 2 s TDR and to X's watchdog; the tests' devices drive none):
    /// never a user event, since releasing an OpenCL object other than an event while a command waits on an unset user
    /// event is undefined behaviour (OpenCL 1.2, clSetUserEventStatus). On Metal, a command buffer waits for a shared
    /// event, and on CUDA the stream waits for a word of host memory (cuStreamWaitValue32): the hold ends at openGate().
    /// Null if the queue can't be held
    virtual void* holdQueue(int factor) = 0;
    /// true while the hold lasts
    virtual bool held(void* gate) = 0;
    /// ends the hold (Metal) and releases the gate
    virtual void openGate(void* gate) = 0;
    /// a stand-in for a submission, to hand over to OFX::GPUDetail::keepSubmission(): one that has failed, with in
    /// *logKey the key of logOnce() that the layer logs its failure with, or one that stays queued (logKey unused)
    virtual void* fakeSubmission(bool failed, std::string* logKey) = 0;
    /// the driver's version and the API version (OpenCL: CL_DRIVER_VERSION and CL_DEVICE_VERSION; Metal: the OS
    /// version, whose release carries the driver; CUDA: the driver's CUDA version and the compute capability), for the
    /// device report
    virtual std::string driverVersion() = 0;
    /// CUDA: the device's memory, in bytes; 0 on the other APIs
    virtual std::uint64_t memory() { return 0; }
    /// CUDA: a stream of a context that the device creates (cuCtxCreate) and makes current, standing in for a host's
    /// context that the host later destroys (destroyTransient()); null on the other APIs
    virtual void* transientQueue() { return nullptr; }
    /// holds transientQueue()'s stream as holdQueue() holds the queue (openGate() ends the hold)
    virtual void* holdTransient() { return nullptr; }
    /// waits for transientQueue()'s stream, destroys it and its context, and makes the device's own context current
    virtual void destroyTransient() {}
    /// CUDA: resets the device's own context (cuDevicePrimaryCtxReset), as a host that resets its device does, which
    /// releases every buffer, stream and module of it: the queues are made again (queue() returns the new one). 1 if
    /// the context's handle got another id, 0 if the driver kept the id, -1 on a failure or on the other APIs
    virtual int resetContext() { return -1; }
};

/// Opens a held queue's gate (Device::holdQueue()) after a delay, unless open() comes first: a test whose work under
/// the gate waits for the held commands (a driver whose release waits for them, a layer that waits) then fails instead
/// of hanging on a gate that only openGate() ends (Metal's). One open() per watchdog; the destructor opens the gate if
/// open() wasn't called.
class GateWatchdog
{
public:
    GateWatchdog(Device& dev,
                 void* gate,
                 std::chrono::seconds delay = std::chrono::seconds(20))
        : _dev(dev)
        , _gate(gate)
        , _thread([this, delay] {
            std::unique_lock<std::mutex> lock(_mutex);
            if ( !_cv.wait_for(lock, delay, [this] { return _opened; }) ) {
                _opened = true;
                _ended = true;
                _dev.openGate(_gate);
            }
        })
    {
    }

    ~GateWatchdog() { open(); }

    GateWatchdog(const GateWatchdog&) = delete;
    GateWatchdog& operator=(const GateWatchdog&) = delete;

    /// opens the gate now, unless the watchdog already did; true if the hold had already ended: the watchdog opened
    /// it, or a busy kernel that holds it has run (the work under the gate waited for it, or the hold was too short)
    bool open()
    {
        {
            std::lock_guard<std::mutex> lock(_mutex);
            if (!_opened) {
                _opened = true;
                _ended = !_dev.held(_gate);
                _dev.openGate(_gate);
            }
        }
        _cv.notify_all();
        if ( _thread.joinable() ) {
            _thread.join();
        }

        return _ended;
    }

private:
    Device& _dev;
    void* _gate;
    std::mutex _mutex;
    std::condition_variable _cv;
    bool _opened = false;
    bool _ended = false;
    std::thread _thread; // (last: it starts once the members above are constructed)
};

/// the device, or null with the reason in *why
std::unique_ptr<Device> openDevice(std::string* why);

// The render arguments of a test render, and the stream of a HIP render or the queue of a SYCL render, which
// RenderArguments can't carry: OFX has no HIP or SYCL properties yet, and a host that passes the provisional ones
// (ofxsGPUProvisional.h) would need a change of the Support library to reach the plug-in; the HIP and SYCL renders
// take their stream or queue through GPURender(api, queue)
struct Args
    : OFX::RenderArguments
{
    void* hipStream = nullptr;
    void* syclQueue = nullptr; // (a sycl::queue*)
};

// whether api is HIP, or SYCL, whose enumerators exist only with OFXS_GPU_PROVISIONAL_APIS
constexpr bool
isHIP(OFX::GPUApiEnum api)
{
#ifdef OFXS_GPU_PROVISIONAL_APIS
    return api == OFX::GPUApiEnum::eGPUApiHIP;
#else
    return (void)api, false;
#endif
}

constexpr bool
isSYCL(OFX::GPUApiEnum api)
{
#ifdef OFXS_GPU_PROVISIONAL_APIS
    return api == OFX::GPUApiEnum::eGPUApiSYCL;
#else
    return (void)api, false;
#endif
}

inline Args
renderArgs(Device& dev,
           void* queue)
{
    Args a;
    static_cast<OFX::RenderArguments&>(a) = OFX::RenderArguments();
    a.isEnabledOpenCLRender = (dev.api() == OFX::GPUApiEnum::eGPUApiOpenCL);
    a.isEnabledMetalRender = (dev.api() == OFX::GPUApiEnum::eGPUApiMetal);
    a.isEnabledCudaRender = (dev.api() == OFX::GPUApiEnum::eGPUApiCUDA);
    a.pOpenCLCmdQ = a.isEnabledOpenCLRender ? queue : nullptr;
    a.pMetalCmdQ = a.isEnabledMetalRender ? queue : nullptr;
    a.pCudaStream = a.isEnabledCudaRender ? queue : nullptr;
    a.hipStream = isHIP( dev.api() ) ? queue : nullptr;
    a.syclQueue = isSYCL( dev.api() ) ? queue : nullptr;

    return a;
}

// a render with args, as the plug-ins start one (the HIP renders: on args.hipStream; SYCL: on args.syclQueue)
inline OFX::GPURender
gpuRender(OFX::GPUApiEnum api,
          const Args& args)
{
    if ( isHIP(api) ) {
        return OFX::GPURender(api, args.hipStream);
    }
    if ( isSYCL(api) ) {
        return OFX::GPURender(api, args.syclQueue);
    }

    return OFX::GPURender(api, args);
}

#ifdef __APPLE__
/// autoreleases one plain NSObject on the calling thread, outside any pool: with OBJC_DEBUG_MISSING_POOLS=YES, the
/// Objective-C runtime reports it, which shows functional_gpu_runtime_pools that the reports it parses are printed
/// (missing_pools.cmake); called once, on a thread with no pool
void autoreleaseCanary();
#endif
} // namespace SxGPU

#endif
