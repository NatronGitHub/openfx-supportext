// The HIP device of functional_gpu_runtime_hip and functional_gpu_unload_hip (gpu_runtime_device.h): device 0 (or
// SX_HIP_DEVICE), current on the test's thread, and a non-blocking stream standing in for the host's, through the
// runtime that the layer loads (ofxsGPUHIPAPI.h) and the functions that it doesn't load. It mirrors the CUDA device
// (gpu_runtime_cuda.cpp): a stream is held by hipStreamWaitValue32 on a word of mapped host memory, which openGate()
// sets; a failed submission is an event whose next poll the layer is told to fail (OFX::GPUDetail::failHIPPolls()), a
// queued one an event recorded on a stream held until the test allocates, frees or reads a buffer again, asks for a
// failed one, or destroys the device (on HIP's NVIDIA platform, the frees and module loads of CUDA's driver wait for
// the queued work, doc/gpu-layer.md, Section 6.5).
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string>

#include <dlfcn.h>

#include "ofxsGPUBackend.h" // failHIPPolls()
#include "ofxsGPUHIPAPI.h"

#include "gpu_runtime_device.h"

namespace SxGPU {
namespace {
using namespace OFX::GPUHIP;

// HIP runtime API (hip_runtime_api.h): Stream Management, Memory Management, Stream Memory Operations
typedef hipError_t (*PFN_hipStreamCreateWithFlags)(hipStream_t*, unsigned int);
typedef hipError_t (*PFN_hipStreamDestroy)(hipStream_t);
typedef hipError_t (*PFN_hipStreamSynchronize)(hipStream_t);
typedef hipError_t (*PFN_hipMalloc)(void**, std::size_t);
typedef hipError_t (*PFN_hipFree)(void*);
typedef hipError_t (*PFN_hipMemcpyHtoD)(void*, void*, std::size_t);
typedef hipError_t (*PFN_hipMemcpyDtoH)(void*, void*, std::size_t);
typedef hipError_t (*PFN_hipHostMalloc)(void**, std::size_t, unsigned int);
typedef hipError_t (*PFN_hipHostGetDevicePointer)(void**, void*, unsigned int);
typedef hipError_t (*PFN_hipHostFree)(void*);
typedef hipError_t (*PFN_hipStreamWaitValue32)(hipStream_t, void*, std::uint32_t, unsigned int, std::uint32_t);

const unsigned int hipStreamNonBlocking = 0x1;
const unsigned int hipHostMallocPortable = 0x1;
const unsigned int hipHostMallocMapped = 0x2;
const unsigned int hipStreamWaitValueGte = 0x0;

struct TestFunctions
{
    PFN_hipStreamCreateWithFlags streamCreate = nullptr;
    PFN_hipStreamDestroy streamDestroy = nullptr;
    PFN_hipStreamSynchronize streamSynchronize = nullptr;
    PFN_hipMalloc malloc = nullptr;
    PFN_hipFree free = nullptr;
    PFN_hipMemcpyHtoD htoD = nullptr;
    PFN_hipMemcpyDtoH dtoH = nullptr;
    PFN_hipHostMalloc hostMalloc = nullptr;
    PFN_hipHostGetDevicePointer hostDevicePointer = nullptr;
    PFN_hipHostFree hostFree = nullptr;
    PFN_hipStreamWaitValue32 waitValue = nullptr;
};

template <class F>
bool
lookUp(void* lib,
       const char* name,
       F* f)
{
    *f = reinterpret_cast<F>( dlsym(lib, name) );

    return *f != nullptr;
}

bool
testFunctions(TestFunctions* t)
{
    void* lib = dlopen("libamdhip64.so.7", RTLD_NOW | RTLD_LOCAL); // (the layer's, already loaded)

    return lib && lookUp(lib, "hipStreamCreateWithFlags", &t->streamCreate) &&
           lookUp(lib, "hipStreamDestroy", &t->streamDestroy) && lookUp(lib, "hipStreamSynchronize", &t->streamSynchronize) &&
           lookUp(lib, "hipMalloc", &t->malloc) && lookUp(lib, "hipFree", &t->free) &&
           lookUp(lib, "hipMemcpyHtoD", &t->htoD) && lookUp(lib, "hipMemcpyDtoH", &t->dtoH) &&
           lookUp(lib, "hipHostMalloc", &t->hostMalloc) && lookUp(lib, "hipHostGetDevicePointer", &t->hostDevicePointer) &&
           lookUp(lib, "hipHostFree", &t->hostFree) && lookUp(lib, "hipStreamWaitValue32", &t->waitValue);
}

// a stream held until its word of mapped host memory is set
struct Gate
{
    hipStream_t stream = nullptr;
    volatile std::uint32_t* word = nullptr;
    void* device = nullptr;
    bool open = false;
};

class HIPDevice
    : public Device
{
public:
    HIPDevice(const Functions* f,
              const TestFunctions& t,
              int device,
              hipStream_t stream,
              hipStream_t other,
              hipStream_t fake)
        : _f(f)
        , _t(t)
        , _device(device)
        , _stream(stream)
        , _other(other)
        , _fake(fake)
    {
    }

    ~HIPDevice() override
    {
        releaseFakes();
        for (hipStream_t s : { _stream, _other, _fake }) {
            _t.streamSynchronize(s);
            _t.streamDestroy(s);
        }
    }

    HIPDevice(const HIPDevice&) = delete;
    HIPDevice& operator=(const HIPDevice&) = delete;

    OFX::GPUApiEnum api() const override { return OFX::GPUApiEnum::eGPUApiHIP; }
    void* queue() override { return _stream; }
    void* outOfOrderQueue() override { return nullptr; } // (a HIP stream is in order)
    void* otherQueue() override { return _other; }
    bool gpu() override { return true; }

    void* newBuffer(std::size_t bytes,
                    const void* init) override
    {
        releaseFakes();
        void* p = nullptr;
        if (_t.malloc(&p, bytes) != hipSuccess) {
            return nullptr;
        }
        if (init) {
            // as on CUDA (gpu_runtime_cuda.cpp), whose cuMemcpyHtoD HIP's NVIDIA platform calls, the copy from pageable
            // memory may still be landing when it returns, on the null stream, which the test's non-blocking streams
            // don't wait for: the null stream is synchronized
            if ( (_t.htoD( p, const_cast<void*>(init), bytes ) != hipSuccess) || (_t.streamSynchronize(nullptr) != hipSuccess) ) {
                _t.free(p);

                return nullptr;
            }
        }

        return p;
    }

    void read(void* buffer,
              std::size_t bytes,
              void* out) override
    {
        releaseFakes();
        _t.streamSynchronize(_stream);
        _t.dtoH(out, buffer, bytes);
    }

    void release(void* buffer) override
    {
        releaseFakes();
        _t.free(buffer);
    }

    // the stream waits for a word of mapped host memory to become 1 (hipStreamWaitValue32): the hold ends at
    // openGate(); factor is unused
    void* holdQueue(int /*factor*/) override { return hold(_stream); }

    bool held(void* gate) override { return !static_cast<Gate*>(gate)->open; }

    void openGate(void* gate) override
    {
        Gate* g = static_cast<Gate*>(gate);
        if (!g->open) {
            g->open = true;
            std::atomic_thread_fence(std::memory_order_seq_cst);
            *g->word = 1u;
        }
        _t.streamSynchronize(g->stream); // (the device reads the word until the wait has completed)
        _t.hostFree( const_cast<std::uint32_t*>(g->word) );
        delete g;
    }

    // an event recorded on the idle stream, whose next poll the layer reports as hipErrorLaunchFailure; or one
    // recorded on a stream held until the device is destroyed
    void* fakeSubmission(bool failed,
                         std::string* logKey) override
    {
        hipEvent_t e = nullptr;
        if (_f->eventCreateWithFlags(&e, hipEventDisableTiming) != hipSuccess) {
            return nullptr;
        }
        if (failed) {
            releaseFakes(); // (the next render may load a module)
            _f->eventRecord(e, _other);
            _t.streamSynchronize(_other);
            OFX::GPUDetail::failHIPPolls(1);
            const char* name = _f->getErrorName(hipErrorLaunchFailure);
            *logKey = std::string("hip-exec ") + (name ? name : "719");
        } else {
            if (!_fakeGate) {
                _fakeGate = static_cast<Gate*>( hold(_fake) );
            }
            _f->eventRecord(e, _fake);
        }

        return e;
    }

    std::string driverVersion() override
    {
        int v = 0;
        _f->driverGetVersion(&v);
        int major = 0, minor = 0;
        _f->deviceGetAttribute(&major, hipDeviceAttributeComputeCapabilityMajor, _device);
        _f->deviceGetAttribute(&minor, hipDeviceAttributeComputeCapabilityMinor, _device);

        return "HIP driver " + std::to_string(v) + ", compute capability " + std::to_string(major) + "." + std::to_string(minor);
    }

private:
    // lets the queued stand-ins' stream run
    void releaseFakes()
    {
        if (_fakeGate) {
            openGate(_fakeGate);
            _fakeGate = nullptr;
        }
    }

    void* hold(hipStream_t s)
    {
        void* host = nullptr;
        if (_t.hostMalloc(&host, sizeof(std::uint32_t), hipHostMallocPortable | hipHostMallocMapped) != hipSuccess) {
            return nullptr;
        }
        Gate* g = new Gate;
        g->stream = s;
        g->word = static_cast<volatile std::uint32_t*>(host);
        *g->word = 0u;
        if ( (_t.hostDevicePointer(&g->device, host, 0) != hipSuccess) ||
             (_t.waitValue(s, g->device, 1u, hipStreamWaitValueGte, 0xFFFFFFFFu) != hipSuccess) ) {
            _t.hostFree(host);
            delete g;

            return nullptr;
        }

        return g;
    }

    const Functions* _f;
    TestFunctions _t;
    int _device; // current on the test's thread
    hipStream_t _stream;
    hipStream_t _other;
    hipStream_t _fake; // the queued stand-ins' stream, held by _fakeGate from the first one until releaseFakes()
    Gate* _fakeGate = nullptr;
};
} // namespace

std::unique_ptr<Device>
openDevice(std::string* why)
{
    const Functions* f = functions();
    TestFunctions t;
    if ( !f || !testFunctions(&t) ) {
        *why = "no HIP runtime (libamdhip64.so.7) with the functions that the test needs";

        return nullptr;
    }
    const char* env = std::getenv("SX_HIP_DEVICE");
    const int device = env ? std::atoi(env) : 0;
    if (f->setDevice(device) != hipSuccess) {
        *why = "no HIP device";

        return nullptr;
    }
    hipStream_t s[3] = { nullptr, nullptr, nullptr };
    for (hipStream_t& x : s) {
        if (t.streamCreate(&x, hipStreamNonBlocking) != hipSuccess) {
            *why = "no HIP stream";

            return nullptr;
        }
    }

    return std::unique_ptr<Device>( new HIPDevice(f, t, device, s[0], s[1], s[2]) );
}
} // namespace SxGPU
