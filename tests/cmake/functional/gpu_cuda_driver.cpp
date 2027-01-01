// functional_gpu_runtime_cuda_driver [<text>]: a CUDA render where the driver doesn't load fails, and logs why. Run with
// a stand-in libcuda.so.1 (gpu_cuda_driver_standin.cpp, or a file that is no library) in LD_LIBRARY_PATH; <text> is
// what the reason must contain (by default, that the library can't be loaded). Nothing is logged before that render, the first
// to ask for CUDA, as on a machine without an NVIDIA driver whose host never enables CUDA.
//
// Why: a release build gave no reason, and a driver too old for the layer (CUDA 11) looked like any other failure.
#include <cstdio>
#include <string>

#include "ofxsGPU.h"
#include "ofxsGPUBackend.h"

int
main(int argc,
     char** argv)
{
    const std::string expected = (argc > 1) ? argv[1] : "can't be loaded: ";
    OFX::ofxsGPUAvailable( { OFX::GPUApiEnum::eGPUApiCUDA } );
    bool ok = !OFX::GPUDetail::loggedOnce("cuda-driver");
    std::string error;
    try {
        OFX::GPURender render(OFX::GPUApiEnum::eGPUApiCUDA, nullptr);
    } catch (const OFX::GPUError& e) {
        ok = ok && (e.status() == kOfxStatGPURenderFailed);
        error = e.what();
    }
    ok = ok && OFX::GPUDetail::loggedOnce("cuda-driver") && (error.find(expected) != std::string::npos);
    std::printf("%s: a driver that doesn't load: \"%s\"\n", ok ? "ok" : "FAIL", error.c_str());

    return ok ? 0 : 1;
}
