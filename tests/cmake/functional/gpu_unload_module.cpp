// The plug-in binary of functional_gpu_unload (gpu_unload.cpp): a module with its own copy of the GPU layer, as a
// plug-in has. sxGPUUnloadPrepare() loads the layer and renders once, which builds the program, so that the
// test's hold covers no compile; sxGPUUnloadRender() then renders one kernel on the queue it is given, without
// waiting for it, and sxGPUUnloadFinish() unloads the layer (the last ofxsGPUUnload()).
#include <cstdio>

#include "ofxsGPU.h"

OFXS_GPU_DECLARE_KERNELS(sxGPUTestKernels)

namespace {
// one render of sxGPUTestIEEE on api's queue (an OFX::GPUApiEnum): 0, or 1 if it failed (a device that the layer
// refuses)
int
render(int api,
       void* queue)
{
    try {
        const OFX::GPUApiEnum e = static_cast<OFX::GPUApiEnum>(api);
        OFX::RenderArguments a = OFX::RenderArguments();
        a.isEnabledOpenCLRender = (e == OFX::GPUApiEnum::eGPUApiOpenCL);
        a.isEnabledMetalRender = (e == OFX::GPUApiEnum::eGPUApiMetal);
        a.isEnabledCudaRender = (e == OFX::GPUApiEnum::eGPUApiCUDA);
        a.pOpenCLCmdQ = a.isEnabledOpenCLRender ? queue : nullptr;
        a.pMetalCmdQ = a.isEnabledMetalRender ? queue : nullptr;
        a.pCudaStream = a.isEnabledCudaRender ? queue : nullptr;
        OFX::GPURender r(e, a);
        const float values[4] = { 0.f, 1.f, -1.f, 1.f + 1.f / 4096 };
        OFX::GPUBuffer in = r.upload(values, 4);
        OFX::GPUBuffer out = r.scratch(OfxRectI{ 0, 0, 8, 1 }, 1);
        OfxsGPUProbeParams p;
        r.launch( OFX::GPUKernels::sxGPUTestKernels, "sxGPUTestIEEE", p, { in, OFX::ofxsGPUOutput(out) }, OfxRectI{ 0, 0, 1, 1 } );
    } catch (const OFX::GPUError& e) {
        std::printf("the render failed: %s\n", e.what());

        return 1;
    }

    return 0;
}
} // namespace

// loads the layer and renders once (the layer stays loaded): 0, or 1 if the render failed, the layer then unloaded
extern "C" __attribute__((visibility("default"))) int
sxGPUUnloadPrepare(int api,
                   void* queue)
{
    OFX::ofxsGPULoad();
    const int status = render(api, queue);
    if (status != 0) {
        OFX::ofxsGPUUnload();
    }

    return status;
}

// after sxGPUUnloadPrepare(): renders; 0, or 1 if the render failed
extern "C" __attribute__((visibility("default"))) int
sxGPUUnloadRender(int api,
                  void* queue)
{
    return render(api, queue);
}

// the last ofxsGPUUnload()
extern "C" __attribute__((visibility("default"))) void
sxGPUUnloadFinish()
{
    OFX::ofxsGPUUnload();
}
