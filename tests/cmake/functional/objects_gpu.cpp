// functional_objects_gpu and functional_objects_cpu: programs that link the objects of TRANSFORM3X3 compiled once
// (the object library functional_objects, supportext_object_library), the first with TRANSFORM3X3_GPU of its own
// (SX_OBJECTS_GPU), the second without. The shared ofxsTransform3x3.cpp reaches the GPU render through
// Transform3x3Detail::gGPU, which ofxsTransform3x3GPU.cpp sets when the binary is loaded: with TRANSFORM3X3_GPU, its
// render and purge are set (the purge is ofxsGPUPurge); without, both are null, and Transform3x3Plugin refuses a GPU
// render with kOfxStatGPURenderFailed. With SX_GPU_CUDA, functional_objects_gpu_cuda (SX_OBJECTS_CUDA) has GPU_CUDA too:
// it declares CUDA (Transform3x3GPUApis()), and functional_objects_gpu, which links the same objects, doesn't.
//
// Why: openfx-misc compiles TRANSFORM3X3 once for its Misc bundle, which renders on the GPU, and its Test bundle,
// which doesn't; a definition that changed ofxsTransform3x3.cpp per target made that impossible.
//
// Prints one line per failed check, and exits with 0 if all passed.
#include <cstdio>

#include "ofxsTransform3x3.h"
#ifdef SX_OBJECTS_GPU
#include "ofxsGPU.h"
#endif

int
main()
{
    const OFX::Transform3x3Detail::GPUFunctions& f = OFX::Transform3x3Detail::gGPU;
#ifdef SX_OBJECTS_GPU
    const bool ok = (f.render != nullptr) && (f.purge == &OFX::ofxsGPUPurge);
    std::printf("%s: with TRANSFORM3X3_GPU, the GPU render and purge are set\n", ok ? "ok" : "FAIL");
#ifdef SX_OBJECTS_CUDA
    const bool cuda = true;
#else
    const bool cuda = false;
#endif
    if (OFX::Transform3x3GPUApis().contains(OFX::GPUApiEnum::eGPUApiCUDA) != cuda) {
        std::printf("FAIL: Transform3x3GPUApis() %s\n", cuda ? "has no CUDA with GPU_CUDA" : "has CUDA without GPU_CUDA");

        return 1;
    }
#else
    const bool ok = (f.render == nullptr) && (f.purge == nullptr);
    std::printf("%s: without TRANSFORM3X3_GPU, no GPU render or purge\n", ok ? "ok" : "FAIL");
#endif

    return ok ? 0 : 1;
}
