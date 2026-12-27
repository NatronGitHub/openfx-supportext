// The HIP runtime of the HIP tests on NVIDIA, a stand-in for libamdhip64.so.7, test-only: the exported names.
// HIP's NVIDIA platform has no runtime library (its functions are inline, in HIP's headers, over the CUDA runtime
// and driver): gpu_hip_nvidia_shim_impl.cpp calls them as sx_<name>, and this file exports them under HIP's names,
// with the types of ofxsGPUHIPAPI.h (pointers as void*, enums and errors as int), which can't be declared next to
// HIP's own. Each function of the table is one the layer loads (ofxsGPUHIPAPI.h) or the test's device uses
// (gpu_runtime_hip.cpp).
#include <cstddef>
#include <cstdint>

#define SX_EXPORT extern "C" __attribute__((visibility("default")))

extern "C" int sx_hipInit(unsigned int flags);
SX_EXPORT int
hipInit(unsigned int flags)
{
    return sx_hipInit(flags);
}

extern "C" int sx_hipDriverGetVersion(int* v);
SX_EXPORT int
hipDriverGetVersion(int* v)
{
    return sx_hipDriverGetVersion(v);
}

extern "C" const char* sx_hipGetErrorName(int e);
SX_EXPORT const char*
hipGetErrorName(int e)
{
    return sx_hipGetErrorName(e);
}

extern "C" int sx_hipGetDevice(int* d);
SX_EXPORT int
hipGetDevice(int* d)
{
    return sx_hipGetDevice(d);
}

extern "C" int sx_hipSetDevice(int d);
SX_EXPORT int
hipSetDevice(int d)
{
    return sx_hipSetDevice(d);
}

extern "C" int sx_hipDeviceGetName(char* name, int len, int d);
SX_EXPORT int
hipDeviceGetName(char* name, int len, int d)
{
    return sx_hipDeviceGetName(name, len, d);
}

extern "C" int sx_hipDeviceGetAttribute(int* v, int attr, int d);
SX_EXPORT int
hipDeviceGetAttribute(int* v, int attr, int d)
{
    return sx_hipDeviceGetAttribute(v, attr, d);
}

extern "C" int sx_hipDeviceTotalMem(std::size_t* bytes, int d);
SX_EXPORT int
hipDeviceTotalMem(std::size_t* bytes, int d)
{
    return sx_hipDeviceTotalMem(bytes, d);
}

extern "C" int sx_hipStreamGetDevice(void* s, int* d);
SX_EXPORT int
hipStreamGetDevice(void* s, int* d)
{
    return sx_hipStreamGetDevice(s, d);
}

extern "C" int sx_hipMemGetAddressRange(void** base, std::size_t* size, void* p);
SX_EXPORT int
hipMemGetAddressRange(void** base, std::size_t* size, void* p)
{
    return sx_hipMemGetAddressRange(base, size, p);
}

extern "C" int sx_hipMallocAsync(void** p, std::size_t bytes, void* s);
SX_EXPORT int
hipMallocAsync(void** p, std::size_t bytes, void* s)
{
    return sx_hipMallocAsync(p, bytes, s);
}

extern "C" int sx_hipFreeAsync(void* p, void* s);
SX_EXPORT int
hipFreeAsync(void* p, void* s)
{
    return sx_hipFreeAsync(p, s);
}

extern "C" int sx_hipModuleLoadData(void** m, const void* image);
SX_EXPORT int
hipModuleLoadData(void** m, const void* image)
{
    return sx_hipModuleLoadData(m, image);
}

extern "C" int sx_hipModuleUnload(void* m);
SX_EXPORT int
hipModuleUnload(void* m)
{
    return sx_hipModuleUnload(m);
}

extern "C" int sx_hipModuleGetFunction(void** f, void* m, const char* name);
SX_EXPORT int
hipModuleGetFunction(void** f, void* m, const char* name)
{
    return sx_hipModuleGetFunction(f, m, name);
}

extern "C" int sx_hipModuleOccupancyMaxPotentialBlockSize(int* grid, int* block, void* f, std::size_t shared, int limit);
SX_EXPORT int
hipModuleOccupancyMaxPotentialBlockSize(int* grid, int* block, void* f, std::size_t shared, int limit)
{
    return sx_hipModuleOccupancyMaxPotentialBlockSize(grid, block, f, shared, limit);
}

extern "C" int sx_hipModuleLaunchKernel(void* f, unsigned int gx, unsigned int gy, unsigned int gz, unsigned int bx, unsigned int by, unsigned int bz, unsigned int shared, void* s, void** params, void** extra);
SX_EXPORT int
hipModuleLaunchKernel(void* f, unsigned int gx, unsigned int gy, unsigned int gz, unsigned int bx, unsigned int by, unsigned int bz, unsigned int shared, void* s, void** params, void** extra)
{
    return sx_hipModuleLaunchKernel(f, gx, gy, gz, bx, by, bz, shared, s, params, extra);
}

extern "C" int sx_hipEventCreateWithFlags(void** e, unsigned int flags);
SX_EXPORT int
hipEventCreateWithFlags(void** e, unsigned int flags)
{
    return sx_hipEventCreateWithFlags(e, flags);
}

extern "C" int sx_hipEventRecord(void* e, void* s);
SX_EXPORT int
hipEventRecord(void* e, void* s)
{
    return sx_hipEventRecord(e, s);
}

extern "C" int sx_hipEventQuery(void* e);
SX_EXPORT int
hipEventQuery(void* e)
{
    return sx_hipEventQuery(e);
}

extern "C" int sx_hipEventDestroy(void* e);
SX_EXPORT int
hipEventDestroy(void* e)
{
    return sx_hipEventDestroy(e);
}

extern "C" int sx_hipStreamCreateWithFlags(void** s, unsigned int flags);
SX_EXPORT int
hipStreamCreateWithFlags(void** s, unsigned int flags)
{
    return sx_hipStreamCreateWithFlags(s, flags);
}

extern "C" int sx_hipStreamDestroy(void* s);
SX_EXPORT int
hipStreamDestroy(void* s)
{
    return sx_hipStreamDestroy(s);
}

extern "C" int sx_hipStreamSynchronize(void* s);
SX_EXPORT int
hipStreamSynchronize(void* s)
{
    return sx_hipStreamSynchronize(s);
}

extern "C" int sx_hipMalloc(void** p, std::size_t bytes);
SX_EXPORT int
hipMalloc(void** p, std::size_t bytes)
{
    return sx_hipMalloc(p, bytes);
}

extern "C" int sx_hipFree(void* p);
SX_EXPORT int
hipFree(void* p)
{
    return sx_hipFree(p);
}

extern "C" int sx_hipMemcpyHtoD(void* dst, void* src, std::size_t bytes);
SX_EXPORT int
hipMemcpyHtoD(void* dst, void* src, std::size_t bytes)
{
    return sx_hipMemcpyHtoD(dst, src, bytes);
}

extern "C" int sx_hipMemcpyDtoH(void* dst, void* src, std::size_t bytes);
SX_EXPORT int
hipMemcpyDtoH(void* dst, void* src, std::size_t bytes)
{
    return sx_hipMemcpyDtoH(dst, src, bytes);
}

extern "C" int sx_hipHostMalloc(void** p, std::size_t bytes, unsigned int flags);
SX_EXPORT int
hipHostMalloc(void** p, std::size_t bytes, unsigned int flags)
{
    return sx_hipHostMalloc(p, bytes, flags);
}

extern "C" int sx_hipHostGetDevicePointer(void** d, void* h, unsigned int flags);
SX_EXPORT int
hipHostGetDevicePointer(void** d, void* h, unsigned int flags)
{
    return sx_hipHostGetDevicePointer(d, h, flags);
}

extern "C" int sx_hipHostFree(void* p);
SX_EXPORT int
hipHostFree(void* p)
{
    return sx_hipHostFree(p);
}

extern "C" int sx_hipStreamWaitValue32(void* s, void* p, std::uint32_t value, unsigned int flags, std::uint32_t mask);
SX_EXPORT int
hipStreamWaitValue32(void* s, void* p, std::uint32_t value, unsigned int flags, std::uint32_t mask)
{
    return sx_hipStreamWaitValue32(s, p, value, flags, mask);
}

