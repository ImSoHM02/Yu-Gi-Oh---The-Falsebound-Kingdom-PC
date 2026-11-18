/*
 * Host services of the sound driver: its DVD reads, its ARAM transfers, and the completions of both.
 *
 * What the driver (src/sound) does on the console, and what the port does instead:
 *
 *   - It starts file reads with DVDReadAsyncPrio and gets a callback from the DVD interrupt. Aurora's own
 *     DVDReadAsyncPrio completes on Aurora's disc worker thread, where driver code must not run. The decomp
 *     sound units are compiled with DVDReadAsyncPrio renamed to port_snd_DVDReadAsyncPrio (CMakeLists.txt):
 *     the read is done at once through DVDReadPrio on the main thread (it waits for the worker, as the game's
 *     own loader does in dvd_host.c), and the callback is queued and delivered by the next AX frame.
 *   - It sends data to ARAM with ARQPostRequest and gets a callback when the DMA is done. Same treatment
 *     (include/dolphin/ar.h turns the call into port_ARQPostRequest): the copy happens at once into the
 *     ARAM buffer Aurora owns, the callback is queued.
 *   - Byte order. The pack headers and the bank and stream headers come from the disc big-endian and the driver
 *     reads their fields as host integers. Each one is converted once, in place, right after the read and
 *     before its callback runs (the "typed fields are swapped once at load" rule). The sample data that goes to
 *     ARAM stays as it is: it is ADPCM bytes for the DSP side of a mixer.
 *     The reads are told apart by the file and the destination, and, for the bank and stream headers (the same
 *     buffer also receives sample data), by the phase of the driver's own state machine at the time of the call:
 *     the header read is the one issued in phase 1 of the bank loader (sd_bank_loader_step,
 *     SndState::bank_load_step) and in phase 0xA of the stream machine (sd_stream_loader_step, SndStream::load_step).
 *
 * All of this runs on the main thread: reads and callbacks never overlap with game code, which is what lets the
 * driver keep its own (interrupt-masking) discipline and lets the port keep the OS interrupt calls as flags.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sound/driver_internal.h>

#include "port_audio.h"
#include "port_debug.h"
#include "port_time.h"

/* Layout of the host copy of the driver state (generated header, see gen_pc_sources.py): the raw-stride accessors
 * of the matched driver code rely on the GameCube sizes and offsets of everything they reach. */
static_assert(sizeof(SndSound) == 0x60, "SndSound");
static_assert(sizeof(SndStreamBank) == 0xE0, "SndStreamBank");
static_assert(sizeof(SndGroupBank) == 0x6020, "SndGroupBank");
static_assert(sizeof(SndVoice) == 0x40, "SndVoice must keep its GameCube size (SndVpbRef is a 32-bit handle)");
static_assert(sizeof(SndStream) == 0xEC, "SndStream");
static_assert(sizeof(SndGroup) == 0x68, "SndGroup");
static_assert(sizeof(SndStreamReq) == 0x30, "SndStreamReq");
static_assert(sizeof(SndEvent) == 0x14, "SndEvent");
static_assert(sizeof(SndSeqSlot) == 8, "SndSeqSlot");
static_assert(sizeof(SndGroupReq) == 0xC, "SndGroupReq");
static_assert(offsetof(SndState, group_bank) == 0x540, "group_bank");
static_assert(offsetof(SndState, voice) == 0x30640, "voice table");
static_assert(offsetof(SndState, stream) == 0x31680, "stream records");
static_assert(offsetof(SndState, group) == 0x31C08, "group records");
/* Members behind the DVDFileInfo / ARQRequest members (req, event, greq, seq_slot, ...) move on the host; the stride views
 * follow them through offsetof. */
static_assert(offsetof(SndSeqView, seq) == offsetof(SndState, seq_slot), "sequence view");
static_assert(offsetof(SndSeqHiView, seq) + 0x30000 == offsetof(SndState, seq_slot), "sequence hi view");
static_assert(offsetof(SndVoiceView, voice) == 0x30640 && offsetof(SndVoiceHiView, voice) == 0x640, "voice views");
static_assert(offsetof(SndBankView, bank) == 0x540, "bank view");

extern "C" {
extern u8* g_sd_stream_buf;   /* the 0x80040-byte DVD read buffer of the driver (sd_init.cpp) */
extern u8 sd_str_header[];  /* str.pac header, u32[0x58] */
extern u32 sd_grp_header[]; /* grp.pac header, u32[0xC0] */
}

namespace {

/* ---- byte order ---------------------------------------------------------------------------------------- */

u16 swap16(u16 v)
{
    return (u16)((v >> 8) | (v << 8));
}

u32 swap32(u32 v)
{
    return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
}

void swap_u32_array(void* p, size_t count)
{
    u32* a = static_cast<u32*>(p);

    for (size_t i = 0; i < count; i++) {
        a[i] = swap32(a[i]);
    }
}

/* One 0x60-byte sound entry of a bank: u32 sample rate at 0x08, u16 loop flag and format, three u32 sample
 * addresses at 0x10, then u16 fields up to 0x53 (ADPCM coefficients, predictor state, priority, volume, pan). */
void swap_sound(SndSound* s)
{
    s->sample_rate = swap32(s->sample_rate);
    s->loop_flag = swap16(s->loop_flag);
    s->format = swap16(s->format);
    s->loop_addr = swap32(s->loop_addr);
    s->end_addr = swap32(s->end_addr);
    s->cur_addr = swap32(s->cur_addr);
    for (int i = 0; i < 16; i++) {
        s->coef[i] = swap16(s->coef[i]);
    }
    s->gain = swap16(s->gain);
    s->pred_scale = swap16(s->pred_scale);
    s->yn1 = swap16(s->yn1);
    s->yn2 = swap16(s->yn2);
    s->loop_pred_scale = swap16(s->loop_pred_scale);
    s->loop_yn1 = swap16(s->loop_yn1);
    s->loop_yn2 = swap16(s->loop_yn2);
    s->excl_class = swap16(s->excl_class);
    s->priority = swap16(s->priority);
    s->volume = swap16(s->volume);
    s->pan = swap16(s->pan);
    s->span = swap16(s->span);
}

/* The 0x6020-byte header of a bank in grp.pac: size of the sample data, number of sounds, 0x18 unknown bytes
 * (not read by the driver, left alone), 256 sound entries. */
void swap_group_bank(SndGroupBank* b)
{
    b->sample_size = swap32(b->sample_size);
    b->count = (s32)swap32((u32)b->count);
    for (int i = 0; i < 256; i++) {
        swap_sound(&b->sound[i]);
    }
}

/* The 0xE0-byte header of a stream in str.pac: 0x20 header bytes (the driver reads the u32 at +8 as the stream
 * flags and nothing else), two sound entries. */
void swap_stream_bank(SndStreamBank* b)
{
    u32 flags;

    memcpy(&flags, &b->header[8], 4);
    flags = swap32(flags);
    memcpy(&b->header[8], &flags, 4);
    for (int i = 0; i < 2; i++) {
        swap_sound(&b->sound[i]);
    }
}

} // namespace

extern "C" void port_snd_swap_group_bank(void* bank)
{
    swap_group_bank(static_cast<SndGroupBank*>(bank));
}

extern "C" void port_snd_swap_stream_bank(void* bank)
{
    swap_stream_bank(static_cast<SndStreamBank*>(bank));
}

namespace {

/* ---- completion queue ---------------------------------------------------------------------------------- */

struct Completion {
    bool arq;
    DVDCallback dvd_callback;
    DVDFileInfo* file;
    s32 result;
    void (*arq_callback)(ARQRequest*);
    ARQRequest* request;
};

constexpr u32 kQueueSize = 64;
Completion g_queue[kQueueSize];
u32 g_head;
u32 g_tail;
u32 g_dvd_reads;
u64 g_dvd_read_ns_max; /* longest single DVDReadPrio (blocks the main thread) */
u64 g_dvd_read_ns_total;

/* PORT_TRACE_SND: 1 events, 2 also a state dump every 100 AX frames (port_debug.h: the menu can change it). */
bool trace_enabled()
{
    return port_debug(PORT_DBG_TRACE_SND) != 0;
}

void push(const Completion& c)
{
    if (g_tail - g_head >= kQueueSize) {
        fprintf(stderr, "[audio] completion queue overflow\n");
        abort();
    }
    g_queue[g_tail++ % kQueueSize] = c;
}

/* Converts the header that a finished read left in the driver's buffers, when it is one. */
const char* convert_loaded(DVDFileInfo* fi, void* addr, s32 length, s32 offset)
{
    SndState* sd = g_sd;

    if (fi == &sd->grp_pack_file && addr == sd_grp_header && offset == 0 && length == 0x300) {
        swap_u32_array(sd_grp_header, 0xC0);
        return "grp.pac header";
    }
    if (fi == &sd->str_pack_file && addr == sd_str_header && offset == 0 && length == 0x160) {
        swap_u32_array(sd_str_header, 0x58);
        return "str.pac header";
    }
    if (fi == &sd->group_file && sd->bank_load_step == 1 && addr == g_sd_stream_buf + 0x40040 && length == 0x6020) {
        swap_group_bank(static_cast<SndGroupBank*>(addr));
        return "bank header";
    }
    if (fi == &sd->stream_file && sd->ev_stream != -1 && sd->stream[sd->ev_stream].load_step == 0xA &&
        addr == g_sd_stream_buf + 0x20 && length == 0xE0) {
        swap_stream_bank(static_cast<SndStreamBank*>(addr));
        return "stream header";
    }
    return nullptr;
}

} // namespace

extern "C" int port_snd_trace(void)
{
    return port_debug(PORT_DBG_TRACE_SND);
}

/* PORT_TRACE_SND=2: the state of the busy streams and of the voices, for finding where a state machine waits. */
extern "C" void port_snd_dump_state(void)
{
    SndState* sd = g_sd;

    if (sd == nullptr) {
        return;
    }
    printf("[snd] state: ev %u..%u ev_stream %d busy %u  greq %u..%u/%u  volumes a %d b %d c %d  group 0 fades %d %d %d\n",
           sd->ev_head, sd->ev_tail, sd->ev_stream, sd->busy_flags, sd->greq_head, sd->greq_tail, sd->bank_load_step, sd->volume_a,
           sd->volume_b, sd->volume_c, sd->group[0].fade[0].cur, sd->group[0].fade[1].cur, sd->group[0].fade[2].cur);
    for (int i = 0; i < 6; i++) {
        const SndStream& s = sd->stream[i];

        if (s.flags != 0 || s.load_step != 0 || s.state != 0) {
            printf("[snd]   stream %d: flags %08X state %08X load_step %d id %d key %d mask %02X timer %d voices %d/%d read_offset %d "
                   "end_addr %d mono %d pos %u\n",
                   i, s.flags, s.state, s.load_step, s.id, s.key, s.mask, s.timer, s.voice[0], s.voice[1], s.read_offset, s.end_addr, s.mono,
                   s.pos);
        }
    }
    for (int i = 0; i < 64; i++) {
        const SndVoice& v = sd->voice[i];

        if (v.flags != 0 || v.state != 0) {
            printf("[snd]   voice %d: flags %08X state %08X owner %d slot %d vol %d vpb %u\n", i, v.flags, v.state, v.owner,
                   v.slot, v.vol, v.vpb.handle);
        }
    }
}

/* ---- DVD ----------------------------------------------------------------------------------------------- */

extern "C" BOOL port_snd_DVDReadAsyncPrio(DVDFileInfo* fi, void* addr, s32 length, s32 offset, DVDCallback callback,
                                          s32 prio)
{
    s32 avail = (s32)fi->length - offset;
    s32 want = length < avail ? length : avail;
    s32 result = 0;
    const char* what = nullptr;
    Completion c = {};

    /* The console reads whole 32-byte units and so reads past the end of the file; Aurora's disc layer refuses
     * that, so the part behind the file is zeroed (same rule as the game loader in dvd_host.c). */
    if (want < 0) {
        want = 0;
    }
    if (want > 0) {
        u64 t0 = port_clock_ns();
        u64 dt;

        result = DVDReadPrio(fi, addr, want, offset, prio);
        dt = port_clock_ns() - t0;
        g_dvd_read_ns_total += dt;
        if (dt > g_dvd_read_ns_max) {
            g_dvd_read_ns_max = dt;
        }
    }
    if (result >= 0 && want < length) {
        memset(static_cast<u8*>(addr) + want, 0, (size_t)(length - want));
    }
    if (result >= 0) {
        what = convert_loaded(fi, addr, length, offset);
    }
    g_dvd_reads++;
    if (trace_enabled()) {
        printf("[snd] dvd read %d bytes at %d -> %p result %d%s%s (AX frame %u)\n", (int)length, (int)offset, addr,
               (int)result, what != nullptr ? " " : "", what != nullptr ? what : "", (unsigned)port_ax_frame_count());
    }
    if (callback != nullptr) {
        c.dvd_callback = callback;
        c.file = fi;
        c.result = result;
        push(c);
    }
    return TRUE;
}

extern "C" uint32_t port_snd_dvd_reads(void)
{
    return g_dvd_reads;
}

extern "C" double port_snd_dvd_read_ms_max(void)
{
    return (double)g_dvd_read_ns_max * 1e-6;
}

extern "C" double port_snd_dvd_read_ms_total(void)
{
    return (double)g_dvd_read_ns_total * 1e-6;
}

/* ---- ARAM ---------------------------------------------------------------------------------------------- */

namespace {

/* Copies between main memory and ARAM; false when the ARAM range does not exist. */
bool aram_copy(u32 type, uintptr_t mainmem, u32 aram, u32 length)
{
    u8* base = static_cast<u8*>(ARGetStorageAddress());

    if (base == nullptr || mainmem == 0 || (u64)aram + length > (u64)ARGetSize()) {
        return false;
    }
    if (type == ARAM_DIR_MRAM_TO_ARAM) {
        memcpy(base + aram, reinterpret_cast<const void*>(mainmem), length);
    } else {
        memcpy(reinterpret_cast<void*>(mainmem), base + aram, length);
    }
    return true;
}

} // namespace

extern "C" void port_ARStartDMA(u32 type, uintptr_t mainmem_addr, u32 aram_addr, u32 length)
{
    if (!aram_copy(type, mainmem_addr, aram_addr, length) && trace_enabled()) {
        printf("[snd] ARStartDMA outside ARAM: aram 0x%X length 0x%X\n", (unsigned)aram_addr, (unsigned)length);
    }
}

extern "C" void port_ARQPostRequest(ARQRequest* task, u32 owner, u32 type, u32 priority, uintptr_t source,
                                    uintptr_t dest, u32 length, void (*callback)(ARQRequest*))
{
    bool ok;
    Completion c = {};

    task->owner = owner;
    task->type = type;
    task->priority = priority;
    task->length = length;
    if (type == ARAM_DIR_MRAM_TO_ARAM) {
        ok = aram_copy(type, source, (u32)dest, length);
    } else {
        ok = aram_copy(type, dest, (u32)source, length);
    }
    if (trace_enabled()) {
        printf("[snd] ARQ %s %u bytes, aram 0x%X%s (AX frame %u)\n", type == ARAM_DIR_MRAM_TO_ARAM ? "to ARAM" : "from ARAM",
               (unsigned)length, (unsigned)(type == ARAM_DIR_MRAM_TO_ARAM ? dest : source), ok ? "" : " (outside ARAM)",
               (unsigned)port_ax_frame_count());
    }
    if (callback != nullptr) {
        c.arq = true;
        c.arq_callback = callback;
        c.request = task;
        push(c);
    }
}

/* ---- driver quirks ------------------------------------------------------------------------------------- */

/*
 * Called from AXInit, which sd_init runs after it has cleared the driver state and before it sets the streams
 * up. sd_event_post queues an event with `s->fill_chunk = (s->fill_chunk + 1) % s->chunk_count`, and a stream's
 * chunk_count (its number of ARAM pieces) is only set when its header is parsed, after the first event (the
 * "start" event) has been queued. On the PowerPC that is a division by zero that does not trap (the compiler's
 * divw / mullw / subf sequence leaves fill_chunk + 1), and the parse overwrites fill_chunk with 1 before anything
 * reads it. On x64 the division traps. A divisor of 1 stands in until the header is parsed; the value it produces
 * for fill_chunk (0 instead of fill_chunk + 1) is overwritten the same way.
 */
extern "C" void port_snd_on_ax_init(void)
{
    if (g_sd == nullptr) {
        return;
    }
    for (int i = 0; i < 6; i++) {
        g_sd->stream[i].chunk_count = 1;
    }
}

/*
 * Driver shutdown. sd_shutdown cancels every sound (three groups, each under OSDisableInterrupts), then spins in
 *
 *     while (busy != 0) { busy = 0; for (i = 0; i < 64; i++) if (g_sd->voice[i].flags != 0) busy++; }
 *
 * until the AX frame callback has freed the voices that are fading out (it frees a voice when its volume has dropped
 * under 0x780, a handful of frames). On the console the AX interrupt fires inside that loop. Here frames run only from
 * VIWaitForRetrace, so the loop would never end. The decomp's definition is compiled under the name
 * port_snd_driver_shutdown (CMakeLists.txt) and sd_shutdown is this wrapper; while it runs, enabling interrupts
 * again (the end of each of the three groups, OSRestoreInterrupts in sdk_os.c) delivers AX frames until no voice that
 * the driver has told to stop is left, exactly the frames the interrupt would have run. The loop itself needs no
 * change: by the third group every voice is on its way out.
 *
 * A voice that is still there after 4000 frames (20 s of virtual time) is released by force with a message, so a driver
 * state the port did not foresee ends the shutdown instead of hanging it.
 */
extern "C" void port_snd_driver_shutdown(void);

namespace {

bool g_in_shutdown;
bool g_pumping; /* the frame callback itself masks and restores interrupts: no pump inside the pump */
int g_shutdown_enables;

bool any_voice_stopping(bool any)
{
    for (int i = 0; i < 64; i++) {
        const SndVoice& v = g_sd->voice[i];

        if (v.flags != 0 && (any || (v.state & 1) != 0)) {
            return true;
        }
    }
    return false;
}

} // namespace

extern "C" void port_snd_interrupts_enabled(void)
{
    int frames = 0;

    if (!g_in_shutdown || g_pumping || g_sd == nullptr) {
        return;
    }
    g_pumping = true;
    g_shutdown_enables++;
    /* A voice with the "fading out" bit (state & 1) is on its way out; the wait ends when none is left. */
    while (any_voice_stopping(false) && frames < 4000) {
        port_ai_tick(); /* the AI interrupt: AX's frame callback (and the movie player's, if it is chained to it) */
        frames++;
    }
    if (g_shutdown_enables >= 3 && any_voice_stopping(true)) {
        for (int i = 0; i < 64; i++) {
            if (g_sd->voice[i].flags != 0) {
                fprintf(stderr, "[audio] driver shutdown: voice %d (flags %08X state %08X) did not end, released\n", i,
                        g_sd->voice[i].flags, g_sd->voice[i].state);
                g_sd->voice[i].flags = 0;
            }
        }
    }
    if (port_snd_trace()) {
        printf("[snd] shutdown: %d AX frames run while the driver waited (group %d of 3)\n", frames, g_shutdown_enables);
    }
    g_pumping = false;
}

extern "C" void sd_shutdown(void)
{
    g_in_shutdown = true;
    g_shutdown_enables = 0;
    port_snd_driver_shutdown();
    g_in_shutdown = false;
}

/* ---- delivery ---------------------------------------------------------------------------------------------- */

extern "C" void port_snd_deliver_completions(void)
{
    /* Only what was queued before this frame: a callback that starts the next read waits for the next frame. */
    u32 end = g_tail;

    while (g_head != end) {
        Completion c = g_queue[g_head++ % kQueueSize];

        if (c.arq) {
            c.arq_callback(c.request);
        } else {
            c.dvd_callback(c.result, c.file);
        }
    }
}

extern "C" uint32_t port_snd_driver_voices(void)
{
    uint32_t n = 0;

    if (g_sd != nullptr) {
        for (int i = 0; i < 64; i++) {
            if (g_sd->voice[i].flags != 0) {
                n++;
            }
        }
    }
    return n;
}

/* What each AX voice plays, by the driver's own flags (SndVoice::flags): 1 = a streamed sound (str.pac: music and fanfares),
 * 2 = a one-shot of a group bank (grp.pac: menu sounds, attacks, hits, cries), 0 = free or not the driver's. The settings
 * menu's music and sound-effect volumes are applied per voice by this (snd_ax.cpp, port_ax_step). */
extern "C" void port_snd_voice_kinds(uint8_t kinds[64])
{
    memset(kinds, 0, 64);
    if (g_sd == nullptr) {
        return;
    }
    for (int i = 0; i < 64; i++) {
        const SndVoice& v = g_sd->voice[i];

        if (v.flags == 0 || v.vpb.handle < 1 || v.vpb.handle > 64) {
            continue;
        }
        kinds[v.vpb.handle - 1] = (v.flags & SND_VF_STREAM_MASK) != 0 ? 1 : (v.flags & SND_VF_GROUP_MASK) != 0 ? 2 : 0;
    }
}

extern "C" uint32_t port_snd_pending_completions(void)
{
    return g_tail - g_head;
}

/* ---- the settings menu's own sounds (port_menu_sound.c) ------------------------------------------------------------------------- */

namespace {

bool own_voice(const SndVoice& v, const uint32_t* own, int own_n)
{
    for (int i = 0; i < own_n; i++) {
        if (own[i] != 0 && own[i] == v.vpb.handle) {
            return true;
        }
    }
    return false;
}

} // namespace

/* Whether sd_play_a(group, slot) would start now without stopping or stealing a voice that is not one of `own` (the AX handles
 * of the menu's own voices). It walks what sd_play_voice does first, reading only: sd_make_room stops the playing voices of the
 * same sound class (SndSound::excl_class) and frees the lowest-priority, oldest one-shot voice when the pool or the one-shot cap
 * (SndState::one_shot_max) is full; then AXAcquireVoice takes a free voice or steals the oldest of a lower priority. 0 = it would cut
 * nothing of the game's; 1 no such sound in the bank; 2 a playing sound of the same class; 3 the pool is full; 4 the voice it
 * would get belongs to a sound of the game. */
extern "C" int port_snd_menu_check(int group, int slot, const uint32_t* own, int own_n)
{
    if (g_sd == nullptr || group < 0 || group >= 8 || slot < 0 || slot >= g_sd->group_bank[group].count) {
        return 1;
    }
    const SndSound& snd = g_sd->group_bank[group].sound[slot];
    int total = 0, busy = 0;

    for (int i = 0; i < 64; i++) {
        const SndVoice& v = g_sd->voice[i];
        const bool one_shot = (v.flags & SND_VF_GROUP) != 0 && (v.flags & 0x60000) != 0;

        if (snd.excl_class > 0 && one_shot && v.owner == group && v.excl_class == (s32)snd.excl_class && !own_voice(v, own, own_n)) {
            return 2;
        }
        total += v.flags != 0 ? 1 : 0;
        busy += one_shot ? 1 : 0;
    }
    if (busy >= g_sd->one_shot_max || total >= 64) {
        return 3;
    }
    const uint32_t cand = port_ax_acquire_candidate(snd.priority);

    if (cand == 0) {
        return 3;
    }
    for (int i = 0; i < 64; i++) {
        const SndVoice& v = g_sd->voice[i];

        if (v.flags != 0 && v.vpb.handle == cand && !own_voice(v, own, own_n)) {
            return 4;
        }
    }
    return 0;
}

/* The AX handle of the voice that sound `slot` of `group` got from the call just made (its age is still 0), 0 if none. */
extern "C" uint32_t port_snd_menu_started(int group, int slot)
{
    if (g_sd == nullptr) {
        return 0;
    }
    for (int i = 0; i < 64; i++) {
        const SndVoice& v = g_sd->voice[i];

        if (v.flags != 0 && (v.flags & SND_VF_GROUP) != 0 && v.owner == group && v.slot == slot && v.age == 0) {
            return v.vpb.handle;
        }
    }
    return 0;
}

/* Sound `slot` of `group`: its AX priority and its class (SndSound::excl_class: a playing sound of the same class is stopped when it
 * starts; 0 = none); 0 when the bank has no such sound. For the self test and the trace. */
extern "C" int port_snd_sound_info(int group, int slot, int* priority, int* cls)
{
    if (g_sd == nullptr || group < 0 || group >= 8 || slot < 0 || slot >= g_sd->group_bank[group].count) {
        return 0;
    }
    *priority = g_sd->group_bank[group].sound[slot].priority;
    *cls = g_sd->group_bank[group].sound[slot].excl_class;
    return 1;
}

/* Whether AX handle `handle` still carries a sound of the driver (the menu forgets its own voices once they end). */
extern "C" int port_snd_voice_live(uint32_t handle)
{
    if (g_sd == nullptr || handle == 0) {
        return 0;
    }
    for (int i = 0; i < 64; i++) {
        if (g_sd->voice[i].flags != 0 && g_sd->voice[i].vpb.handle == handle) {
            return 1;
        }
    }
    return 0;
}
