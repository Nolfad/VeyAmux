// VeyAmux for Linux - AMD FidelityFX Super Resolution 3.1.6 frame generation (FidelityFX SDK 1.1.4 framework + SDK 2.4.0 effect code, MIT) on Vulkan.
//
// Same structure as the Windows build's FsrFgPresenter ("frame interpolation into application-owned GPU textures"):
// no swapchain replacement, no presentation thread. Per real frame we record, into the caller's command buffer:
//   1. FidelityFX optical flow on the new frame (motion + scene-change detection),
//   2. a dense motion field built from that flow (video has no engine motion vectors),
//   3. ffxFrameInterpolationPrepare + ffxFrameInterpolationDispatch -> the frame half-way between the previous
//      frame and this one, written into `output`.
// The previous frame is kept inside the FidelityFX frame interpolation context.
#pragma once
#include "VkContext.h"
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace veyamux {

// Context creation is serialised with ffxBackendLock() (FsrUpscaler.h): the FidelityFX Vulkan backend keeps the device
// in a process-global.

class FsrFrameGen {
public:
    FsrFrameGen(VkContext& ctx, std::string shaderDir);
    ~FsrFrameGen();
    FsrFrameGen(const FsrFrameGen&) = delete;
    FsrFrameGen& operator=(const FsrFrameGen&) = delete;

    // (Re)creates the FidelityFX contexts for this display size. Cheap when the size is unchanged.
    bool ensure(uint32_t width, uint32_t height, std::string& error);

    // `current`: the newest real frame, RGBA8 UNORM (sRGB-coded), GENERAL layout, SAMPLED|STORAGE usage.
    // `output`: same size/format, receives the generated in-between frame. reset=true after seeks/cuts/size changes;
    // a reset frame produces no usable in-between frame (the caller shows the real frame only).
    // pq: the frames are PQ-coded (HDR display), peakNits their brightest level; else sRGB-coded SDR.
    bool record(VkCommandBuffer cb, const ImageRes& current, const ImageRes& output, bool reset, float frameTimeMs,
                std::string& error, bool pq = false, float peakNits = 1000.0f);

    // VeyAmux's own interpolation only: more in-between frames per real one (3x, 4x). With n extra outputs, record()
    // fills `output` at 1/(n+2) of the way from the previous frame to the current one and extra[k] at (k+2)/(n+2).
    // Set before each record(); n = 0 (the default) is 2x. The other interpolators ignore it.
    // VeyAmux's own interpolation with MihawkGen's network beside it (its picture weighted in where its motion fits better)
    void setNeuralAssist(bool on) { mhAssist_ = on; }
    void setExtraOutputs(const ImageRes* const* extra, int n) { extraN_ = n; for (int i = 0; i < n && i < 2; ++i) extra_[i] = extra[i]; }

    // Motion source for FSR's "game motion vector" input: +1 / -1 = optical flow (sign), 0 = none.
    void setMotionSign(float s) { motionSign_ = s; }
    // Keep static on-screen elements (HUD, text, logos) sharp in generated frames: pixels unchanged for
    // kStaticFrames real frames get zero motion and the real pixel.
    void setProtectStatic(bool on) { protectStatic_ = on; }
    // Where the previous and current frame disagree after moving half-way (fine/aliased detail), use sharp pixels from
    // one of them instead of FSR's smeared average (which flickers against the sharp real frames).
    void setKeepDetail(bool on) { keepDetail_ = on; }
    static constexpr float kStaticFrames = 6.0f;
    // Which interpolation makes the in-between frame (the optical flow runs for all of them):
    //   0 AMD FSR 3.1.6 frame interpolation, 1 afmf-linux's (block flow, ported), 2 VeyAmux's own (dense field)
    enum Interp { kFsr = 0, kAfmf = 1, kVeyAmux = 2, kMihawk = 3 };   // 3: MihawkGen's network alone (Debug)
    void setInterpolator(int i) { interp_ = i; }
    int interpolator() const { return interp_; }
    void release();
    // GPU time of the three parts of a generated frame (the benchmark): optical flow, dense motion, the in-between
    // frame itself (FSR's prepare + interpolation, or afmf-linux's / VeyAmux's interpolation), ms per frame since
    // resetPartSums(); n = frames measured
    struct Parts { int n = 0; double flow = 0, motion = 0, interp = 0; };
    Parts partSums() const;
    void resetPartSums();
    // Test hook: copies the latest optical-flow vectors (int16x2 per 8x8 block) into a host buffer.
    bool debugCopyFlow(VkCommandBuffer cb, VkBuffer dst, uint32_t& w, uint32_t& h);
    static const char* versionString();

private:
    const ImageRes* extra_[2] = {};
    bool mhAssist_ = false;
    int extraN_ = 0;
    struct Impl;
    VkContext& ctx_;
    std::string shaderDir_;
    std::unique_ptr<Impl> p_;
    float motionSign_ = 1.0f;
    bool protectStatic_ = true;
    bool keepDetail_ = true;
    int interp_ = kFsr;
};

} // namespace veyamux
