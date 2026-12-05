#include "FsrFrameGen.h"
#include <algorithm>
#include "FsrUpscaler.h"
#include "MotionEstimator.h"
#include "GpuTimer.h"
#include "framegen.h"   // MihawkGen (third_party/mihawkgen)
#include <fstream>
#include <iterator>
#include <cstdlib>

#include <FidelityFX/host/backends/vk/ffx_vk.h>
#include <FidelityFX/host/ffx_frameinterpolation.h>
#include <FidelityFX/host/ffx_opticalflow.h>

#include <cfloat>
#include <cstring>
#include <fstream>
#include <mutex>

namespace veyamux {
namespace {
constexpr size_t kMaxContexts = 4;      // optical flow (+ VeyAmux's half-size one) + frame interpolation + shared resources (the backend sizes its descriptor pools by this)

std::string ffxErr(const char* what, FfxErrorCode e) {
    std::string r = std::string(what) + " failed (FfxErrorCode " + std::to_string(int(e)) + ")";
    if (e == FFX_ERROR_BACKEND_API_ERROR && *ffxVeyamuxLastBackendError()) r += std::string(" at ") + ffxVeyamuxLastBackendError();
    return r;
}

FfxResourceDescription describe(const ImageRes& img, FfxResourceUsage usage) {
    FfxResourceDescription d{};
    d.type = FFX_RESOURCE_TYPE_TEXTURE2D;
    d.format = ffxGetSurfaceFormatVK(img.format);
    d.width = img.width;
    d.height = img.height;
    d.depth = 1;
    d.mipCount = 1;
    d.flags = FFX_RESOURCE_FLAGS_NONE;
    d.usage = usage;
    return d;
}

// All VeyAmux images live in VK_IMAGE_LAYOUT_GENERAL, which the FidelityFX Vulkan backend maps to the UAV state;
// it transitions what it needs and restores the state it was given.
FfxResource wrap(const ImageRes& img, const wchar_t* name, FfxResourceUsage usage = FFX_RESOURCE_USAGE_UAV) {
    return ffxGetResourceVK(reinterpret_cast<void*>(img.image), describe(img, usage), name, FFX_RESOURCE_STATE_UNORDERED_ACCESS);
}
} // namespace


struct FsrFrameGen::Impl {
    VkContext& ctx;
    std::vector<uint8_t> scratch;
    FfxInterface iface{};
    bool ifaceOk = false;
    FfxOpticalflowContext of{};
    FfxFrameInterpolationContext fi{};
    bool ofOk = false, fiOk = false;
    uint32_t sharedId = 0;
    bool sharedOk = false;
    FfxResourceInternal ofVector{}, ofScd{}, dilDepth{}, dilMv{}, prevDepth{};
    bool resOk = false;
    ImageRes depth, motion, ofView, scdView;   // motion: zero field for the test hook (motion sign 0)
    ImageRes prevImg, stable;         // previous real frame + per-pixel "unchanged for n frames" (static UI)
    bool havePrevImg = false;
    VkPipeline staticPipe = VK_NULL_HANDLE, detailPipe = VK_NULL_HANDLE, afmfPipe = VK_NULL_HANDLE, interpPipe = VK_NULL_HANDLE;
    std::unique_ptr<MotionEstimator> estimator;
    uint32_t w = 0, h = 0, ofW = 0, ofH = 0;
    uint64_t frameId = 0;
    // VeyAmux's own interpolation on large frames: the block flow from a half-size copy (a quarter of the cost; its
    // 8x8 blocks are 16x16 pixels of the picture, plenty as candidates for the per-pixel selection)
    FfxOpticalflowContext ofLo{};
    bool ofLoOk = false, ofLoResOk = false;
    FfxResourceInternal ofLoVector{}, ofLoScd{};
    ImageRes half, ofLoView;
    VkPipeline downPipe = VK_NULL_HANDLE;
    // MihawkGen's network (third_party/mihawkgen): its flow and mask as candidates for VeyAmux's own interpolation,
    // or its in-between frames alone (kMihawk)
    fg_context* mh = nullptr;
    bool mhFailed = false;
    uint32_t mhW = 0, mhH = 0;
    static constexpr uint32_t kMhSlots = 4;
    // the parts' GPU time: a GpuTimer of its own, its first three stages standing for flow, motion and interpolation
    GpuTimer parts;
    bool partsInit = false;
    int partsSlot = 0;
    static constexpr GpuTimer::Stage kFlow = GpuTimer::Input, kMotion = GpuTimer::Denoise, kInterp = GpuTimer::AntiAlias;

    explicit Impl(VkContext& c) : ctx(c) {}
    ~Impl() {
        destroyAll();
        parts.destroy();
        if (mh) fg_context_destroy(mh);
        for (VkPipeline p : {staticPipe, detailPipe, afmfPipe, interpPipe, downPipe}) if (p) ctx.destroy(p);
    }

    void destroyAll() {
        if (ctx.device()) vkDeviceWaitIdle(ctx.device());
        if (fiOk) ffxFrameInterpolationContextDestroy(&fi);
        if (ofOk) ffxOpticalflowContextDestroy(&of);
        if (ofLoOk) ffxOpticalflowContextDestroy(&ofLo);
        fiOk = ofOk = ofLoOk = false;
        if (resOk && sharedOk) {
            for (FfxResourceInternal r : {ofVector, ofScd, dilDepth, dilMv, prevDepth}) iface.fpDestroyResource(&iface, r, sharedId);
        }
        if (ofLoResOk && sharedOk) for (FfxResourceInternal r : {ofLoVector, ofLoScd}) iface.fpDestroyResource(&iface, r, sharedId);
        ofLoResOk = false;
        ctx.destroyView(ofLoView);
        ctx.destroy(half);
        resOk = false;
        if (sharedOk) iface.fpDestroyBackendContext(&iface, sharedId);
        sharedOk = false;
        ctx.destroyView(ofView);
        ctx.destroyView(scdView);
        ctx.destroy(depth);
        ctx.destroy(motion);
        ctx.destroy(prevImg);
        ctx.destroy(stable);
        havePrevImg = false;
        w = h = 0;
    }
};

FsrFrameGen::FsrFrameGen(VkContext& ctx, std::string shaderDir) : ctx_(ctx), shaderDir_(std::move(shaderDir)) {}
FsrFrameGen::~FsrFrameGen() = default;

const char* FsrFrameGen::versionString() { return "AMD FSR 3.1.6 frame generation (FidelityFX SDK 2.4.0 effect code)"; }

void FsrFrameGen::release() { p_.reset(); }

bool FsrFrameGen::ensure(uint32_t width, uint32_t height, std::string& error) {
    if (p_ && p_->w == width && p_->h == height && p_->fiOk) return true;
    // The FidelityFX Vulkan backend reads the device through a process-global (ffxGetDeviceVK); file playback and
    // the live path each have their own VkDevice, so (re)creation is serialised and re-points that global first.
    std::lock_guard<std::mutex> guard(ffxBackendLock());
    if (!p_) p_ = std::make_unique<Impl>(ctx_);
    Impl& s = *p_;
    s.destroyAll();

    if (!s.ifaceOk) {
        s.scratch.assign(ffxGetScratchMemorySizeVK(ctx_.physical(), kMaxContexts), 0);
        VkDeviceContext dc{ctx_.device(), ctx_.physical(), vkGetDeviceProcAddr};
        const FfxErrorCode e = ffxGetInterfaceVK(&s.iface, ffxGetDeviceVK(&dc), s.scratch.data(), s.scratch.size(), kMaxContexts);
        if (e != FFX_OK) { error = ffxErr("ffxGetInterfaceVK", e); return false; }
        s.ifaceOk = true;
    }
    auto load = [&](const char* name, VkPipeline& out) {
        if (out) return true;
        std::ifstream f(shaderDir_ + "/" + name + ".spv", std::ios::binary | std::ios::ate);
        if (!f) { error = std::string("Missing shader ") + name + ".spv"; return false; }
        const size_t n = size_t(f.tellg());
        f.seekg(0);
        std::vector<uint32_t> code((n + 3) / 4);
        f.read(reinterpret_cast<char*>(code.data()), std::streamsize(n));
        out = ctx_.createComputePipeline(code, error);
        return out != VK_NULL_HANDLE;
    };
    if (!load("LxStatic", s.staticPipe) || !load("LxDetail", s.detailPipe) || !load("LxAfmf", s.afmfPipe) || !load("LxInterp", s.interpPipe) ||
        !load("LxDownscale", s.downPipe))
        return false;

    VkDeviceContext dc{ctx_.device(), ctx_.physical(), vkGetDeviceProcAddr};
    s.iface.device = ffxGetDeviceVK(&dc);
    FfxOpticalflowContextDescription od{};
    od.backendInterface = s.iface;
    od.resolution = {width, height};
    if (FfxErrorCode e = ffxOpticalflowContextCreate(&s.of, &od); e != FFX_OK) { error = ffxErr("ffxOpticalflowContextCreate", e); return false; }
    s.ofOk = true;

    FfxFrameInterpolationContextDescription fd{};
    fd.backendInterface = s.iface;
    // Video has no depth: a constant "infinitely far" inverted depth plus display-resolution motion from optical flow.
    fd.flags = FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INVERTED | FFX_FRAMEINTERPOLATION_ENABLE_DEPTH_INFINITE |
               FFX_FRAMEINTERPOLATION_ENABLE_DISPLAY_RESOLUTION_MOTION_VECTORS;
    fd.maxRenderSize = {width, height};
    fd.displaySize = {width, height};
    fd.backBufferFormat = FFX_SURFACE_FORMAT_R8G8B8A8_UNORM;
    fd.previousInterpolationSourceFormat = FFX_SURFACE_FORMAT_R8G8B8A8_UNORM;
    if (FfxErrorCode e = ffxFrameInterpolationContextCreate(&s.fi, &fd); e != FFX_OK) { error = ffxErr("ffxFrameInterpolationContextCreate", e); return false; }
    s.fiOk = true;

    if (FfxErrorCode e = s.iface.fpCreateBackendContext(&s.iface, FFX_EFFECT_SHAREDRESOURCES, nullptr, &s.sharedId); e != FFX_OK) {
        error = ffxErr("shared resource context", e);
        return false;
    }
    s.sharedOk = true;
    FfxOpticalflowSharedResourceDescriptions ofr{};
    FfxFrameInterpolationSharedResourceDescriptions fir{};
    ffxOpticalflowGetSharedResourceDescriptions(&s.of, &ofr);
    ffxFrameInterpolationGetSharedResourceDescriptions(&s.fi, &fir);
    FfxErrorCode e = FFX_OK;
    e |= s.iface.fpCreateResource(&s.iface, &ofr.opticalFlowVector, s.sharedId, &s.ofVector);
    e |= s.iface.fpCreateResource(&s.iface, &ofr.opticalFlowSCD, s.sharedId, &s.ofScd);
    e |= s.iface.fpCreateResource(&s.iface, &fir.dilatedDepth, s.sharedId, &s.dilDepth);
    e |= s.iface.fpCreateResource(&s.iface, &fir.dilatedMotionVectors, s.sharedId, &s.dilMv);
    e |= s.iface.fpCreateResource(&s.iface, &fir.reconstructedPrevNearestDepth, s.sharedId, &s.prevDepth);
    if (e != FFX_OK) { error = ffxErr("shared resource creation", e); return false; }
    s.resOk = true;
    // The backend tracks these as already usable; actually move them out of UNDEFINED so the first (reset) frame
    // does not read an image in the wrong layout.
    for (FfxResourceInternal r : {s.ofVector, s.ofScd, s.dilDepth, s.dilMv, s.prevDepth}) {
        const FfxResource res = s.iface.fpGetResource(&s.iface, r);
        if (res.description.type != FFX_RESOURCE_TYPE_BUFFER && res.resource)
            ctx_.transitionToGeneral(reinterpret_cast<VkImage>(res.resource));
    }
    s.ofW = ofr.opticalFlowVector.resourceDescription.width;
    s.ofH = ofr.opticalFlowVector.resourceDescription.height;

    const VkImageUsageFlags u = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    s.depth = ctx_.createImage(width, height, VK_FORMAT_R32_SFLOAT, u);
    s.motion = ctx_.createImage(width, height, VK_FORMAT_R16G16B16A16_SFLOAT, u);
    s.prevImg = ctx_.createImage(width, height, VK_FORMAT_R8G8B8A8_UNORM, u);
    s.stable = ctx_.createImage(width, height, ctx_.lumaFormat(), u);
    const FfxResource ov = s.iface.fpGetResource(&s.iface, s.ofVector);
    s.ofView = ctx_.wrapImage(reinterpret_cast<VkImage>(ov.resource), VK_FORMAT_R16G16_SINT, s.ofW, s.ofH);
    {
        const FfxResource sc = s.iface.fpGetResource(&s.iface, s.ofScd);
        if (sc.description.type != FFX_RESOURCE_TYPE_BUFFER && sc.resource)
            s.scdView = ctx_.wrapImage(reinterpret_cast<VkImage>(sc.resource), VK_FORMAT_R32_UINT, sc.description.width, sc.description.height);
    }
    if (!s.depth.image || !s.motion.image || !s.ofView.view || !s.prevImg.image || !s.stable.image) { error = "Out of GPU memory for frame generation"; return false; }
    s.w = width;
    s.h = height;
    s.frameId = 0;
    return true;
}

bool FsrFrameGen::record(VkCommandBuffer cb, const ImageRes& current, const ImageRes& output, bool reset,
                         float frameTimeMs, std::string& error, bool pq, float peakNits) {
    // how the pictures are coded, so FSR judges brightness and scene changes on the right scale
    const FfxBackbufferTransferFunction transfer = pq ? FFX_BACKBUFFER_TRANSFER_FUNCTION_PQ : FFX_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
    const float lumMin = pq ? 0.0001f : 0.0f, lumMax = pq ? std::clamp(peakNits, 100.0f, 10000.0f) : 1.0f;
    if (!p_ || !p_->fiOk || p_->w != current.width || p_->h != current.height) {
        if (!ensure(current.width, current.height, error)) return false;
        reset = true;
    }
    Impl& s = *p_;
    if (!s.partsInit) { s.partsInit = true; s.parts.init(ctx_.physical(), ctx_.device(), ctx_.queueFamily()); }
    s.parts.begin(cb, s.partsSlot++);
    const FfxCommandList cl = ffxGetCommandListVK(cb);
    if (reset || s.frameId == 0) {
        // Constant depth (0 = infinitely far with inverted depth) and zero motion until optical flow has run.
        VkClearColorValue zero{};
        VkImageSubresourceRange rng{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, s.depth.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &rng);
        vkCmdClearColorImage(cb, s.motion.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &rng);
        ctx_.computeBarrier();
    }
    ++s.frameId;
    const FfxResource ofVec = s.iface.fpGetResource(&s.iface, s.ofVector);
    const FfxResource ofScd = s.iface.fpGetResource(&s.iface, s.ofScd);
    const FfxResource dDepth = s.iface.fpGetResource(&s.iface, s.dilDepth);
    const FfxResource dMv = s.iface.fpGetResource(&s.iface, s.dilMv);
    const FfxResource pDepth = s.iface.fpGetResource(&s.iface, s.prevDepth);
    const FfxResource cur = wrap(current, L"veyamux_current", FFX_RESOURCE_USAGE_UAV);

    // 1) optical flow (current vs. the frame it saw last time)
    FfxOpticalflowDispatchDescription od{};
    od.commandList = cl;
    od.color = cur;
    od.opticalFlowVector = ofVec;
    od.opticalFlowSCD = ofScd;
    od.reset = reset;
    od.backbufferTransferFunction = transfer;
    od.minMaxLuminance = {lumMin, lumMax};
    // VeyAmux's own interpolation: variant 3 (default) picks per pixel among the dense field's vectors and the block
    // flow's; 0 the dense field only; 1, 2 (tests) also the forward field (VEYAMUX_FG_VARIANT)
    static const uint32_t vxVariant = std::getenv("VEYAMUX_FG_VARIANT") ? uint32_t(std::atoi(std::getenv("VEYAMUX_FG_VARIANT"))) : 3u;
    const bool vxBlocks = vxVariant == 3;
    // VEYAMUX_FG_OFHALF: 1 (default) the half-size block flow above 1920 pixels wide, 0 never, 2 always (tests)
    static const int ofHalfMode = std::getenv("VEYAMUX_FG_OFHALF") ? std::atoi(std::getenv("VEYAMUX_FG_OFHALF")) : 1;
    const bool ofHalf = interp_ == kVeyAmux && vxBlocks && (ofHalfMode == 2 || (ofHalfMode == 1 && s.w > 1920));
    if (ofHalf) {
        if (!s.ofLoOk) {
            std::lock_guard<std::mutex> guard(ffxBackendLock());
            VkDeviceContext dc{ctx_.device(), ctx_.physical(), vkGetDeviceProcAddr};
            s.iface.device = ffxGetDeviceVK(&dc);
            FfxOpticalflowContextDescription ld{};
            ld.backendInterface = s.iface;
            ld.resolution = {(s.w + 1) / 2, (s.h + 1) / 2};
            if (FfxErrorCode e = ffxOpticalflowContextCreate(&s.ofLo, &ld); e != FFX_OK) { error = ffxErr("ffxOpticalflowContextCreate (half)", e); return false; }
            s.ofLoOk = true;
            FfxOpticalflowSharedResourceDescriptions r{};
            ffxOpticalflowGetSharedResourceDescriptions(&s.ofLo, &r);
            FfxErrorCode e = FFX_OK;
            e |= s.iface.fpCreateResource(&s.iface, &r.opticalFlowVector, s.sharedId, &s.ofLoVector);
            e |= s.iface.fpCreateResource(&s.iface, &r.opticalFlowSCD, s.sharedId, &s.ofLoScd);
            if (e != FFX_OK) { error = ffxErr("shared resource creation (half)", e); return false; }
            s.ofLoResOk = true;
            for (FfxResourceInternal ri : {s.ofLoVector, s.ofLoScd}) {
                const FfxResource res = s.iface.fpGetResource(&s.iface, ri);
                if (res.description.type != FFX_RESOURCE_TYPE_BUFFER && res.resource) ctx_.transitionToGeneral(reinterpret_cast<VkImage>(res.resource));
            }
            const FfxResource ov = s.iface.fpGetResource(&s.iface, s.ofLoVector);
            s.ofLoView = ctx_.wrapImage(reinterpret_cast<VkImage>(ov.resource), VK_FORMAT_R16G16_SINT,
                                        r.opticalFlowVector.resourceDescription.width, r.opticalFlowVector.resourceDescription.height);
            s.half = ctx_.createImage((s.w + 1) / 2, (s.h + 1) / 2, VK_FORMAT_R8G8B8A8_UNORM,
                                      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
            if (!s.half.image || !s.ofLoView.view) { error = "Out of GPU memory for frame generation"; return false; }
            reset = true;   // (the new flow has no previous frame)
        }
        struct { uint32_t sw, sh, dw, dh, pq, p0, p1, p2; } dp{s.w, s.h, s.half.width, s.half.height, 0, 0, 0, 0};
        const ImageRes* din[] = {&current};
        const ImageRes* dout[] = {&s.half};
        ctx_.dispatch(s.downPipe, din, 1, dout, 1, &dp, sizeof dp, (s.half.width + 15) / 16, (s.half.height + 15) / 16);
        ctx_.computeBarrier();
        FfxOpticalflowDispatchDescription ld = od;
        ld.color = wrap(s.half, L"veyamux_half", FFX_RESOURCE_USAGE_UAV);
        ld.opticalFlowVector = s.iface.fpGetResource(&s.iface, s.ofLoVector);
        ld.opticalFlowSCD = s.iface.fpGetResource(&s.iface, s.ofLoScd);
        ld.reset = reset;
        if (FfxErrorCode e = ffxOpticalflowContextDispatch(&s.ofLo, &ld); e != FFX_OK) { error = ffxErr("ffxOpticalflowContextDispatch (half)", e); return false; }
        ctx_.computeBarrier();
    } else if (interp_ != kMihawk && (interp_ != kVeyAmux || vxBlocks)) {   // (VeyAmux's own interpolation uses its dense field, and the blocks in variant 3)
        if (FfxErrorCode e = ffxOpticalflowContextDispatch(&s.of, &od); e != FFX_OK) { error = ffxErr("ffxOpticalflowContextDispatch", e); return false; }
        ctx_.computeBarrier();
    }
    s.parts.mark(cb, Impl::kFlow);

    // MihawkGen: made when first wanted (its network alone, or its flow for VeyAmux's own; VEYAMUX_FG_MH=0 leaves it out)
    static const int mhEnv = std::getenv("VEYAMUX_FG_MH") ? std::atoi(std::getenv("VEYAMUX_FG_MH")) : -1;   // (tests: 0 / 1 force)
    const bool mhHybrid = mhEnv >= 0 ? mhEnv != 0 : mhAssist_;
    const bool wantMh = interp_ == kMihawk || (interp_ == kVeyAmux && vxBlocks && mhHybrid);
    if (wantMh && s.mh && (s.mhW != s.w || s.mhH != s.h)) { vkDeviceWaitIdle(ctx_.device()); fg_context_destroy(s.mh); s.mh = nullptr; }
    if (wantMh && !s.mh && !s.mhFailed) {
        char e[256] = "";
        fg_create_info ci{};
        ci.device = ctx_.device(); ci.physical_device = ctx_.physical(); ci.width = s.w; ci.height = s.h;
        ci.slots = Impl::kMhSlots; ci.output_format = VK_FORMAT_R8G8B8A8_UNORM;
        std::ifstream f(shaderDir_ + "/mihawkgen.fgw", std::ios::binary);
        const std::vector<char> blob((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (blob.empty()) std::snprintf(e, sizeof e, "%s/mihawkgen.fgw not found", shaderDir_.c_str());
        else if (fg_context_create(&ci, &s.mh, e, sizeof e) == VK_SUCCESS && fg_context_load_network(s.mh, blob.data(), blob.size(), e, sizeof e) != VK_SUCCESS) {
            fg_context_destroy(s.mh); s.mh = nullptr;
        }
        if (!s.mh) { s.mhFailed = true; std::fprintf(stderr, "FG: MihawkGen unavailable: %s\n", e); }
        s.mhW = s.w; s.mhH = s.h;
    }
    const uint32_t mhSlot = uint32_t(s.frameId % Impl::kMhSlots);
    // one MihawkGen call for the in-between frame at t (field only: the flow and mask, for VeyAmux's own)
    auto recordMh = [&](float t, const ImageRes* out) {
        fg_frame_pair pr{};
        pr.prev_color = s.prevImg.view; pr.next_color = current.view; pr.t = t;
        pr.field_only = out ? 0u : 1u;
        ctx_.computeBarrier();
        fg_record_generate(s.mh, cb, mhSlot, FG_METHOD_NEURAL, &pr, out ? out->view : current.view);
        ctx_.computeBarrier();
    };

    if (interp_ != kFsr) {
        // afmf-linux's interpolation (block flow) or VeyAmux's own (dense field); the previous real frame is ours
        if (interp_ == kMihawk) {
            if (!s.mh) { error = "MihawkGen is unavailable (see the log)"; return false; }
            s.parts.mark(cb, Impl::kMotion);
            if (s.havePrevImg && !reset) {
                const int n = std::clamp(extraN_, 0, 2);
                for (int k = 0; k <= n; ++k) recordMh(float(k + 1) / float(n + 2), k == 0 ? &output : extra_[k - 1]);
            }
        } else if (interp_ == kVeyAmux) {
            if (!s.estimator) s.estimator = std::make_unique<MotionEstimator>(ctx_, shaderDir_);
            // the dense field is estimated coarser than the picture: the candidate search below refines it per pixel
            // (by default as fine as ~1000 pixels wide: 1080p and 1440p at half size, 4K at a quarter)
            static const int finestEnv = std::getenv("VEYAMUX_FG_FINEST") ? std::atoi(std::getenv("VEYAMUX_FG_FINEST")) : -1;
            int finest = finestEnv;
            if (finest < 0) { finest = 0; while ((s.w >> (finest + 1)) >= 950) ++finest; }
            s.estimator->setFinestLevel(finest);
            const ImageRes* mv = s.estimator->record(cb, current, reset || s.frameId <= 1, error);
            if (!mv) return false;
            const uint32_t variant = vxVariant;
            const ImageRes* mvR = mv;
            if (variant == 1 || variant == 2) { mvR = s.estimator->recordReverse(cb, error); if (!mvR) return false; }
            s.parts.mark(cb, Impl::kMotion);
            if (s.havePrevImg && !reset) {
                static const uint32_t iters = std::getenv("VEYAMUX_FG_ITERS") ? uint32_t(std::atoi(std::getenv("VEYAMUX_FG_ITERS"))) : 3u;
                // variant 3: how much the dense field is preferred over the other candidates; 1, 2: round-trip tolerance
                static const float sigma = std::getenv("VEYAMUX_FG_SIGMA") ? float(std::atof(std::getenv("VEYAMUX_FG_SIGMA"))) : (variant >= 3 ? 0.9f : 1.0f);
                static const float margin = std::getenv("VEYAMUX_FG_MARGIN") ? float(std::atof(std::getenv("VEYAMUX_FG_MARGIN"))) : 0.0f;
                static const uint32_t sharp = std::getenv("VEYAMUX_FG_SHARP") ? uint32_t(std::atoi(std::getenv("VEYAMUX_FG_SHARP"))) : 2u;   // 1 Catmull-Rom, 2/3 Lanczos-2/3
                static const float sharpMax = std::getenv("VEYAMUX_FG_SHARPMAX") ? float(std::atof(std::getenv("VEYAMUX_FG_SHARPMAX"))) : 64.0f;   // (Catmull-Rom up to 8 px of motion: beyond, the motion error matters more than the softening)
                // variant 4: the coarse candidates come from this level of the dense field (3: cells of 8 pixels)
                static const int coarseLevel = std::getenv("VEYAMUX_FG_LEVEL") ? std::atoi(std::getenv("VEYAMUX_FG_LEVEL")) : 3;
                // ... and a pixel whose dense vector already matches this well (sum over the patch) tries nothing else
                static const float early = std::getenv("VEYAMUX_FG_EARLY") ? float(std::atof(std::getenv("VEYAMUX_FG_EARLY"))) : 0.5f;
                static const uint32_t patch = std::getenv("VEYAMUX_FG_PATCH") ? uint32_t(std::atoi(std::getenv("VEYAMUX_FG_PATCH"))) : 1u;   // 1: 5 taps per candidate (as good as 9 on the test clips)
                const int lvl = std::clamp(coarseLevel, 0, s.estimator->levelCount() - 1);
                struct { uint32_t w, h; float hud; uint32_t iters, variant; float sigma, margin; uint32_t sharp; float sharpMax; float coarseScale, early; uint32_t patch; float blockPx, blockScale, p0, p1, tf, q0, q1, q2; } ip{
                    s.w, s.h, protectStatic_ ? kStaticFrames : 0.0f, iters, variant, sigma, margin, sharp, sharpMax, float(1 << lvl), early, patch,
                    ofHalf ? 16.0f : 8.0f, ofHalf ? 2.0f : 1.0f, std::getenv("VEYAMUX_FG_FLOOR") ? float(std::atof(std::getenv("VEYAMUX_FG_FLOOR"))) : 1.0f, std::getenv("VEYAMUX_FG_OUT") ? float(std::atof(std::getenv("VEYAMUX_FG_OUT"))) : 0.0f,
                    0.5f, 0, 0, 0};
                // HUD lock: per pixel, how many frames in a row it has not changed (only textured pixels count). One
                // unchanged pixel is not enough: on fast-moving fine detail single pixels match by chance in both frames,
                // and keeping those showed as dark or bright specks.
                if (protectStatic_) {
                    struct { uint32_t w, h, mode; float need; } sp{s.w, s.h, 0, kStaticFrames};
                    const ImageRes* sin[] = {&current, &s.prevImg};
                    const ImageRes* sout[] = {&s.stable, &s.motion, &output};
                    ctx_.dispatch(s.staticPipe, sin, 2, sout, 3, &sp, sizeof sp, (s.w + 15) / 16, (s.h + 15) / 16);
                    ctx_.computeBarrier();
                }
                // 2x: one frame half-way; 3x / 4x: two / three, evenly spaced (the field and flow are shared)
                const int n = std::clamp(extraN_, 0, 2);
                ImageRes mhFlow, mhMask;   // (views of MihawkGen's images, in GENERAL)
                for (int k = 0; k <= n; ++k) {
                    ip.tf = float(k + 1) / float(n + 2);
                    ip.q0 = 0.0f;
                    if (s.mh && wantMh) {   // its flow and mask at this t as candidates
                        recordMh(ip.tf, nullptr);
                        float sx = 0, sy = 0;
                        // VEYAMUX_FG_MHMODE (tests): 1 its flow as a candidate, 2 the same tried at every pixel, 3 the mean of the two
                        // pictures, 4 / 5 / 5.x (default 5.4) the two pictures weighted by how well each one's motion fits, the
                        // weight's softness 0.05 / 0.15 / x - 5
                        static const float mhMode = std::getenv("VEYAMUX_FG_MHMODE") ? float(std::atof(std::getenv("VEYAMUX_FG_MHMODE"))) : 5.4f;
                        if (fg_context_neural_field(s.mh, mhSlot, &mhFlow.view, &mhMask.view, &sx, &sy)) { ip.q0 = mhMode; ip.q1 = sx; ip.q2 = sy; }
                    }
                    const ImageRes* in2[] = {&current, &s.prevImg, mv, mvR, ofHalf ? &s.ofLoView : &s.ofView, &s.estimator->levelField(lvl),
                                             ip.q0 > 0.0f ? &mhFlow : mv, ip.q0 > 0.0f ? &mhMask : mv, &s.stable};
                    const ImageRes* out[] = {k == 0 ? &output : extra_[k - 1]};
                    ctx_.dispatch(s.interpPipe, in2, 9, out, 1, &ip, sizeof ip, (s.w + 7) / 8, (s.h + 7) / 8);
                }
            } else {   // (a new start: no pixel is known to be static)
                VkClearColorValue zero{};
                VkImageSubresourceRange rng{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                vkCmdClearColorImage(cb, s.stable.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &rng);
                ctx_.computeBarrier();
            }
        } else if (s.havePrevImg && !reset && s.scdView.view) {
            struct { uint32_t w, h; float maxMotion, hud; } ap{s.w, s.h, 128.0f, protectStatic_ ? 1.0f / 255.0f : 0.0f};
            const ImageRes* in[] = {&current, &s.prevImg, &s.ofView};
            const ImageRes* out[] = {&s.scdView, &output};
            ctx_.dispatch(s.afmfPipe, in, 3, out, 2, &ap, sizeof ap, (s.w + 7) / 8, (s.h + 7) / 8);
        }
        ctx_.computeBarrier();
        VkImageCopy c{};
        c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        c.extent = {s.w, s.h, 1};
        vkCmdCopyImage(cb, current.image, VK_IMAGE_LAYOUT_GENERAL, s.prevImg.image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
        ctx_.computeBarrier();
        s.parts.mark(cb, Impl::kInterp);
        s.havePrevImg = true;
        return true;
    }

    // 2) dense per-pixel motion (FSR's "game motion vectors"), in pixels. VeyAmux's own coarse-to-fine estimator, not
    //    the optical flow above: that one is whole-pixel per 8x8 block and reports no motion for the first ~6 frames
    //    after a reset or a detected scene change, which made frame interpolation blend two frames (double edges on
    //    every pan). FSR still gets the optical flow too, as designed.
    const ImageRes* motion = &s.motion;
    if (motionSign_ != 0.0f) {
        if (!s.estimator) s.estimator = std::make_unique<MotionEstimator>(ctx_, shaderDir_);
        s.estimator->setFinestLevel(0);
        motion = s.estimator->record(cb, current, reset || s.frameId <= 1, error);
        if (!motion) return false;
    }
    s.parts.mark(cb, Impl::kMotion);
    // static on-screen elements (HUD, text): count unchanged frames per pixel, zero their motion
    struct { uint32_t w, h, mode; float need; } sp{s.w, s.h, 0, kStaticFrames};
    const bool staticOn = protectStatic_ && s.havePrevImg && !reset;
    if (reset || !s.havePrevImg) {
        VkClearColorValue zero{};
        VkImageSubresourceRange rng{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, s.stable.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &rng);
        ctx_.computeBarrier();
    } else if (staticOn) {
        const ImageRes* in[] = {&current, &s.prevImg};
        const ImageRes* out[] = {&s.stable, motion, &output};
        ctx_.dispatch(s.staticPipe, in, 2, out, 3, &sp, sizeof sp, (s.w + 15) / 16, (s.h + 15) / 16);
        ctx_.computeBarrier();
    }

    // 3) prepare (dilate motion/depth) and interpolate
    FfxFrameInterpolationPrepareDescription pd{};
    pd.commandList = cl;
    pd.renderSize = {s.w, s.h};
    pd.jitterOffset = {0.0f, 0.0f};
    pd.motionVectorScale = {1.0f, 1.0f};       // vectors are in pixels
    pd.frameTimeDelta = frameTimeMs;
    pd.cameraNear = FLT_MAX;                    // inverted infinite depth: near is the large value
    pd.cameraFar = 0.1f;
    pd.viewSpaceToMetersFactor = 1.0f;
    pd.cameraFovAngleVertical = 1.0f;
    pd.depth = wrap(s.depth, L"veyamux_depth", FFX_RESOURCE_USAGE_READ_ONLY);
    pd.motionVectors = wrap(*motion, L"veyamux_motion", FFX_RESOURCE_USAGE_READ_ONLY);
    pd.frameID = s.frameId;
    pd.dilatedDepth = dDepth;
    pd.dilatedMotionVectors = dMv;
    pd.reconstructedPrevDepth = pDepth;
    if (FfxErrorCode e = ffxFrameInterpolationPrepare(&s.fi, &pd); e != FFX_OK) { error = ffxErr("ffxFrameInterpolationPrepare", e); return false; }

    FfxFrameInterpolationDispatchDescription fd{};
    fd.commandList = cl;
    fd.displaySize = {s.w, s.h};
    fd.renderSize = {s.w, s.h};
    fd.currentBackBuffer = cur;
    fd.output = wrap(output, L"veyamux_generated", FFX_RESOURCE_USAGE_UAV);
    fd.interpolationRect = {0, 0, int32_t(s.w), int32_t(s.h)};
    fd.opticalFlowVector = ofVec;
    fd.opticalFlowSceneChangeDetection = ofScd;
    fd.opticalFlowBufferSize = {s.ofW, s.ofH};
    fd.opticalFlowScale = {1.0f / float(s.w), 1.0f / float(s.h)};
    fd.opticalFlowBlockSize = 8;
    fd.cameraNear = pd.cameraNear;
    fd.cameraFar = pd.cameraFar;
    fd.cameraFovAngleVertical = pd.cameraFovAngleVertical;
    fd.viewSpaceToMetersFactor = 1.0f;
    fd.frameTimeDelta = frameTimeMs;
    fd.reset = reset;
    fd.backBufferTransferFunction = transfer;
    fd.minMaxLuminance[0] = lumMin;
    fd.minMaxLuminance[1] = lumMax;
    fd.frameID = s.frameId;
    fd.dilatedDepth = dDepth;
    fd.dilatedMotionVectors = dMv;
    fd.reconstructedPrevDepth = pDepth;
    if (FfxErrorCode e = ffxFrameInterpolationDispatch(&s.fi, &fd); e != FFX_OK) { error = ffxErr("ffxFrameInterpolationDispatch", e); return false; }
    ctx_.computeBarrier();
    // keep fine detail sharp where the two half-way samples disagree (otherwise FSR's average flickers against the
    // sharp real frames)
    if (keepDetail_ && s.havePrevImg && !reset) {
        static const float thr = std::getenv("VEYAMUX_FG_DETAIL_THR") ? float(std::atof(std::getenv("VEYAMUX_FG_DETAIL_THR"))) : 0.08f;
        struct { uint32_t w, h; float thr; uint32_t p0; } dp{s.w, s.h, thr, 0};
        const ImageRes* in[] = {&current, &s.prevImg};
        const ImageRes* out[] = {motion, &output};
        ctx_.dispatch(s.detailPipe, in, 2, out, 2, &dp, sizeof dp, (s.w + 15) / 16, (s.h + 15) / 16);
        ctx_.computeBarrier();
    }
    // static pixels are identical in both real frames: give the generated frame the real ones
    if (staticOn) {
        sp.mode = 1;
        const ImageRes* in[] = {&current, &s.prevImg};
        const ImageRes* out[] = {&s.stable, motion, &output};
        ctx_.dispatch(s.staticPipe, in, 2, out, 3, &sp, sizeof sp, (s.w + 15) / 16, (s.h + 15) / 16);
        ctx_.computeBarrier();
    }
    VkImageCopy c{};
    c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.extent = {s.w, s.h, 1};
    vkCmdCopyImage(cb, current.image, VK_IMAGE_LAYOUT_GENERAL, s.prevImg.image, VK_IMAGE_LAYOUT_GENERAL, 1, &c);
    ctx_.computeBarrier();
    s.parts.mark(cb, Impl::kInterp);
    s.havePrevImg = true;
    return true;
}

FsrFrameGen::Parts FsrFrameGen::partSums() const {
    Parts r;
    if (!p_) return r;
    const GpuTimer::Sums g = p_->parts.sums();
    r.n = g.frames;
    auto avg = [&](GpuTimer::Stage st) { const size_t i = size_t(st); return g.ran[i] ? g.stage[i] / g.ran[i] : 0.0; };
    r.flow = avg(Impl::kFlow);
    r.motion = avg(Impl::kMotion);
    r.interp = avg(Impl::kInterp);
    return r;
}

void FsrFrameGen::resetPartSums() { if (p_) p_->parts.resetSums(); }

bool FsrFrameGen::debugCopyFlow(VkCommandBuffer cb, VkBuffer dst, uint32_t& w, uint32_t& h) {
    if (!p_ || !p_->ofView.image) return false;
    w = p_->ofW; h = p_->ofH;
    ctx_.computeBarrier();
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(cb, p_->ofView.image, VK_IMAGE_LAYOUT_GENERAL, dst, 1, &c);
    return true;
}

} // namespace veyamux
