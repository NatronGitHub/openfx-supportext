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
 * The OFX side of the grain fit (ofxsGrainFit.h): analyzeSample() fetches a grain sample from a clip, a rectangle in
 * canonical coordinates over a frame range, converts it to float RGB, measures it (GrainFit::measure()) and fits a
 * generator's model to it (GrainFit::fit()). It is what an "Analyze Sample" push button of a grain generator calls,
 * in its changedParam(). analyzeSample() sets no param: the plug-in sets its own from the result (setAnalyzedValue(),
 * below). Header-only: a plug-in that includes it compiles the GRAINFIT component and links openfx's Support library.
 * The caller runs it inside the InAnalysisScope and ProgressScope of ofxsAnalysisScope.h, as the other analyses of
 * the plug-in repositories do: the host's "in analysis" property (kOfxImageEffectPropInAnalysis, of OFX 1.3, which
 * hosts without it ignore) and the progress bar end however the analysis ends.
 *
 * The plug-in side, shared by the grain generators so that their Analyze Sample behaves the same (at the end of this
 * file): describeFit() and describeCoarseFit(), the messages for the user after a fit; setAnalyzedValue(), which
 * writes a fitted value at the current time where the param is animated; and setSampleDefaults(), the rectangle and
 * the frame range of a Sample input that the user connects.
 *
 * When images can be fetched: ofxImageClip.rst (OFX 1.5.1 and upstream main), "Images may be fetched from an attached
 * clip in the following situations... in the kOfxImageEffectActionRender action, in the kOfxActionInstanceChanged and
 * kOfxActionEndInstanceChanged actions with a kOfxPropChangeReason of kOfxChangeUserEdited". So the caller runs it
 * on a user edit only (InstanceChangedArgs::reason == eChangeUserEdit), as ImageStatistics' Analyze buttons do.
 * Random temporal access: "it is an error for a plugin to attempt random temporal image access if the host does not
 * support it" and "if it has not flagged that it wishes to do so and the clip it wishes to do so from". The caller
 * flags it on its descriptor and on the sample and source clips only where the host supports it
 * (setTemporalClipAccess(getImageEffectHostDescription()->temporalClipAccess)), and analyzeSample() fetches only the
 * current frame, SampleRequest::time, on a host without it (SampleResult::onlyCurrentFrame), as on an OFX 1.4 host
 * that lacks it.
 *
 * What it does:
 * - the frames: the request's range, intersected with the sample clip's frame range (kOfxImageEffectPropFrameRange,
 *   "the frames for which the clip can produce valid data"), at most kMaxSampleFrames, or the current frame alone
 *   (above). Each frame is fetched once and measured as it comes (MeasureAccumulator, ofxsGrainFit.h). The frames
 *   before the first one that the host gives (clipGetImage's kOfxStatFailed for the others), with its source if one is
 *   given, are skipped, and so are those after the last one; between them, a frame without a sample or source image is
 *   a frame without pixels, so that the lags of MeasureOptions::frameLags stay lags in time (its pairs are left out);
 * - the pixels: each frame is fetched on the rectangle (clipGetImage's region, in canonical coordinates), and the
 *   rectangle's enclosing pixels at the render scale and the image's pixel aspect ratio (Coords::toPixelEnclosing),
 *   within the first image's bounds, are measured: at least kMinSampleSide x kMinSampleSide of them. Pixels that a
 *   later frame or the source lacks are NaN, which measure() leaves out. So are the sample's pixels that can't be
 *   measured: a channel at 0 or at the largest value of an 8-bit or 16-bit image (clipped), and an alpha below 1
 *   (transparent or premultiplied: RGBA is measured as fetched, not unpremultiplied; on float, below
 *   kOpaqueFloatAlpha, since an alpha filtered in float upstream is often 1 - 2^-24 where it is 1);
 * - the depths: 8-bit and 16-bit integers (divided by 255 and 65535) and float; RGB and RGBA (their first 3
 *   channels); other depths (half) and components are an error;
 * - the source: the clean version of the sample, if given, is fetched at each frame, so that a moving plate has its
 *   own. Without it, the local mean of MeasureOptions::localMeanRadius pixels (kDefaultLocalMeanRadius if it is 0; in
 *   pixels at the render scale) gives the level. The local mean also takes away part of the grain, so the sizes come
 *   out smaller: by about 10 % for sizes of 4 to 6 pixels at the default radius (functional_grain_analyze), more for
 *   coarser grain, and the intensities are off by about 4 %. The caller says that the fit is approximate then;
 * - the cost: one frame at a time, whatever the number of frames: the frame and its source in float (12 bytes per pixel
 *   each), the accumulator's buffers of one frame (about 85 bytes per pixel, 100 without a source) and the level values
 *   and grain of the frames of the largest frame lag before (32 bytes per pixel each), and its pair tables (15 to 100
 *   MB at 32 lags and 8 bins, bounded whatever the frames): about 142 bytes per pixel with the frame lag 1, 32 more per
 *   further frame of the largest frame lag (measured at 4096 x 4096: 2.4 GB with the frame lag 1, 4.0 GB with 4), with
 *   a source or a local mean alike (without a source, the box mean's buffers take about the room of the source's
 *   plane), so a window of more than kMaxSamplePixels pixels is refused at the first frame. The time grows with the
 *   frames, each fetched once: at 256 x 256 pixels, about 5 to 20 ms a frame for the measurement on one thread (Apple
 *   M-series), more with a local mean than with a source. The measurement's pair tables are filled on the host's
 *   threads, through the multithread suite (OFX::MultiThread::Processor, as ImageStatistics' analysis in openfx-misc
 *   does from its instanceChanged): the suite isn't limited to the render actions, and a host without it runs them in
 *   the calling thread. The statistics are the same, to the bit, whatever the threads. With MeasureOptions::maxLag 0,
 *   the largest lag is a quarter of the window's smaller side, at most kAreaLag (the lags that compare() and the blur
 *   fit read). SampleRequest::progress, if set, is called after each frame fetched, with or without an image, from 0 to
 *   1, and stops the analysis when it returns false (the caller's progressUpdate() and abort()): a cancel is not an
 *   error, SampleResult::cancelled is set and error is empty;
 * - the render scale: the images are at the action's render scale, SampleRequest::renderScale (the
 *   kOfxImageEffectPropRenderScale of kOfxActionInstanceChanged's inArgs, "the render scale currently being applied
 *   to any image fetched from a clip"; not the image's own property, which openfx's Support library keeps protected
 *   because a host, Fusion, sets it wrong), and the sizes are reported at render scale 1, in canonical units along x:
 *   both generators divide x times the pixel aspect ratio by the size, so FitOptions::renderScale is
 *   (renderScale.x / par, renderScale.y). A render scale below 1 is the host's downscale of the plate, which filters
 *   the grain: a fit at render scale 1 is the accurate one;
 * - errors: every case above, and a sample that fit() can't fit (its SampleError: no grain, or channels that can't be
 *   un-mixed), gives a message for the user in SampleResult::error, which says what is wrong with the sample and what
 *   to do, for the plug-in to show as it is (sendMessage, after a prefix of its own such as "Analyze Sample: "); a
 *   direct call of fit() on the same sample gives the same message. Running out of memory (std::bad_alloc, in the
 *   fetch, measure() or fit()) is such an error too, kOutOfMemory, since the planes are freed when it is reported,
 *   and so is a fit that isn't finite (checkFiniteFit(), a safety net: no path to one is known), kNonFiniteFit.
 *   checkSampleRequest() makes the checks that fetch no image (the rectangle, the render scale, the frames, and the
 *   rectangle against the clip's region of definition), which analyzeSample() makes first, for a plug-in to call
 *   before a costly step of its own.
 *   Wrong options of the caller (MeasureOptions::levelBins 0, a fixed mix out of range...) are the caller's bug:
 *   measure()'s and fit()'s std::invalid_argument propagates, as do the Support library's exceptions of clipGetImage
 *   and clipGetRegionOfDefinition (kOfxStatErrMemory...).
 */

#ifndef openfx_supportext_ofxsGrainAnalyze_h
#define openfx_supportext_ofxsGrainAnalyze_h

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef> // std::ptrdiff_t, std::size_t
#include <cstdint>
#include <cstdio> // std::snprintf
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "ofxsImageEffect.h"
#include "ofxsMultiThread.h"
#include "ofxsCoords.h"
#include "ofxsGrainFit.h"

namespace OFX {
namespace GrainFit {
// The local mean radius used without a source when MeasureOptions::localMeanRadius is 0, in pixels at the render
// scale.
constexpr int kDefaultLocalMeanRadius = 8;
// The smallest window measured, in pixels along x and y at the render scale.
constexpr int kMinSampleSide = 16;
// The largest window of one frame, in pixels at the render scale (2^24, such as a DCI 4K frame of 4096 x 2160 or 4096 x
// 4096: 2.4 GB at 4096 x 4096 with one frame lag, 1.3 GB at 4096 x 2160; analyzeSample() holds one frame at a time,
// whatever the number of frames).
constexpr double kMaxSamplePixels = 16777216.;
// The most frames of a sample (2^16): the analysis reads each one once, which takes time but no more memory, and the
// user sees its progress and can cancel it; this bound only refuses a frame range that no one means to analyze.
constexpr int kMaxSampleFrames = 65536;
// The smallest alpha of a float sample taken as opaque (8-bit and 16-bit: the largest value only).
constexpr float kOpaqueFloatAlpha = 1.f - 1e-5f;
// The SampleError of a rectangle outside the image, before (checkSampleRequest()) and after the fetch.
constexpr const char* kOutsideImage = "the sample rectangle is outside the Sample input's image: move it over the image";
// The error of a sample whose analysis ran out of memory (std::bad_alloc), for the user.
constexpr const char* kOutOfMemory = "not enough memory for this sample: draw a smaller rectangle";
// The error of a fit whose sizes, intensities, blacks or mix aren't all finite (checkFiniteFit()), for the user. It
// names no input, since each plug-in labels its own (SeGrain's clean input is "Sample Clean").
constexpr const char* kNonFiniteFit = "the grain of the sample could not be fitted: draw the rectangle over a flat, "
                                      "grainy area of the plate and, if a clean plate is connected, check that it is "
                                      "the degrained version of the sample";

// A safety net on fit(), for analyzeSample() and a caller's own refit (as GrainOFX's octaves): throws
// SampleError(kNonFiniteFit) unless the values that a generator sets from fit (its sizes, intensities, blacks and
// mix) are all finite. No path to a non-finite fit is known: measure() leaves out the pixels that aren't finite,
// fit() refuses options that aren't, and its divisions are guarded.
inline void
checkFiniteFit(const Fit& fit)
{
    bool finite = std::isfinite(fit.mix);
    for (int c = 0; c < 3; ++c) {
        finite = finite && std::isfinite(fit.sizeX[c]) && std::isfinite(fit.sizeY[c]) && std::isfinite(fit.intensity[c]) &&
                 std::isfinite(fit.black[c]);
    }
    if (!finite) {
        throw SampleError(kNonFiniteFit);
    }
}

struct SampleRequest
{
    OfxRectD rect = { 0., 0., 0., 0. }; // the sample rectangle, in canonical coordinates
    double time = 0.; // the current time (InstanceChangedArgs::time), the frame measured without temporal access
    OfxPointD renderScale = { 1., 1. }; // the action's render scale (InstanceChangedArgs::renderScale)
    int firstFrame = 0; // the frames measured, both included
    int lastFrame = 0;
    // if set, called after each frame fetched with the fraction done; false stops it (SampleResult::cancelled)
    std::function<bool(double)> progress;
};

struct SampleResult
{
    bool ok = false; // fit is valid; else error says why, for the user
    bool cancelled = false; // SampleRequest::progress returned false: ok is false and error is empty
    std::string error;
    Fit fit; // the sizes at render scale 1, in canonical units along x
    FitOptions fitOptions; // the options of fit: the caller's, with the render scale set, for a refit with another model
    SampleStats stats; // the per-level statistics (LevelStats::pixelCount: the pixels of each level, over the frames)
    std::int64_t pixelCount = 0; // the pixels measured, over every level and frame
    std::vector<double> frames; // the frames measured (with a sample image, and its source if one is given)
    bool onlyCurrentFrame = false; // the host has no temporal clip access: only the current frame was measured
    OfxRectI window = { 0, 0, 0, 0 }; // the pixel window measured, at the render scale
    double pixelAspectRatio = 1.; // the images' pixel aspect ratio
    OfxPointD renderScale = { 1., 1. }; // the render scale measured at (SampleRequest::renderScale)
    bool hasSource = false; // a clean source was given (without it, the local mean gave the levels)
};

namespace Detail {
// The frames of request: its range within the sample clip's frame range (as ImageStatistics' Analyze Sequence), or the
// current frame alone without temporal clip access. Throws SampleError for a range of more than kMaxSampleFrames.
inline std::vector<double>
sampleTimes(Clip& sample,
            const SampleRequest& request)
{
    std::vector<double> times;
    if (!getImageEffectHostDescription()->temporalClipAccess) {
        times.push_back(request.time);

        return times;
    }
    const OfxRangeD range = sample.getFrameRange();
    const double first = (std::max)( double( (std::min)(request.firstFrame, request.lastFrame) ), std::ceil(range.min) );
    const double last = (std::min)( double( (std::max)(request.firstFrame, request.lastFrame) ), std::floor(range.max) );
    if (last - first + 1. > double(kMaxSampleFrames) ) {
        throw SampleError("the frame range is too long: analyze fewer frames");
    }
    for (double t = first; t <= last; t += 1.) {
        times.push_back(t);
    }

    return times;
}

// The 3 first channels of img over window into out (3 floats per pixel, rows bottom-up from window.y1). A pixel is NaN
// where img has none, and, for a sample, where a channel is clipped (0 or maxValue, integer depths) or the alpha of
// RGBA is below maxValue (below kOpaqueFloatAlpha on float).
template <class PIX, int maxValue>
void
copyRGB(const Image& img,
        const OfxRectI& window,
        bool sample,
        float* out)
{
    constexpr bool integer = (maxValue != 1);
    const bool rgba = (img.getPixelComponents() == ePixelComponentRGBA);
    const float scale = 1.f / float(maxValue);
    const float opaque = integer ? float(maxValue) : kOpaqueFloatAlpha;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    float* dst = out;
    for (int y = window.y1; y < window.y2; ++y) {
        for (int x = window.x1; x < window.x2; ++x, dst += 3) {
            const PIX* p = static_cast<const PIX*>( img.getPixelAddress(x, y) ); // null outside the bounds
            bool ok = (p != nullptr) && !( sample && rgba && !(float(p[3]) >= opaque) ); // (a NaN alpha is left out)
            for (int c = 0; ok && sample && integer && c < 3; ++c) {
                ok = (p[c] != PIX(0)) && (p[c] != PIX(maxValue));
            }
            for (int c = 0; c < 3; ++c) {
                dst[c] = ok ? float(p[c]) * scale : nan;
            }
        }
    }
}

// img's pixels over window, as copyRGB(); throws SampleError, with a message naming input, for a depth or
// components that it doesn't read.
inline void
toFloatRGB(const Image& img,
           const OfxRectI& window,
           bool sample,
           const char* input,
           float* out)
{
    const PixelComponentEnum comps = img.getPixelComponents();
    if ( (comps != ePixelComponentRGB) && (comps != ePixelComponentRGBA) ) {
        throw SampleError(std::string("the ") + input + " is neither RGB nor RGBA: convert it to RGBA");
    }
    switch ( img.getPixelDepth() ) {
    case eBitDepthUByte:
        copyRGB<unsigned char, 255>(img, window, sample, out);
        break;
    case eBitDepthUShort:
        copyRGB<unsigned short, 65535>(img, window, sample, out);
        break;
    case eBitDepthFloat:
        copyRGB<float, 1>(img, window, sample, out);
        break;
    default:
        throw SampleError(std::string("the ") + input + " is not 8-bit, 16-bit or float: convert it to float");
    }
}

// The window of the first image, checked: at least kMinSampleSide pixels each way, and at most kMaxSamplePixels.
// Throws SampleError with a message for the user.
inline OfxRectI
sampleWindow(const Image& img,
             const SampleRequest& request,
             double par)
{
    OfxRectI window;
    Coords::toPixelEnclosing(request.rect, request.renderScale, par, &window);
    if ( !Coords::rectIntersection(window, img.getBounds(), &window) || (window.x2 <= window.x1) ||
         (window.y2 <= window.y1) ) {
        throw SampleError(kOutsideImage);
    }
    const long long w = window.x2 - window.x1;
    const long long h = window.y2 - window.y1;
    if ( (w < kMinSampleSide) || (h < kMinSampleSide) ) {
        throw SampleError("the sample rectangle is too small (" + std::to_string(w) + " x " + std::to_string(h) +
                          " pixels at the current render scale, and at least " + std::to_string(kMinSampleSide) + " x " +
                          std::to_string(kMinSampleSide) + " are needed): draw a larger rectangle");
    }
    if (double(w) * double(h) > kMaxSamplePixels) {
        throw SampleError("the sample rectangle is too large (" + std::to_string(w) + " x " + std::to_string(h) +
                          " pixels at the current render scale, and at most " +
                          std::to_string( (long long)kMaxSamplePixels ) + " are allowed): draw a smaller rectangle");
    }

    return window;
}

// One frame of a sample and its source, fetched: the window's pixels in float RGB (3 floats per pixel).
struct FramePlanes
{
    std::vector<float> frame;
    std::vector<float> source;
};

// Fetches frame t of sample, and of source if not null, into planes; returns whether both images are there (sets
// *sampleImage to whether the sample's is). The first frame with both images (result->window still empty) sets
// result's window and pixel aspect ratio. Throws SampleError with a message for the user.
inline bool
fetchFrame(Clip& sample,
           Clip* source,
           const SampleRequest& request,
           double t,
           FramePlanes* planes,
           SampleResult* result,
           bool* sampleImage)
{
    std::unique_ptr<const Image> img( sample.fetchImage(t, request.rect) );
    std::unique_ptr<const Image> clean( (img.get() && source) ? source->fetchImage(t, request.rect) : nullptr );
    *sampleImage = img.get() != nullptr;
    const bool first = (result->window.x2 <= result->window.x1);
    if ( first && !(img.get() && (!source || clean.get())) ) {
        return false; // (the frames before the first one are skipped)
    }
    if (first) {
        result->pixelAspectRatio = Coords::parOrOne( img->getPixelAspectRatio() );
        result->window = sampleWindow(*img, request, result->pixelAspectRatio);
    }
    if ( img.get() && (Coords::parOrOne( img->getPixelAspectRatio() ) != result->pixelAspectRatio) ) {
        throw SampleError("the frames of the Sample input have different pixel aspect ratios: analyze frames of "
                          "one pixel aspect ratio");
    }
    if ( clean.get() && (Coords::parOrOne( clean->getPixelAspectRatio() ) != result->pixelAspectRatio) ) {
        throw SampleError("the clean plate and the Sample input have different pixel aspect ratios: give them "
                          "the same one");
    }
    if ( !img.get() || (source && !clean.get()) ) {
        return false;
    }
    const OfxRectI& w = result->window;
    const std::size_t floats = std::size_t(w.x2 - w.x1) * std::size_t(w.y2 - w.y1) * 3;
    planes->frame.resize(floats);
    Detail::toFloatRGB(*img, w, true, "Sample input", planes->frame.data());
    if (source) {
        planes->source.resize(floats);
        Detail::toFloatRGB(*clean, w, false, "clean plate", planes->source.data());
    }

    return true;
} // fetchFrame
} // namespace Detail

namespace Detail {
// MeasureAccumulator's tasks on the host's threads, through the multithread suite (OFX::MultiThread::Processor, which
// runs on the calling thread alone on a host without it, or when called from one of its threads): each thread takes
// the next task until none is left. An exception of a task is kept and rethrown here, that of the first task in
// order, so that none escapes into the host's thread. The tasks must call no host function (no OFX suite, no progress
// or abort callback): they run on threads the host spawned, where the OFX thread-safety rules, written for its main and
// render threads, say nothing of what may be called.
class TaskProcessor
    : public OFX::MultiThread::Processor
{
public:
    TaskProcessor(int count,
                  const std::function<void(int)>& task)
        : _count(count)
        , _task(task)
        , _errors( std::size_t( (std::max)(count, 0) ) )
    {
    }

    void run()
    {
        try {
            multiThread( (std::min)( unsigned(_count), OFX::MultiThread::getNumCPUs() ) );
        } catch (...) {
            // the host could not start its threads (the tasks' own exceptions are kept in _errors)
        }
        multiThreadFunction(0, 1); // the tasks that no thread took
        for (const std::exception_ptr& e : _errors) {
            if (e) {
                std::rethrow_exception(e);
            }
        }
    }

    void multiThreadFunction(unsigned int /*threadID*/,
                             unsigned int /*nThreads*/) override
    {
        for (int k = _next++; k < _count; k = _next++) {
            try {
                _task(k);
            } catch (...) {
                _errors[std::size_t(k)] = std::current_exception();
            }
        }
    }

private:
    const int _count;
    const std::function<void(int)>& _task;
    std::atomic<int> _next{0};
    std::vector<std::exception_ptr> _errors;
};

inline void
runTasksOnHostThreads(int count,
                      const std::function<void(int)>& task)
{
    if (count > 0) {
        TaskProcessor(count, task).run();
    }
}

// checkSampleRequest(), which returns the frames of request (sampleTimes()).
inline std::vector<double>
checkedSampleTimes(Clip& sample,
                   const SampleRequest& request)
{
    if ( Coords::rectIsEmpty(request.rect) ) {
        throw SampleError("the sample rectangle is empty: draw it over a flat area of the Sample input");
    }
    if ( !(request.renderScale.x > 0. && request.renderScale.y > 0. && std::isfinite(request.renderScale.x) &&
           std::isfinite(request.renderScale.y)) ) {
        throw SampleError("the render scale is not finite and positive: analyze at full resolution");
    }
    std::vector<double> times = sampleTimes(sample, request);
    if ( times.empty() ) {
        throw SampleError("no frame of the frame range is in the Sample input's frame range: choose frames within "
                          "the Sample input's range");
    }
    // the rectangle against the regions of definition, from the first frame on: a frame with an empty one (Natron's,
    // without an upstream image) has no image, and is skipped as fetchFrame() skips it
    bool outside = false;
    for (double t : times) {
        OfxRectD rod;
        try {
            rod = sample.getRegionOfDefinition(t);
        } catch (const Exception::Suite& e) {
            if (e.status() != kOfxStatFailed) {
                throw;
            }

            return times; // (no region of definition at that frame: the images decide)
        }
        if ( Coords::rectIsEmpty(rod) ) {
            continue;
        }
        OfxRectD inside;
        if ( Coords::rectIntersection(request.rect, rod, &inside) && !Coords::rectIsEmpty(inside) ) { // (not touching its edge)
            return times;
        }
        outside = true;
    }
    if (outside) {
        throw SampleError(kOutsideImage);
    }

    return times; // (no frame with a region of definition: the images decide)
}
} // namespace Detail

// The checks of a request that fetch no image, which analyzeSample() makes first: a plug-in can call it before a costly
// step of its own (such as building its Model), to fail early with the same messages. Throws SampleError, with a
// message for the user, for an empty rectangle, a render scale that isn't finite and positive, a frame range too long
// or with no frame in the sample clip's frame range, or a rectangle outside the clip's region of definition at every
// frame of the range that has one (a frame whose region is empty has no image; where the host can't give the region,
// or gives only empty ones, the images decide). The Support library's exceptions of clipGetRegionOfDefinition
// (kOfxStatErrMemory...) propagate.
inline void
checkSampleRequest(Clip& sample,
                   const SampleRequest& request)
{
    Detail::checkedSampleTimes(sample, request);
}

// Fetches the sample of request from sample (and its clean version from source, if not null), measures it with
// measureOptions and fits model to it with fitOptions (whose renderScale it sets; SampleResult::fitOptions keeps them).
// Call it from changedParam() on a user edit (see above).
inline SampleResult
analyzeSample(Clip& sample,
              Clip* source,
              const SampleRequest& request,
              const Model& model,
              MeasureOptions measureOptions = MeasureOptions(),
              FitOptions fitOptions = FitOptions())
{
    SampleResult result;
    result.renderScale = request.renderScale;
    result.hasSource = (source != nullptr);
    try {
        const std::vector<double> times = Detail::checkedSampleTimes(sample, request);
        result.onlyCurrentFrame = !getImageEffectHostDescription()->temporalClipAccess;

        // one read of the frames, one at a time (MeasureAccumulator): from the first frame with an image on, each
        // frame is measured as it is fetched, and a frame without an image is a frame without pixels
        double noClean = std::numeric_limits<double>::quiet_NaN(); // the first frame with a sample image but no clean one
        Detail::FramePlanes planes;
        std::unique_ptr<MeasureAccumulator> accumulator;
        for (std::size_t i = 0; i < times.size(); ++i) {
            bool sampleImage = false;
            const bool complete = Detail::fetchFrame(sample, source, request, times[i], &planes, &result, &sampleImage);
            if ( sampleImage && !complete && std::isnan(noClean) ) {
                noClean = times[i];
            }
            if (complete && !accumulator) { // the first frame
                const int width = result.window.x2 - result.window.x1;
                const int height = result.window.y2 - result.window.y1;
                if (!source && measureOptions.localMeanRadius <= 0) {
                    measureOptions.localMeanRadius = kDefaultLocalMeanRadius;
                }
                if (measureOptions.maxLag <= 0) {
                    measureOptions.maxLag = (std::min)( (std::min)(width, height) / 4, kAreaLag ); // >= kMinSampleSide / 4
                }
                accumulator = std::make_unique<MeasureAccumulator>(width, height, std::ptrdiff_t(width) * 3, 3,
                                                                   source != nullptr, measureOptions);
                accumulator->setRunTasks(Detail::runTasksOnHostThreads);
            }
            if (complete) {
                accumulator->addFrame( planes.frame.data(), source ? planes.source.data() : nullptr );
                result.frames.push_back(times[i]);
            } else if (accumulator) {
                accumulator->addFrame(nullptr, nullptr); // (no pixels: the frame lags stay lags in time)
            }
            if ( request.progress && !request.progress( double(i + 1) / double( times.size() ) ) ) {
                result.frames.clear();
                result.cancelled = true; // not an error

                return result;
            }
        }
        if (!accumulator) {
            if ( !std::isnan(noClean) ) {
                throw SampleError("the clean plate gave no image at frame " + std::to_string( (long long)noClean ) +
                                  ": connect a clean plate that covers the frame range, or disconnect it");
            }
            throw SampleError("the Sample input gave no image in the frame range: choose frames within its range");
        }
        planes = Detail::FramePlanes();
        result.stats = accumulator->stats();
        accumulator.reset();
        for (const LevelStats& l : result.stats.levels) {
            result.pixelCount += l.pixelCount;
        }
        if ( result.stats.levels.empty() ) {
            throw SampleError("no part of the sample could be measured (each brightness level needs at least " +
                              std::to_string(kMinBinPixels) + " pixels that are opaque, not clipped and above Minimum): "
                              "draw the rectangle over a larger flat area");
        }
        // both generators divide x par by the size: the sizes are in canonical units along x
        result.fitOptions = fitOptions;
        result.fitOptions.renderScale = { { request.renderScale.x / result.pixelAspectRatio, request.renderScale.y } };
        result.fit = fit(result.stats, model, result.fitOptions);
        checkFiniteFit(result.fit);
        result.ok = true;
    } catch (const SampleError& e) {
        result.error = e.what();
    } catch (const std::bad_alloc&) {
        // the planes and the accumulator's buffers (see above) are freed by now
        result.error = kOutOfMemory;
    }

    return result;
} // analyzeSample

// The plug-in side of Analyze Sample (see above).

// The labels that the messages of describeFit() and describeCoarseFit() name.
struct DescribeOptions
{
    std::string cleanInput = "Sample Clean"; // the clean input's
    std::string mix = "Correlation"; // the mix param's (Fit::mix); empty for a model without a mix (Model::hasMix false)
};

// The channels of flags, for a message: "red", "red and blue", "red, green and blue" (empty: none).
inline std::string
channelList(const std::array<bool, 3>& flags)
{
    static const char* const names[3] = { "red", "green", "blue" };
    std::string list;
    const int n = int(flags[0]) + int(flags[1]) + int(flags[2]);
    int listed = 0;
    for (int c = 0; c < 3; ++c) {
        if (flags[c]) {
            list += (listed == 0) ? "" : (listed == n - 1) ? " and " : ", ";
            list += names[c];
            ++listed;
        }
    }

    return list;
}

namespace Detail {
// v with %g.
inline std::string
formatG(double v)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g", v);

    return buf;
}

inline bool
any(const std::array<bool, 3>& flags)
{
    return flags[0] || flags[1] || flags[2];
}
} // namespace Detail

// The warning when fit has a channel above the limit (Fit::aboveLimit), for the plug-in to show as it is
// (eMessageWarning), instead of setting its params: a size at the coarse end of the lookup comes from image detail or
// a clean input that doesn't match the sample, which corrupts the fit of the other channels too (ofxsGrainFit.h).
inline std::string
describeCoarseFit(const Fit& fit,
                  const DescribeOptions& options = DescribeOptions())
{
    return "Analyze Sample: the " + channelList(fit.aboveLimit) + " grain comes out coarser than any real grain, so "
           "nothing was set. The sample has image detail, or " + options.cleanInput + " doesn't match it: draw the "
           "rectangle over a flat, grainy area of the plate, or connect its degrained version to " + options.cleanInput +
           ".";
}

// The message after a fit whose values the plug-in has set (eMessageMessage): what result measured (its pixels,
// frames and levels), the misfit of fit, and what the sample could not tell, in one sentence per case, on lines of
// their own; nothing more about a channel without grain (Fit::noGrain), which keeps its Size. fit is result's, or a
// refit of result.stats with result.fitOptions (as GrainOFX's octaves), whose fixed black and mix are the caller's,
// not something that the sample can't tell. Without a channel above the limit (else: describeCoarseFit()).
inline std::string
describeFit(const Fit& fit,
            const SampleResult& result,
            const DescribeOptions& options = DescribeOptions())
{
    const std::size_t nFrames = result.frames.size();
    // (the frames are whole: sampleTimes())
    const auto frame = [](double t) { return std::to_string( (long long)t ); };
    const std::string frames = (nFrames == 0) ? "no frame"
                               : (nFrames == 1) ? "1 frame (frame " + frame( result.frames.front() ) + ")"
                               : std::to_string(nFrames) + " frames (frames " + frame( result.frames.front() ) + " to " +
                                 frame( result.frames.back() ) + ")";
    const bool mix = !options.mix.empty();
    std::string msg = "Analyze Sample measured " + std::to_string(result.pixelCount) + " pixels in " + frames + ", at " +
                      std::to_string( result.stats.levels.size() ) +
                      (result.stats.levels.size() == 1 ? " brightness level" : " brightness levels") +
                      (mix ? ", and set the sizes, the intensities, Black and " + options.mix
                           : std::string(", and set the sizes, the intensities and Black")) +
                      ". The RMS misfit of the grain's autocorrelations is " + Detail::formatG(fit.residual) + ".";
    // (a single level below 0 has no brightness range: the bound, not the sample, set its Intensity to 0)
    std::array<bool, 3> belowLimit{}, intensityAtZero{}, singleLevel{}, singleNegativeLevel{}, noSignal{}, bounded{};
    std::array<bool, 3> boundedLine{}, boundedIntensity{};
    for (int c = 0; c < 3; ++c) {
        double lowest = std::numeric_limits<double>::infinity(), highest = -lowest;
        for (const LevelStats& l : result.stats.levels) {
            lowest = (std::min)(lowest, l.level[c]);
            highest = (std::max)(highest, l.level[c]);
        }
        // the fit's single-level rule (fitLine() in ofxsGrainFit.cpp: the pooled spread of the levels against the
        // squared mean level), measured more strictly here, by the range of the levels: where the two disagree (levels
        // that spread by a few 1e-6), the channel just gets the sloping sample's sentence below, which is still true
        const bool oneLevel = (highest - lowest) <= 1e-6 * (std::max)( 1., std::fabs(highest) );
        belowLimit[c] = fit.belowLimit[c] && !fit.noGrain[c];
        // (a bounded amplitude has its own sentence: FitOptions::nonNegativeAmplitude)
        bounded[c] = fit.amplitudeBounded[c] && !fit.noGrain[c];
        boundedLine[c] = bounded[c] && !fit.blackFixed[c];
        boundedIntensity[c] = bounded[c] && fit.blackFixed[c]; // (a fixed black: the bound sets Intensity alone)
        intensityAtZero[c] = fit.intensityAtZero[c] && !oneLevel && !fit.noGrain[c] && !bounded[c];
        singleNegativeLevel[c] = fit.intensityAtZero[c] && oneLevel && !fit.noGrain[c] && !bounded[c];
        singleLevel[c] = fit.blackFixed[c] && !result.fitOptions.fixedBlack && !fit.noGrain[c]; // (not the caller's black)
        noSignal[c] = fit.noSignal[c] && !fit.noGrain[c];
    }
    if ( Detail::any(belowLimit) ) {
        msg += "\nThe " + channelList(belowLimit) + " grain is finer than the sample can resolve: its size is set to the "
               "finest that the sample can tell, and it may be smaller.";
    }
    if ( Detail::any(intensityAtZero) ) {
        msg += "\nThe " + channelList(intensityAtZero) + " grain doesn't get stronger with the brightness in the sample: "
               "its Intensity is set to 0, and Black to its mean amplitude.";
    }
    for (int fixed = 0; fixed < 2; ++fixed) {
        const std::array<bool, 3>& channels = fixed ? boundedIntensity : boundedLine;
        if ( Detail::any(channels) ) {
            msg += "\nThe " + channelList(channels) + " grain's amplitude (Intensity times the level, plus Black) would "
                   "be negative at the darkest or the brightest level of the sample: " +
                   (fixed ? "Intensity is" : "Intensity and Black are") +
                   " set to the closest fit that keeps it at 0 or above there.";
        }
    }
    if ( Detail::any(singleLevel) ) {
        msg += "\nThe sample has a single brightness level in " + channelList(singleLevel) + ", which can't tell "
               "Intensity from Black: Black is set to 0 there. A sample with darker and brighter areas fits both.";
    }
    if ( Detail::any(singleNegativeLevel) ) {
        msg += "\nThe sample has a single brightness level, below 0, in " + channelList(singleNegativeLevel) + ": its "
               "Intensity is set to 0, and Black to the grain's amplitude. A sample with darker and brighter areas fits "
               "both.";
    }
    if ( Detail::any(noSignal) ) {
        msg += "\nThe sample is black (no signal) in " + channelList(noSignal) + ", which can't tell Intensity from "
               "Black: Intensity is set to 0 there, and Black to the grain's amplitude.";
    }
    if ( Detail::any(fit.noGrain) ) {
        msg += "\nThe sample has no grain in " + channelList(fit.noGrain) + ": Intensity and Black are set to 0 there, "
               "and Size is kept.";
    }
    if (mix && fit.mixFixed && !result.fitOptions.fixedMix) { // (not the caller's mix)
        msg += "\nThe sample can't tell " + options.mix + ": it is set to " + Detail::formatG(fit.mix) + ".";
    }
    if (!result.hasSource) {
        msg += "\nWithout " + options.cleanInput + ", the levels are estimated by a local mean, which takes away part of "
               "the grain: the sizes and intensities are approximate (the sizes come out smaller), and edges in the "
               "rectangle are taken for grain.";
    }
    if ( (result.renderScale.x != 1.) || (result.renderScale.y != 1.) ) {
        msg += "\nThe sample was measured at render scale " + Detail::formatG(result.renderScale.x) + " x " +
               Detail::formatG(result.renderScale.y) + " (proxy or a reduced resolution), which filters the grain: "
               "analyze at full resolution for the best fit.";
    }
    if (result.onlyCurrentFrame) {
        msg += "\nThe host can only give the current frame: only that frame was measured.";
    }

    return msg;
} // describeFit

// Sets param to values (its components) as Analyze Sample sets a fitted value: at time if the param is animated (it
// has keys), else its constant value.
template <class PARAM, class... VALUES>
void
setAnalyzedValue(PARAM& param,
                 double time,
                 VALUES... values)
{
    if (param.getNumKeys() > 0) {
        param.setValueAtTime(time, values...);
    } else {
        param.setValue(values...);
    }
}

// The default side of the sample rectangle, in canonical units (its Size param's default along x and y).
inline constexpr double kDefaultSampleSide = 256.;

// The defaults of a Sample input that the user connects (call it from changedClip() for the Sample input), in one
// edit block ("Sample connected", one undo step for these param changes), each only if its params still have their
// defaults (described with these values) and no keys:
// - the rectangle at (0, 0) of size (kDefaultSampleSide, kDefaultSampleSide) becomes a square of that side, or of the
//   smaller side of the Sample's region of definition at args.time if it is smaller, at its centre (its bottom left
//   corner rounded down to whole canonical units; unless that region is empty or infinite);
// - the frame range (1, 1) becomes the whole frames of the Sample's frame range (kOfxImageEffectPropFrameRange): the
//   analysis holds one frame at a time, so that its frame count costs time, not memory. A range of more than
//   kMaxSampleFrames frames gets that many, from the current one (clamped into the range), or ending at the range's
//   last frame where the current one is too close to it; unless that range has no whole frame or is not a range of
//   ints, as a generator's may be.
// On a host's own change (args.reason other than eChangeUserEdit, such as a project load) or with the Sample
// disconnected, it changes nothing.
inline void
setSampleDefaults(ImageEffect& effect,
                  const InstanceChangedArgs& args,
                  Clip& sample,
                  Double2DParam& sampleBtmLeft,
                  Double2DParam& sampleSize,
                  Int2DParam& sampleFrameRange)
{
    if ( (args.reason != eChangeUserEdit) || !sample.isConnected() ) {
        return;
    }
    ParamSet::EditBlock eb(effect, "Sample connected"); // (these param changes in one undo step)
    double x, y, w, h;
    sampleBtmLeft.getValue(x, y);
    sampleSize.getValue(w, h);
    if ( (x == 0.) && (y == 0.) && (w == kDefaultSampleSide) && (h == kDefaultSampleSide) &&
         (sampleBtmLeft.getNumKeys() == 0) && (sampleSize.getNumKeys() == 0) ) {
        const OfxRectD rod = sample.getRegionOfDefinition(args.time);
        if ( !Coords::rectIsEmpty(rod) && !Coords::rectIsInfinite(rod) ) {
            const double side = (std::min)( kDefaultSampleSide, (std::min)(rod.x2 - rod.x1, rod.y2 - rod.y1) );
            x = std::floor( (rod.x1 + rod.x2 - side) / 2. );
            y = std::floor( (rod.y1 + rod.y2 - side) / 2. );
            w = h = side;
            sampleBtmLeft.setValue(x, y);
            sampleSize.setValue(w, h);
        }
    }
    int first, last;
    sampleFrameRange.getValue(first, last);
    if ( (first == 1) && (last == 1) && (sampleFrameRange.getNumKeys() == 0) ) {
        const OfxRangeD range = sample.getFrameRange();
        const double lo = std::ceil(range.min);
        const double hi = std::floor(range.max);
        // (a range of ints with a whole frame: not an infinite or huge one, e.g. a generator's)
        if ( (lo <= hi) && (std::fabs(lo) < 1e9) && (std::fabs(hi) < 1e9) ) {
            const double frames = double(kMaxSampleFrames);
            // (the whole range if it has at most kMaxSampleFrames; else from the current frame, slid back to end at the
            // last one)
            const double from = (std::max)( lo, (std::min)(std::floor(args.time), hi - frames + 1.) );
            const double to = (std::min)(hi, from + frames - 1.);
            sampleFrameRange.setValue( (int)from, (int)to );
        }
    }
} // setSampleDefaults
} // namespace GrainFit
} // namespace OFX

#endif // openfx_supportext_ofxsGrainAnalyze_h
