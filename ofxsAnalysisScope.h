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
 * Scope guards for the analyses of TrackerPM, ImageStatistics, HSVTool, ColorLookup and
 * DenoiseSharpen (openfx-misc#237): the "in analysis" property and the progress bar are restored when
 * the analysis ends, is cancelled, or throws (C++ Core Guidelines R.1, E.6).
 */

#ifndef openfx_supportext_ofxsAnalysisScope_h
#define openfx_supportext_ofxsAnalysisScope_h

#include <algorithm>
#include <climits> // INT_MIN, INT_MAX
#include <cmath>
#include <string>

#include "ofxOld.h" // kOfxImageEffectPropInAnalysis
#include "ofxsImageEffect.h"

namespace OFX {

// Sets kOfxImageEffectPropInAnalysis to 1 on the effect, and to 0 on exit. Scopes must not nest:
// the inner one would end the outer analysis. The property was deprecated in OFX 1.4, which moved
// it to ofxOld.h ("officially commented out v1.4"), and the Support headers include that file.
// openfx's HostSupport still gives effect instances the property (read/write, default 0) where
// ofxOld.h defines it, but other hosts may lack it: it is set with throwOnFailure=false, so hosts
// that don't have it ignore it.
class InAnalysisScope
{
public:
    explicit InAnalysisScope(ImageEffect& effect)
        : _effect(effect)
    {
        _effect.getPropertySet().propSetInt(kOfxImageEffectPropInAnalysis, 1, false);
    }

    // a destructor must not throw (C.36, E.16)
    ~InAnalysisScope()
    {
        try {
            _effect.getPropertySet().propSetInt(kOfxImageEffectPropInAnalysis, 0, false);
        } catch (...) {
            // nothing sensible to do: the analysis is over either way
        }
    }

    InAnalysisScope(const InAnalysisScope&) = delete;
    InAnalysisScope& operator=(const InAnalysisScope&) = delete;

private:
    ImageEffect& _effect;
};

// Starts a progress bar, and ends it on exit, including when the analysis is cancelled or throws.
class ProgressScope
{
public:
    ProgressScope(ImageEffect& effect,
                  const std::string& message)
        : _effect(effect)
    {
        _effect.progressStart(message);
    }

    // a destructor must not throw (C.36, E.16)
    ~ProgressScope()
    {
        try {
            _effect.progressEnd();
        } catch (...) {
            // nothing sensible to do: the analysis is over either way
        }
    }

    ProgressScope(const ProgressScope&) = delete;
    ProgressScope& operator=(const ProgressScope&) = delete;

private:
    ImageEffect& _effect;
};

// The whole frames of range, for an analysis that loops over them: *first = ceil(range.min) and
// *last = floor(range.max), each clamped to [INT_MIN, INT_MAX] before the conversion to int, so that an
// unbounded range does not overflow. A range with no whole frame in it gives *first > *last; so does a range
// with a NaN bound, or one that lies wholly above INT_MAX or wholly below INT_MIN (*first = 1, *last = 0). A
// loop up to *last == INT_MAX needs a counter wider than int.
inline void
ofxsFrameRangeToInts(const OfxRangeD& range,
                     int* first,
                     int* last)
{
    const double lo = std::ceil(range.min);
    const double hi = std::floor(range.max);

    // NaN fails every comparison, so the negated tests also catch it
    if ( !(lo <= (double)INT_MAX) || !(hi >= (double)INT_MIN) ) {
        *first = 1;
        *last = 0;

        return;
    }
    *first = (int)(std::max)( (double)INT_MIN, lo );
    *last = (int)(std::min)( (double)INT_MAX, hi );
}

} // namespace OFX

#endif // openfx_supportext_ofxsAnalysisScope_h
