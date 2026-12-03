// RECTANGLE_INTERACT alone (and GENERATOR, which brings it): ofxsRectangleInteract.h includes
// ofxsOverlayDraw.h, whose OverlayDraw::bitmapString calls TextRenderer::bitmapString, so the
// component must bring TEXT (through OVERLAY): this call fails to link without it.
#include "ofxsRectangleInteract.h"

void
sxTestRectangleInteractText(OFX::OverlayDraw& d)
{
    d.bitmapString(0., 0., "rectangle");
}
