#pragma once

#include "engine/Renderer.h"

#include <QString>

#include <memory>

// Draws the preview on the graphics card. The CPU renderer does the timeline work and the decoding and records what to
// draw (PreviewRenderer::plan); this class uploads the decoded pictures, scales / colour-converts / grades / keys / blends
// them in a shader and reads the finished frame back into an RGBA8888 buffer, so it is a drop-in for the CPU path.
//
// Threads: construct on the GUI thread (it creates an off-screen surface). render() and release() must always be called
// from one and the same thread: the first render() creates the OpenGL context there.
class GpuPreview {
public:
    GpuPreview();
    ~GpuPreview();
    GpuPreview(const GpuPreview&) = delete;
    GpuPreview& operator=(const GpuPreview&) = delete;

    // Draws `plan` (plan.w x plan.h) into `rgba`. Returns false if the GPU path is unavailable or failed; the caller
    // then renders that frame (and from then on) on the CPU.
    bool render(const cl::PreviewPlan& plan, uint8_t* rgba, int stride);

    // Frees the OpenGL objects. Call from the render thread when it stops.
    void release();

    bool failed() const;
    QString adapter() const; // e.g. "NVIDIA GeForce GTX 1650/PCIe/SSE2" once the first frame was drawn
    QString lastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
