// The HIP runtime of the HIP tests on NVIDIA, a stand-in for libamdhip64.so.7, test-only: the calls, through HIP's
// NVIDIA headers (inline functions over the CUDA runtime and driver; see gpu_hip_nvidia_shim_exports.cpp).
#include <cstddef>
#include <cstdint>

#include <hip/hip_runtime_api.h>

extern "C" int
sx_hipInit(unsigned int flags)
{
    return static_cast<int>(hipInit(flags));
}

extern "C" int
sx_hipDriverGetVersion(int* v)
{
    return static_cast<int>(hipDriverGetVersion(v));
}

extern "C" const char*
sx_hipGetErrorName(int e)
{
    return hipGetErrorName(static_cast<hipError_t>(e));
}

extern "C" int
sx_hipGetDevice(int* d)
{
    return static_cast<int>(hipGetDevice(d));
}

extern "C" int
sx_hipSetDevice(int d)
{
    return static_cast<int>(hipSetDevice(d));
}

extern "C" int
sx_hipDeviceGetName(char* name, int len, int d)
{
    return static_cast<int>(hipDeviceGetName(name, len, d));
}

extern "C" int
sx_hipDeviceGetAttribute(int* v, int attr, int d)
{
    return static_cast<int>(hipDeviceGetAttribute(v, static_cast<hipDeviceAttribute_t>(attr), d));
}

extern "C" int
sx_hipDeviceTotalMem(std::size_t* bytes, int d)
{
    return static_cast<int>(hipDeviceTotalMem(bytes, d));
}

extern "C" int
sx_hipStreamGetDevice(void* s, int* d)
{
    return static_cast<int>(hipStreamGetDevice(static_cast<hipStream_t>(s), d));
}

extern "C" int
sx_hipMemGetAddressRange(void** base, std::size_t* size, void* p)
{
    return static_cast<int>(hipMemGetAddressRange(reinterpret_cast<hipDeviceptr_t*>(base), size, reinterpret_cast<hipDeviceptr_t>(p)));
}

extern "C" int
sx_hipMallocAsync(void** p, std::size_t bytes, void* s)
{
    return static_cast<int>(hipMallocAsync(p, bytes, static_cast<hipStream_t>(s)));
}

extern "C" int
sx_hipFreeAsync(void* p, void* s)
{
    return static_cast<int>(hipFreeAsync(p, static_cast<hipStream_t>(s)));
}

extern "C" int
sx_hipModuleLoadData(void** m, const void* image)
{
    return static_cast<int>(hipModuleLoadData(reinterpret_cast<hipModule_t*>(m), image));
}

extern "C" int
sx_hipModuleUnload(void* m)
{
    return static_cast<int>(hipModuleUnload(static_cast<hipModule_t>(m)));
}

extern "C" int
sx_hipModuleGetFunction(void** f, void* m, const char* name)
{
    return static_cast<int>(hipModuleGetFunction(reinterpret_cast<hipFunction_t*>(f), static_cast<hipModule_t>(m), name));
}

extern "C" int
sx_hipModuleOccupancyMaxPotentialBlockSize(int* grid, int* block, void* f, std::size_t shared, int limit)
{
    return static_cast<int>(hipModuleOccupancyMaxPotentialBlockSize(grid, block, static_cast<hipFunction_t>(f), shared, limit));
}

extern "C" int
sx_hipModuleLaunchKernel(void* f, unsigned int gx, unsigned int gy, unsigned int gz, unsigned int bx, unsigned int by, unsigned int bz, unsigned int shared, void* s, void** params, void** extra)
{
    return static_cast<int>(hipModuleLaunchKernel(static_cast<hipFunction_t>(f), gx, gy, gz, bx, by, bz, shared, static_cast<hipStream_t>(s), params, extra));
}

extern "C" int
sx_hipEventCreateWithFlags(void** e, unsigned int flags)
{
    return static_cast<int>(hipEventCreateWithFlags(reinterpret_cast<hipEvent_t*>(e), flags));
}

extern "C" int
sx_hipEventRecord(void* e, void* s)
{
    return static_cast<int>(hipEventRecord(static_cast<hipEvent_t>(e), static_cast<hipStream_t>(s)));
}

extern "C" int
sx_hipEventQuery(void* e)
{
    return static_cast<int>(hipEventQuery(static_cast<hipEvent_t>(e)));
}

extern "C" int
sx_hipEventDestroy(void* e)
{
    return static_cast<int>(hipEventDestroy(static_cast<hipEvent_t>(e)));
}

extern "C" int
sx_hipStreamCreateWithFlags(void** s, unsigned int flags)
{
    return static_cast<int>(hipStreamCreateWithFlags(reinterpret_cast<hipStream_t*>(s), flags));
}

extern "C" int
sx_hipStreamDestroy(void* s)
{
    return static_cast<int>(hipStreamDestroy(static_cast<hipStream_t>(s)));
}

extern "C" int
sx_hipStreamSynchronize(void* s)
{
    return static_cast<int>(hipStreamSynchronize(static_cast<hipStream_t>(s)));
}

extern "C" int
sx_hipMalloc(void** p, std::size_t bytes)
{
    return static_cast<int>(hipMalloc(p, bytes));
}

extern "C" int
sx_hipFree(void* p)
{
    return static_cast<int>(hipFree(p));
}

extern "C" int
sx_hipMemcpyHtoD(void* dst, void* src, std::size_t bytes)
{
    return static_cast<int>(hipMemcpyHtoD(reinterpret_cast<hipDeviceptr_t>(dst), src, bytes));
}

extern "C" int
sx_hipMemcpyDtoH(void* dst, void* src, std::size_t bytes)
{
    return static_cast<int>(hipMemcpyDtoH(dst, reinterpret_cast<hipDeviceptr_t>(src), bytes));
}

extern "C" int
sx_hipHostMalloc(void** p, std::size_t bytes, unsigned int flags)
{
    return static_cast<int>(hipHostMalloc(p, bytes, flags));
}

extern "C" int
sx_hipHostGetDevicePointer(void** d, void* h, unsigned int flags)
{
    return static_cast<int>(hipHostGetDevicePointer(d, h, flags));
}

extern "C" int
sx_hipHostFree(void* p)
{
    return static_cast<int>(hipHostFree(p));
}

// (HIP's NVIDIA header declares hipStreamWaitValue32 only for nvcc, under __CUDACC__: this is its body, the driver's
// cuStreamWaitValue32, which ignores the mask)
extern "C" int
sx_hipStreamWaitValue32(void* s, void* p, std::uint32_t value, unsigned int flags, std::uint32_t /*mask*/)
{
    return static_cast<int>( hipCUResultTohipError( cuStreamWaitValue32(static_cast<hipStream_t>(s),
                                                                        reinterpret_cast<CUdeviceptr>(p), value, flags) ) );
}

