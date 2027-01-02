// A stand-in libcuda.so.1 for functional_gpu_runtime_cuda_driver: a driver of CUDA SX_CUDA_VERSION with no other
// function, or, with SX_ALL_FUNCTIONS, with all those that the layer looks up, and no device (cuInit fails)
extern "C" int
cuDriverGetVersion(int* version)
{
    *version = SX_CUDA_VERSION;

    return 0;
}

#ifdef SX_ALL_FUNCTIONS
// each returns CUDA_ERROR_NO_DEVICE
#define FAIL(name) extern "C" int name() { return 100; }
FAIL(cuInit) FAIL(cuGetErrorName) FAIL(cuDeviceGet) FAIL(cuDeviceGetName) FAIL(cuDeviceGetAttribute)
FAIL(cuDeviceTotalMem_v2) FAIL(cuCtxGetCurrent) FAIL(cuCtxPushCurrent_v2) FAIL(cuCtxPopCurrent_v2)
FAIL(cuCtxGetDevice) FAIL(cuCtxGetId) FAIL(cuStreamGetCtx) FAIL(cuStreamSynchronize)
FAIL(cuMemGetAddressRange_v2) FAIL(cuMemPoolCreate) FAIL(cuMemPoolSetAttribute) FAIL(cuMemPoolGetAttribute)
FAIL(cuMemPoolTrimTo) FAIL(cuMemAllocFromPoolAsync) FAIL(cuMemFreeAsync) FAIL(cuModuleLoadData)
FAIL(cuModuleUnload) FAIL(cuModuleGetFunction) FAIL(cuOccupancyMaxPotentialBlockSize) FAIL(cuLaunchKernel)
FAIL(cuEventCreate) FAIL(cuEventRecord) FAIL(cuEventQuery) FAIL(cuEventDestroy_v2)
#endif
