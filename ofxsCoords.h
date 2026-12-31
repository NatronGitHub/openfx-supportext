/* -*- mode: c++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4; -*- */
/* ***** BEGIN LICENSE BLOCK *****
 * This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
 * (C) 2018-2021 The Natron Developers
 * (C) 2013-2018 INRIA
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
 * OFX Coords helpers
 */

#ifndef openfx_supportext_ofxsCoords_h
#define openfx_supportext_ofxsCoords_h

#include <cmath>
#include <cfloat>
#include <algorithm>

#include "ofxsImageEffect.h"
#include "ofxsMacros.h" // OFXS_LN2

namespace OFX {
namespace Coords {
template <typename Rect>
bool
rectIsEmpty(const Rect & r)
{
    return (r.x2 <= r.x1) || (r.y2 <= r.y1);
}

/// Bounding box of two rectangles
/// bbox may be aliased to a or b
template <typename Rect>
void
rectBoundingBox(const Rect & a,
                const Rect & b,
                Rect* bbox)
{
    if ( rectIsEmpty(a) ) {
        *bbox = b;

        return;
    }
    if ( rectIsEmpty(b) ) {
        *bbox = a;

        return;
    }
    bbox->x1 = (std::min)(a.x1, b.x1);
    bbox->x2 = (std::max)( bbox->x1, (std::max)(a.x2, b.x2) );
    bbox->y1 = (std::min)(a.y1, b.y1);
    bbox->y2 = (std::max)( bbox->y1, (std::max)(a.y2, b.y2) );
}

template <typename Rect>
bool
rectIsInfinite(const Rect & r)
{
    return (r.x1 <= kOfxFlagInfiniteMin) || (r.x2 >= kOfxFlagInfiniteMax) ||
           (r.y1 <= kOfxFlagInfiniteMin) || (r.y2 >= kOfxFlagInfiniteMax);
}

/// compute the intersection of two rectangles, and return true if they intersect
/// intersection may be aliased to r1 or r2
template <typename Rect>
bool
rectIntersection(const Rect & r1,
                 const Rect & r2,
                 Rect* intersection)
{
    if ( rectIsEmpty(r1) || rectIsEmpty(r2) ) {
        if (intersection) {
            intersection->x1 = 0;
            intersection->x2 = 0;
            intersection->y1 = 0;
            intersection->y2 = 0;
        }

        return false;
    }

    if ( ( r1.x1 > r2.x2) || ( r2.x1 > r1.x2) || ( r1.y1 > r2.y2) || ( r2.y1 > r1.y2) ) {
        if (intersection) {
            intersection->x1 = 0;
            intersection->x2 = 0;
            intersection->y1 = 0;
            intersection->y2 = 0;
        }

        return false;
    }

    if (intersection) {
        intersection->x1 = (std::max)(r1.x1, r2.x1);
        // the region must be *at least* empty, thus the maximin.
        intersection->x2 = (std::max)( intersection->x1, (std::min)(r1.x2, r2.x2) );
        intersection->y1 = (std::max)(r1.y1, r2.y1);
        // the region must be *at least* empty, thus the maximin.
        intersection->y2 = (std::max)( intersection->y1, (std::min)(r1.y2, r2.y2) );
    }

    return true;
}

/*
 * Mipmap levels: mipmapLevelFromScale() returns at most 30, the largest level for which a caller's
 * 1 << level fits an int. The functions that take a level accept any unsigned value without undefined
 * behaviour, with their own limit, beyond which the result no longer changes:
 * downscalePowerOfTwoSmallestEnclosing() at 32 (an int shifted by 32 is 0 or -1), and
 * scaleFromMipmapLevel() at 1100 (2^-level is 0 in double beyond 1074; the limit keeps -(int)level defined).
 */

/**
 * @brief Scales down the rectangle in pixel coordinates by the given power of 2, and return the smallest *enclosing* rectangle in pixel coordinates
 * Never use this with canonical coordinates, or never round canonical coordinates to use this: use toPixelEnclosing instead.
 **/
inline
OfxRectI
downscalePowerOfTwoSmallestEnclosing(const OfxRectI & r,
                                     unsigned int thisLevel)
{
    if (thisLevel == 0) {
        return r;
    }
    if (thisLevel > 32) {
        // a level beyond 32 gives the same result as 32 (see "Mipmap levels" above)
        thisLevel = 32;
    }
    OfxRectI ret;
    // the arithmetic is in long long: r.x2 + pot_minus1 overflowed an int for r.x2 near INT_MAX
    const long long pot = (1LL << thisLevel);
    const long long pot_minus1 = pot - 1;
    if (r.x1 <= kOfxFlagInfiniteMin) {
        ret.x1 = kOfxFlagInfiniteMin;
    } else {
        ret.x1 = (int)( (long long)r.x1 >> thisLevel );
        assert(ret.x1 * pot <= r.x1);
    }
    if (r.x2 >= kOfxFlagInfiniteMax) {
        ret.x2 = kOfxFlagInfiniteMax;
    } else {
        ret.x2 = (int)( ( (long long)r.x2 + pot_minus1 ) >> thisLevel );
        assert(ret.x2 * pot >= r.x2);
    }
    if (r.y1 <= kOfxFlagInfiniteMin) {
        ret.y1 = kOfxFlagInfiniteMin;
    } else {
        ret.y1 = (int)( (long long)r.y1 >> thisLevel );
        assert(ret.y1 * pot <= r.y1);
    }
    if (r.y2 >= kOfxFlagInfiniteMax) {
        ret.y2 = kOfxFlagInfiniteMax;
    } else {
        ret.y2 = (int)( ( (long long)r.y2 + pot_minus1 ) >> thisLevel );
        assert(ret.y2 * pot >= r.y2);
    }

    return ret;
}

inline
double
scaleFromMipmapLevel(unsigned int level)
{
    // 1. / (1 << level) exactly, without the undefined shift for level >= 31 (see "Mipmap levels" above)
    return std::ldexp( 1., -(int)( (std::min)(level, 1100u) ) );
}

// Convert a pixel coordinate computed in double (already rounded down or up)
// to int, without undefined behaviour: values beyond the int range are clamped
// to kOfxFlagInfiniteMin/kOfxFlagInfiniteMax (the infinite flags). Values within
// the int range are converted exactly as a plain (int) cast would.
// The int cast is only reached for a value strictly inside the int range. A
// NaN coordinate (only from a host-supplied NaN RoD: toPixelEnclosing doesn't
// create one) fails every comparison and gives nanValue in IEEE builds; this is
// not a NaN test, and builds with -ffinite-math-only may give another flag.
inline int
pixelToIntClamped(double v,
                  int nanValue)
{
    if ( (v > (double)kOfxFlagInfiniteMin) && (v < (double)kOfxFlagInfiniteMax) ) {
        return (int)v;
    }
    if (v <= (double)kOfxFlagInfiniteMin) {
        return kOfxFlagInfiniteMin;
    }
    if (v >= (double)kOfxFlagInfiniteMax) {
        return kOfxFlagInfiniteMax;
    }

    return nanValue;
}

/// A pixel aspect ratio, or 1 if it is not > 0: 0, negative or NaN, from a buggy host or a param (the OFX
/// spec requires PAR > 0). Such a PAR would give 0/0, a NaN or an undefined int conversion in the pixel and
/// canonical conversions. Any PAR > 0, +inf included, is returned unchanged.
inline double
parOrOne(double par)
{
    return (par > 0.) ? par : 1.; // also for NaN
}

inline void
toPixelEnclosing(const OfxRectD & regionOfInterest,
                 const OfxPointD & renderScale,
                 double par,
                 OfxRectI *rect)
{
    assert(par);
    if ( rectIsEmpty(regionOfInterest) ) {
        rect->x1 = rect->y1 = rect->x2 = rect->y2 = 0;

        return;
    }
    // the OFX spec requires PAR > 0 and render scales in (0, 1]: a zero, negative or NaN one from a
    // buggy host would give 0/0 or 0*inf = NaN below
    par = parOrOne(par);
    OfxPointD rs = renderScale;
    if (rs.x <= 0.) {
        rs.x = 1.;
    }
    if (rs.y <= 0.) {
        rs.y = 1.;
    }
    // same arithmetic as before; only the int conversion is protected
    rect->x1 = pixelToIntClamped(std::floor(regionOfInterest.x1 * rs.x / par), kOfxFlagInfiniteMin);
    rect->y1 = pixelToIntClamped(std::floor(regionOfInterest.y1 * rs.y), kOfxFlagInfiniteMin);
    rect->x2 = pixelToIntClamped(std::ceil(regionOfInterest.x2 * rs.x / par), kOfxFlagInfiniteMax);
    rect->y2 = pixelToIntClamped(std::ceil(regionOfInterest.y2 * rs.y), kOfxFlagInfiniteMax);
}

inline void
toPixelNearest(const OfxRectD & regionOfInterest,
               const OfxPointD & renderScale,
               double par,
               OfxRectI *rect)
{
    assert(par);
    if ( rectIsEmpty(regionOfInterest) ) {
        rect->x1 = rect->y1 = rect->x2 = rect->y2 = 0;

        return;
    }
    // the int conversion is protected (an infinite RoD with PAR < 1 is outside the int range)
    rect->x1 = pixelToIntClamped(std::floor(regionOfInterest.x1 * renderScale.x / par + 0.5), kOfxFlagInfiniteMin);
    rect->y1 = pixelToIntClamped(std::floor(regionOfInterest.y1 * renderScale.y + 0.5), kOfxFlagInfiniteMin);
    rect->x2 = pixelToIntClamped(std::ceil(regionOfInterest.x2 * renderScale.x / par - 0.5), kOfxFlagInfiniteMax);
    rect->y2 = pixelToIntClamped(std::ceil(regionOfInterest.y2 * renderScale.y - 0.5), kOfxFlagInfiniteMax);
}

inline void
toPixelSub(const OfxRectD & regionOfInterest,
           const OfxPointD & renderScale,
           double par,
           OfxRectD *rect)
{
    assert(par);
    if ( rectIsEmpty(regionOfInterest) ) {
        rect->x1 = rect->y1 = rect->x2 = rect->y2 = 0;

        return;
    }
    rect->x1 = regionOfInterest.x1 * renderScale.x / par;
    rect->y1 = regionOfInterest.y1 * renderScale.y;
    rect->x2 = regionOfInterest.x2 * renderScale.x / par;
    rect->y2 = regionOfInterest.y2 * renderScale.y;
}

inline void
toPixel(const OfxPointD & p_canonical,
        const OfxPointD & renderScale,
        double par,
        OfxPointI *p_pixel)
{
    assert(par);
    // the int conversion is protected (values outside the int range are clamped)
    p_pixel->x = pixelToIntClamped(std::floor(p_canonical.x * renderScale.x / par), kOfxFlagInfiniteMin);
    p_pixel->y = pixelToIntClamped(std::floor(p_canonical.y * renderScale.y), kOfxFlagInfiniteMin);
}

// subpixel version (no rounding)
inline void
toPixelSub(const OfxPointD & p_canonical,
           const OfxPointD & renderScale,
           double par,
           OfxPointD *p_pixel)
{
    assert(par);
    p_pixel->x = p_canonical.x * renderScale.x / par - 0.5;
    p_pixel->y = p_canonical.y * renderScale.y - 0.5;
}

// transforms the middle of the given pixel to canonical coordinates
inline void
toCanonical(const OfxPointI & p_pixel,
            const OfxPointD & renderScale,
            double par,
            OfxPointD *p_canonical)
{
    assert(par);
    p_canonical->x = (p_pixel.x + 0.5) * par / renderScale.x;
    p_canonical->y = (p_pixel.y + 0.5) / renderScale.y;
}

// subpixel version (no rounding)
inline void
toCanonicalSub(const OfxPointD & p_pixel,
               const OfxPointD & renderScale,
               double par,
               OfxPointD *p_canonical)
{
    assert(par);
    p_canonical->x = (p_pixel.x + 0.5) * par / renderScale.x;
    p_canonical->y = (p_pixel.y + 0.5) / renderScale.y;
}

inline void
toCanonical(const OfxRectI & rect,
            const OfxPointD & renderScale,
            double par,
            OfxRectD *regionOfInterest)
{
    assert(par);
    if ( rectIsEmpty(rect) ) {
        regionOfInterest->x1 = regionOfInterest->y1 = regionOfInterest->x2 = regionOfInterest->y2 = 0;

        return;
    }
    regionOfInterest->x1 = rect.x1 * par / renderScale.x;
    regionOfInterest->y1 = rect.y1 / renderScale.y;
    regionOfInterest->x2 = rect.x2 * par / renderScale.x;
    regionOfInterest->y2 = rect.y2 / renderScale.y;
}

inline void
toCanonical(const OfxRectD & rect,
            const OfxPointD & renderScale,
            double par,
            OfxRectD *regionOfInterest)
{
    assert(par);
    if ( rectIsEmpty(rect) ) {
        regionOfInterest->x1 = regionOfInterest->y1 = regionOfInterest->x2 = regionOfInterest->y2 = 0;

        return;
    }
    regionOfInterest->x1 = rect.x1 * par / renderScale.x;
    regionOfInterest->y1 = rect.y1 / renderScale.y;
    regionOfInterest->x2 = rect.x2 * par / renderScale.x;
    regionOfInterest->y2 = rect.y2 / renderScale.y;
}

/// A format (in pixels at render scale 1: kOfxImageClipPropFormat, a Format param, or (0, 0, width,
/// height)) in canonical coordinates: x times par (parOrOne(par)), y unchanged; an empty format gives
/// (0, 0, 0, 0). Each x edge is the double nearest to x times par, from the format's side, whose division by par
/// doesn't cross the format's edge, so that the enclosing pixels (the floor and ceil of x / par:
/// toPixelEnclosing() at render scale 1, or a host that divides by the PAR and rounds outwards) are the format's:
/// x times par rounded to the nearest double can divide back just past the edge (above 1920 at PAR 1.33, above
/// 480 at PAR 16/11), and be rounded out to one pixel more. That is toCanonical(format, {1, 1}, par, &r) where
/// its x edges don't cross, and one or two units in the last place inside it where they do (one, in every case
/// measured); the edge then divides back to just inside the format's, not exactly to it.
inline OfxRectD
formatToCanonical(const OfxRectI & format,
                  double par)
{
    const OfxPointD rs1 = {1., 1.};
    OfxRectD r;
    par = parOrOne(par);
    toCanonical(format, rs1, par, &r);
    if ( rectIsEmpty(r) ) {
        return r;
    }
    // division by par is monotonic (correctly rounded), so each loop moves its edge by one or two units in the
    // last place; an infinite edge (an infinite PAR, or one too large for a double) divides back to infinity or
    // NaN and is left as it is
    while ( (r.x2 > r.x1) && (r.x2 / par > format.x2) && (r.x2 < HUGE_VAL) ) {
        r.x2 = std::nextafter(r.x2, -HUGE_VAL);
    }
    while ( (r.x1 < r.x2) && (r.x1 / par < format.x1) && (r.x1 > -HUGE_VAL) ) {
        r.x1 = std::nextafter(r.x1, HUGE_VAL);
    }

    return r;
}

inline
unsigned int
mipmapLevelFromScale(double s)
{
    assert(0. < s && s <= 1.);
    if (s <= 0.) {
        // log(0) = -inf, then an undefined unsigned conversion (spec: render scales are > 0)
        return 0;
    }
    const double level = (std::max)(0., -std::floor(std::log(s) / OFXS_LN2 + 0.5));

    // 30 at most, so that 1 << level stays defined for the callers (see "Mipmap levels" above)
    return (level < 30.) ? (unsigned int)level : 30u;
}

/// The format of clip, in canonical coordinates: its kOfxImageClipPropFormat (a Natron extension, in
/// pixels at render scale 1) if the clip is connected and the format is not empty; otherwise (no
/// clip, a disconnected clip, or a host without the format extension, such as OFX 1.4 hosts) the
/// project, from (0, 0) to the project extent (kOfxImageEffectPropProjectExtent: "the extent is
/// always rooted at 0,0"). clip may be NULL.
inline OfxRectD
clipFormatCanonical(const OFX::Clip* clip,
                    const OFX::ImageEffect & effect)
{
    OfxRectD format;
#ifdef OFX_EXTENSIONS_NATRON
    if ( clip && clip->isConnected() ) {
        OfxRectI formatPixel;
        clip->getFormat(formatPixel); // 0 if the host does not have the property
        if ( !rectIsEmpty(formatPixel) ) {
            return formatToCanonical( formatPixel, clip->getPixelAspectRatio() );
        }
    }
#else
    (void)clip;
#endif
    const OfxPointD extent = effect.getProjectExtent();
    format.x1 = 0.;
    format.y1 = 0.;
    format.x2 = extent.x;
    format.y2 = extent.y;

    return format;
}

/// val rounded to a multiple of the power of 10 at or below pscale (1, 1/10, 10...), so that an
/// overlay drag gives round param values. pscale is the pen's args.pixelScale in x or y
/// (kOfxInteractPropPixelScale: the size of a screen pixel in canonical coordinates).
/// A zero, negative, denormal, infinite or NaN pscale (buggy host) returns val unchanged.
inline double
fround(double val,
       double pscale)
{
    if ( !( (pscale >= FLT_MIN) && (pscale <= DBL_MAX) ) ) {
        // these would give log10(<= 0), inf*0 or NaN
        return val;
    }
    const double pscale10 = std::pow( 10., std::floor( std::log10(pscale) ) );

    return pscale10 * std::floor(val / pscale10 + 0.5);
}

/// p rounded as fround in x and y; pscale is the pen's args.pixelScale.
inline OfxPointD
fround(const OfxPointD& p,
       const OfxPointD& pscale)
{
    OfxPointD r;

    r.x = fround(p.x, pscale.x);
    r.y = fround(p.y, pscale.y);

    return r;
}
} // Coords
} // OFX


#endif // openfx_supportext_ofxsCoords_h
