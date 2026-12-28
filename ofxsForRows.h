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
 * A loop over the rows of a region, split over the host's threads: openfx-misc's light plug-ins (Glint, GodRays,
 * Flare, Sparkles) and ScreenKeyer each had one.
 */

#ifndef openfx_supportext_ofxsForRows_h
#define openfx_supportext_ofxsForRows_h

#include <algorithm> // std::min

#include "ofxsMacros.h" // OVERRIDE, FINAL
#include "ofxsMultiThread.h"

namespace OFX {
namespace ForRowsDetail {
// Runs f(y1, y2) on the range [y1, y2) of [rowBegin, rowEnd) of each thread (MultiThread::getThreadRange)
template <class F>
class Rows
    : public MultiThread::Processor
{
public:
    Rows(int rowBegin,
         int rowEnd,
         const F& f)
        : _rowBegin(rowBegin)
        , _rowEnd(rowEnd)
        , _f(f)
    {
    }

    void multiThreadFunction(unsigned int threadID,
                             unsigned int nThreads) OVERRIDE FINAL
    {
        int y1 = 0, y2 = 0;
        MultiThread::getThreadRange(threadID, nThreads, _rowBegin, _rowEnd, &y1, &y2);
        if (y1 < y2) {
            _f(y1, y2);
        }
    }

private:
    int _rowBegin;
    int _rowEnd;
    const F& _f;
};
} // namespace ForRowsDetail

// Calls f(y1, y2) on the rows [rowBegin, rowEnd), one range of consecutive rows [y1, y2) per thread, with at most one
// thread per row and at most MultiThread::getNumCPUs() threads; nothing if the range is empty. f runs concurrently on
// disjoint ranges, which cover [rowBegin, rowEnd) once. On a host without the thread suite's multiThread, or from a
// thread that multiThread spawned (it "cannot be called recursively", ofxMultiThread.h), f runs once, on the whole
// range, in the calling thread. An exception of f makes ofxsForRows throw: the exception itself where f runs alone in
// the calling thread, else OFX::Exception::Suite with its status (MultiThread::Processor::multiThread).
template <class F>
void
ofxsForRows(int rowBegin,
            int rowEnd,
            const F& f)
{
    if (rowBegin >= rowEnd) {
        return;
    }
    ForRowsDetail::Rows<F> rows(rowBegin, rowEnd, f);
    // the number of rows in long long: rowEnd - rowBegin may not fit in an int
    const long long nRows = (long long)rowEnd - rowBegin;
    rows.multiThread( (unsigned int)(std::min)(nRows, (long long)MultiThread::getNumCPUs()) );
}
} // namespace OFX

#endif // openfx_supportext_ofxsForRows_h
