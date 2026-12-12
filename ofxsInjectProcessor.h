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
 * InjectProcessor, the writer of Inject (see ofxsMaskFromInput.h): header-only, it needs ofxsProcessing.H
 * (openfx's Support/Plugins/include).
 */

#ifndef openfx_supportext_ofxsInjectProcessor_h
#define openfx_supportext_ofxsInjectProcessor_h

#include <cassert>

#include "ofxsImageEffect.h"
#include "ofxsProcessing.H"
#include "ofxsMacros.h"

namespace OFX {
namespace MultiPlane {
// Inject: writes component maskIndex of maskImg, as it is, into every component of the output's mask layer (0
// where there is no mask image, or outside it).
// Preconditions: maskImg (if any) has the depth of the output (PIX), and maskIndex is a component index of maskImg,
// 0 to its component count minus 1 (getColorChannelComponentIndex(), ofxsMaskFromInput.h, gives it for a color
// channel). An index out of that range is a bug of the caller: it asserts, and writes 0 in release builds.
template <class PIX>
class InjectProcessor
    : public ImageProcessor
{
public:
    InjectProcessor(ImageEffect &instance,
                    const Image* maskImg,
                    int maskIndex)
        : ImageProcessor(instance)
        , _maskImg(maskImg)
        , _maskIndex(maskIndex)
    {
        const bool inRange = !maskImg || ( (0 <= maskIndex) && ( maskIndex < maskImg->getPixelComponentCount() ) );
        assert(inRange);
        if (!inRange) {
            _maskImg = nullptr; // no mask: never read past the pixel
        }
    }

private:
    void multiThreadProcessImages(const OfxRectI& procWindow, const OfxPointD& rs) OVERRIDE FINAL
    {
        unused(rs);
        assert(_dstImg);
        const int n = _dstImg->getPixelComponentCount();
        for (int y = procWindow.y1; y < procWindow.y2; y++) {
            if ( _effect.abort() ) {
                break;
            }
            PIX *dstPix = (PIX *) _dstImg->getPixelAddress(procWindow.x1, y);
            for (int x = procWindow.x1; x < procWindow.x2; x++) {
                const PIX* maskPix = _maskImg ? (const PIX*)_maskImg->getPixelAddress(x, y) : nullptr;
                const PIX v = (PIX)( maskPix ? (float)maskPix[_maskIndex] : 0.f );
                for (int c = 0; c < n; ++c) {
                    dstPix[c] = v;
                }
                dstPix += n;
            }
        }
    }

    const Image* _maskImg;
    int _maskIndex;
};
} // namespace MultiPlane
} // namespace OFX

#endif // openfx_supportext_ofxsInjectProcessor_h
