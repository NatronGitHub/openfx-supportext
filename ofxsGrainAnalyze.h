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
 * in its changedParam(); it sets no param, and the plug-in sets its own from the result. Header-only: a plug-in that
 * includes it compiles the GRAINFIT component and links openfx's Support library.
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
 *   "the frames for which the clip can produce valid data"), or the current frame alone (above). The frames before
 *   the first one that the host gives (clipGetImage's kOfxStatFailed for the others), with its source if one is given,
 *   are skipped, and so are those after the last one; between them, a frame without a sample or source image is a
 *   frame of NaN pixels, so that the lags of MeasureOptions::frameLags stay lags in time (its pairs are left out);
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
 * - the cost: measure() holds about 80 bytes per pixel and frame, and this 24 more (the sample and the source), so a
 *   sample of more than kMaxSamplePixelFrames pixels times frames (about 1.7 GB) is refused before its frames are
 *   fetched (only the first is). With MeasureOptions::maxLag 0, the largest lag is a quarter of the window's smaller
 *   side, at most kAreaLag (the lags that compare() and the blur fit read). SampleRequest::progress, if set, is called
 *   after each frame fetched, with or without an image, and stops the analysis when it returns false (the caller's
 *   progressUpdate() and abort()): a cancel is not an error, SampleResult::cancelled is set and error is empty;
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
 *   direct call of fit() on the same sample gives the same message. checkSampleRequest() makes the checks that fetch
 *   no image (the rectangle, the render scale, the frames, and the rectangle against the clip's region of definition),
 *   which analyzeSample() makes first, for a plug-in to call before a costly step of its own.
 *   Wrong options of the caller (MeasureOptions::levelBins 0, a fixed mix out of range...) are the caller's bug:
 *   measure()'s and fit()'s std::invalid_argument propagates, as do the Support library's exceptions of clipGetImage
 *   and clipGetRegionOfDefinition (kOfxStatErrMemory...).
 */

#ifndef openfx_supportext_ofxsGrainAnalyze_h
#define openfx_supportext_ofxsGrainAnalyze_h

#include <algorithm>
#include <cmath>
#include <cstddef> // std::ptrdiff_t, std::size_t
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "ofxsImageEffect.h"
#include "ofxsCoords.h"
#include "ofxsGrainFit.h"

namespace OFX {
namespace GrainFit {
// The local mean radius used without a source when MeasureOptions::localMeanRadius is 0, in pixels at the render
// scale.
constexpr int kDefaultLocalMeanRadius = 8;
// The smallest window measured, in pixels along x and y at the render scale.
constexpr int kMinSampleSide = 16;
// The largest sample, in pixels times frames (2^24: about 1.7 GB).
constexpr double kMaxSamplePixelFrames = 16777216.;
// The smallest alpha of a float sample taken as opaque (8-bit and 16-bit: the largest value only).
constexpr float kOpaqueFloatAlpha = 1.f - 1e-5f;
// The SampleError of a rectangle outside the image, before (checkSampleRequest()) and after the fetch.
constexpr const char* kOutsideImage = "the sample rectangle is outside the Sample input's image: move it over the image";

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
};

namespace Detail {
// The frames of request: its range within the sample clip's frame range (as ImageStatistics' Analyze Sequence), or the
// current frame alone without temporal clip access. Throws SampleError for a range too long to fit the budget.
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
    // (each frame has kMinSampleSide x kMinSampleSide pixels at least)
    if (last - first + 1. > kMaxSamplePixelFrames / double(kMinSampleSide * kMinSampleSide) ) {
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

// The window of the first image, checked: at least kMinSampleSide pixels each way, and within the budget for the
// frames left. Throws SampleError with a message for the user.
inline OfxRectI
sampleWindow(const Image& img,
             const SampleRequest& request,
             double par,
             std::size_t frames)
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
    const double pixelFrames = double(w) * double(h) * double(frames);
    if (pixelFrames > kMaxSamplePixelFrames) {
        throw SampleError("the sample is too large (" + std::to_string(w) + " x " + std::to_string(h) + " pixels over " +
                          std::to_string(frames) + " frames need " + std::to_string( (long long)pixelFrames ) +
                          " pixel-frames, and at most " + std::to_string( (long long)kMaxSamplePixelFrames ) +
                          " are allowed): draw a smaller rectangle or analyze fewer frames");
    }

    return window;
}

// The frames of a sample and their sources (none without a source), each the window's pixels in float RGB.
struct Planes
{
    std::vector<std::vector<float> > frames;
    std::vector<std::vector<float> > sources;
};

// Fetches the frames of times into planes (see above) and sets result's frames, window and pixel aspect ratio.
// Returns false if request.progress stopped it. Throws SampleError with a message for the user.
inline bool
fetchPlanes(Clip& sample,
            Clip* source,
            const SampleRequest& request,
            const std::vector<double>& times,
            Planes* planes,
            SampleResult* result)
{
    std::vector<float> missing; // the NaN plane of a frame without an image
    std::size_t trailing = 0; // the NaN planes at the end
    double noClean = std::numeric_limits<double>::quiet_NaN(); // the first frame with a sample image but no clean one
    for (std::size_t i = 0; i < times.size(); ++i) {
        const double t = times[i];
        std::unique_ptr<const Image> img( sample.fetchImage(t, request.rect) );
        std::unique_ptr<const Image> clean( (img.get() && source) ? source->fetchImage(t, request.rect) : nullptr );
        const bool complete = img.get() && (!source || clean.get());
        if ( img.get() && !complete && std::isnan(noClean) ) {
            noClean = t;
        }
        if ( complete && planes->frames.empty() ) { // the first frame
            result->pixelAspectRatio = Coords::parOrOne( img->getPixelAspectRatio() );
            result->window = sampleWindow(*img, request, result->pixelAspectRatio, times.size() - i);
            const OfxRectI& w = result->window;
            missing.assign( std::size_t(w.x2 - w.x1) * std::size_t(w.y2 - w.y1) * 3, std::numeric_limits<float>::quiet_NaN() );
        }
        if ( !planes->frames.empty() || complete ) { // (the frames before the first one are skipped)
            if ( img.get() && (Coords::parOrOne( img->getPixelAspectRatio() ) != result->pixelAspectRatio) ) {
                throw SampleError("the frames of the Sample input have different pixel aspect ratios: analyze frames of "
                                  "one pixel aspect ratio");
            }
            if ( clean.get() && (Coords::parOrOne( clean->getPixelAspectRatio() ) != result->pixelAspectRatio) ) {
                throw SampleError("the clean input and the Sample input have different pixel aspect ratios: give them "
                                  "the same one");
            }
            planes->frames.emplace_back( missing.size() );
            if (source) {
                planes->sources.emplace_back( missing.size() );
            }
            if (complete) {
                Detail::toFloatRGB(*img, result->window, true, "Sample input", planes->frames.back().data());
                if (source) {
                    Detail::toFloatRGB(*clean, result->window, false, "clean input", planes->sources.back().data());
                }
                result->frames.push_back(t);
                trailing = 0;
            } else {
                // a frame of NaN pixels, which keeps the frame lags
                planes->frames.back() = missing;
                if (source) {
                    planes->sources.back() = missing;
                }
                ++trailing;
            }
        }
        if ( request.progress && !request.progress( double(i + 1) / double( times.size() ) ) ) {
            return false;
        }
    }
    planes->frames.resize(planes->frames.size() - trailing);
    if (source) {
        planes->sources.resize(planes->sources.size() - trailing);
    }
    if ( planes->frames.empty() ) {
        if ( !std::isnan(noClean) ) {
            throw SampleError("the clean input gave no image at frame " + std::to_string( (long long)noClean ) +
                              ": connect a clean input that covers the frame range, or disconnect it");
        }
        throw SampleError("the Sample input gave no image in the frame range: choose frames within its range");
    }

    return true;
} // fetchPlanes
} // namespace Detail

namespace Detail {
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
    // without an upstream image) has no image, and is skipped as fetchPlanes() skips it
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
    try {
        const std::vector<double> times = Detail::checkedSampleTimes(sample, request);
        result.onlyCurrentFrame = !getImageEffectHostDescription()->temporalClipAccess;

        Detail::Planes planes;
        if ( !Detail::fetchPlanes(sample, source, request, times, &planes, &result) ) {
            result.cancelled = true; // not an error

            return result;
        }
        std::vector<const float*> frames;
        std::vector<const float*> sources;
        for (std::size_t f = 0; f < planes.frames.size(); ++f) {
            frames.push_back( planes.frames[f].data() );
            if (source) {
                sources.push_back( planes.sources[f].data() );
            }
        }
        const int width = result.window.x2 - result.window.x1;
        const int height = result.window.y2 - result.window.y1;
        if (!source && measureOptions.localMeanRadius <= 0) {
            measureOptions.localMeanRadius = kDefaultLocalMeanRadius;
        }
        if (measureOptions.maxLag <= 0) {
            measureOptions.maxLag = (std::min)( (std::min)(width, height) / 4, kAreaLag ); // >= kMinSampleSide / 4
        }
        result.stats = measure(frames.data(), int( frames.size() ), source ? sources.data() : nullptr, width, height,
                               std::ptrdiff_t(width) * 3, 3, measureOptions);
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
        result.ok = true;
    } catch (const SampleError& e) {
        result.error = e.what();
    }

    return result;
} // analyzeSample
} // namespace GrainFit
} // namespace OFX

#endif // openfx_supportext_ofxsGrainAnalyze_h
