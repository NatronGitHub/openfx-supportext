// TRANSFORM_INTERACT alone: ofxsTransformInteract.h includes ofxsOverlayDraw.h (a subclass draws
// through TransformInteractHelper::drawOverlay's OverlayDraw), whose OverlayDraw::bitmapString calls
// TextRenderer::bitmapString, so the component must bring TEXT (through OVERLAY): this call fails to
// link without it.
#include "ofxsTransformInteract.h"

void
sxTestTransformInteractText(OFX::OverlayDraw& d)
{
    d.bitmapString(0., 0., "transform");
}
