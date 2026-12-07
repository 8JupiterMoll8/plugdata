/*
 // PRD 1.4: lightweight declaration for native GEM render capture.
 // Defined in Mcp/McpGemCapture.cpp (which includes the heavy Gem headers).
 // Kept out of MCPBridge.cpp so the bridge does not pull in Gem/OpenGL headers.
 */
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#if ENABLE_GEM
// Capture the live GEM render window as an image. MUST run on the JUCE message
// thread. Returns an invalid image when no GEM window exists.
juce::Image captureGemWindowImage();

// Fork night 2026-12-07 C0: with a [gemcanvas] on the patch the desktop Gem window is hidden and the
// picture lives in the canvas, so a window grab shows the patch behind it, not the 3D frame.
enum class GemCanvasCapture {
    NoCanvas, // no [gemcanvas] is active: use captureGemWindowImage()
    NoFrame,  // a [gemcanvas] is active but Gem has not published a frame yet (no [gemwin] rendering into it)
    Ok        // `out` holds the frame the canvas box draws
};

// Copy of the frame the active [gemcanvas] draws (its published readback of the canvas FBO, the very pixels the
// host paints into the patch). Reads only: the host's "new frame" flag is left alone, so the box keeps drawing.
// Call with the Pd lock held (McpHost::PdLockScope): a [gemcanvas] being deleted must not go away under the read.
// `seeThrough` is true when the clear colour had alpha below 1; those frames are composited over a grey
// checkerboard so the shapes stay readable in a PNG. Any thread that holds the Pd lock may call this.
GemCanvasCapture captureGemCanvasImage(juce::Image& out, bool& seeThrough);
#endif
