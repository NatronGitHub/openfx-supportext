/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2026 The Natron Developers
 *
 * openfx-supportext is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * openfx-supportext is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with openfx-supportext.  If not, see <http://www.gnu.org/licenses/gpl-2.0.html>
 * ***** END LICENSE BLOCK ***** */

/*
 * The host side of SupportExt's GPU layer (doc/gpu-layer.md, Sections 4 to 7), plain C++, in namespace OFX:
 * - the checks of the parameter blocks' layout (gpu/ofxsGPUParams.h, Section 4.1), and of the codes of their enums
 *   against ofxsMaskMix.h's;
 * - the weight and tap tables of the sums (Sections 4.1 and 8.2): weights computed in double, scaled by 2^-s so that
 *   their magnitudes sum to at most 1, and split into float pairs hi + lo; the kernel multiplies the sum back by the
 *   exact float scaleUp = 2^s;
 * - the first pass of a two-pass separable filter (Section 9.4);
 * - the device interface (Section 6.1): the API of a render, the "supported" properties, the render object that
 *   launches the kernels embedded by supportext_gpu_kernels() (Section 5) on the host's queue, and the errors that
 *   make the host render on the CPU (Section 7). GPU handles appear only as void*: this header includes no OpenCL,
 *   Metal or CUDA header. The component GPU of cmake/SupportExt.cmake compiles the implementation, ofxsGPU.cpp and
 *   its backends.
 */

#ifndef openfx_supportext_ofxsGPU_h
#define openfx_supportext_ofxsGPU_h

#include <algorithm>
#include <cmath>
#include <cstddef> // offsetof
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "ofxCore.h" // OfxRectI
#include "ofxGPURender.h" // the statuses and properties of GPU renders
#include "ofxsImageEffect.h"
#include "ofxsMaskMix.h" // the enums whose codes the blocks carry

#include "gpu/ofxsGPUParams.h"

// the layout of the blocks, identical on the host and in every device language: 4-byte members, no padding
static_assert(sizeof(OfxsGPUWindow) == 16 && offsetof(OfxsGPUWindow, x1) == 0 && offsetof(OfxsGPUWindow, y1) == 4 &&
              offsetof(OfxsGPUWindow, x2) == 8 && offsetof(OfxsGPUWindow, y2) == 12, "OfxsGPUWindow layout");
static_assert(sizeof(OfxsGPUImageDesc) == 32 && offsetof(OfxsGPUImageDesc, x1) == 0 &&
              offsetof(OfxsGPUImageDesc, y1) == 4 && offsetof(OfxsGPUImageDesc, x2) == 8 &&
              offsetof(OfxsGPUImageDesc, y2) == 12 && offsetof(OfxsGPUImageDesc, rowStride) == 16 &&
              offsetof(OfxsGPUImageDesc, nComponents) == 20 && offsetof(OfxsGPUImageDesc, depth) == 24 &&
              offsetof(OfxsGPUImageDesc, present) == 28, "OfxsGPUImageDesc layout");
static_assert(sizeof(OfxsGPUMaskMixParams) == 40 && offsetof(OfxsGPUMaskMixParams, premult) == 0 &&
              offsetof(OfxsGPUMaskMixParams, premultChannel) == 4 && offsetof(OfxsGPUMaskMixParams, premultInvert) == 8 &&
              offsetof(OfxsGPUMaskMixParams, premultRule) == 12 && offsetof(OfxsGPUMaskMixParams, domask) == 16 &&
              offsetof(OfxsGPUMaskMixParams, maskInvert) == 20 && offsetof(OfxsGPUMaskMixParams, maskFringe) == 24 &&
              offsetof(OfxsGPUMaskMixParams, maskClamp) == 28 && offsetof(OfxsGPUMaskMixParams, mixClamp) == 32 &&
              offsetof(OfxsGPUMaskMixParams, mix) == 36, "OfxsGPUMaskMixParams layout");
static_assert(sizeof(OfxsGPUCopyParams) == 188 && offsetof(OfxsGPUCopyParams, win) == 0 &&
              offsetof(OfxsGPUCopyParams, srcDesc) == 16 && offsetof(OfxsGPUCopyParams, origDesc) == 48 &&
              offsetof(OfxsGPUCopyParams, maskDesc) == 80 && offsetof(OfxsGPUCopyParams, dstDesc) == 112 &&
              offsetof(OfxsGPUCopyParams, srcBoundary) == 144 && offsetof(OfxsGPUCopyParams, mm) == 148,
              "OfxsGPUCopyParams layout");
static_assert(sizeof(OfxsGPUWeight) == 8 && offsetof(OfxsGPUWeight, hi) == 0 && offsetof(OfxsGPUWeight, lo) == 4,
              "OfxsGPUWeight layout");
static_assert(sizeof(OfxsGPUTap) == 16 && offsetof(OfxsGPUTap, dx) == 0 && offsetof(OfxsGPUTap, dy) == 4 &&
              offsetof(OfxsGPUTap, hi) == 8 && offsetof(OfxsGPUTap, lo) == 12, "OfxsGPUTap layout");
static_assert(sizeof(OfxsGPUFilter1DParams) == 120 && offsetof(OfxsGPUFilter1DParams, win) == 0 &&
              offsetof(OfxsGPUFilter1DParams, srcDesc) == 16 && offsetof(OfxsGPUFilter1DParams, dstDesc) == 48 &&
              offsetof(OfxsGPUFilter1DParams, edgeRect) == 80 && offsetof(OfxsGPUFilter1DParams, edge) == 96 &&
              offsetof(OfxsGPUFilter1DParams, axis) == 100 && offsetof(OfxsGPUFilter1DParams, radius) == 104 &&
              offsetof(OfxsGPUFilter1DParams, reduction) == 108 && offsetof(OfxsGPUFilter1DParams, reverseOrder) == 112 &&
              offsetof(OfxsGPUFilter1DParams, scaleUp) == 116, "OfxsGPUFilter1DParams layout");
static_assert(sizeof(OfxsGPUGather2DParams) == 108 && offsetof(OfxsGPUGather2DParams, win) == 0 &&
              offsetof(OfxsGPUGather2DParams, srcDesc) == 16 && offsetof(OfxsGPUGather2DParams, dstDesc) == 48 &&
              offsetof(OfxsGPUGather2DParams, edgeRect) == 80 && offsetof(OfxsGPUGather2DParams, edge) == 96 &&
              offsetof(OfxsGPUGather2DParams, nTaps) == 100 && offsetof(OfxsGPUGather2DParams, scaleUp) == 104,
              "OfxsGPUGather2DParams layout");
static_assert(sizeof(OfxsGPUProbeParams) == 16 && offsetof(OfxsGPUProbeParams, win) == 0, "OfxsGPUProbeParams layout");
// Apple's guidance for setBytes, and far within OpenCL's minimum constant buffer size (64 KB)
static_assert(sizeof(OfxsGPUCopyParams) < 4096 && sizeof(OfxsGPUFilter1DParams) < 4096 &&
              sizeof(OfxsGPUGather2DParams) < 4096, "parameter blocks under 4 KB");

// the codes of OfxsGPUMaskMixParams are the values of the CPU enums
static_assert(static_cast<int>(OFX::PremultRuleEnum::ePremultRuleLegacy) == OFXS_GPU_PREMULT_RULE_LEGACY &&
              static_cast<int>(OFX::PremultRuleEnum::ePremultRuleReference) == OFXS_GPU_PREMULT_RULE_REFERENCE,
              "PremultRuleEnum codes");
static_assert(static_cast<int>(OFX::MaskClampEnum::eMaskClampNone) == OFXS_GPU_MASK_CLAMP_NONE &&
              static_cast<int>(OFX::MaskClampEnum::eMaskClampWeight) == OFXS_GPU_MASK_CLAMP_WEIGHT &&
              static_cast<int>(OFX::MaskClampEnum::eMaskClampMask) == OFXS_GPU_MASK_CLAMP_MASK, "MaskClampEnum codes");
static_assert(static_cast<int>(OFX::MixClampEnum::eMixClamp) == OFXS_GPU_MIX_CLAMP &&
              static_cast<int>(OFX::MixClampEnum::eMixClampWeight) == OFXS_GPU_MIX_CLAMP_WEIGHT &&
              static_cast<int>(OFX::MixClampEnum::eMixClampNone) == OFXS_GPU_MIX_CLAMP_NONE, "MixClampEnum codes");

namespace OFX {
/// A tap of a 2D gather, its weight computed in double (ofxsGPUTapTable)
struct GPUTapWeight
{
    int dx;
    int dy;
    double w;
};

/// The exponent s of the weights whose magnitudes sum to sumAbs (Section 8.2): 0 for sumAbs = 0, else the smallest
/// s >= 0 with 2^s >= 2 sumAbs, one bit of headroom, so that the float-float operations of a sum of taps up to
/// FLT_MAX can't overflow. None, where the render fails with kOfxStatGPURenderFailed, if sumAbs is not finite or
/// s > 127, where 2^s is not a float (sumAbs > 2^126).
inline std::optional<int>
ofxsGPUWeightExponent(double sumAbs)
{
    if ( !std::isfinite(sumAbs) ) {
        return std::nullopt;
    }
    if (sumAbs == 0.) {
        return 0;
    }
    int e = 0;
    const double m = std::frexp(sumAbs, &e); // sumAbs = m 2^e, m in [0.5, 1): 2 sumAbs = m 2^(e + 1)
    const int k = (std::max)(0, (m == 0.5) ? e : e + 1);
    if (k > 127) {
        return std::nullopt;
    }

    return k;
}

/// The weight w scaled by 2^-s, as hi + lo: hi = float(w 2^-s), lo = float(w 2^-s - hi), about 48 bits of w
inline OfxsGPUWeight
ofxsGPUSplitWeight(double w,
                   int s)
{
    const double v = std::ldexp(w, -s);
    const float hi = static_cast<float>(v);
    OfxsGPUWeight r;

    r.hi = hi;
    r.lo = static_cast<float>(v - hi);

    return r;
}

/// The table of ofxsGPUFilter1D (weights[0] is the weight of offset -radius) and its scaleUp = 2^s
struct GPUWeightTable
{
    std::vector<OfxsGPUWeight> weights;
    float scaleUp;
};

/// The table of ofxsGPUFilter1D for the weights w, or none if they can't be scaled (ofxsGPUWeightExponent)
inline std::optional<GPUWeightTable>
ofxsGPUWeightTable(const std::vector<double>& w)
{
    double sumAbs = 0.;
    for (double v : w) {
        sumAbs += std::fabs(v);
    }
    const std::optional<int> s = ofxsGPUWeightExponent(sumAbs);
    if (!s) {
        return std::nullopt;
    }
    GPUWeightTable t;
    for (double v : w) {
        t.weights.push_back( ofxsGPUSplitWeight(v, *s) );
    }
    t.scaleUp = std::ldexp(1.f, *s);

    return t;
}

/// The table of ofxsGPUGather2D (its taps in their order) and its scaleUp = 2^s
struct GPUTapTable
{
    std::vector<OfxsGPUTap> taps;
    float scaleUp;
};

/// The table of ofxsGPUGather2D for the taps, or none if their weights can't be scaled: the weights of
/// ofxsGPUWeightTable, with the taps' offsets
inline std::optional<GPUTapTable>
ofxsGPUTapTable(const std::vector<GPUTapWeight>& taps)
{
    std::vector<double> w;
    w.reserve( taps.size() );
    for (const GPUTapWeight& t : taps) {
        w.push_back(t.w);
    }
    const std::optional<GPUWeightTable> weights = ofxsGPUWeightTable(w);
    if (!weights) {
        return std::nullopt;
    }
    GPUTapTable table;
    for (std::size_t i = 0; i < taps.size(); ++i) {
        OfxsGPUTap tap;
        tap.dx = taps[i].dx;
        tap.dy = taps[i].dy;
        tap.hi = weights->weights[i].hi;
        tap.lo = weights->weights[i].lo;
        table.taps.push_back(tap);
    }
    table.scaleUp = weights->scaleUp;

    return table;
}

/// The window of the first, horizontal, pass of a two-pass separable filter of radius radius over renderWindow
/// (Section 9.4), whose edge rectangle is edgeRect, on a source with the bounds srcBounds: the columns of
/// renderWindow, and the rows that the second pass reads. The first pass uses edgeRect, as the single pass and the
/// gather do. Its float output, whose bounds are that window, is the second pass's source, with those bounds as its
/// edge rectangle: with OFXS_GPU_EDGE_NEAREST, the window's rows are those of edgeRect that the second pass's taps
/// reach after clamping, rows outside srcBounds included (they are black), so that the second pass clamps its rows
/// to them as the single pass clamps to edgeRect; with OFXS_GPU_EDGE_BLACK, they are also limited to srcBounds,
/// since the rows outside it are black either way, and the second pass reads the rows outside the window as black.
/// The window is empty where every output sample is 0.
inline OfxRectI
ofxsGPUSeparableFirstPass(const OfxRectI& renderWindow,
                          const OfxRectI& edgeRect,
                          const OfxRectI& srcBounds,
                          int radius,
                          int edge)
{
    OfxRectI window;

    window.x1 = renderWindow.x1;
    window.x2 = renderWindow.x2;
    window.y1 = window.y2 = renderWindow.y1; // empty
    std::int64_t e1 = edgeRect.y1; // ES.103: 64 bits
    std::int64_t e2 = edgeRect.y2;
    if (edge != OFXS_GPU_EDGE_NEAREST) {
        e1 = (std::max)( e1, static_cast<std::int64_t>(srcBounds.y1) );
        e2 = (std::min)( e2, static_cast<std::int64_t>(srcBounds.y2) );
    }
    if ( (e1 >= e2) || (edgeRect.x1 >= edgeRect.x2) || (srcBounds.x1 >= srcBounds.x2) || (srcBounds.y1 >= srcBounds.y2) ||
         (renderWindow.x1 >= renderWindow.x2) || (renderWindow.y1 >= renderWindow.y2) ) {
        return window;
    }
    const std::int64_t lo = static_cast<std::int64_t>(renderWindow.y1) - radius;
    const std::int64_t hi = static_cast<std::int64_t>(renderWindow.y2) + radius;
    std::int64_t y1 = 0;
    std::int64_t y2 = 0;
    if (edge == OFXS_GPU_EDGE_NEAREST) {
        y1 = (std::max)( e1, (std::min)(lo, e2 - 1) );
        y2 = (std::max)( e1, (std::min)(hi - 1, e2 - 1) ) + 1;
    } else {
        y1 = (std::max)(e1, lo);
        y2 = (std::min)(e2, hi);
    }
    if (y1 < y2) {
        window.y1 = static_cast<int>(y1);
        window.y2 = static_cast<int>(y2);
    }

    return window;
}
/// A device binary of a kernel source, compiled ahead of time by supportext_gpu_kernels() (Section 5): a CUDA fat
/// binary (PTX and machine code), a HIP code object bundle, or null and 0 where the target doesn't build it
struct GPUDeviceBinary
{
    const unsigned char* data;
    std::size_t size;
};

/// A SYCL kernel of a kernel source (the component GPU_SYCL, Section 6.7): its name, and the function that submits it
/// on an in-order sycl::queue* over width by height, with args the device copy of the parameter block and the
/// buffers, writing its sycl::event to *event; it returns 0, or 1 if nArgs is not the kernel's number of pointers
struct GPUSYCLKernel
{
    const char* name;
    int (*submit)(void* queue, void* const* args, unsigned int nArgs, int width, int height, void* event);
};

/// The SYCL kernels of a kernel source, compiled with the plug-in by the SYCL compiler (Section 6.7)
struct GPUSYCLKernels
{
    const GPUSYCLKernel* kernels;
    unsigned int count;
};

/// The binaries of a kernel source for the backends that compile ahead of time (Sections 5, 6.5 to 6.7)
struct GPUKernelBinaries
{
    GPUDeviceBinary cuda; ///< the component GPU_CUDA: clang's PTX, or nvcc's fat binary with SUPPORTEXT_USE_NVCC
    GPUDeviceBinary hip; ///< the component GPU_HIP: hipcc's code object bundle (AMD), or nvcc's fat binary (NVIDIA)
    const GPUSYCLKernels* sycl; ///< the component GPU_SYCL: the kernels' submissions, or null
};

/// A kernel source embedded by supportext_gpu_kernels() (Section 5): the text with its includes inlined, its length
/// without the final NUL, the SHA-256 of the text in hexadecimal, which keys the program caches, and the binaries
/// built from it ahead of time (null: none)
struct GPUKernelSource
{
    const char* text;
    std::size_t length;
    const char* sha256;
    const GPUKernelBinaries* binaries;
};

/// Declares OFX::GPUKernels::name, embedded by supportext_gpu_kernels(<target> name SOURCES ...); at global scope
#define OFXS_GPU_DECLARE_KERNELS(name) \
    namespace OFX { namespace GPUKernels { extern const ::OFX::GPUKernelSource name; } }

/// The GPU APIs (Section 6.1). The provisional ones exist only where OFXS_GPU_PROVISIONAL_APIS is defined, which a
/// target defines on all its sources (cmake/SupportExt.cmake, GPU_HIP)
enum class GPUApiEnum
{
    eGPUApiNone,
    eGPUApiOpenCL,
    eGPUApiMetal,
    eGPUApiCUDA,
#ifdef OFXS_GPU_PROVISIONAL_APIS
    eGPUApiHIP, ///< provisional: OFX has no HIP properties yet (ofxsGPUProvisional.h, Section 6.6)
    eGPUApiSYCL ///< provisional: OFX has no SYCL properties yet (ofxsGPUProvisional.h, Section 6.7)
#endif
};

/// A set of GPU APIs: GPUApiSet{GPUApiEnum::eGPUApiOpenCL, GPUApiEnum::eGPUApiMetal}
class GPUApiSet
{
public:
    GPUApiSet() = default;
    GPUApiSet(std::initializer_list<GPUApiEnum> apis)
    {
        for (GPUApiEnum a : apis) {
            insert(a);
        }
    }

    void insert(GPUApiEnum a) { _bits |= bit(a); }
    void erase(GPUApiEnum a) { _bits &= ~bit(a); }
    bool contains(GPUApiEnum a) const { return (a != GPUApiEnum::eGPUApiNone) && ( (_bits & bit(a)) != 0 ); }
    bool empty() const { return _bits == 0; }

private:
    static unsigned bit(GPUApiEnum a) { return (a == GPUApiEnum::eGPUApiNone) ? 0u : ( 1u << static_cast<unsigned>(a) ); }

    unsigned _bits = 0;
};

/// A GPU render that can't be done, with kOfxStatGPURenderFailed or kOfxStatGPUOutOfMemory (Section 7): the Support
/// library returns the status to the host, which then renders on the CPU
class GPUError
    : public OFX::Exception::Suite
{
public:
    GPUError(OfxStatus status,
             const std::string& message)
        : OFX::Exception::Suite(status)
        , _message( std::make_shared<const std::string>(message) )
    {
    }

    const char* what() const OFX_NOTHROW override { return _message->c_str(); }

private:
    std::shared_ptr<const std::string> _message; // shared, so that copying the exception can't throw (E.16)
};

/// Called last in each plug-in factory's load(), and in its unload(): the last unload releases the cached programs
void ofxsGPULoad();
void ofxsGPUUnload();

/// Called from each plug-in's purgeCaches(): releases the GPU buffers that the layer keeps for reuse and the finished
/// renders' events (OpenCL; Metal keeps no buffers). It may wait in the driver (NVIDIA's release of a buffer waits for
/// its queue's queued work), and runs no code of the plug-in after it returns
void ofxsGPUPurge();

/// The APIs of apis that this build has (OpenCL on platforms other than Apple's, Metal on Apple's, and the components
/// GPU_CUDA, GPU_HIP and GPU_SYCL) and that the environment variable OFXS_GPU_DISABLE doesn't turn off (1 or all:
/// every API; else a comma-separated list of opencl, metal, cuda, hip and sycl)
GPUApiSet ofxsGPUAvailable(const GPUApiSet& apis);

/// In describe: declares the APIs of ofxsGPUAvailable(apis) "supported" (kOfxImageEffectPropOpenCLRenderSupported,
/// kOfxImageEffectPropMetalRenderSupported); the CPU render stays supported
void ofxsGPUDescribe(ImageEffectDescriptor& desc, const GPUApiSet& apis);

/// On an instance (its constructor, changedParam): the same properties, true for the APIs of ofxsGPUAvailable(apis)
/// and false for the others that the build has; the empty set for parameters that select a CPU-only path (R17)
void ofxsGPUSetInstanceSupport(ImageEffect& effect, const GPUApiSet& apis);

/// In render: the API that the host enabled, or eGPUApiNone for a CPU render. Throws a GPUError with
/// kOfxStatGPURenderFailed if more than one API is enabled, for a Metal texture render, and for an API that no
/// ofxsGPUDescribe() of this binary declared or that ofxsGPUAvailable() leaves out.
GPUApiEnum ofxsGPUApiFromArgs(const RenderArguments& args);

/// An image of a GPU render (Section 4.2): its buffer (a cl_mem or an id<MTLBuffer>) and descriptor. An absent image
/// (null) has present = 0 and binds no buffer. Throws a GPUError with kOfxStatGPURenderFailed for an OpenCL image,
/// a depth other than 8-bit, 16-bit and float, a component count other than 1 to 4, and row bytes that are not
/// positive multiples of the sample size at least as large as a row.
class GPUImage
{
public:
    explicit GPUImage(const Image* image);

    const OfxsGPUImageDesc& desc() const { return _desc; }
    void* handle() const { return _handle; }
    /// the bytes that the bounds need in the buffer
    std::uint64_t bytes() const { return _bytes; }

private:
    OfxsGPUImageDesc _desc;
    void* _handle;
    std::uint64_t _bytes;
};

/// A scratch or uploaded buffer of a GPURender, owned by it: valid until the render object is destroyed. A scratch
/// buffer has a float descriptor (desc().present = 1); an uploaded table has none (present = 0).
class GPUBuffer
{
public:
    const OfxsGPUImageDesc& desc() const { return _desc; }
    void* handle() const { return _handle; }

private:
    friend class GPURender;
    GPUBuffer(void* handle,
              const OfxsGPUImageDesc& desc)
        : _desc(desc)
        , _handle(handle)
    {
    }

    OfxsGPUImageDesc _desc;
    void* _handle;
};

class GPUArg;
class GPURender;

/// The argument for an image or a scratch buffer that the kernel writes
template <class T>
GPUArg ofxsGPUOutput(const T& imageOrBuffer);

/// An argument of GPURender::launch(): an image or a buffer that the kernel reads, or with ofxsGPUOutput() one it
/// writes, whose bounds must then contain the launch window. It refers to its image or buffer, so it lives only in
/// a launch's brace list: launch(..., { s, ofxsGPUOutput(d) }, ...), never in a variable or a container.
class GPUArg
{
public:
    // implicit, so that a launch's arguments are a brace list of images and buffers
    GPUArg(const GPUImage& image)
        : _handle( image.handle() )
        , _desc( &image.desc() )
        , _bytes( image.bytes() )
        , _hostImage(true)
        , _writes(false)
    {
    }

    GPUArg(const GPUBuffer& buffer)
        : _handle( buffer.handle() )
        , _desc( &buffer.desc() )
        , _bytes(0)
        , _hostImage(false)
        , _writes(false)
    {
    }

private:
    friend class GPURender;
    template <class T>
    friend GPUArg ofxsGPUOutput(const T& imageOrBuffer);

    void* _handle;
    const OfxsGPUImageDesc* _desc;
    std::uint64_t _bytes; ///< for an image of the host, the bytes its bounds need in its buffer
    bool _hostImage;
    bool _writes;
};

template <class T>
GPUArg
ofxsGPUOutput(const T& imageOrBuffer)
{
    GPUArg a(imageOrBuffer);

    a._writes = true;

    return a;
}

namespace GPUDetail {
class Backend;
}

/// One per GPU render action (Section 6.1): the host's queue, the device found from it, the render's scratch and
/// uploaded buffers, and the launches. Every method throws a GPUError on failure; the destructor releases the
/// buffers and submits the launched work without waiting for it, unless an exception is unwinding the render, where
/// it submits nothing that the API lets it withdraw (Section 6.8). Not copyable.
class GPURender
{
public:
    GPURender(GPUApiEnum api, const RenderArguments& args);
    /// For the APIs whose queue the render arguments don't carry (the provisional HIP and SYCL APIs,
    /// ofxsGPUProvisional.h): the queue or stream that the host passed for api, as GPURender(api, args) takes it from
    /// args (a cl_command_queue, an id<MTLCommandQueue>, a cudaStream_t or null), or a hipStream_t, or a sycl::queue*
    GPURender(GPUApiEnum api, void* queue);
    ~GPURender();
    GPURender(const GPURender&) = delete;
    GPURender& operator=(const GPURender&) = delete;

    GPUApiEnum api() const { return _api; }
    /// the name of the device, for diagnostics and tests
    std::string deviceName() const;

    /// A float scratch buffer of nComponents per pixel over bounds, not initialized (Section 4.3)
    GPUBuffer scratch(const OfxRectI& bounds, int nComponents);

    /// A read-only copy of count table entries (Section 4.1)
    template <class T>
    GPUBuffer upload(const T* data,
                     std::size_t count)
    {
        static_assert(std::is_trivially_copyable<T>::value && (sizeof(T) % 4 == 0), "tables have 4-byte members");

        return uploadBytes( data, count * sizeof(T) );
    }

    /// Fills params.win from window, and launches the kernel kernelName of source over window, with params at index 0
    /// and args at 1, 2...; builds the program on its first use on the device. An empty window launches nothing.
    template <class P>
    void launch(const GPUKernelSource& source,
                const char* kernelName,
                P& params,
                std::initializer_list<GPUArg> args,
                const OfxRectI& window)
    {
        static_assert(std::is_trivially_copyable<P>::value && std::is_standard_layout<P>::value,
                      "a parameter block of gpu/ofxsGPUParams.h");
        static_assert(std::is_same<decltype(params.win), OfxsGPUWindow>::value && (offsetof(P, win) == 0),
                      "a parameter block begins with its window");
        static_assert(sizeof(P) < 4096, "parameter blocks under 4 KB");
        params.win.x1 = window.x1;
        params.win.y1 = window.y1;
        params.win.x2 = window.x2;
        params.win.y2 = window.y2;
        launchBytes(source, kernelName, &params, sizeof(P), args, window);
    }

    /// Ends a group of launches that fits one launch budget (Section 6.4): on Metal, the launches so far are committed
    /// in one command buffer, and the next ones go into another, which the queue executes after it; on OpenCL, CUDA,
    /// HIP and SYCL, nothing to do. A later group may read the scratch buffers that an earlier one wrote, but no host
    /// image that it wrote.
    void endGroup();

private:
    GPUBuffer uploadBytes(const void* data, std::size_t bytes);
    void launchBytes(const GPUKernelSource& source, const char* kernelName, const void* params, std::size_t paramBytes,
                     std::initializer_list<GPUArg> args, const OfxRectI& window);

    GPUApiEnum _api;
    int _uncaught; // std::uncaught_exceptions() at construction: the destructor discards the work of a failed render
    std::unique_ptr<GPUDetail::Backend> _backend;
};
} // namespace OFX

#endif // openfx_supportext_ofxsGPU_h
