/*
 // Native GEM window capture for /pd/gem_capture (Plan 3 P3.2 S8: moved verbatim
 // out of Source/Objects/ImplementationBase.cpp; declared in Objects/GemCapture.h).
 */
#include <juce_gui_basics/juce_gui_basics.h>
#include <typeinfo>
#include <cstring>
#include "Utility/Config.h"
#include "Objects/GemCapture.h"

#if ENABLE_GEM
// GemCanvas (public members: the published frame and its lock). The struct lives in the Gem library's
// header, the same one the [gemcanvas] box (Objects/GemWindowObject.h) reads, so the layout is shared.
#    include <z_libpd.h> // libpd_this_instance / libpd_set_instance, which the Gem header uses
#    define GEM_NO_SETUP 1
#    include <Gem/src/Output/gemjucewindow.h>

// PRD 1.4: native GEM render capture. Upstream moved GEM's JUCE window into
// the Gem library (gemjucewindow::Window, a private top-level Component) and
// dropped plugdata's per-instance window map, so find it among the desktop
// components by its dynamic type. Mirror screenshot_canvas: grab the native
// window. MUST be called on the JUCE message thread (same constraint as
// createSnapshotOfNativeWindow). Returns an invalid image when no GEM window
// is open.
juce::Image captureGemWindowImage()
{
    auto& desktop = juce::Desktop::getInstance();
    for (int i = 0; i < desktop.getNumComponents(); ++i) {
        auto* win = desktop.getComponent(i);
        if (!win || !win->isVisible())
            continue;
        if (!juce::String(typeid(*win).name()).contains("gemjucewindow"))
            continue;
        if (auto* peer = win->getPeer())
            return juce::createSnapshotOfNativeWindow(peer->getNativeHandle());
    }

    return {};
}

namespace {
// Grey checkerboard behind a see-through frame, so a PNG shows the shapes (a transparent PNG is viewed on
// black or white depending on the viewer, and a grey shape on it would vanish).
constexpr int kCheckCell = 16;
constexpr std::uint8_t kCheckLight = 0xC8;
constexpr std::uint8_t kCheckDark = 0x90;

// `bgra` is what GemCanvas::endFrame publishes: top row first, bytes B G R A, premultiplied when the frame
// is see-through and alpha forced to 255 otherwise. A JUCE ARGB image keeps its pixels as B G R A (little
// endian) premultiplied, so an opaque frame is a plain row copy.
juce::Image frameToImage(std::vector<std::uint8_t> const& bgra, int w, int h, bool seeThrough)
{
    juce::Image img(juce::Image::ARGB, w, h, false);
    juce::Image::BitmapData bits(img, juce::Image::BitmapData::writeOnly);
    auto const stride = static_cast<std::size_t>(w) * 4;
    for (int y = 0; y < h; ++y) {
        auto* dst = bits.getLinePointer(y);
        auto const* src = bgra.data() + static_cast<std::size_t>(y) * stride;
        if (!seeThrough) {
            std::memcpy(dst, src, stride);
            continue;
        }
        for (int x = 0; x < w; ++x) {
            std::uint8_t const back = (((x / kCheckCell) + (y / kCheckCell)) & 1) ? kCheckDark : kCheckLight;
            unsigned const inv = 255u - src[x * 4 + 3]; // premultiplied source over the backdrop
            for (int c = 0; c < 3; ++c)
                dst[x * 4 + c] = static_cast<std::uint8_t>(juce::jmin(255u, src[x * 4 + c] + (back * inv + 127u) / 255u));
            dst[x * 4 + 3] = 0xFF;
        }
    }
    return img;
}

// The active canvas of this Pd instance, else any active one (the bridge thread may not be bound to the instance).
GemCanvas* findActiveGemCanvas()
{
    if (auto* c = GemCanvas::getActive())
        return c;
    std::lock_guard<std::mutex> lock(GemCanvas::s_mutex);
    for (auto const& entry : GemCanvas::s_active)
        if (entry.second)
            return entry.second;
    return nullptr;
}
} // namespace

GemCanvasCapture captureGemCanvasImage(juce::Image& out, bool& seeThrough)
{
    auto* canvas = findActiveGemCanvas();
    if (!canvas)
        return GemCanvasCapture::NoCanvas;

    std::vector<std::uint8_t> frame;
    int w = 0, h = 0;
    {
        juce::ScopedLock sl(canvas->pixelLock);
        w = canvas->pixelW;
        h = canvas->pixelH;
        if (w < 1 || h < 1 || canvas->pixelFront.size() != static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4)
            return GemCanvasCapture::NoFrame;
        frame = canvas->pixelFront; // a copy: pullPixels' frameDirty flag stays the box's own
        seeThrough = canvas->transparentFrame.load();
    }
    out = frameToImage(frame, w, h, seeThrough);
    return GemCanvasCapture::Ok;
}
#endif
