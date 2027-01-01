// The CUDA device of functional_gpu_runtime_cuda and functional_gpu_unload_cuda (gpu_runtime_device.h): the primary
// context of device 0 (or of SX_CUDA_DEVICE), current on the test's thread, and a non-blocking stream standing in for
// the host's, through the driver that the layer loads (ofxsGPUCUDAAPI.h) and the functions that it doesn't load. A
// stream is held by cuStreamWaitValue32 on a word of mapped host memory, which openGate() sets; a failed submission is
// an event whose next poll the layer is told to fail (OFX::GPUDetail::failCUDAPolls()), a queued one an event recorded
// on a stream held until the test allocates, frees or reads a buffer again, asks for a failed one, or destroys the
// device: on NVIDIA's driver, cuMemFree and the load of a module wait for the context's queued work (doc/gpu-layer.md,
// Section 6.5), which would then wait forever. transientQueue() makes a context of its own, which destroyTransient()
// destroys, as a host may destroy a context that the layer has kept a submission and a module of; resetContext()
// resets the primary context, whose handle stays and gets another id.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "ofxsGPUBackend.h" // failCUDAPolls()
#include "ofxsGPUCUDAAPI.h"

#include "gpu_runtime_device.h"

namespace SxGPU {
namespace {
using namespace OFX::GPUCUDA;

// CUDA Driver API: Primary Context Management, Stream Management, Memory Management, Stream Memory Operations
typedef CUresult (*PFN_cuDevicePrimaryCtxRetain)(CUcontext*, CUdevice);
typedef CUresult (*PFN_cuDevicePrimaryCtxRelease)(CUdevice); // _v2
typedef CUresult (*PFN_cuDevicePrimaryCtxReset)(CUdevice); // _v2
typedef CUresult (*PFN_cuCtxSetCurrent)(CUcontext);
typedef CUresult (*PFN_cuCtxCreate)(CUcontext*, unsigned int, CUdevice); // _v2
typedef CUresult (*PFN_cuCtxDestroy)(CUcontext); // _v2
typedef CUresult (*PFN_cuStreamCreate)(CUstream*, unsigned int);
typedef CUresult (*PFN_cuStreamDestroy)(CUstream); // _v2
typedef CUresult (*PFN_cuMemAlloc)(CUdeviceptr*, std::size_t); // _v2
typedef CUresult (*PFN_cuMemFree)(CUdeviceptr); // _v2
typedef CUresult (*PFN_cuMemcpyHtoD)(CUdeviceptr, const void*, std::size_t); // _v2
typedef CUresult (*PFN_cuMemcpyDtoH)(void*, CUdeviceptr, std::size_t); // _v2
typedef CUresult (*PFN_cuMemHostAlloc)(void**, std::size_t, unsigned int);
typedef CUresult (*PFN_cuMemHostGetDevicePointer)(CUdeviceptr*, void*, unsigned int); // _v2
typedef CUresult (*PFN_cuMemFreeHost)(void*);
typedef CUresult (*PFN_cuStreamWaitValue32)(CUstream, CUdeviceptr, unsigned int, unsigned int); // _v2
typedef CUresult (*PFN_cuStreamWaitEvent)(CUstream, CUevent, unsigned int);

const unsigned int CU_STREAM_NON_BLOCKING = 0x1;
const unsigned int CU_MEMHOSTALLOC_PORTABLE = 0x1;
const unsigned int CU_MEMHOSTALLOC_DEVICEMAP = 0x2;
const unsigned int CU_STREAM_WAIT_VALUE_GEQ = 0x0;

struct TestFunctions
{
    PFN_cuDevicePrimaryCtxRetain primaryRetain = nullptr;
    PFN_cuDevicePrimaryCtxRelease primaryRelease = nullptr;
    PFN_cuDevicePrimaryCtxReset primaryReset = nullptr;
    PFN_cuCtxSetCurrent setCurrent = nullptr;
    PFN_cuCtxCreate ctxCreate = nullptr;
    PFN_cuCtxDestroy ctxDestroy = nullptr;
    PFN_cuStreamCreate streamCreate = nullptr;
    PFN_cuStreamDestroy streamDestroy = nullptr;
    PFN_cuMemAlloc memAlloc = nullptr;
    PFN_cuMemFree memFree = nullptr;
    PFN_cuMemcpyHtoD htoD = nullptr;
    PFN_cuMemcpyDtoH dtoH = nullptr;
    PFN_cuMemHostAlloc hostAlloc = nullptr;
    PFN_cuMemHostGetDevicePointer hostDevicePointer = nullptr;
    PFN_cuMemFreeHost freeHost = nullptr;
    PFN_cuStreamWaitValue32 waitValue = nullptr;
    PFN_cuStreamWaitEvent waitEvent = nullptr;
};

template <class F>
bool
lookUp(void* lib,
       const char* name,
       F* f)
{
#ifdef _WIN32
    // Through void (*)(), which -Wcast-function-type exempts: MinGW GCC rejects the direct cast from FARPROC.
    *f = reinterpret_cast<F>( reinterpret_cast<void (*)()>( GetProcAddress(static_cast<HMODULE>(lib), name) ) );
#else
    *f = reinterpret_cast<F>( dlsym(lib, name) );
#endif

    return *f != nullptr;
}

bool
testFunctions(TestFunctions* t)
{
#ifdef _WIN32
    void* lib = reinterpret_cast<void*>( LoadLibraryExW(L"nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) );
#else
    void* lib = dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL); // (the layer's, already loaded)
#endif

    return lib && lookUp(lib, "cuDevicePrimaryCtxRetain", &t->primaryRetain) &&
           lookUp(lib, "cuDevicePrimaryCtxRelease_v2", &t->primaryRelease) &&
           lookUp(lib, "cuDevicePrimaryCtxReset_v2", &t->primaryReset) &&
           lookUp(lib, "cuCtxSetCurrent", &t->setCurrent) &&
           lookUp(lib, "cuCtxCreate_v2", &t->ctxCreate) && lookUp(lib, "cuCtxDestroy_v2", &t->ctxDestroy) &&
           lookUp(lib, "cuStreamCreate", &t->streamCreate) && lookUp(lib, "cuStreamDestroy_v2", &t->streamDestroy) &&
           lookUp(lib, "cuMemAlloc_v2", &t->memAlloc) && lookUp(lib, "cuMemFree_v2", &t->memFree) &&
           lookUp(lib, "cuMemcpyHtoD_v2", &t->htoD) && lookUp(lib, "cuMemcpyDtoH_v2", &t->dtoH) &&
           lookUp(lib, "cuMemHostAlloc", &t->hostAlloc) && lookUp(lib, "cuMemHostGetDevicePointer_v2", &t->hostDevicePointer) &&
           lookUp(lib, "cuMemFreeHost", &t->freeHost) && lookUp(lib, "cuStreamWaitValue32_v2", &t->waitValue) &&
           lookUp(lib, "cuStreamWaitEvent", &t->waitEvent);
}

// a stream held until its word of mapped host memory is set
struct Gate
{
    CUstream stream = nullptr;
    volatile unsigned int* word = nullptr;
    CUdeviceptr device = 0;
    bool open = false;
};

class CUDADevice
    : public Device
{
public:
    CUDADevice(const Functions* f,
               const TestFunctions& t,
               CUdevice device,
               CUcontext context,
               CUstream stream,
               CUstream other,
               CUstream fake)
        : _f(f)
        , _t(t)
        , _device(device)
        , _context(context)
        , _stream(stream)
        , _other(other)
        , _fake(fake)
    {
    }

    ~CUDADevice() override
    {
        destroyTransient();
        releaseFakes();
        for (CUstream s : { _stream, _other, _fake }) {
            _f->streamSynchronize(s);
            _t.streamDestroy(s);
        }
        for (int i = 0; i < _retains; ++i) {
            _t.primaryRelease(_device);
        }
    }

    CUDADevice(const CUDADevice&) = delete;
    CUDADevice& operator=(const CUDADevice&) = delete;

    OFX::GPUApiEnum api() const override { return OFX::GPUApiEnum::eGPUApiCUDA; }
    void* queue() override { return _stream; }
    void* outOfOrderQueue() override { return nullptr; } // (a CUDA stream is in order)
    void* otherQueue() override { return _other; }

    bool canOrderQueues() const override { return true; }

    bool orderQueues(void* queue,
                     void* after) override
    {
        CUevent e = nullptr;
        if (_f->eventCreate(&e, CU_EVENT_DISABLE_TIMING) != CUDA_SUCCESS) {
            return false;
        }
        const bool ordered = (_f->eventRecord( e, static_cast<CUstream>(after) ) == CUDA_SUCCESS) &&
                             (_t.waitEvent(static_cast<CUstream>(queue), e, 0) == CUDA_SUCCESS);
        _f->eventDestroy(e); // (released once it has completed: CUDA Driver API, cuEventDestroy)

        return ordered;
    }

    bool gpu() override { return true; }

    void* newBuffer(std::size_t bytes,
                    const void* init) override
    {
        releaseFakes();
        CUdeviceptr p = 0;
        if (_t.memAlloc(&p, bytes) != CUDA_SUCCESS) {
            return nullptr;
        }
        if (init) {
            // from pageable memory, cuMemcpyHtoD may return "once the pageable buffer has been copied to the staging
            // memory for DMA transfer to device memory, but the DMA to final destination may not have completed" (CUDA
            // Driver API, API synchronization behavior), on the legacy stream, which the test's non-blocking streams
            // don't wait for: the legacy stream is synchronized, so that a kernel can't run before the copy lands
            if ( (_t.htoD(p, init, bytes) != CUDA_SUCCESS) || (_f->streamSynchronize(nullptr) != CUDA_SUCCESS) ) {
                _t.memFree(p);

                return nullptr;
            }
        }

        return reinterpret_cast<void*>( static_cast<std::uintptr_t>(p) );
    }

    void read(void* buffer,
              std::size_t bytes,
              void* out) override
    {
        releaseFakes();
        _f->streamSynchronize(_stream);
        _t.dtoH(out, reinterpret_cast<std::uintptr_t>(buffer), bytes);
    }

    void release(void* buffer) override
    {
        releaseFakes();
        _t.memFree( reinterpret_cast<std::uintptr_t>(buffer) );
    }

    // the stream waits for a word of mapped host memory to become 1 (CUDA Driver API, cuStreamWaitValue32): the
    // hold ends at openGate(); factor is unused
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
        _f->streamSynchronize(g->stream); // (the device reads the word until the wait has completed)
        _t.freeHost( const_cast<unsigned int*>(g->word) );
        delete g;
    }

    // an event recorded on the idle stream, whose next poll the layer reports as CUDA_ERROR_LAUNCH_FAILED; or one
    // recorded on a stream held until the device is destroyed
    void* fakeSubmission(bool failed,
                         std::string* logKey) override
    {
        CUevent e = nullptr;
        if (_f->eventCreate(&e, CU_EVENT_DISABLE_TIMING) != CUDA_SUCCESS) {
            return nullptr;
        }
        if (failed) {
            releaseFakes(); // (the next render may load a module)
            _f->eventRecord(e, _other);
            _f->streamSynchronize(_other);
            OFX::GPUDetail::failCUDAPolls(1);
            const char* name = nullptr;
            _f->getErrorName(CUDA_ERROR_LAUNCH_FAILED, &name);
            *logKey = std::string("cuda-exec ") + (name ? name : "719");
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
        _f->deviceGetAttribute(&major, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, _device);
        _f->deviceGetAttribute(&minor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, _device);

        return "CUDA " + std::to_string(v / 1000) + "." + std::to_string( (v % 1000) / 10 ) + ", sm_" + std::to_string(major) + std::to_string(minor);
    }

    std::uint64_t memory() override
    {
        std::size_t bytes = 0;

        return (_f->deviceTotalMem(&bytes, _device) == CUDA_SUCCESS) ? bytes : 0;
    }

    void* transientQueue() override
    {
        if ( _transient || (_t.ctxCreate(&_transient, 0, _device) != CUDA_SUCCESS) ) { // (current once created)
            return nullptr;
        }
        if (_t.streamCreate(&_transientStream, CU_STREAM_NON_BLOCKING) != CUDA_SUCCESS) {
            destroyTransient();

            return nullptr;
        }

        return _transientStream;
    }

    void* holdTransient() override { return _transientStream ? hold(_transientStream) : nullptr; }

    void destroyTransient() override
    {
        if (_transient) {
            if (_transientStream) {
                _f->streamSynchronize(_transientStream);
                _t.streamDestroy(_transientStream);
                _transientStream = nullptr;
            }
            _t.ctxDestroy(_transient);
            _transient = nullptr;
            _t.setCurrent(_context);
        }
    }

    int resetContext() override
    {
        releaseFakes();
        for (CUstream* s : { &_stream, &_other, &_fake }) {
            _f->streamSynchronize(*s);
            _t.streamDestroy(*s);
            *s = nullptr;
        }
        // the reset leaves the primary context inactive (cuCtxGetId fails on it) until it is retained again, as the
        // CUDA runtime does at its next call after cudaDeviceReset
        unsigned long long before = 0, after = 0;
        CUcontext again = nullptr;
        CUresult e[5] = { _f->ctxGetId(_context, &before), CUDA_SUCCESS, CUDA_SUCCESS, CUDA_SUCCESS, CUDA_SUCCESS };
        if (e[0] == CUDA_SUCCESS) {
            e[1] = _t.primaryReset(_device);
        }
        if (e[1] == CUDA_SUCCESS) {
            e[2] = _t.primaryRetain(&again, _device);
            _retains += (e[2] == CUDA_SUCCESS) ? 1 : 0;
        }
        if (e[2] == CUDA_SUCCESS) {
            e[3] = _t.setCurrent(again);
        }
        if (e[3] == CUDA_SUCCESS) {
            e[4] = _f->ctxGetId(again, &after);
        }
        for (int i = 0; i < 5; ++i) {
            if (e[i] != CUDA_SUCCESS) {
                std::printf("the reset of the primary context: step %d (cuCtxGetId, cuDevicePrimaryCtxReset, "
                            "cuDevicePrimaryCtxRetain, cuCtxSetCurrent, cuCtxGetId) failed with %d\n", i + 1, (int)e[i]);

                return -1;
            }
        }
        if (again != _context) {
            std::printf("the reset of the primary context: its handle changed\n");
            _context = again;
        }
        for (CUstream* s : { &_stream, &_other, &_fake }) {
            if (_t.streamCreate(s, CU_STREAM_NON_BLOCKING) != CUDA_SUCCESS) {
                return -1;
            }
        }

        return (after != before) ? 1 : 0;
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

    void* hold(CUstream s)
    {
        void* host = nullptr;
        if (_t.hostAlloc(&host, sizeof(unsigned int), CU_MEMHOSTALLOC_PORTABLE | CU_MEMHOSTALLOC_DEVICEMAP) != CUDA_SUCCESS) {
            return nullptr;
        }
        Gate* g = new Gate;
        g->stream = s;
        g->word = static_cast<volatile unsigned int*>(host);
        *g->word = 0u;
        if ( (_t.hostDevicePointer(&g->device, host, 0) != CUDA_SUCCESS) ||
             (_t.waitValue(s, g->device, 1u, CU_STREAM_WAIT_VALUE_GEQ) != CUDA_SUCCESS) ) {
            _t.freeHost(host);
            delete g;

            return nullptr;
        }

        return g;
    }

    const Functions* _f;
    TestFunctions _t;
    CUdevice _device; // whose primary context the device retains, current on the test's thread
    CUcontext _context; // that primary context
    int _retains = 1; // of that primary context, by the device (resetContext() retains it again)
    CUcontext _transient = nullptr; // transientQueue()'s context, until destroyTransient()
    CUstream _transientStream = nullptr;
    CUstream _stream;
    CUstream _other;
    CUstream _fake; // the queued stand-ins' stream, held by _fakeGate from the first one until releaseFakes()
    Gate* _fakeGate = nullptr;
};
} // namespace

std::unique_ptr<Device>
openDevice(std::string* why)
{
    const Functions* f = functions();
    TestFunctions t;
    if ( !f || !testFunctions(&t) ) {
        *why = "no CUDA driver (libcuda.so.1, nvcuda.dll) with the functions that the test needs";

        return nullptr;
    }
    const char* env = std::getenv("SX_CUDA_DEVICE");
    CUdevice device = 0;
    CUcontext context = nullptr;
    if ( (f->deviceGet(&device, env ? std::atoi(env) : 0) != CUDA_SUCCESS) ||
         (t.primaryRetain(&context, device) != CUDA_SUCCESS) || (t.setCurrent(context) != CUDA_SUCCESS) ) {
        *why = "no CUDA device";

        return nullptr;
    }
    CUstream s[3] = { nullptr, nullptr, nullptr };
    for (CUstream& x : s) {
        if (t.streamCreate(&x, CU_STREAM_NON_BLOCKING) != CUDA_SUCCESS) {
            *why = "no CUDA stream";

            return nullptr;
        }
    }

    return std::unique_ptr<Device>( new CUDADevice(f, t, device, context, s[0], s[1], s[2]) );
}
} // namespace SxGPU
