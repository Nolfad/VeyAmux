// VeyAmux for Linux: GeForce NOW through OpenNOW's native streamer (see Gfn.h).
#include "Gfn.h"
#include "CaptureSource.h"
#include "RemotePlay.h"   // the Button bits

#include "../third_party/opennow/opennow_streamer_ffi.h"

#include <vulkan/vulkan.h>

#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

namespace veyamux::gfn {

namespace {

// ---- the streamer library and its one instance (made once, kept for VeyAmux's lifetime, like OpenNOW's runtime)
struct Api {
    decltype(&opennow_streamer_create) create = nullptr;
    decltype(&opennow_streamer_send) send = nullptr;
    decltype(&opennow_streamer_vulkan_device_create) deviceCreate = nullptr;
    decltype(&opennow_streamer_vulkan_device_info) deviceInfo = nullptr;
    decltype(&opennow_streamer_set_graphics_context) setGraphics = nullptr;
    decltype(&opennow_streamer_acquire_latest_frame) acquire = nullptr;
    decltype(&opennow_streamer_record_frame) record = nullptr;
    decltype(&opennow_streamer_release_frame) release = nullptr;
    decltype(&opennow_streamer_scene_graph_shutdown) shutdown = nullptr;
    decltype(&opennow_streamer_submit_gamepad) gamepad = nullptr;
    decltype(&opennow_streamer_set_capture_active) captureActive = nullptr;
    decltype(&opennow_streamer_set_log_file) logFile = nullptr;
};

std::mutex g_m;                      // the members below
std::condition_variable g_cv;
void* g_lib = nullptr;
Api g_api;
OpenNowStreamerVulkanDevice* g_vdev = nullptr;
OpenNowStreamerVulkanDeviceInfo g_info{};
OpenNowStreamer* g_handle = nullptr;
std::map<std::string, std::string> g_responses;   // id -> the response's JSON
std::string g_capabilities;
bool g_frameReady = false;
std::string g_logPath;
std::function<void(const std::string&)> g_eventCb;
int g_seq = 0;

struct Pending {
    std::string sessionId, context, title;
    int w = 1920, h = 1080, fps = 60;
    bool ready = false;
};
Pending g_pending;

// a string field of a flat JSON object ("" when absent); enough for "id", "type", "status", "message"
std::string field(const std::string& json, const char* name) {
    const std::string key = std::string("\"") + name + "\":\"";
    const size_t a = json.find(key);
    if (a == std::string::npos) return {};
    std::string out;
    for (size_t i = a + key.size(); i < json.size(); ++i) {
        if (json[i] == '\\' && i + 1 < json.size()) { out += json[++i]; continue; }
        if (json[i] == '"') break;
        out += json[i];
    }
    return out;
}

void failActive(const std::string& why);
void onResponse(const uint8_t* bytes, size_t n, void*) {
    const std::string s(reinterpret_cast<const char*>(bytes), n);
    std::function<void(const std::string&)> cb;
    std::string id;
    {
        std::lock_guard l(g_m);
        id = field(s, "id");
        if (!id.empty()) g_responses[id] = s;
        cb = g_eventCb;
    }
    g_cv.notify_all();
    if (cb) cb(s);
    // the stream's own start refused (the answer comes when the connection fails)
    if (id.rfind("vm-start-", 0) == 0 && field(s, "type") == "error") {
        const std::string msg = field(s, "message");
        failActive("GeForce NOW's stream could not start: " + (msg.empty() ? std::string("no reason given") : msg));
    }
}
void onEvent(const uint8_t* bytes, size_t n, void* user) { onResponse(bytes, n, user); }
void onFrame(void*) {
    { std::lock_guard l(g_m); g_frameReady = true; }
    g_cv.notify_all();
}

// sends a command and waits for its answer (empty after timeoutMs)
std::string call(const std::string& type, const std::string& extra, int timeoutMs) {
    std::unique_lock l(g_m);
    if (!g_handle) return {};
    const std::string id = "vm-" + std::to_string(++g_seq);
    const std::string cmd = "{\"id\":\"" + id + "\",\"type\":\"" + type + "\"" + (extra.empty() ? "" : "," + extra) + "}";
    l.unlock();
    if (g_api.send(g_handle, reinterpret_cast<const uint8_t*>(cmd.data()), cmd.size()) != OPENNOW_STREAMER_OK) return {};
    l.lock();
    g_cv.wait_for(l, std::chrono::milliseconds(timeoutMs), [&] { return g_responses.count(id) > 0; });
    auto it = g_responses.find(id);
    if (it == g_responses.end()) return {};
    std::string r = it->second;
    g_responses.erase(it);
    return r;
}

} // namespace

const char* statusName(int st) {
    switch (st) {
    case OPENNOW_STREAMER_OK: return "ok";
    case OPENNOW_STREAMER_NULL_POINTER: return "null pointer";
    case OPENNOW_STREAMER_INVALID_CONFIG: return "invalid config";
    case OPENNOW_STREAMER_CLOSED: return "closed";
    case OPENNOW_STREAMER_NO_FRAME: return "no frame";
    case OPENNOW_STREAMER_GRAPHICS_UNAVAILABLE: return "graphics unavailable";
    case OPENNOW_STREAMER_WRONG_THREAD: return "wrong thread";
    case OPENNOW_STREAMER_STALE_FRAME: return "stale frame";
    case OPENNOW_STREAMER_RENDER_FAILED: return "render failed";
    case OPENNOW_STREAMER_SCENE_GRAPH_ACTIVE: return "scene graph active";
    case OPENNOW_STREAMER_FRAME_ALREADY_RECORDED: return "frame already recorded";
    case OPENNOW_STREAMER_GRAPHICS_UNSUPPORTED: return "graphics unsupported";
    case OPENNOW_STREAMER_PANIC: return "panic";
    default: return "other";
    }
}

void setLogFile(const std::string& path) { std::lock_guard l(g_m); g_logPath = path; }

bool load(const std::string& libraryPath, std::string& capabilitiesJson, std::string& error) {
    {
        std::lock_guard l(g_m);
        if (g_handle) { capabilitiesJson = g_capabilities; return true; }
    }
    void* lib = dlopen(libraryPath.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib) { error = std::string("Could not load the GeForce NOW streamer: ") + dlerror(); return false; }
    Api a;
    auto sym = [&](auto& f, const char* name) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(dlsym(lib, name)); return f != nullptr; };
    if (!sym(a.create, "opennow_streamer_create") || !sym(a.send, "opennow_streamer_send") ||
        !sym(a.deviceCreate, "opennow_streamer_vulkan_device_create") || !sym(a.deviceInfo, "opennow_streamer_vulkan_device_info") ||
        !sym(a.setGraphics, "opennow_streamer_set_graphics_context") || !sym(a.acquire, "opennow_streamer_acquire_latest_frame") ||
        !sym(a.record, "opennow_streamer_record_frame") || !sym(a.release, "opennow_streamer_release_frame") ||
        !sym(a.shutdown, "opennow_streamer_scene_graph_shutdown") || !sym(a.gamepad, "opennow_streamer_submit_gamepad") ||
        !sym(a.captureActive, "opennow_streamer_set_capture_active") || !sym(a.logFile, "opennow_streamer_set_log_file")) {
        dlclose(lib);
        error = "The GeForce NOW streamer is not the expected version";
        return false;
    }
    {
        std::string lp;
        { std::lock_guard l(g_m); lp = g_logPath; }
        if (!lp.empty()) a.logFile(lp.c_str());   // the streamer's own log (in the Full report)
    }
    // its own Vulkan device: one whose graphics queue is free for VeyAmux's copies, next to its decode queues. It is
    // never shown, so the implicit layers of VeyAmux's process (lsfg-vk, overlays, VeyAmux's own) are kept off it:
    // the loader reads VK_LOADER_LAYERS_DISABLE at each new instance
    OpenNowStreamerVulkanDevice* vdev = nullptr;
    OpenNowStreamerVulkanDeviceInfo info{};
    const char* oldDisable = std::getenv("VK_LOADER_LAYERS_DISABLE");
    const std::string keep = oldDisable ? oldDisable : "";
    if (std::getenv("VEYAMUX_GFN_LAYERS") == nullptr) setenv("VK_LOADER_LAYERS_DISABLE", "~implicit~", 1);
    const OpenNowStreamerStatus made = a.deviceCreate(&vdev);
    if (oldDisable) setenv("VK_LOADER_LAYERS_DISABLE", keep.c_str(), 1); else unsetenv("VK_LOADER_LAYERS_DISABLE");
    std::fprintf(stderr, "geforcenow: streamer Vulkan device: %s\n", statusName(made));
    if (made == OPENNOW_STREAMER_OK && vdev) {
        info.version = OPENNOW_STREAMER_VULKAN_DEVICE_INFO_VERSION;
        info.struct_size = sizeof info;
        if (a.deviceInfo(vdev, &info) != OPENNOW_STREAMER_OK) info = {};
    }
    if (!info.device) {
        error = "The graphics card cannot decode GeForce NOW's video with Vulkan (see the streamer log)";
        return false;
    }
    OpenNowStreamerConfig c{};
    c.abi_version = OPENNOW_STREAMER_FFI_ABI_VERSION;
    c.struct_size = sizeof c;
    c.command_queue_capacity = 64;
    c.response_queue_capacity = 64;
    c.event_queue_capacity = 512;
    c.max_command_bytes = 1 << 20;
    c.response_callback = onResponse;
    c.event_callback = onEvent;
    c.frame_available_callback = onFrame;
    c.vulkan_device = vdev;
    OpenNowStreamer* h = nullptr;
    if (a.create(&c, &h) != OPENNOW_STREAMER_OK || !h) { error = "The GeForce NOW streamer could not start"; return false; }
    {
        std::lock_guard l(g_m);
        g_lib = lib;
        g_api = a;
        g_vdev = vdev;
        g_info = info;
        g_handle = h;
    }
    const std::string hello = call("hello", "\"protocolVersion\":8", 8000);
    if (field(hello, "type") != "ready") { error = "The GeForce NOW streamer did not answer: " + (hello.empty() ? std::string("no answer") : hello); return false; }
    // the capabilities object, as it is
    const size_t at = hello.find("\"capabilities\":");
    std::string caps;
    if (at != std::string::npos) {
        int depth = 0;
        for (size_t i = at + 15; i < hello.size(); ++i) {
            caps += hello[i];
            if (hello[i] == '{') ++depth;
            else if (hello[i] == '}' && --depth == 0) break;
        }
    }
    std::lock_guard l(g_m);
    g_capabilities = caps;
    capabilitiesJson = caps;
    return true;
}

bool loaded() { std::lock_guard l(g_m); return g_handle != nullptr; }

void setStartContext(const std::string& sessionId, const std::string& contextJson, int width, int height, int fps,
                     const std::string& title) {
    std::lock_guard l(g_m);
    g_pending = {sessionId, contextJson, title, width, height, fps, true};
}

void setEventCallback(std::function<void(const std::string&)> cb) { std::lock_guard l(g_m); g_eventCb = std::move(cb); }

// ------------------------------------------------------------------ the stream

struct Stream::Impl {
    Pending cfg;
    std::thread render;
    std::atomic<bool> quit{false};
    std::atomic<bool> streaming{false};
    std::atomic<double> copyMs{0};
    std::atomic<uint32_t> format{0};

    std::mutex m;
    std::condition_variable cv;
    RawFrame latest, spare;
    bool fresh = false, failed = false;
    std::string failReason;

    void fail(const std::string& why) {
        std::lock_guard l(m);
        if (!failed) { failed = true; failReason = why; }
        cv.notify_all();
    }

    // Vulkan objects of the copy, on the streamer's device
    VkDevice dev = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize bufSize = 0;

    bool ensureBuffer(VkDeviceSize size) {
        if (size <= bufSize) return true;
        if (buf) { vkDestroyBuffer(dev, buf, nullptr); buf = VK_NULL_HANDLE; }
        if (mem) { vkUnmapMemory(dev, mem); vkFreeMemory(dev, mem, nullptr); mem = VK_NULL_HANDLE; mapped = nullptr; }
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = size;
        bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (vkCreateBuffer(dev, &bi, nullptr, &buf) != VK_SUCCESS) return false;
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(dev, buf, &req);
        VkPhysicalDeviceMemoryProperties props;
        vkGetPhysicalDeviceMemoryProperties(static_cast<VkPhysicalDevice>(g_info.physical_device), &props);
        uint32_t type = UINT32_MAX;
        for (const VkMemoryPropertyFlags want : {VkMemoryPropertyFlags(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT),
                                                 VkMemoryPropertyFlags(VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)}) {
            for (uint32_t i = 0; i < props.memoryTypeCount && type == UINT32_MAX; ++i)
                if ((req.memoryTypeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & want) == want) type = i;
            if (type != UINT32_MAX) break;
        }
        if (type == UINT32_MAX) return false;
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = type;
        if (vkAllocateMemory(dev, &ai, nullptr, &mem) != VK_SUCCESS) return false;
        vkBindBufferMemory(dev, buf, mem, 0);
        if (vkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) return false;
        bufSize = size;
        return true;
    }

    void cleanupVulkan() {
        if (!dev) return;
        if (queue) vkQueueWaitIdle(queue);
        if (buf) vkDestroyBuffer(dev, buf, nullptr);
        if (mem) { vkUnmapMemory(dev, mem); vkFreeMemory(dev, mem, nullptr); }
        if (fence) vkDestroyFence(dev, fence, nullptr);
        if (pool) vkDestroyCommandPool(dev, pool, nullptr);
        buf = VK_NULL_HANDLE; mem = VK_NULL_HANDLE; fence = VK_NULL_HANDLE; pool = VK_NULL_HANDLE; mapped = nullptr; bufSize = 0;
    }

    // the render thread: every new picture is recorded on the streamer's device, copied to memory and handed on
    void run() {
        OpenNowStreamer* h;
        Api api;
        { std::lock_guard l(g_m); h = g_handle; api = g_api; }
        dev = static_cast<VkDevice>(g_info.device);
        queue = static_cast<VkQueue>(g_info.graphics_queue);
        OpenNowStreamerGraphicsContext gc{};
        gc.version = OPENNOW_STREAMER_GRAPHICS_CONTEXT_VERSION;
        gc.struct_size = sizeof gc;
        gc.graphics_api = OPENNOW_STREAMER_GRAPHICS_API_VULKAN;
        gc.instance = g_info.instance;
        gc.physical_device = g_info.physical_device;
        gc.device = g_info.device;
        gc.queue = g_info.graphics_queue;
        gc.queue_family_index = g_info.graphics_queue_family_index;
        const OpenNowStreamerStatus gs = api.setGraphics(h, &gc);
        if (gs != OPENNOW_STREAMER_OK) {
            std::fprintf(stderr, "geforcenow: set_graphics_context: %s (%d)\n", statusName(gs), int(gs));
            fail("The GeForce NOW streamer refused the graphics device");
            return;
        }
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pi.queueFamilyIndex = g_info.graphics_queue_family_index;
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkCommandBufferAllocateInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        if (vkCreateCommandPool(dev, &pi, nullptr, &pool) != VK_SUCCESS || vkCreateFence(dev, &fi, nullptr, &fence) != VK_SUCCESS) {
            fail("Could not prepare the GeForce NOW picture copy");
            api.shutdown(h);
            cleanupVulkan();
            return;
        }
        ci.commandPool = pool;
        ci.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ci.commandBufferCount = 1;
        vkAllocateCommandBuffers(dev, &ci, &cmd);
        uint32_t slot = 0;
        int recordFailures = 0;
        bool firstFrame = true;
        while (!quit) {
            {
                std::unique_lock l(g_m);
                g_cv.wait_for(l, std::chrono::milliseconds(100), [&] { return g_frameReady || quit.load(); });
                g_frameReady = false;
            }
            if (quit) break;
            OpenNowStreamerFrame* frame = nullptr;
            OpenNowStreamerFrameInfo info{};
            if (api.acquire(h, &frame, &info) != OPENNOW_STREAMER_OK || !frame) continue;
            const auto t0 = std::chrono::steady_clock::now();
            vkResetCommandBuffer(cmd, 0);
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            vkBeginCommandBuffer(cmd, &bi);
            OpenNowStreamerRecordCommand rc{};
            rc.version = OPENNOW_STREAMER_RENDER_COMMAND_VERSION;
            rc.struct_size = sizeof rc;
            rc.command_buffer = cmd;
            rc.frame_slot = slot;
            slot ^= 1;
            OpenNowStreamerRecordedFrame out{};
            const OpenNowStreamerStatus st = api.record(h, frame, &rc, &out);
            const uint32_t bpp = out.texture_format == OPENNOW_STREAMER_TEXTURE_FORMAT_RGBA16F ? 8 : 4;
            if (st != OPENNOW_STREAMER_OK || !out.resource || !out.width || !out.height ||
                !ensureBuffer(VkDeviceSize(out.width) * out.height * bpp)) {
                vkEndCommandBuffer(cmd);
                api.release(frame);
                if (++recordFailures <= 5 || recordFailures % 300 == 0)
                    std::fprintf(stderr, "geforcenow: record_frame: %s (%d), %ux%u (failure %d)\n", statusName(st), int(st),
                                 out.width, out.height, recordFailures);
                // the decoded pictures cannot be used on this device: the same for every picture
                if (st == OPENNOW_STREAMER_GRAPHICS_UNSUPPORTED) { fail("The graphics card cannot use GeForce NOW's decoded video"); break; }
                if (recordFailures >= 600) { fail("GeForce NOW's pictures could not be recorded"); break; }
                continue;
            }
            recordFailures = 0;
            if (firstFrame) {
                firstFrame = false;
                std::fprintf(stderr, "geforcenow: first picture %ux%u, format %u, color space %u\n", out.width, out.height,
                             out.texture_format, out.color_space);
            }
            const VkImage img = reinterpret_cast<VkImage>(out.resource);
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            b.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = img;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {out.width, out.height, 1};
            vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &region);
            std::swap(b.oldLayout, b.newLayout);
            b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            vkEndCommandBuffer(cmd);
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cmd;
            const bool ok = vkQueueSubmit(queue, 1, &si, fence) == VK_SUCCESS &&
                            vkWaitForFences(dev, 1, &fence, VK_TRUE, 2000000000ull) == VK_SUCCESS;
            vkResetFences(dev, 1, &fence);
            api.release(frame);
            if (!ok) { fail("The graphics card stopped while copying GeForce NOW's picture"); break; }
            format = out.texture_format;
            deliver(out.width, out.height, out.texture_format, out.color_space);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            const double o = copyMs.load();
            copyMs = o <= 0 ? ms : o + 0.1 * (ms - o);
            streaming = true;
        }
        api.shutdown(h);
        cleanupVulkan();
    }

    // HDR (PQ, BT.2020 RGB) -> P010 (Y'CbCr BT.2020, limited range), which VeyAmux's HDR path takes like a PS5's or a
    // Sunshine PC's picture; chroma from each 2 x 2 block
    void deliverPq(uint32_t w, uint32_t h, uint32_t fmt) {
        RawFrame f;
        { std::lock_guard l(m); f.data.swap(spare.data); }
        f.fmt = RawFrame::P010;
        f.w = int(w & ~1u); f.h = int(h & ~1u); f.stride = f.w * 2;
        const size_t W = size_t(f.w), H = size_t(f.h);
        f.data.resize(W * H * 2 + W * H);
        uint16_t* Y = reinterpret_cast<uint16_t*>(f.data.data());
        uint16_t* UV = Y + W * H;
        auto rgbAt = [&](size_t x, size_t y, float& r, float& g, float& b) {
            const size_t i = y * w + x;
            if (fmt == OPENNOW_STREAMER_TEXTURE_FORMAT_RGB10A2) {
                const uint32_t p = static_cast<const uint32_t*>(mapped)[i];
                r = float(p & 1023) / 1023.0f; g = float((p >> 10) & 1023) / 1023.0f; b = float((p >> 20) & 1023) / 1023.0f;
            } else {
                const uint16_t* s = static_cast<const uint16_t*>(mapped) + i * 4;
                auto half = [](uint16_t v) {
                    const int e = (v >> 10) & 31, mm = v & 1023;
                    const float x = e == 0 ? mm / 16777216.0f : std::ldexp(1.0f + mm / 1024.0f, e - 15);
                    return (v & 0x8000) ? 0.0f : std::min(x, 1.0f);
                };
                r = half(s[0]); g = half(s[1]); b = half(s[2]);
            }
        };
        for (size_t y = 0; y < H; y += 2)
            for (size_t x = 0; x < W; x += 2) {
                float cb = 0, cr = 0;
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx) {
                        float r, g, b;
                        rgbAt(x + dx, y + dy, r, g, b);
                        const float yy = 0.2627f * r + 0.6780f * g + 0.0593f * b;
                        cb += (b - yy) / 1.8814f;
                        cr += (r - yy) / 1.4746f;
                        Y[(y + dy) * W + x + dx] = uint16_t(std::lround(64.0f + 876.0f * yy)) << 6;
                    }
                UV[(y / 2) * W + x] = uint16_t(std::lround(std::clamp(512.0f + 896.0f * cb / 4.0f, 64.0f, 960.0f))) << 6;
                UV[(y / 2) * W + x + 1] = uint16_t(std::lround(std::clamp(512.0f + 896.0f * cr / 4.0f, 64.0f, 960.0f))) << 6;
            }
        f.captured = std::chrono::steady_clock::now();
        std::lock_guard l(m);
        std::swap(latest, f);
        if (f.data.capacity() > spare.data.capacity()) spare.data.swap(f.data);
        fresh = true;
        cv.notify_all();
    }

    // -> RGBA8; a PQ HDR picture -> P010 (HLG is narrowed to SDR)
    void deliver(uint32_t w, uint32_t h, uint32_t fmt, uint32_t colorSpace) {
        if (colorSpace == OPENNOW_STREAMER_COLOR_SPACE_PQ2020 && fmt != OPENNOW_STREAMER_TEXTURE_FORMAT_RGBA8) { deliverPq(w, h, fmt); return; }
        RawFrame f;
        { std::lock_guard l(m); f.data.swap(spare.data); }
        f.fmt = RawFrame::RGBA;
        f.w = int(w); f.h = int(h); f.stride = int(w) * 4;
        f.data.resize(size_t(w) * h * 4);
        if (fmt == OPENNOW_STREAMER_TEXTURE_FORMAT_RGB10A2) {
            const uint32_t* s = static_cast<const uint32_t*>(mapped);
            uint8_t* d = f.data.data();
            for (size_t i = 0, n = size_t(w) * h; i < n; ++i) {
                const uint32_t p = s[i];
                d[4 * i] = uint8_t((p >> 2) & 0xff); d[4 * i + 1] = uint8_t((p >> 12) & 0xff); d[4 * i + 2] = uint8_t((p >> 22) & 0xff); d[4 * i + 3] = 255;
            }
        } else if (fmt == OPENNOW_STREAMER_TEXTURE_FORMAT_RGBA16F) {
            const uint16_t* s = static_cast<const uint16_t*>(mapped);
            auto half = [](uint16_t v) {
                const int e = (v >> 10) & 31, m = v & 1023;
                const float x = e == 0 ? m / 16777216.0f : std::ldexp(1.0f + m / 1024.0f, e - 15);
                return (v & 0x8000) ? 0.0f : x;
            };
            uint8_t* d = f.data.data();
            for (size_t i = 0, n = size_t(w) * h; i < n; ++i)
                for (int c = 0; c < 4; ++c) d[4 * i + c] = c == 3 ? 255 : uint8_t(std::lround(std::clamp(half(s[4 * i + c]), 0.0f, 1.0f) * 255.0f));
        } else {
            std::memcpy(f.data.data(), mapped, f.data.size());
        }
        f.captured = std::chrono::steady_clock::now();
        std::lock_guard l(m);
        std::swap(latest, f);
        if (f.data.capacity() > spare.data.capacity()) spare.data.swap(f.data);
        fresh = true;
        cv.notify_all();
    }
};

namespace {
std::mutex g_activeM;
Stream::Impl* g_active = nullptr;
void failActive(const std::string& why) {
    std::lock_guard l(g_activeM);
    if (g_active) g_active->fail(why);
}
}

Stream::Stream() = default;
Stream::~Stream() { close(); }

bool Stream::open(const std::string& path, std::string& error) {
    close();
    Pending pend;
    { std::lock_guard l(g_m); pend = g_pending; g_pending.ready = false; if (!g_handle) { error = "The GeForce NOW streamer is not loaded"; return false; } }
    const std::string id = path.rfind("gfn:", 0) == 0 ? path.substr(4) : path;
    if (!pend.ready || pend.sessionId != id) { error = "Start the game in the GeForce NOW window first"; return false; }
    auto p = std::make_unique<Impl>();
    p->cfg = pend;
    // the streamer connects to the cloud PC itself; the answer comes when the stream runs
    {
        std::lock_guard l(g_m);
        const std::string cmd = "{\"id\":\"vm-start-" + std::to_string(++g_seq) + "\",\"type\":\"start\",\"microphoneEnabled\":false,\"context\":" + pend.context + "}";
        if (g_api.send(g_handle, reinterpret_cast<const uint8_t*>(cmd.data()), cmd.size()) != OPENNOW_STREAMER_OK) {
            error = "The GeForce NOW streamer refused the session";
            return false;
        }
        bool raw = false;
        g_api.captureActive(g_handle, true, false, 0, &raw);   // the controller's input is passed on from now
    }
    Impl* s = p.get();
    s->render = std::thread([s] { s->run(); });
    { std::lock_guard l(g_activeM); g_active = s; }
    p_ = std::move(p);
    return true;
}

void Stream::close() {
    if (!p_) return;
    { std::lock_guard l(g_activeM); if (g_active == p_.get()) g_active = nullptr; }
    p_->quit = true;
    g_cv.notify_all();
    if (p_->render.joinable()) p_->render.join();
    {
        std::lock_guard l(g_m);
        if (g_handle) {
            bool raw = false;
            g_api.captureActive(g_handle, false, false, 0, &raw);
            const std::string cmd = "{\"id\":\"vm-stop-" + std::to_string(++g_seq) + "\",\"type\":\"stop\",\"reason\":\"VeyAmux closed the stream\"}";
            g_api.send(g_handle, reinterpret_cast<const uint8_t*>(cmd.data()), cmd.size());
        }
    }
    p_.reset();
}

NetStream::Result Stream::readLatest(RawFrame& out, int timeoutMs, std::string& error) {
    if (!p_) { error = "GeForce NOW is closed"; return Result::Error; }
    std::unique_lock l(p_->m);
    p_->cv.wait_for(l, std::chrono::milliseconds(timeoutMs), [&] { return p_->fresh || p_->failed; });
    if (p_->fresh) {
        std::swap(out, p_->latest);
        p_->fresh = false;
        if (p_->latest.data.capacity() > p_->spare.data.capacity()) p_->spare.data.swap(p_->latest.data);
        return Result::Frame;
    }
    if (p_->failed) { error = p_->failReason; return Result::Error; }
    return Result::Timeout;
}

int Stream::width() const { return p_ ? p_->cfg.w : 1920; }
int Stream::height() const { return p_ ? p_->cfg.h : 1080; }
double Stream::fps() const { return p_ ? p_->cfg.fps : 60.0; }
std::string Stream::name() const { return (p_ && !p_->cfg.title.empty() ? p_->cfg.title + " " : std::string()) + "(GeForce NOW)"; }

void setController(uint32_t buttons, double lx, double ly, double rx, double ry, double l2, double r2) {
    {
        std::lock_guard l(g_activeM);
        if (!g_active || !g_active->streaming) return;
    }
    using namespace remoteplay;
    // XInput's bits (the same as Moonlight's)
    uint16_t f = 0;
    auto map = [&](uint32_t b, uint16_t flag) { if (buttons & b) f |= flag; };
    map(DpadUp, 0x0001); map(DpadDown, 0x0002); map(DpadLeft, 0x0004); map(DpadRight, 0x0008);
    map(Options, 0x0010); map(Share, 0x0020); map(L3, 0x0040); map(R3, 0x0080);
    map(L1, 0x0100); map(R1, 0x0200); map(PS, 0x0400);
    map(Cross, 0x1000); map(Circle, 0x2000); map(Square, 0x4000); map(Triangle, 0x8000);
    auto axis = [](double v) { return int16_t(std::lround(std::clamp(v, -1.0, 1.0) * 32767.0)); };
    auto trig = [](double v) { return uint8_t(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); };
    std::lock_guard l(g_m);
    if (g_handle) g_api.gamepad(g_handle, 0, 1, f, trig(l2), trig(r2), axis(lx), axis(-ly), axis(rx), axis(-ry));
}

bool active() { std::lock_guard l(g_activeM); return g_active != nullptr; }

Stats stats() {
    std::lock_guard l(g_activeM);
    Stats s;
    if (!g_active || !g_active->streaming) return s;
    s.active = true;
    s.copyMs = g_active->copyMs.load();
    const uint32_t f = g_active->format.load();
    s.format = f == OPENNOW_STREAMER_TEXTURE_FORMAT_RGB10A2 ? "10-bit" : f == OPENNOW_STREAMER_TEXTURE_FORMAT_RGBA16F ? "16-bit float" : "8-bit";
    return s;
}

} // namespace veyamux::gfn
