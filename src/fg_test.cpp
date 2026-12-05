// Frame generation quality and speed: veyamux-fg-test <shaderDir> [source] [options]
//
// A hold-out test. From a 60 fps sequence every other frame is left out; each interpolation method gets only the even
// frames (as from a 30 fps game) and makes the in-between frame, which is compared with the real odd frame. So the
// score says how close a generated frame is to what the game would really have shown, and the GPU time how much it
// cost. Methods: FSR 3.1.6, afmf-linux (ported), VeyAmux's own, and two references: blending the two frames and
// repeating the previous one.
//
// source:  abyssal[:pose]          frames rendered by the built-in demo, the camera swimming and turning (default)
//          raw:<file>:<w>x<h>      tightly packed RGBA frames (e.g. ffmpeg -i clip.mkv -f rawvideo -pix_fmt rgba out.rgba)
// options: --frames N (rendered / read, default 64)   --size WxH (demo size, default 1280x720)   --dump DIR (PPM of
//          one generated frame per method, and the truth)   --gen FILE (all generated frames of one method, raw RGBA)   --save FILE (the sequence as raw RGBA, to test again
//          quickly with raw:FILE:WxH)   --methods fsr,afmf,veyamux,blend,repeat (which to run)
// Scores: PSNR over the whole frame (dB, higher is better), and over the moving part only (pixels where the truth
// differs from both neighbours by more than 4/255): static areas say little about interpolation.
#include "FsrFrameGen.h"
#ifdef VEYAMUX_HAVE_ABYSSAL
#include "AbyssalScene.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace veyamux;
using Frame = std::vector<uint8_t>;

namespace {
struct Score { double se = 0, n = 0, seMove = 0, nMove = 0; double gpuMs = 0; int gpuN = 0; };

double psnr(double se, double n) { return n > 0 && se > 0 ? 10.0 * std::log10(255.0 * 255.0 / (se / n)) : 99.0; }

void writePpm(const std::string& path, const uint8_t* rgba, int w, int h) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; ++i) std::fwrite(rgba + size_t(i) * 4, 1, 3, f);
    std::fclose(f);
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s <shaderDir> [abyssal[:pose] | raw:<file>:<w>x<h>] [--frames N] [--size WxH] [--dump DIR]\n", argv[0]); return 2; }
    const std::string shaderDir = argv[1];
    int mult = 2;   // --mult 3|4: the game shows every 3rd / 4th frame, the methods make the 2 / 3 between (VeyAmux, blend)
    std::string source = "abyssal", dump, save, only, genFile;   // --gen FILE: every generated frame, raw RGBA (one method)
    int frames = 64, W = 1280, H = 720;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
        else if (a == "--size" && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &W, &H);
        else if (a == "--dump" && i + 1 < argc) dump = argv[++i];
        else if (a == "--save" && i + 1 < argc) save = argv[++i];
        else if (a == "--gen" && i + 1 < argc) genFile = argv[++i];
        else if (a == "--mult" && i + 1 < argc) mult = std::clamp(std::atoi(argv[++i]), 2, 4);
        else if (a == "--methods" && i + 1 < argc) only = std::string(",") + argv[++i] + ",";
        else source = a;
    }
    // ---- the 60 fps sequence
    std::vector<Frame> seq;
    if (source.rfind("raw:", 0) == 0) {
        const size_t c = source.rfind(':');
        const std::string file = source.substr(4, c - 4);
        std::sscanf(source.c_str() + c + 1, "%dx%d", &W, &H);
        FILE* f = std::fopen(file.c_str(), "rb");
        if (!f) { std::fprintf(stderr, "cannot open %s\n", file.c_str()); return 1; }
        for (int i = 0; i < frames; ++i) {
            Frame fr(size_t(W) * H * 4);
            if (std::fread(fr.data(), 1, fr.size(), f) != fr.size()) break;
            seq.push_back(std::move(fr));
        }
        std::fclose(f);
    } else {
#ifdef VEYAMUX_HAVE_ABYSSAL
        int pose = 0;
        if (source.size() > 8 && source[7] == ':') pose = std::atoi(source.c_str() + 8);
        abyssal::Scene scene;
        std::string err;
        if (!scene.init(W, H, [](const char*, double) {}, err)) { std::fprintf(stderr, "demo: %s\n", err.c_str()); return 1; }
        abyssal::Controls c;
        c.pose = pose;
        Frame rgba;
        scene.frame(1.0 / 60, c, rgba);
        c.pose = -1;
        c.forward = 0.7;   // swimming forward while turning: parallax, occlusion, new content at the edges
        c.stickX = 0.35;
        c.stickY = 0.05;
        for (int i = 0; i < frames; ++i) { scene.frame(1.0 / 60, c, rgba); seq.push_back(rgba); }
        W = scene.width(); H = scene.height();
#else
        std::fprintf(stderr, "built without the demo scene: use raw:<file>:<w>x<h>\n");
        return 1;
#endif
    }
    if (seq.size() < 12) { std::fprintf(stderr, "too few frames (%zu)\n", seq.size()); return 1; }
    std::printf("%zu frames %dx%d from %s\n", seq.size(), W, H, source.c_str());
    if (!save.empty()) {
        if (FILE* f = std::fopen(save.c_str(), "wb")) { for (const Frame& fr : seq) std::fwrite(fr.data(), 1, fr.size(), f); std::fclose(f); }
    }

    VkContext ctx;
    std::string err;
    if (!ctx.init(err)) { std::fprintf(stderr, "vk: %s\n", err.c_str()); return 1; }
    std::printf("GPU: %s\n", ctx.deviceName().c_str());
    const VkImageUsageFlags u = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ImageRes in = ctx.createImage(uint32_t(W), uint32_t(H), VK_FORMAT_R8G8B8A8_UNORM, u);
    ImageRes out = ctx.createImage(uint32_t(W), uint32_t(H), VK_FORMAT_R8G8B8A8_UNORM, u);
    ImageRes extra[2] = {ctx.createImage(uint32_t(W), uint32_t(H), VK_FORMAT_R8G8B8A8_UNORM, u),
                         ctx.createImage(uint32_t(W), uint32_t(H), VK_FORMAT_R8G8B8A8_UNORM, u)};
    const ImageRes* extraP[2] = {&extra[0], &extra[1]};
    BufferRes rb = ctx.createBuffer(VkDeviceSize(W) * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);
    VkQueryPool qp = VK_NULL_HANDLE;
    {
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = 2;
        vkCreateQueryPool(ctx.device(), &qi, nullptr, &qp);
    }
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(ctx.physical(), &props);
    const double tickMs = double(props.limits.timestampPeriod) / 1e6;

    // which pixels move (truth differs from both of its neighbours): the part of the frame that tests interpolation
    auto moving = [&](size_t k, size_t i) {
        const uint8_t* t = &seq[k][i]; const uint8_t* a = &seq[k - 1][i]; const uint8_t* b = &seq[k + 1][i];
        int da = 0, db = 0;
        for (int c = 0; c < 3; ++c) { da = std::max(da, std::abs(t[c] - a[c])); db = std::max(db, std::abs(t[c] - b[c])); }
        return da > 4 && db > 4;
    };
    auto score = [&](Score& s, size_t k, const uint8_t* gen) {
        const Frame& t = seq[k];
        for (size_t i = 0; i < t.size(); i += 4) {
            double e = 0;
            for (int c = 0; c < 3; ++c) { const double d = double(gen[i + c]) - double(t[i + c]); e += d * d; }
            s.se += e; s.n += 3;
            if (moving(k, i)) { s.seMove += e; s.nMove += 3; }
        }
    };
    const int warm = 4;   // in-between frames left out of the score while the motion estimates settle
    struct Method { const char* name; const char* key; int interp; };   // interp -1 / -2: blend / repeat references
    const Method methods[] = {{"FSR 3.1.6", "fsr", FsrFrameGen::kFsr}, {"afmf-linux", "afmf", FsrFrameGen::kAfmf},
                              {"VeyAmux", "veyamux", FsrFrameGen::kVeyAmux}, {"MihawkGen", "mihawk", FsrFrameGen::kMihawk}, {"blend", "blend", -1}, {"repeat", "repeat", -2}};
    std::printf("%-12s %10s %12s %10s\n", "method", "PSNR dB", "moving dB", "GPU ms");   // (then flow / motion / interpolation ms)
    for (const Method& m : methods) {
        if (!only.empty() && only.find(std::string(",") + m.key + ",") == std::string::npos) continue;
        Score s;
        std::unique_ptr<FsrFrameGen> fg;
        if (m.interp >= 0) { fg = std::make_unique<FsrFrameGen>(ctx, shaderDir); fg->setInterpolator(m.interp); }
        int pair = 0;
        FILE* genOut = genFile.empty() ? nullptr : std::fopen(genFile.c_str(), "wb");
        if (mult > 2 && m.interp >= 0 && m.interp != FsrFrameGen::kVeyAmux && m.interp != FsrFrameGen::kMihawk) continue;   // (only VeyAmux makes 3x / 4x)
        const size_t N = size_t(mult);
        for (size_t k = 0; k + N < seq.size(); k += N, ++pair) {
            // the game shows frame k+N; the in-between frames should look like k+1 .. k+N-1
            std::vector<Frame> gens(N - 1, Frame(seq[k].size()));
            if (fg) {
                fg->setExtraOutputs(extraP, int(N) - 2);
                if (!ctx.uploadImage(in, seq[k + N].data(), uint32_t(W) * 4)) { std::fprintf(stderr, "upload failed\n"); return 1; }
                if (pair == 0) {   // the first frame of the run
                    if (!ctx.uploadImage(in, seq[k].data(), uint32_t(W) * 4)) return 1;
                    ctx.beginFrame();
                    if (!fg->record(ctx.cmd(), in, out, true, 33.3f, err)) { std::fprintf(stderr, "%s: %s\n", m.name, err.c_str()); return 1; }
                    if (!ctx.submitAndWait(err)) return 1;
                    if (!ctx.uploadImage(in, seq[k + N].data(), uint32_t(W) * 4)) return 1;
                }
                ctx.beginFrame();
                vkCmdResetQueryPool(ctx.cmd(), qp, 0, 2);
                vkCmdWriteTimestamp(ctx.cmd(), VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qp, 0);
                if (!fg->record(ctx.cmd(), in, out, false, 33.3f, err)) { std::fprintf(stderr, "%s: %s\n", m.name, err.c_str()); return 1; }
                vkCmdWriteTimestamp(ctx.cmd(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qp, 1);
                if (!ctx.submitAndWait(err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
                uint64_t ts[2] = {};
                if (vkGetQueryPoolResults(ctx.device(), qp, 0, 2, sizeof ts, ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && pair >= warm) {
                    s.gpuMs += double(ts[1] - ts[0]) * tickMs; ++s.gpuN;
                }
                for (size_t g = 0; g + 1 < N; ++g) {   // read back each in-between frame
                    ctx.beginFrame();
                    VkBufferImageCopy bc{};
                    bc.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                    bc.imageExtent = {uint32_t(W), uint32_t(H), 1};
                    vkCmdCopyImageToBuffer(ctx.cmd(), (g == 0 ? out : extra[g - 1]).image, VK_IMAGE_LAYOUT_GENERAL, rb.buffer, 1, &bc);
                    if (!ctx.submitAndWait(err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
                    std::memcpy(gens[g].data(), rb.mapped, gens[g].size());
                }
            } else if (m.interp == -1) {
                for (size_t g = 0; g + 1 < N; ++g) {
                    const int wb = int(g + 1), wa = int(N) - wb;   // (weights of frame k+N and k)
                    for (size_t i = 0; i < gens[g].size(); ++i) gens[g][i] = uint8_t((int(seq[k][i]) * wa + int(seq[k + N][i]) * wb + int(N) / 2) / int(N));
                }
            } else {
                for (auto& g : gens) g = seq[k];
            }
            if (genOut) for (auto& g : gens) std::fwrite(g.data(), 1, g.size(), genOut);   // (pair p: between frames Np and Np+N)
            if (pair < warm) continue;
            for (size_t g = 0; g + 1 < N; ++g) score(s, k + 1 + g, gens[g].data());
            if (!dump.empty() && pair == warm + 4) {
                std::string n = m.name; for (char& c : n) if (c == ' ' || c == '.') c = '_';
                writePpm(dump + "/gen_" + n + ".ppm", gens[0].data(), W, H);
                if (m.interp == FsrFrameGen::kFsr || (mult > 2 && m.interp == FsrFrameGen::kVeyAmux)) writePpm(dump + "/truth.ppm", seq[k + 1].data(), W, H);
            }
        }
        if (genOut) std::fclose(genOut);
        std::string parts;
        if (fg) {   // flow / motion / in-between frame
            ctx.beginFrame(); fg->record(ctx.cmd(), in, out, false, 33.3f, err); ctx.submitAndWait(err);   // (collects the last)
            const auto p = fg->partSums();
            char b[96];
            if (p.n) { std::snprintf(b, sizeof b, "   %.1f / %.1f / %.1f", p.flow, p.motion, p.interp); parts = b; }
        }
        std::printf("%-12s %10.2f %12.2f %10s%s\n", m.name, psnr(s.se, s.n), psnr(s.seMove, s.nMove),
                    s.gpuN ? (std::to_string(s.gpuMs / s.gpuN).substr(0, 5)).c_str() : "-", parts.c_str());
        std::fflush(stdout);
    }
    vkDestroyQueryPool(ctx.device(), qp, nullptr);
    ctx.destroy(rb);
    ctx.destroy(in);
    ctx.destroy(out);
    return 0;
}
