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
 * The image fetch, the view indices and the view params of the multiview plug-ins (Anaglyph, JoinViews, MixViews,
 * OneView, SideBySide).
 */

#ifndef openfx_supportext_ofxsMultiView_h
#define openfx_supportext_ofxsMultiView_h

#include <algorithm>
#include <climits> // INT_MAX
#include <string>
#include <type_traits>
#include <utility>

#include "ofxsImageEffect.h"

namespace OFX {
#ifdef OFX_EXTENSIONS_NUKE
// SupportExt needs NatronGitHub openfx 7ae8096d (2026-12-03) or later, whose Support library has the view chooser and view
// pair params (defineViewChooserParam() and the others, used below). That commit defines no feature macro, and the
// macros it uses (OFX_EXTENSIONS_NUKE, kFnOfxParamTypeViewChooser) predate it, so an #error can't tell: this
// static_assert on the member is the check, and its message comes before the errors of the calls below.
namespace ofxsMultiViewDetail {
template <class D, class = void>
struct HasViewChooserParam
    : std::false_type
{
};

template <class D>
struct HasViewChooserParam<D, std::void_t<decltype( std::declval<D&>().defineViewChooserParam( std::string() ) )> >
    : std::true_type
{
};
} // namespace ofxsMultiViewDetail
static_assert(ofxsMultiViewDetail::HasViewChooserParam<ImageEffectDescriptor>::value,
              "SupportExt needs NatronGitHub openfx 7ae8096d (2026-12-03) or later, whose Support library has the view chooser "
              "and view pair params (ParamSetDescriptor::defineViewChooserParam)");
#endif

// The image of a view of clip at time. OFX 1.4 hosts have neither the multiview plane suite
// (kFnOfxImageEffectPlaneSuite v2, OFX_EXTENSIONS_NUKE) nor the Vegas stereoscopic suite
// (OFX_EXTENSIONS_VEGAS): they have a single view, which is then every view (clip->fetchImage()).
// The caller owns the image, which may be NULL, as with fetchImage().
inline Image*
fetchViewImage(Clip* clip,
               double time,
               int view)
{
#ifdef OFX_EXTENSIONS_NUKE
    if ( fetchSuite(kFnOfxImageEffectPlaneSuite, 2, true) ) {
        return clip->fetchStereoscopicImage(time, view);
    }
#endif
#ifdef OFX_EXTENSIONS_VEGAS
    if ( fetchSuite(kOfxVegasStereoscopicImageEffectSuite, 1, true) ) {
        return clip->fetchStereoscopicImage(time, view);
    }
#endif
#if !defined(OFX_EXTENSIONS_NUKE) && !defined(OFX_EXTENSIONS_VEGAS)
    (void)view;
#endif

    return clip->fetchImage(time);
}

// Whether the host supports views: it has the multiview plane suite (kFnOfxImageEffectPlaneSuite
// v2, OFX_EXTENSIONS_NUKE) or the Vegas stereoscopic suite (OFX_EXTENSIONS_VEGAS), as in
// fetchViewImage(); it is true in a project with one view too (Natron always has the plane suite).
// Other hosts (e.g. OFX 1.4 hosts) have a single view, whatever the view asked for, so the plug-ins
// hide their view params there.
inline bool
hostHasViews()
{
#ifdef OFX_EXTENSIONS_NUKE
    if ( fetchSuite(kFnOfxImageEffectPlaneSuite, 2, true) ) {
        return true;
    }
#endif
#ifdef OFX_EXTENSIONS_VEGAS
    if ( fetchSuite(kOfxVegasStereoscopicImageEffectSuite, 1, true) ) {
        return true;
    }
#endif

    return false;
}

// A view index, clamped to the host's views: the value may come from a project that had more
// views. A host that can't count its views (getViewCount() is 1 without the multiview plane
// suite) gets the index as it is, as before. A negative index (a corrupt project or a script)
// is always view 0: no view has a negative index.
inline int
clampView(const ImageEffect& effect,
          int view)
{
#ifdef OFX_EXTENSIONS_NUKE
    const int nViews = effect.getViewCount();
    if (nViews >= 2) {
        view = (std::min)(view, nViews - 1);
    }
#else
    (void)effect;
#endif

    return (std::max)(0, view);
}

// The params that choose views: a view (OneView, SideBySide) or a pair of views, left and right (Anaglyph,
// MixViews). They are the host's view menus where it has them (kFnOfxParamTypeViewChooser and
// kFnOfxParamTypeViewPair, OFX_EXTENSIONS_NUKE), else view indices (Int and Int2D params, from 0); not animated,
// and hidden on hosts that have a single view (hostHasViews()). The instance fetches them with fetchViewParam and
// fetchViewsParam, which return the param that the describe defined.

// A view param, with the view defaultView by default.
inline IntParamDescriptor*
defineViewParam(ImageEffectDescriptor& desc,
                const std::string& name,
                const std::string& label,
                const std::string& hint,
                int defaultView,
                PageParamDescriptor* page)
{
    IntParamDescriptor* param = NULL;
#ifdef OFX_EXTENSIONS_NUKE
    param = desc.defineViewChooserParam(name); // NULL if the host has no view chooser params
#endif
    if (!param) {
        param = desc.defineIntParam(name);
        param->setRange(0, INT_MAX);
        param->setDisplayRange(0, 1);
    }
    param->setLabel(label);
    param->setHint(hint);
    param->setDefault(defaultView);
    param->setAnimates(false);
    param->setIsSecretAndDisabled( !hostHasViews() );
    if (page) {
        page->addChild(*param);
    }

    return param;
}

// A pair of views, the left one and the right one, by default views 0 and 1.
inline Int2DParamDescriptor*
defineViewsParam(ImageEffectDescriptor& desc,
                 const std::string& name,
                 const std::string& label,
                 const std::string& hint,
                 PageParamDescriptor* page)
{
    Int2DParamDescriptor* param = NULL;
#ifdef OFX_EXTENSIONS_NUKE
    param = desc.defineViewPairParam(name); // NULL if the host has no view pair params
#endif
    if (!param) {
        param = desc.defineInt2DParam(name);
        param->setDimensionLabels("left", "right");
        param->setRange(0, 0, INT_MAX, INT_MAX);
        param->setDisplayRange(0, 0, 1, 1);
    }
    param->setLabel(label);
    param->setHint(hint);
    param->setDefault(0, 1);
    param->setAnimates(false);
    param->setIsSecretAndDisabled( !hostHasViews() );
    if (page) {
        page->addChild(*param);
    }

    return param;
}

// The view param of defineViewParam: the view chooser, or the Int param.
inline IntParam*
fetchViewParam(const ImageEffect& effect,
               const std::string& name)
{
#ifdef OFX_EXTENSIONS_NUKE
    if (effect.getParam(name)->getType() == eViewChooserParam) {
        return effect.fetchViewChooserParam(name);
    }
#endif

    return effect.fetchIntParam(name);
}

// The pair of views of defineViewsParam: the view pair, or the Int2D param.
inline Int2DParam*
fetchViewsParam(const ImageEffect& effect,
                const std::string& name)
{
#ifdef OFX_EXTENSIONS_NUKE
    if (effect.getParam(name)->getType() == eViewPairParam) {
        return effect.fetchViewPairParam(name);
    }
#endif

    return effect.fetchInt2DParam(name);
}

// The left and right views of a pair of views at time, clamped to the host's views (clampView).
inline void
getViewsAtTime(const ImageEffect& effect,
               const Int2DParam& views,
               double time,
               int* left,
               int* right)
{
    views.getValueAtTime(time, *left, *right);
    *left = clampView(effect, *left);
    *right = clampView(effect, *right);
}
} // namespace OFX

#endif // ifndef openfx_supportext_ofxsMultiView_h
