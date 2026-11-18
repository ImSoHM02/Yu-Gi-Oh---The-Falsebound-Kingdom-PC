/*
 * The flight recorder: a ring of the last few seconds of presented frames with the data that explains them
 * (docs/flight-recorder.md). This file is the ring, the hotkey and the GPU capture; the writer is port_flight_save.cpp.
 *
 * Capture. Aurora has no frame readback API, so the recorder uses two of its extension points: an encoder task
 * (aurora::gfx::push_encoder_task, public API of include/aurora/gfx.hpp) pushed right after the game's picture was put into
 * the frame, and the texture the picture is resolved into (aurora::webgpu::present_source(), an INTERNAL header,
 * lib/webgpu/gpu.hpp: this file is tied to this Aurora version, and the build fails or the recorder reports itself unavailable
 * if that changes). The task runs on Aurora's render thread between two render passes of the frame's own command encoder:
 *
 *     game thread: push_encoder_task()        seals the EFB pass (a pass break: the contents are kept), queues the task
 *     render thread, at encode time:          a compute pass reads the resolved EFB, averages it down to the recorded size (an area
 *                                             filter) and packs it as R G B bytes into a storage buffer; the buffer is copied into one
 *                                             of a few mappable "stage" buffers
 *     render thread, after submit + present:  Aurora calls the task's after-submit callback; it asks for the stage buffer to be
 *                                             mapped (MapAsync) and notes the time the frame was presented
 *     the map completes (a frame or two later, from Aurora's ProcessEvents): a collector thread copies the bytes into the ring entry
 *
 * Nothing waits for the GPU: when no stage buffer is free the frame is simply not captured (counted). The picture is the game's
 * image at the EFB, before Aurora's present blit scales and letterboxes it into the window and before the ImGui menu is drawn on
 * top, resampled to the recorded size (the present viewport size times dev.flight_scale).
 */
#include "port_flight.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_time.h>
#include <aurora/aurora.h>
#include <aurora/event.h>
#include <aurora/gfx.hpp>
#include <imgui.h>

#include "port_debug.h"
#include "port_flight_internal.hpp"
#include "port_menu.h"
#include "port_paths.h"
#include "port_settings.h"
#include "port_time.h"
#include "webgpu/gpu.hpp" /* INTERNAL (build/port-eval/aurora/lib): present_source(), g_graphicsConfig, calculate_present_viewport() */

using flight::Entry;
using flight::TickBlock;

namespace {

/* ---- settings ----------------------------------------------------------------------------------------------------------- */

const char* const k_scale_names[] = { "full", "half", "quarter", nullptr };

const PortSettingDef k_settings[] = {
    { "dev.flight_enabled", PORT_SETTING_BOOL, "Developer", "Flight recorder", 0, 0, nullptr, 0, 0, 0, 0, nullptr,
      "Keeps every frame that is presented for the last few seconds (and how the frame generation paired the matrices) in memory, so that a key press saves exactly what "
      "was on the screen. Off by default: it needs hundreds of megabytes (docs/flight-recorder.md)." },
    { "dev.flight_seconds", PORT_SETTING_INT, "Developer", "Seconds to keep", 3, 0, nullptr, 1, 20, 0, 0, nullptr,
      "How many seconds of presented frames the ring holds. At 144 frames per second a second of half-size frames is about 220 MB." },
    { "dev.flight_scale", PORT_SETTING_ENUM, "Developer", "Size of a recorded frame", 1, 0, nullptr, 0, 0, 0, 0, k_scale_names,
      "full = the size of the picture in the window, half = half of that on each side (960x540 for a 1080p window), quarter = a quarter. The frames are shrunk on the GPU." },
    { "dev.flight_key", PORT_SETTING_STRING, "Developer", "Save key", 0, 0, "F10", 0, 0, 0, 0, nullptr,
      "SDL key name that saves the recorded frames to a new folder under flight/ (in the game's folder, or below dev.screenshot_dir)." },
};

constexpr size_t kMaxRingBytes = size_t(2048) * 1024 * 1024; /* hard cap on the memory the frames take */
constexpr int kStages = 8;                                   /* read-back buffers */

struct Config {
    unsigned gen = ~0u;
    bool enabled = false;
    int seconds = 3;
    int scale = 1;
    int scancode = 0;
};

/* ---- state -------------------------------------------------------------------------------------------------------------- */

std::mutex g_mu; /* the ring, the ticks, the counters below */
Config g_cfg;
std::atomic<int> g_state{ PORT_FLIGHT_OFF };
char g_reason[160];

std::deque<Entry*> g_live;           /* oldest first */
std::vector<Entry*> g_free;          /* recycled entries of the current size */
std::vector<Entry*> g_retired;       /* entries dropped from the ring (a new frame size, the recorder switched off) that still have a capture in flight */
std::atomic<int> g_retired_n{ 0 };   /* g_retired.size(), readable without the lock */
std::atomic<bool> g_enabled{ false };/* g_cfg.enabled, for the saver thread */
uint32_t g_w = 0, g_h = 0;
size_t g_total_bytes = 0;            /* pixel memory of every entry alive (live + free + retired) */
std::deque<TickBlock> g_ticks;
uint64_t g_seq = 0;
std::atomic<Entry*> g_last{ nullptr };  /* the entry of the present in progress (for port_flight_present_end); cleared whenever the ring lets go of its entries */

std::atomic<uint64_t> g_captured{ 0 }, g_dropped_no_buffer{ 0 }, g_dropped_other{ 0 };
std::atomic<uint64_t> g_gpu_ns{ 0 }, g_gpu_n{ 0 };   /* render thread: time to record a capture */
uint64_t g_game_ns = 0, g_game_n = 0;                /* game thread: time in port_flight_present_stream_end */

char g_last_dir[520];
int g_last_frames;
char g_message[200];
std::atomic<int> g_toast_pending{ 0 };
char g_toast_text[260];

std::thread g_saver;
std::atomic<int> g_saving{ 0 };

bool g_inited;
aurora::gfx::EncoderTaskId g_task = aurora::gfx::InvalidEncoderTask;

void set_message(const char* fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(g_message, sizeof(g_message), fmt, ap);
    va_end(ap);
}

void set_unavailable(const char* why)
{
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_state.load() != PORT_FLIGHT_UNAVAILABLE) {
        snprintf(g_reason, sizeof(g_reason), "%s", why);
        printf("[flight] recorder unavailable: %s\n", why);
    }
    g_state.store(PORT_FLIGHT_UNAVAILABLE);
}

/* ---- the GPU side (render thread) ------------------------------------------------------------------------------------- */

const char* const kWgsl = R"(
struct Params {
    src_w: u32,
    src_h: u32,
    out_w: u32,
    out_h: u32,
    pad0: u32,
    pad1: u32,
    pad2: u32,
    pad3: u32,
};
@group(0) @binding(0) var src: texture_2d<f32>;
@group(0) @binding(1) var<storage, read_write> dst: array<u32>;
@group(0) @binding(2) var<uniform> p: Params;

fn area(ox: u32, oy: u32) -> vec3<u32> {
    let fx0 = f32(ox) * f32(p.src_w) / f32(p.out_w);
    let fx1 = f32(ox + 1u) * f32(p.src_w) / f32(p.out_w);
    let fy0 = f32(oy) * f32(p.src_h) / f32(p.out_h);
    let fy1 = f32(oy + 1u) * f32(p.src_h) / f32(p.out_h);
    let x0 = min(u32(floor(fx0)), p.src_w - 1u);
    let y0 = min(u32(floor(fy0)), p.src_h - 1u);
    let x1 = max(min(u32(ceil(fx1)), p.src_w), x0 + 1u);
    let y1 = max(min(u32(ceil(fy1)), p.src_h), y0 + 1u);
    let sx = max(1u, (x1 - x0 + 5u) / 6u);
    let sy = max(1u, (y1 - y0 + 5u) / 6u);
    var acc = vec3<f32>(0.0);
    var n = 0.0;
    for (var y = y0; y < y1; y = y + sy) {
        for (var x = x0; x < x1; x = x + sx) {
            acc = acc + textureLoad(src, vec2<i32>(i32(x), i32(y)), 0).rgb;
            n = n + 1.0;
        }
    }
    let c = clamp(acc / n, vec3<f32>(0.0), vec3<f32>(1.0));
    return vec3<u32>(c * 255.0 + vec3<f32>(0.5));
}

@compute @workgroup_size(8, 8, 1)
fn main(@builtin(global_invocation_id) gid: vec3<u32>) {
    let ox = gid.x * 4u;
    let oy = gid.y;
    if (ox >= p.out_w || oy >= p.out_h) {
        return;
    }
    let a = area(ox, oy);
    let b = area(ox + 1u, oy);
    let c = area(ox + 2u, oy);
    let d = area(ox + 3u, oy);
    let base = (oy * (p.out_w / 4u) + gid.x) * 3u;
    dst[base] = a.x | (a.y << 8u) | (a.z << 16u) | (b.x << 24u);
    dst[base + 1u] = b.y | (b.z << 8u) | (c.x << 16u) | (c.y << 24u);
    dst[base + 2u] = c.z | (d.x << 8u) | (d.y << 16u) | (d.z << 24u);
}
)";

struct Payload {
    Entry* e;
    uint32_t out_w, out_h;
    uint64_t seq;
};

struct Stage {
    wgpu::Buffer buf;
    uint64_t size = 0;
    std::atomic<int> state{ 0 }; /* 0 free, 1 copy recorded, 2 mapping, 3 mapped (the collector copies it) */
    Entry* e = nullptr;
};
std::array<Stage, kStages> g_stage;

/* Created on the render thread at the first capture; used only there. */
struct Gpu {
    bool tried = false;
    bool ok = false;
    wgpu::ComputePipeline pipeline;
    wgpu::BindGroupLayout bgl;
    wgpu::Buffer params;
    wgpu::Buffer storage;
    uint64_t storage_size = 0;
};
Gpu g_gpu;

/* Collector: copies mapped stage buffers into their entries. */
std::thread g_collector;
std::mutex g_cmu;
std::condition_variable g_ccv;
std::deque<int> g_cqueue; /* stage indices */
bool g_cstop;

/* Last line of defence at process exit. A std::thread that is still joinable when its destructor runs calls std::terminate
 * (abort), and an exit path that skipped port_flight_shutdown (an early return or an exit() anywhere) would leave the
 * collector, and possibly a finished saver, joinable. This object is defined after the threads, the mutex and the condition
 * variable, so its destructor runs before theirs: it stops and joins both threads while the objects they use still exist.
 * It never frees entries or GPU objects (the process is ending; port_flight_shutdown is the real teardown). */
void stop_threads_at_exit()
{
    const std::thread::id self = std::this_thread::get_id();

    if (g_saver.joinable()) {
        if (g_saver.get_id() != self) {
            g_saver.join(); /* a save in progress finishes writing its folder */
        } else {
            g_saver.detach();
        }
    }
    if (g_collector.joinable()) {
        {
            std::lock_guard<std::mutex> lk(g_cmu);
            g_cstop = true;
        }
        g_ccv.notify_all();
        if (g_collector.get_id() != self) {
            g_collector.join();
        } else {
            g_collector.detach();
        }
    }
}

struct ExitGuard {
    ~ExitGuard() { stop_threads_at_exit(); }
};
ExitGuard g_exit_guard;

void collector_main()
{
    for (;;) {
        int k;

        {
            std::unique_lock<std::mutex> lk(g_cmu);
            g_ccv.wait(lk, [] { return g_cstop || !g_cqueue.empty(); });
            if (g_cqueue.empty()) {
                return; /* stopping */
            }
            k = g_cqueue.front();
            g_cqueue.pop_front();
        }
        Stage& s = g_stage[(size_t)k];
        Entry* e = s.e;
        size_t bytes = e != nullptr ? (size_t)e->w * e->h * 3 : 0;
        const void* p = bytes != 0 ? s.buf.GetConstMappedRange(0, bytes) : nullptr;

        if (p != nullptr && e->px != nullptr) {
            memcpy(e->px, p, bytes);
            e->state.store(flight::ES_READY, std::memory_order_release);
        } else if (e != nullptr) {
            e->failure = "the mapped range was not available";
            e->state.store(flight::ES_FAILED, std::memory_order_release);
        }
        s.buf.Unmap();
        s.e = nullptr;
        s.state.store(0, std::memory_order_release);
        if (e != nullptr) {
            e->inflight.store(0, std::memory_order_release); /* the last access to the entry */
        }
    }
}

std::atomic<bool> g_gpu_retry{ false }; /* set when the recorder is switched on again: the next capture tries to create the GPU part again */

bool ensure_gpu(const wgpu::Device& dev)
{
    if (g_gpu.tried && !g_gpu_retry.exchange(false)) {
        return g_gpu.ok;
    }
    g_gpu.tried = true;
    const char* test_fail = getenv("PORT_FLIGHT_TEST_FAIL");

    if (test_fail != nullptr && test_fail[0] != '\0') { /* test hook: a device that cannot do it */
        set_unavailable("test: the GPU part was forced to fail (PORT_FLIGHT_TEST_FAIL)");
        return false;
    }
    wgpu::Limits limits{};
    dev.GetLimits(&limits);
    if (limits.maxStorageBuffersPerShaderStage < 1 || limits.maxStorageBufferBindingSize < 4u * 1024 * 1024) {
        set_unavailable("the device has no usable storage buffers");
        return false;
    }
    const wgpu::ShaderSourceWGSL wgsl{ wgpu::ShaderSourceWGSL::Init{ .code = kWgsl } };
    const wgpu::ShaderModuleDescriptor md{ .nextInChain = &wgsl, .label = "Flight recorder shader" };
    wgpu::ShaderModule module = dev.CreateShaderModule(&md);
    const std::array entries{
        wgpu::BindGroupLayoutEntry{
            .binding = 0,
            .visibility = wgpu::ShaderStage::Compute,
            .texture = wgpu::TextureBindingLayout{ .sampleType = wgpu::TextureSampleType::Float, .viewDimension = wgpu::TextureViewDimension::e2D },
        },
        wgpu::BindGroupLayoutEntry{
            .binding = 1,
            .visibility = wgpu::ShaderStage::Compute,
            .buffer = wgpu::BufferBindingLayout{ .type = wgpu::BufferBindingType::Storage },
        },
        wgpu::BindGroupLayoutEntry{
            .binding = 2,
            .visibility = wgpu::ShaderStage::Compute,
            .buffer = wgpu::BufferBindingLayout{ .type = wgpu::BufferBindingType::Uniform },
        },
    };
    const wgpu::BindGroupLayoutDescriptor bgld{ .label = "Flight recorder layout", .entryCount = entries.size(), .entries = entries.data() };
    g_gpu.bgl = dev.CreateBindGroupLayout(&bgld);
    const wgpu::PipelineLayoutDescriptor pld{ .bindGroupLayoutCount = 1, .bindGroupLayouts = &g_gpu.bgl };
    wgpu::PipelineLayout layout = dev.CreatePipelineLayout(&pld);
    const wgpu::ComputePipelineDescriptor cpd{
        .label = "Flight recorder pipeline",
        .layout = layout,
        .compute = wgpu::ComputeState{ .module = module, .entryPoint = "main" },
    };
    g_gpu.pipeline = dev.CreateComputePipeline(&cpd);
    const wgpu::BufferDescriptor pbd{ .label = "Flight recorder params", .usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::Uniform, .size = 32 };
    g_gpu.params = dev.CreateBuffer(&pbd);
    if (!g_gpu.pipeline || !g_gpu.params) {
        set_unavailable("the capture pipeline could not be created");
        return false;
    }
    g_gpu.ok = true;
    return true;
}

bool ensure_storage(const wgpu::Device& dev, uint64_t bytes)
{
    if (g_gpu.storage && g_gpu.storage_size >= bytes) {
        return true;
    }
    const wgpu::BufferDescriptor bd{ .label = "Flight recorder storage", .usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc, .size = bytes };
    g_gpu.storage = dev.CreateBuffer(&bd);
    g_gpu.storage_size = g_gpu.storage ? bytes : 0;
    return (bool)g_gpu.storage;
}

int acquire_stage(const wgpu::Device& dev, uint64_t bytes)
{
    for (int k = 0; k < kStages; k++) {
        Stage& s = g_stage[(size_t)k];
        int expect = 0;

        if (!s.state.compare_exchange_strong(expect, 1, std::memory_order_acq_rel)) {
            continue;
        }
        if (!s.buf || s.size != bytes) {
            const wgpu::BufferDescriptor bd{ .label = "Flight recorder stage", .usage = wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst, .size = bytes };
            s.buf = dev.CreateBuffer(&bd);
            s.size = s.buf ? bytes : 0;
        }
        if (!s.buf) {
            s.state.store(0, std::memory_order_release);
            return -1;
        }
        return k;
    }
    return -1;
}

void fail_entry(Entry* e, const char* why)
{
    e->failure = why;
    e->state.store(flight::ES_FAILED, std::memory_order_release);
}

/* Render thread, at encode time: between the sealed EFB pass and its continuation. */
void task_cb(const aurora::gfx::EncoderTaskContext& ctx, const wgpu::CommandEncoder& cmd, const void* payload, size_t size, void*)
{
    Payload pl;
    uint64_t t0 = port_clock_ns();

    if (size != sizeof(pl)) {
        return;
    }
    memcpy(&pl, payload, sizeof(pl));
    Entry* e = pl.e;
    const auto& src = aurora::webgpu::present_source();
    const uint64_t bytes = (uint64_t)pl.out_w * pl.out_h * 3;

    e->stage.store(-1);
    if (!ensure_gpu(ctx.device)) {
        fail_entry(e, "the GPU part is unavailable");
        return;
    }
    if (!src.texture || !src.view || src.size.width == 0 || src.size.height == 0) {
        g_dropped_other++;
        fail_entry(e, "no picture to read");
        return;
    }
    if (!ensure_storage(ctx.device, bytes)) {
        g_dropped_other++;
        fail_entry(e, "the storage buffer could not be created");
        return;
    }
    int k = acquire_stage(ctx.device, bytes);
    if (k < 0) {
        g_dropped_no_buffer++;
        fail_entry(e, "no read-back buffer was free");
        return;
    }
    const uint32_t params[8] = { src.size.width, src.size.height, pl.out_w, pl.out_h, 0, 0, 0, 0 };
    ctx.queue.WriteBuffer(g_gpu.params, 0, params, sizeof(params));
    const std::array entries{
        wgpu::BindGroupEntry{ .binding = 0, .textureView = src.view },
        wgpu::BindGroupEntry{ .binding = 1, .buffer = g_gpu.storage, .size = bytes },
        wgpu::BindGroupEntry{ .binding = 2, .buffer = g_gpu.params, .size = sizeof(params) },
    };
    const wgpu::BindGroupDescriptor bgd{ .label = "Flight recorder bind group", .layout = g_gpu.bgl, .entryCount = entries.size(), .entries = entries.data() };
    wgpu::BindGroup bg = ctx.device.CreateBindGroup(&bgd);
    const wgpu::ComputePassDescriptor cpd{ .label = "Flight recorder pass" };
    const wgpu::ComputePassEncoder pass = cmd.BeginComputePass(&cpd);
    pass.SetPipeline(g_gpu.pipeline);
    pass.SetBindGroup(0, bg);
    pass.DispatchWorkgroups(((pl.out_w / 4) + 7) / 8, (pl.out_h + 7) / 8);
    pass.End();
    cmd.CopyBufferToBuffer(g_gpu.storage, 0, g_stage[(size_t)k].buf, 0, bytes);
    g_stage[(size_t)k].e = e;
    e->stage.store(k);
    g_captured++;
    g_gpu_ns += port_clock_ns() - t0;
    g_gpu_n++;
}

/* Render thread, after the frame was submitted and presented. */
void after_cb(const aurora::gfx::EncoderTaskCompletionContext&, const void* payload, size_t size, void*)
{
    Payload pl;

    if (size != sizeof(pl)) {
        return;
    }
    memcpy(&pl, payload, sizeof(pl));
    Entry* e = pl.e;
    int k = e->stage.load();

    e->gpu_done_ns.store(port_clock_ns());
    if (k < 0) {
        e->inflight.store(0, std::memory_order_release); /* no read-back was started: nothing else will touch the entry */
        return;
    }
    Stage& s = g_stage[(size_t)k];
    const uint64_t bytes = (uint64_t)pl.out_w * pl.out_h * 3;

    s.state.store(2, std::memory_order_release);
    s.buf.MapAsync(wgpu::MapMode::Read, 0, bytes, wgpu::CallbackMode::AllowSpontaneous,
                   [k, e](wgpu::MapAsyncStatus status, wgpu::StringView) {
                       Stage& st = g_stage[(size_t)k];

                       if (status != wgpu::MapAsyncStatus::Success) {
                           fail_entry(e, "the read-back mapping failed");
                           st.e = nullptr;
                           st.state.store(0, std::memory_order_release);
                           e->inflight.store(0, std::memory_order_release); /* the last access to the entry */
                           return;
                       }
                       st.state.store(3, std::memory_order_release);
                       {
                           std::lock_guard<std::mutex> lk(g_cmu);
                           g_cqueue.push_back(k);
                       }
                       g_ccv.notify_one();
                   });
}

/* ---- the ring (game thread) ------------------------------------------------------------------------------------------- */

void destroy_entry(Entry* e)
{
    free(e->px);
    delete e;
}

/* Entries of an old size, or all of them when the recorder is switched off, go; those with a capture in flight wait in g_retired
 * until the last step of the capture is done with them (an entry the GPU side or the collector may still write to is never freed).
 * Call with g_mu held. */
void reset_ring_locked(uint32_t w, uint32_t h)
{
    auto retire = [](Entry* e) {
        if (e->inflight.load(std::memory_order_acquire) != 0) {
            g_retired.push_back(e);
        } else {
            g_total_bytes -= (size_t)e->w * e->h * 3;
            destroy_entry(e);
        }
    };

    g_last = nullptr;
    for (Entry* e : g_live) {
        retire(e);
    }
    g_live.clear();
    for (Entry* e : g_free) {
        retire(e);
    }
    g_free.clear();
    g_retired_n.store((int)g_retired.size());
    g_w = w;
    g_h = h;
}

void sweep_retired_locked()
{
    for (size_t i = 0; i < g_retired.size();) {
        Entry* e = g_retired[i];

        if (e->inflight.load(std::memory_order_acquire) == 0) {
            g_total_bytes -= (size_t)e->w * e->h * 3;
            destroy_entry(e);
            g_retired[i] = g_retired.back();
            g_retired.pop_back();
        } else {
            i++;
        }
    }
    g_retired_n.store((int)g_retired.size());
}

/* Gives out a recycled or new entry for a frame of w x h, dropping the entries older than the horizon. Returns nullptr when the
 * ring is at its memory cap with nothing it may recycle. `now` is the host clock. */
Entry* claim_locked(uint32_t w, uint32_t h, uint64_t now)
{
    const size_t bytes = (size_t)w * h * 3;
    const uint64_t horizon = (uint64_t)g_cfg.seconds * 1000000000ull;

    if (w != g_w || h != g_h) {
        reset_ring_locked(w, h);
    }
    sweep_retired_locked();
    while (!g_live.empty()) {
        Entry* f = g_live.front();
        bool old = now - f->t_start_ns > horizon;
        bool over = g_free.empty() && g_total_bytes + bytes > kMaxRingBytes;

        if (f->inflight.load(std::memory_order_acquire) != 0) {
            break; /* a capture of this frame is still in flight: the entry stays where it is */
        }
        if (!old && !over) {
            break;
        }
        g_live.pop_front();
        g_free.push_back(f);
    }
    Entry* e;

    e = nullptr;
    for (size_t i = g_free.size(); i-- > 0;) { /* a recycled entry must have no capture in flight */
        if (g_free[i]->inflight.load(std::memory_order_acquire) == 0) {
            e = g_free[i];
            g_free.erase(g_free.begin() + (std::ptrdiff_t)i);
            break;
        }
    }
    if (e == nullptr) {
        if (g_total_bytes + bytes > kMaxRingBytes) {
            return nullptr;
        }
        e = new Entry;
        e->px = (uint8_t*)malloc(bytes);
        if (e->px == nullptr) {
            delete e;
            return nullptr;
        }
        e->w = w;
        e->h = h;
        g_total_bytes += bytes;
    }
    e->state.store(flight::ES_PENDING);
    e->stage.store(-1);
    e->failure = nullptr;
    e->gpu_done_ns.store(0);
    e->total_ns = 0;
    g_live.push_back(e);
    return e;
}

void trim_ticks_locked()
{
    /* keep the ticks the oldest frame in the ring belongs to, and the one before it (it is the other half of every pair) */
    uint32_t oldest = g_live.empty() ? UINT32_MAX : g_live.front()->tick;
    size_t cap = (size_t)g_cfg.seconds * 40 + 16;

    while (g_ticks.size() > cap || (g_ticks.size() > 2 && oldest != UINT32_MAX && g_ticks[1].t.tick < oldest)) {
        g_ticks.pop_front();
    }
}

void clear_locked()
{
    g_last = nullptr;
    for (Entry* e : g_live) {
        g_free.push_back(e);
    }
    g_live.clear();
    g_ticks.clear();
}

/* ---- settings refresh and the hotkey ---------------------------------------------------------------------------------- */

void refresh_cfg()
{
    unsigned gen = port_settings_generation();

    if (gen == g_cfg.gen) {
        return;
    }
    bool was = g_cfg.enabled;

    g_cfg.gen = gen;
    g_cfg.enabled = port_settings_get_int("dev.flight_enabled") != 0;
    g_enabled.store(g_cfg.enabled);
    g_cfg.seconds = port_settings_get_int("dev.flight_seconds");
    g_cfg.scale = port_settings_get_int("dev.flight_scale");
    {
        const char* name = port_settings_get_string("dev.flight_key");

        g_cfg.scancode = (name != nullptr && name[0] != '\0') ? (int)SDL_GetScancodeFromName(name) : 0;
    }
    if (g_cfg.enabled && !was && g_state.load() != PORT_FLIGHT_SAVING) {
        g_gpu_retry.store(true);
        g_state.store(PORT_FLIGHT_RECORDING);
        printf("[flight] recorder on: %d s, %s frames, save key %s\n", g_cfg.seconds, k_scale_names[g_cfg.scale], port_settings_get_string("dev.flight_key"));
    } else if (!g_cfg.enabled && was && g_state.load() != PORT_FLIGHT_SAVING) {
        std::lock_guard<std::mutex> lk(g_mu);
        clear_locked();
        reset_ring_locked(0, 0);
        g_state.store(PORT_FLIGHT_OFF);
        printf("[flight] recorder off\n");
    }
}

void toast_now(const char* text)
{
    port_menu_toast(text);
}

void poll_toast()
{
    if (g_toast_pending.exchange(0) != 0) {
        char text[260];

        {
            std::lock_guard<std::mutex> lk(g_mu);
            snprintf(text, sizeof(text), "%s", g_toast_text);
        }
        toast_now(text);
    }
}

std::string base_dir()
{
    const char* dir = port_settings_get_string("dev.screenshot_dir");

    if (dir != nullptr && dir[0] != '\0') {
        std::string d = dir;

        if (d.back() != '/' && d.back() != '\\') {
            d += '/';
        }
        return d;
    }
    return port_paths_files_root(); /* the game's folder, or the per-user folder when the game's files are there (port_paths.h) */
}

std::string stamp()
{
    SDL_DateTime dt;
    SDL_Time t = 0;
    char buf[64];

    SDL_GetCurrentTime(&t);
    SDL_TimeToDateTime(t, &dt, true);
    snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d", dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
    return buf;
}

void saver_main(std::shared_ptr<flight::SaveJob> job)
{
    flight::SaveResult r = flight::write_recording(*job);

    {
        std::lock_guard<std::mutex> lk(g_mu);
        snprintf(g_last_dir, sizeof(g_last_dir), "%s", job->dir.c_str());
        g_last_frames = r.frames_written;
        set_message("%s", r.message.c_str());
        snprintf(g_toast_text, sizeof(g_toast_text), "%s", r.message.c_str());
        /* the frames go back to the pool; recording starts again */
        for (Entry* e : job->frames) {
            g_free.push_back(e);
        }
        g_live.clear();
        g_ticks.clear();
        if (g_state.load() == PORT_FLIGHT_SAVING) {
            const bool on = g_enabled.load();

            g_state.store(on ? PORT_FLIGHT_RECORDING : PORT_FLIGHT_OFF);
            if (!on) { /* switched off while the files were written: refresh_cfg left the ring alone, release it now */
                clear_locked();
                reset_ring_locked(0, 0);
            }
        }
    }
    printf("[flight] %s\n", r.message.c_str());
    g_toast_pending.store(1);
    g_saving.store(0);
}

} // namespace

/* ============================================================================================================== */
/* C API                                                                                                           */
/* ============================================================================================================== */

extern "C" void port_flight_define_settings(void)
{
    for (const PortSettingDef& d : k_settings) {
        port_settings_define(&d);
    }
}

extern "C" void port_gpu_log_info(void); /* port_gpu_info.cpp */

extern "C" void port_flight_init(void)
{
    if (g_inited) {
        return;
    }
    g_inited = true;
    port_gpu_log_info(); /* the first port code after aurora_initialize that has Aurora's internals at hand: backend, HLSL compiler */
    const aurora::gfx::EncoderTaskDescriptor d{ .label = "Flight recorder", .callback = task_cb, .userdata = nullptr, .afterSubmit = after_cb };

    g_task = aurora::gfx::register_encoder_task_type(d);
    if (g_task == aurora::gfx::InvalidEncoderTask) {
        set_unavailable("Aurora refused the encoder task");
    }
    g_cstop = false;
    g_collector = std::thread(collector_main);
    refresh_cfg();
}

namespace {

/* Entries (in the ring, the free list or retired) with a capture in flight. Call with g_mu held. */
int count_inflight_locked()
{
    int n = 0;

    for (const Entry* e : g_live) {
        n += e->inflight.load(std::memory_order_acquire) != 0;
    }
    for (const Entry* e : g_free) {
        n += e->inflight.load(std::memory_order_acquire) != 0;
    }
    for (const Entry* e : g_retired) {
        n += e->inflight.load(std::memory_order_acquire) != 0;
    }
    return n;
}

/* Waits (up to `timeout_ms`) until no capture is in flight, driving the GPU instance's events so that the pending read-back mappings
 * complete; the collector thread keeps running meanwhile. Returns true when everything is done. */
bool drain_captures(int timeout_ms)
{
    const uint64_t t0 = port_clock_ns();

    for (;;) {
        int n;

        {
            std::lock_guard<std::mutex> lk(g_mu);
            n = count_inflight_locked();
        }
        if (n == 0) {
            return true;
        }
        if (port_clock_ns() - t0 > (uint64_t)timeout_ms * 1000000ull) {
            return false;
        }
        if (aurora::webgpu::g_instance) {
            aurora::webgpu::g_instance.ProcessEvents();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

} // namespace

/* Teardown (docs/flight-recorder.md, "Teardown"). Nothing that the render thread, a map callback or the collector can still write to
 * is freed: the order is (1) no new captures, (2) the render thread has run every queued task and after-submit callback (synchronize),
 * (3) every read-back has completed or failed and the collector has copied it (drain), (4) the collector is stopped and joined, and
 * only then (5) the ring, the read-back buffers and the GPU objects are released. If a capture still has not finished after the wait
 * (a lost device), the entries and buffers are leaked on purpose instead: the process is about to exit. */
extern "C" void port_flight_shutdown(void)
{
    if (!g_inited) {
        return;
    }
    g_inited = false; /* port_flight_present_stream_end and the key handler stop queueing captures */
    if (g_saver.joinable()) {
        g_saver.join();
    }
    g_state.store(PORT_FLIGHT_OFF);
    g_cfg = Config{}; /* a later port_flight_init reads the settings afresh and starts recording again if the setting is on */
    g_enabled.store(false);
    aurora::gfx::synchronize(); /* the render thread has run every queued task and callback */
    const bool clean = drain_captures(3000);

    {
        std::lock_guard<std::mutex> lk(g_cmu);
        g_cstop = true;
    }
    g_ccv.notify_all();
    if (g_collector.joinable()) {
        g_collector.join();
    }
    if (g_task != aurora::gfx::InvalidEncoderTask) {
        aurora::gfx::unregister_encoder_task_type(g_task);
        g_task = aurora::gfx::InvalidEncoderTask;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    clear_locked();
    reset_ring_locked(0, 0);
    if (!clean) {
        printf("[flight] shutdown: %d capture(s) never completed; their memory is left to the process exit\n", count_inflight_locked());
        return;
    }
    for (Entry* e : g_free) {
        destroy_entry(e);
    }
    g_free.clear();
    for (Entry* e : g_retired) {
        destroy_entry(e);
    }
    g_retired.clear();
    g_retired_n.store(0);
    g_total_bytes = 0;
    for (Stage& s : g_stage) {
        s.buf = nullptr;
        s.size = 0;
    }
    g_gpu = Gpu{};
    {
        std::lock_guard<std::mutex> ck(g_cmu); /* a fresh start for port_flight_init (the self test restarts the recorder) */
        g_cqueue.clear();
    }
}

extern "C" int port_flight_wants_meta(void)
{
    refresh_cfg();
    return g_state.load() == PORT_FLIGHT_RECORDING;
}

extern "C" void port_flight_tick(const PortFlightTick* tick, const PortFlightMat* mats)
{
    if (g_state.load() != PORT_FLIGHT_RECORDING) {
        return;
    }
    TickBlock tb;

    tb.t = *tick;
    tb.mats.assign(mats, mats + tick->nmats);
    std::lock_guard<std::mutex> lk(g_mu);
    g_ticks.push_back(std::move(tb));
    trim_ticks_locked();
}

extern "C" int port_flight_present_stream_end(const PortFlightPresent* p)
{
    uint64_t t0;

    if (!g_inited) {
        return 0;
    }
    refresh_cfg();
    poll_toast();
    if (g_state.load() != PORT_FLIGHT_RECORDING) {
        g_last = nullptr;
        if (g_retired_n.load() != 0) { /* the recorder was switched off with captures in flight: free their entries as they finish */
            std::lock_guard<std::mutex> lk(g_mu);
            sweep_retired_locked();
        }
        return 0;
    }
    t0 = port_clock_ns();
    const auto& src = aurora::webgpu::present_source();

    if (!src.texture || src.size.width == 0) {
        g_dropped_other++;
        g_last = nullptr;
        return 0;
    }
    if (src.format != wgpu::TextureFormat::BGRA8Unorm && src.format != wgpu::TextureFormat::RGBA8Unorm) {
        set_unavailable("the picture is not an 8-bit RGBA or BGRA texture");
        g_last = nullptr;
        return 0;
    }
    const auto& cfg = aurora::webgpu::g_graphicsConfig.surfaceConfiguration;
    const aurora::webgpu::Viewport vp = aurora::webgpu::calculate_present_viewport(cfg.width, cfg.height, src.size.width, src.size.height);
    const float f = g_cfg.scale == 0 ? 1.0f : (g_cfg.scale == 1 ? 0.5f : 0.25f);
    uint32_t ow = (uint32_t)((float)vp.width * f + 0.5f);
    uint32_t oh = (uint32_t)((float)vp.height * f + 0.5f);

    ow = std::max(4u, ow & ~3u);
    oh = std::max(2u, oh);
    Entry* e;
    uint64_t seq;

    {
        std::lock_guard<std::mutex> lk(g_mu);
        e = claim_locked(ow, oh, p->t_start_ns);
        seq = ++g_seq;
        if (e != nullptr) {
            e->inflight.store(1, std::memory_order_release); /* from here until the last step of the capture, nobody may recycle or free it */
            g_last = e;
            e->seq = seq;
            e->tick = p->tick;
            e->index_in_tick = p->index_in_tick;
            e->alpha = p->alpha;
            e->interpolated = p->interpolated;
            e->path = p->path;
            e->t_start_ns = p->t_start_ns;
            e->begin_wait_ns = p->begin_wait_ns;
            e->t_queued_ns = t0;
        }
        trim_ticks_locked();
    }
    if (e == nullptr) {
        g_dropped_other++;
        g_last = nullptr;
        return 0;
    }
    Payload pl{ e, ow, oh, seq };

    if (!aurora::gfx::push_encoder_task(g_task, &pl, sizeof(pl))) {
        fail_entry(e, "Aurora could not queue the capture (no open render pass)");
        e->inflight.store(0, std::memory_order_release); /* no task was queued: nothing will touch the entry */
        g_dropped_other++;
        return 0;
    }
    g_game_ns += port_clock_ns() - t0;
    g_game_n++;
    return 1;
}

extern "C" void port_flight_present_end(uint64_t total_ns)
{
    if (g_last.load() != nullptr) {
        std::lock_guard<std::mutex> lk(g_mu); /* g_last is cleared whenever the ring lets go of its entries */
        Entry* last = g_last.load();

        if (last != nullptr) {
            last->total_ns = total_ns;
            g_last = nullptr;
        }
    }
}

extern "C" void port_flight_status(PortFlightStatus* out)
{
    memset(out, 0, sizeof(*out));
    out->state = (PortFlightState)g_state.load();
    std::lock_guard<std::mutex> lk(g_mu);
    out->frames = (int)g_live.size();
    for (const Entry* e : g_live) {
        out->frames_ready += e->state.load() == flight::ES_READY;
    }
    if (g_live.size() >= 2) {
        out->seconds = (double)(g_live.back()->t_start_ns - g_live.front()->t_start_ns) * 1e-9;
    }
    out->ring_mb = (double)g_total_bytes / (1024.0 * 1024.0);
    out->width = (int)g_w;
    out->height = (int)g_h;
    out->captured = g_captured.load();
    out->dropped_no_buffer = g_dropped_no_buffer.load();
    out->dropped_other = g_dropped_other.load();
    out->gpu_ms = g_gpu_n != 0 ? (double)g_gpu_ns.load() / (double)g_gpu_n.load() * 1e-6 : 0.0;
    out->game_ms = g_game_n != 0 ? (double)g_game_ns / (double)g_game_n * 1e-6 : 0.0;
    out->ticks = (int)g_ticks.size();
    snprintf(out->reason, sizeof(out->reason), "%s", g_reason);
    snprintf(out->last_dir, sizeof(out->last_dir), "%s", g_last_dir);
    out->last_frames = g_last_frames;
    snprintf(out->message, sizeof(out->message), "%s", g_message);
}

extern "C" void port_flight_clear(void)
{
    if (g_state.load() == PORT_FLIGHT_SAVING) {
        return;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    clear_locked();
}

extern "C" int port_flight_save_now(void)
{
    if (!g_inited || g_saving.load() != 0) {
        return 0;
    }
    refresh_cfg();
    if (g_saver.joinable()) {
        g_saver.join();
    }
    int st = g_state.load();

    if (st == PORT_FLIGHT_OFF) {
        toast_now("The flight recorder is off: turn it on in Settings > Developer first");
        return 0;
    }
    if (st == PORT_FLIGHT_UNAVAILABLE) {
        char text[260];

        snprintf(text, sizeof(text), "The flight recorder is unavailable: %s", g_reason);
        toast_now(text);
        return 0;
    }
    auto job = std::make_shared<flight::SaveJob>();
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_live.empty()) {
            toast_now("The flight recorder has no frames yet");
            return 0;
        }
        job->frames.assign(g_live.begin(), g_live.end());
        job->ticks.assign(g_ticks.begin(), g_ticks.end());
        job->captured = g_captured.load();
        job->dropped_no_buffer = g_dropped_no_buffer.load();
        job->dropped_other = g_dropped_other.load();
        job->game_ms = g_game_n != 0 ? (double)g_game_ns / (double)g_game_n * 1e-6 : 0.0;
        job->gpu_ms = g_gpu_n != 0 ? (double)g_gpu_ns.load() / (double)g_gpu_n.load() * 1e-6 : 0.0;
        g_state.store(PORT_FLIGHT_SAVING);
        g_saving.store(1);
    }
    job->dir = base_dir() + "flight/" + stamp();
    for (int i = 0; i < port_settings_count(); i++) {
        const PortSettingDef* d = port_settings_def_at(i);

        if (strncmp(d->key, "graphics.", 9) == 0 || strncmp(d->key, "display.", 8) == 0 || strncmp(d->key, "dev.", 4) == 0 ||
            strncmp(d->key, "effects.", 8) == 0 || strcmp(d->key, "audio.mute") == 0) {
            const char* v = d->kind == PORT_SETTING_STRING ? port_settings_get_string(d->key)
                            : d->kind == PORT_SETTING_ENUM ? port_settings_get_enum_name(d->key)
                                                           : nullptr;
            char num[64];

            if (v == nullptr) {
                if (d->kind == PORT_SETTING_FLOAT) {
                    snprintf(num, sizeof(num), "%g", (double)port_settings_get_float(d->key));
                } else {
                    snprintf(num, sizeof(num), "%d", port_settings_get_int(d->key));
                }
                v = num;
            }
            job->settings.emplace_back(d->key, v);
        }
    }
    {
        char note[600];
        PortFlightStatus st2;

        port_flight_status(&st2);
        snprintf(note, sizeof(note), "recorder: %d s, %s frames of %dx%d, key %s; ring %.0f MB for %d frames; captured %llu, dropped (no read-back buffer) %llu, other %llu\n",
                 g_cfg.seconds, k_scale_names[g_cfg.scale], st2.width, st2.height, port_settings_get_string("dev.flight_key"), st2.ring_mb, st2.frames,
                 (unsigned long long)st2.captured, (unsigned long long)st2.dropped_no_buffer, (unsigned long long)st2.dropped_other);
        job->recorder_note = note;
    }
    {
        char text[300];

        snprintf(text, sizeof(text), "Saving %d frames to %s ...", (int)job->frames.size(), job->dir.c_str());
        toast_now(text);
    }
    g_saver = std::thread(saver_main, job);
    return 1;
}

extern "C" void port_flight_handle_event(const struct AuroraEvent* event)
{
    if (!g_inited || event->type != AURORA_SDL_EVENT || event->sdl.type != SDL_EVENT_KEY_DOWN || event->sdl.key.repeat) {
        return;
    }
    refresh_cfg();
    if (g_cfg.scancode == 0 || (int)event->sdl.key.scancode != g_cfg.scancode) {
        return;
    }
    if (!port_developer_mode()) {
        return; /* a developer hotkey: only with --developer (release blocker R13); the recorder itself follows dev.flight_enabled */
    }
    if (port_menu_capturing()) {
        return; /* a rebind is waiting for this key */
    }
    if (ImGui::GetCurrentContext() != nullptr && ImGui::GetIO().WantTextInput) {
        return;
    }
    port_flight_save_now();
}

extern "C" int port_flight_test_peek(int index, uint32_t* tick, int32_t* idx_in_tick, float* alpha, int* w, int* h, const uint8_t** px)
{
    std::lock_guard<std::mutex> lk(g_mu);

    if (index < 0 || index >= (int)g_live.size()) {
        return -1;
    }
    const Entry* e = g_live[(size_t)index];

    *tick = e->tick;
    *idx_in_tick = e->index_in_tick;
    *alpha = e->alpha;
    *w = (int)e->w;
    *h = (int)e->h;
    *px = e->px;
    return e->state.load() == flight::ES_READY ? 1 : 0;
}

extern "C" int port_flight_test_exit_guard(void)
{
    if (!g_inited) {
        return 0;
    }
    const bool running = g_collector.joinable();

    stop_threads_at_exit(); /* what the guard does when the process exits without port_flight_shutdown */
    const bool stopped = !g_collector.joinable() && !g_saver.joinable();

    port_flight_shutdown(); /* finds the collector already joined */
    port_flight_init();     /* back to normal: a new collector */
    return running && stopped && g_collector.joinable() ? 1 : 0;
}

extern "C" void port_flight_test_counts(int* live, int* free_list, int* retired, int* inflight, double* total_mb)
{
    std::lock_guard<std::mutex> lk(g_mu);

    *live = (int)g_live.size();
    *free_list = (int)g_free.size();
    *retired = (int)g_retired.size();
    *inflight = count_inflight_locked();
    *total_mb = (double)g_total_bytes / (1024.0 * 1024.0);
}

/* ---- self test: the ring without a GPU ---------------------------------------------------------------------------------- */

extern "C" int port_flight_selftest_ring(const char* dir, char* err, int errlen)
{
    int fails = 0;
    auto fail = [&](const char* what) {
        if (fails++ == 0) {
            snprintf(err, (size_t)errlen, "%s", what);
        }
    };
    const uint32_t w = 64, h = 36;
    const uint64_t ms = 1000000ull;

    err[0] = '\0';
    {
        std::lock_guard<std::mutex> lk(g_mu);
        clear_locked();
        reset_ring_locked(0, 0);
        g_cfg.seconds = 1;
    }
    /* 200 frames, 5 ms apart: 1 s of ring keeps the last 200 */
    for (int i = 0; i < 300; i++) {
        std::lock_guard<std::mutex> lk(g_mu);
        Entry* e = claim_locked(w, h, (uint64_t)i * 5 * ms);

        if (e == nullptr) {
            fail("the ring refused a frame");
            break;
        }
        e->seq = (uint64_t)i + 1;
        e->tick = (uint32_t)(i / 5);
        e->index_in_tick = i % 5;
        e->alpha = (float)(i % 5) / 5.0f;
        e->interpolated = 1;
        e->path = 1;
        e->t_start_ns = (uint64_t)i * 5 * ms;
        for (uint32_t y = 0; y < h; y++) {
            for (uint32_t x = 0; x < w; x++) {
                uint8_t* px = e->px + ((size_t)y * w + x) * 3;

                px[0] = (uint8_t)(x * 4 + (uint32_t)i);
                px[1] = (uint8_t)(y * 7);
                px[2] = (uint8_t)i;
            }
        }
        e->state.store(flight::ES_READY);
        if (i % 5 == 0) {
            TickBlock tb;

            memset(&tb.t, 0, sizeof(tb.t));
            tb.t.tick = (uint32_t)(i / 5);
            tb.t.nmats = 2;
            tb.t.flags = PORT_FLIGHT_TF_INTERP | PORT_FLIGHT_TF_WALKED;
            tb.mats.resize(2);
            memset(tb.mats.data(), 0, 2 * sizeof(PortFlightMat));
            for (int m = 0; m < 2; m++) {
                tb.mats[(size_t)m].order = (uint32_t)m;
                tb.mats[(size_t)m].ctx = 0xABCD0000u + (uint32_t)m;
                tb.mats[(size_t)m].kind = PORT_FLIGHT_MAT_POS;
                tb.mats[(size_t)m].nwords = 12;
                tb.mats[(size_t)m].status = PORT_FLIGHT_ST_SLERP;
                tb.mats[(size_t)m].pair = m;
                tb.mats[(size_t)m].v[3] = (float)i + (float)m;
                tb.mats[(size_t)m].a[3] = (float)i - 5.0f + (float)m;
            }
            g_ticks.push_back(std::move(tb));
            trim_ticks_locked();
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_live.size() < 195 || g_live.size() > 205) {
            fail("the ring did not hold about one second of frames");
        }
        if (g_live.front()->tick + 1 < 59 - 41) {
            fail("the ring kept frames older than the horizon");
        }
        if (g_total_bytes > (size_t)230 * w * h * 3) {
            fail("the ring grew past what one second needs (frames were not recycled)");
        }
        if (g_ticks.size() < 40 || g_ticks.size() > 46) {
            fail("the tick data was not trimmed with the frames");
        }
    }
    /* a save */
    flight::SaveJob job;

    {
        std::lock_guard<std::mutex> lk(g_mu);
        job.frames.assign(g_live.begin(), g_live.end());
        job.ticks.assign(g_ticks.begin(), g_ticks.end());
    }
    job.dir = dir;
    job.settings.emplace_back("graphics.fps", "144");
    job.recorder_note = "recorder: self test\n";
    flight::SaveResult r = flight::write_recording(job);

    if (!r.ok || r.frames_written != (int)job.frames.size()) {
        fail("the writer did not write every frame");
    }
    /* a frame without pixels is listed but not written */
    {
        std::lock_guard<std::mutex> lk(g_mu);
        job.frames.front()->state.store(flight::ES_FAILED);
    }
    {
        flight::SaveJob job2;

        job2.frames = { job.frames.front(), job.frames.back() };
        job2.dir = std::string(dir) + "_b";
        flight::SaveResult r2 = flight::write_recording(job2);

        if (!r2.ok || r2.frames_written != 1 || r2.frames_without_pixels != 1) {
            fail("a frame without pixels was not handled");
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        clear_locked();
        reset_ring_locked(0, 0);
        for (Entry* e : g_free) {
            destroy_entry(e);
        }
        g_free.clear();
        g_total_bytes = 0;
        g_cfg.gen = ~0u; /* re-read the settings at the next use */
    }
    return fails;
}
