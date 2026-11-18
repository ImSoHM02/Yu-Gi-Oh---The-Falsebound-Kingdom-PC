/*
 * Self test of the host audio (--selftest, called from port_selftest.c): the AX voice emulation on voices set up
 * the way the sound driver sets them up, the completion queue (reads and ARAM transfers are finished by the next AX
 * frame, not inside the call), the byte-order conversion of the bank headers, and the driver itself through the
 * game's own interface (sound_if.c): the common bank loads and the title jingle becomes ready.
 */
#include "port_loop.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

extern "C" {
#include <dolphin/ax.h>
#include <dolphin/dvd.h>
}
#include <dolphin/ar.h>

extern "C" {
#include <game/sound_if.h>
#include <sound/driver.h>
int sd_rand_range(int lo, int hi); /* sound/sd_master.cpp: random number in [lo, hi] */
BOOL port_snd_DVDReadAsyncPrio(DVDFileInfo* fi, void* addr, s32 length, s32 offset, DVDCallback callback, s32 prio);
}

#include "port_audio.h"
#include "port_menu_sound.h"
#include "port_state_hash.h"
#include "snd_dsp.h"

namespace {

int failures;

void check(int ok, const char* what)
{
    printf("[selftest] %s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        failures++;
    }
}

/* A voice as sd_play_voice sets it up: ADPCM at `ratio` (16.16, 1.0 = 32 kHz), addresses in nibbles. */
void start_voice(AXVPB* vp, u32 cur, u32 end, u32 loop, u16 loop_flag, u32 ratio, u16 volume)
{
    vp->pb.addr.loopFlag = loop_flag;
    vp->pb.addr.format = 0;
    vp->pb.addr.loopAddressHi = loop >> 16;
    vp->pb.addr.loopAddressLo = (u16)loop;
    vp->pb.addr.endAddressHi = end >> 16;
    vp->pb.addr.endAddressLo = (u16)end;
    vp->pb.addr.currentAddressHi = cur >> 16;
    vp->pb.addr.currentAddressLo = (u16)cur;
    vp->pb.src.ratioHi = ratio >> 16;
    vp->pb.src.ratioLo = (u16)ratio;
    vp->pb.src.currentAddressFrac = 0;
    vp->pb.ve.currentVolume = volume;
    vp->pb.ve.currentDelta = 0;
    vp->pb.state = 1;
    vp->sync = 0x16121E; /* the value the driver writes when it starts a voice */
}

u32 cur_addr(const AXVPB* vp)
{
    return ((u32)vp->pb.addr.currentAddressHi << 16) | vp->pb.addr.currentAddressLo;
}

int steps_until_stopped(AXVPB* vp, int limit)
{
    int n = 0;

    while (vp->pb.state != 0 && n < limit) {
        port_ax_step();
        n++;
    }
    return n;
}

constexpr u32 kSilent = 0x8002; /* aram_chunk * 2 + 2, the driver's silent loop block */

void test_voices()
{
    AXVPB* vp;
    int n;

    /* 2000 ADPCM frames = 28000 samples from nibble 0x10002 to the last nibble of the last frame. */
    const u32 cur = 0x10002;
    const u32 end = 0x10000 + 2000 * 16 - 1;

    vp = AXAcquireVoice(20, nullptr, 0);
    check(vp != nullptr && vp->priority == 20, "AXAcquireVoice hands out a voice at the requested priority");
    start_voice(vp, cur, end, kSilent, 0, 0x10000, 0x3FFF);
    port_ax_step();
    check(vp->pb.state == 1 && cur_addr(vp) == cur, "a started voice has not moved in the frame that synchronised it");
    n = steps_until_stopped(vp, 1000);
    printf("[selftest] one-shot of 28000 samples at 32 kHz ended after %d AX frames (%.3f s)\n", n, n * 0.005);
    check(n >= 174 && n <= 178, "a one-shot voice ends after its samples last (28000 / 160 = 175 AX frames)");
    check(cur_addr(vp) == kSilent, "a stopped one-shot voice sits on its loop address (the driver's silent block)");

    start_voice(vp, cur, end, kSilent, 0, 0x20000, 0x3FFF);
    port_ax_step();
    n = steps_until_stopped(vp, 1000);
    check(n >= 86 && n <= 90, "twice the sample rate ends in half the time");

    {
        const u32 loop_start = 0x10002 + 14 * 16;
        int moved_back = 0;
        u32 last;

        start_voice(vp, cur, end, loop_start, 1, 0x10000, 0x3FFF);
        port_ax_step();
        last = cur_addr(vp);
        for (int i = 0; i < 400; i++) {
            port_ax_step();
            if (cur_addr(vp) < last) {
                moved_back++;
            }
            last = cur_addr(vp);
        }
        /* 175 frames to the end, then 173.6 per pass through the loop: two wraps in 400. */
        check(vp->pb.state == 1 && moved_back == 2, "a looping voice wraps twice in 400 frames and keeps running");
        check(cur_addr(vp) >= loop_start && cur_addr(vp) <= end, "a looping voice stays between its loop and end addresses");
    }

    /* The fade-out the driver uses to stop a voice: AXSetVoiceVeDelta(-0x18); it frees the voice under 0x780. */
    start_voice(vp, cur, end, kSilent, 0, 0x10000, 0x3FFF);
    port_ax_step();
    AXSetVoiceVeDelta(vp, -0x18);
    n = 0;
    while ((s16)vp->pb.ve.currentVolume >= 0x780 && n < 100) {
        port_ax_step();
        n++;
    }
    check(n >= 4 && n <= 8, "a voice fading out at -0x18 per sample is under 0x780 within a few frames");

    /* A voice stopped by AXSetVoiceState(0) halts. */
    start_voice(vp, cur, end, kSilent, 0, 0x10000, 0x3FFF);
    port_ax_step();
    port_ax_step();
    AXSetVoiceState(vp, 0);
    port_ax_step();
    port_ax_step(); /* the DSP's final position has been copied back by now */
    {
        u32 a = cur_addr(vp);

        port_ax_step();
        port_ax_step();
        check(vp->pb.state == 0 && cur_addr(vp) == a, "AXSetVoiceState(0) stops a voice where it is");
    }
}

void test_acquire()
{
    AXVPB* v[AX_MAX_VOICES];
    AXVPB* stolen;
    int dropped = 0;

    AXInit();
    for (int i = 0; i < AX_MAX_VOICES; i++) {
        v[i] = AXAcquireVoice(5, [](void*) {}, (u32)i);
        if (v[i] == nullptr) {
            break;
        }
    }
    check(v[AX_MAX_VOICES - 1] != nullptr, "64 voices can be acquired");
    check(AXAcquireVoice(5, nullptr, 0) == nullptr, "a request at the same priority finds no voice when all 64 are taken");
    stolen = AXAcquireVoice(6, nullptr, 0);
    check(stolen == v[0], "a higher priority request steals the oldest voice of the lowest priority");
    AXSetVoicePriority(v[1], 30);
    stolen = AXAcquireVoice(7, nullptr, 0);
    check(stolen == v[2], "the next one takes the next oldest, not the voice raised to priority 30");
    (void)dropped;
    AXInit(); /* back to an empty pool */
}

/* ---- completions ---- */

struct DvdProbe {
    int calls;
    s32 result;
    DVDFileInfo* file;
};
DvdProbe g_dvd_probe;
int g_arq_calls;
ARQRequest* g_arq_req;

void dvd_cb(s32 result, DVDFileInfo* fi)
{
    g_dvd_probe.calls++;
    g_dvd_probe.result = result;
    g_dvd_probe.file = fi;
}

void arq_cb(ARQRequest* req)
{
    g_arq_calls++;
    g_arq_req = req;
}

void test_completions()
{
    DVDFileInfo fi;
    DVDFileInfo ref;
    u8 got[64];
    u8 want[64];
    s32 entry = DVDConvertPathToEntrynum("/sd_intr/grp.pac");
    ARQRequest req;
    u8 src[256];
    u8* aram = static_cast<u8*>(ARGetStorageAddress());

    check(entry >= 0 && DVDFastOpen(entry, &fi) && DVDFastOpen(entry, &ref), "sd_intr/grp.pac is on the disc");
    memset(got, 0xEE, sizeof(got));
    port_ax_step(); /* flush anything older */
    memset(&g_dvd_probe, 0, sizeof(g_dvd_probe));
    check(port_snd_DVDReadAsyncPrio(&fi, got, 64, 0, dvd_cb, 0) == TRUE, "the driver's read is accepted");
    check(g_dvd_probe.calls == 0 && port_snd_pending_completions() == 1,
          "its callback has not run inside the call and is queued");
    check(DVDReadPrio(&ref, want, 64, 0, 0) == 64 && memcmp(got, want, 64) == 0, "the data is there already (read on the main thread)");
    port_ax_step();
    check(g_dvd_probe.calls == 1 && g_dvd_probe.result == 64 && g_dvd_probe.file == &fi && port_snd_pending_completions() == 0,
          "the next AX frame delivers the callback once, with the result and the file");
    port_ax_step();
    check(g_dvd_probe.calls == 1, "and never again");

    /* A read that starts inside the last 32 bytes asks for more than the file has: the rest is zeroed. */
    memset(got, 0xEE, sizeof(got));
    check(port_snd_DVDReadAsyncPrio(&fi, got, 64, (s32)fi.length - 16, nullptr, 0) == TRUE && memcmp(got + 16, "\0\0\0\0\0\0\0\0", 8) == 0,
          "a read past the end of the file is zero filled");

    /* ARQ: the copy is done at once, the callback comes with the next frame. */
    for (int i = 0; i < 256; i++) {
        src[i] = (u8)(i * 7 + 1);
    }
    memset(aram + 0xF00000, 0, 256);
    g_arq_calls = 0;
    port_ARQPostRequest(&req, 0x3100002, ARQ_TYPE_MRAM_TO_ARAM, ARQ_PRIORITY_HIGH, (uintptr_t)src, 0xF00000, 256, arq_cb);
    check(g_arq_calls == 0 && memcmp(aram + 0xF00000, src, 256) == 0,
          "an ARQ request copies to ARAM at once and does not call back inside the call");
    port_ax_step();
    check(g_arq_calls == 1 && g_arq_req == &req, "the next AX frame delivers the ARQ callback");
    memset(got, 0, sizeof(got));
    port_ARStartDMA(ARAM_DIR_ARAM_TO_MRAM, (uintptr_t)got, 0xF00000, 64);
    check(memcmp(got, src, 64) == 0, "ARStartDMA reads ARAM back into main memory");
}

/* ---- byte order ---- */

void put16(u8* p, u32 v)
{
    p[0] = (u8)(v >> 8);
    p[1] = (u8)v;
}

void put32(u8* p, u32 v)
{
    p[0] = (u8)(v >> 24);
    p[1] = (u8)(v >> 16);
    p[2] = (u8)(v >> 8);
    p[3] = (u8)v;
}

void put_sound(u8* s)
{
    put32(s + 0x08, 44100);
    put16(s + 0x0C, 1);
    put16(s + 0x0E, 0);
    put32(s + 0x10, 0x00000002);
    put32(s + 0x14, 0x0001F3A5);
    put32(s + 0x18, 0x00000002);
    for (int i = 0; i < 16; i++) {
        put16(s + 0x1C + i * 2, 0x100 + i);
    }
    put16(s + 0x3C, 0x0800);
    put16(s + 0x3E, 0x0C);
    put16(s + 0x4A, 77);
    put16(s + 0x4C, 18);
    put16(s + 0x4E, 0x6A);
    put16(s + 0x50, 0x40);
    put16(s + 0x52, 0x7F);
}

void test_byte_order()
{
    static u8 bank[0x6020];
    static u8 stream[0xE0];

    memset(bank, 0, sizeof(bank));
    put32(bank + 0x00, 0x0059F0A0);
    put32(bank + 0x04, 141);
    put_sound(bank + 0x20);
    put_sound(bank + 0x20 + 255 * 0x60);
    port_snd_swap_group_bank(bank);

    u32 sample_size, count, rate;
    u16 loop_flag, format, coef5, priority, pan;
    u32 end_addr;
    memcpy(&sample_size, bank + 0x00, 4);
    memcpy(&count, bank + 0x04, 4);
    memcpy(&rate, bank + 0x20 + 0x08, 4);
    memcpy(&loop_flag, bank + 0x20 + 0x0C, 2);
    memcpy(&format, bank + 0x20 + 0x0E, 2);
    memcpy(&end_addr, bank + 0x20 + 0x14, 4);
    memcpy(&coef5, bank + 0x20 + 0x1C + 10, 2);
    memcpy(&priority, bank + 0x20 + 0x4C, 2);
    memcpy(&pan, bank + 0x20 + 0x50, 2);
    check(sample_size == 0x0059F0A0 && count == 141, "a bank header's size and sound count come out as host integers");
    check(rate == 44100 && loop_flag == 1 && format == 0 && end_addr == 0x0001F3A5, "sound entry: rate, loop flag, format, addresses");
    check(coef5 == 0x105 && priority == 18 && pan == 0x40, "sound entry: coefficients, priority, pan");
    memcpy(&rate, bank + 0x20 + 255 * 0x60 + 0x08, 4);
    check(rate == 44100, "the last of the 256 entries is converted too");

    memset(stream, 0, sizeof(stream));
    put32(stream + 0x08, 0x10000000);
    put_sound(stream + 0x20);
    put_sound(stream + 0x20 + 0x60);
    port_snd_swap_stream_bank(stream);
    {
        u32 flags;
        u32 r1;

        memcpy(&flags, stream + 8, 4);
        memcpy(&r1, stream + 0x20 + 0x60 + 0x08, 4);
        check(flags == 0x10000000 && r1 == 44100, "a stream header's flags and both sound entries are converted");
    }
}

/* ---- the driver through the game's interface ---- */

void test_driver()
{
    int steps = 0;

    check(snd_if.active == 1, "the game started the driver (snd_init)");
    while (!snd_if.ready && steps < 3000) {
        snd_poll(); /* the game polls this once per frame (scene_update) */
        port_ax_step();
        steps++;
    }
    printf("[selftest] sound interface ready after %d AX frames (%.2f s)\n", steps, steps * 0.005);
    check(snd_if.loaded && snd_if.ready, "the driver reads both pack headers and loads the common bank by itself");
    for (int i = 0; i < 200; i++) { /* the bank of group 7 is queued behind the common bank */
        snd_poll();
        port_ax_step();
    }
    check(snd_group_loaded(0) != 0 && snd_group_loaded(7) != 0, "groups 0 (bank 0xBC) and 7 (bank 0) hold their banks");

    /* The cue tables the interface layer queued with the game's loader (SECTL.MRG, big-endian bit-field words). */
    port_dvd_pump();
    {
        int cues = 0;
        int plausible = 0;
        int types[16] = { 0 };

        for (int slot = 0; slot < SND_SLOT_COUNT; slot++) {
            for (int j = 0; j < SND_CUES_PER_SLOT; j++) {
                const SndCue c = snd_if.cues[slot][j];

                if (c.type == 0xF) {
                    break; /* the list of a slot ends at the first 0xF */
                }
                cues++;
                types[c.type]++;
                /* One-shot sounds are 0x9nbb (group n = 0 to 7 of the actor's banks, sound bb; sound_if.h) and the
                 * trigger types are small (0 to 3); a bit-field decoded from the wrong end puts animation bits in
                 * the type. */
                if (c.type <= 3 && (c.sound & 0xF000) == 0x9000 && ((c.sound >> 8) & 0xF) <= 7 && (c.sound & 0xFF) < 0x80) {
                    plausible++;
                }
            }
        }
        printf("[selftest] cue tables: %d cues, %d plausible (types 0/1/2/3: %d/%d/%d/%d)\n", cues, plausible, types[0],
               types[1], types[2], types[3]);
        check(cues > 500 && plausible == cues, "the cue tables read from SECTL.MRG decode into plausible cues (type, sound)");
    }

    snd_play(0x103D); /* the title's jingle: prepare the streams */
    steps = 0;
    while (snd_is_done(0x103D) == 0 && steps < 3000) {
        port_ax_step();
        steps++;
    }
    printf("[selftest] title jingle 0x103D ready after %d AX frames (%.2f s)\n", steps, steps * 0.005);
    check(snd_is_done(0x103D) != 0 && steps < 3000, "the title's jingle wait ends by itself");

    snd_play(0x1001); /* start it */
    for (int i = 0; i < 100; i++) {
        port_ax_step();
    }
    check(port_ax_running_voices() == 2, "starting it runs its two stream voices");
    for (int i = 0; i < 400; i++) {
        port_ax_step();
    }
    check(port_ax_running_voices() == 2, "and they are still running two seconds later (the stream loops through ARAM)");
}

/* The settings menu's sounds (port_menu_sound.c) on the real driver, while the title jingle's two stream voices play: the cursor
 * sound starts on a voice of its own next to them, a game sound of the same class is never cut, and the battle's logic hash is
 * the same before and after. */
void test_menu_sounds()
{
    const uint32_t running = port_ax_running_voices();
    const uint64_t hash = port_state_hash_logic();
    int prio = 0, cls = 0;

    failures += port_menu_sound_selftest();
    check(port_snd_sound_info(0, 6, &prio, &cls) != 0, "menu sounds: the common bank holds the cursor sound 0x9006");
    printf("[selftest] menu sounds: 0x9006 has priority %d, class %d\n", prio, cls);
    const uint32_t h = port_menu_sound_test_play_now(PORT_MENU_SOUND_MOVE);

    check(h != 0 && port_snd_voice_live(h), "menu sounds: the cursor sound 0x9006 starts on a voice of the menu's own");
    for (int i = 0; i < 4; i++) {
        port_ax_step();
    }
    check(port_ax_running_voices() == running + 1, "menu sounds: it runs next to the jingle's two stream voices (none of them taken)");
    /* the game's own decide sound plays; the menu's decide may start only if that cuts nothing of it */
    snd_play(0x9002);
    port_ax_step();
    {
        const uint32_t game_running = port_ax_running_voices();
        int p2 = 0, c2 = 0;
        const uint32_t own[1] = { h };
        const int r = port_snd_menu_check(0, 2, own, 1);

        port_snd_sound_info(0, 2, &p2, &c2);
        check(c2 > 0 ? r == 2 : r == 0, "menu sounds: a game sound of the same class playing refuses the menu's (class 0: no conflict)");
        const uint32_t h2 = port_menu_sound_test_play_now(PORT_MENU_SOUND_DECIDE);

        port_ax_step();
        check(c2 > 0 ? h2 == 0 : (h2 != 0 && port_ax_running_voices() >= game_running),
              "menu sounds: the game's decide sound keeps playing through the menu's");
    }
    check(port_state_hash_logic() == hash, "menu sounds: the battle's logic hash is unchanged");
}

/* The battle banks: groups 1 to 6 hold the banks of the six monsters of a battle (bank = monster id + 1, the ones the
 * battle demo with PORT_SEED=5 loads). Load them through the game's interface, play sound 0 of each and check that a voice
 * runs for each. With --audio-wav and PORT_TRACE_SND=1 the voices' start frames and parameters can be checked against an
 * independent decode of the bank (docs/audio.md, "Verification"). */
void test_battle_banks()
{
    static const int banks[6] = { 0x37, 0x52, 0x55, 0x5, 0x68, 0x3E };
    int steps = 0;
    bool all = false;
    int started = 0;

    for (int i = 0; i < 1000 && port_ax_running_voices() > 0; i++) { /* the one-shot of the restart test */
        port_ax_step();
    }
    for (int g = 0; g < 6; g++) {
        snd_set_group_bank(g + 1, banks[g], 0);
    }
    while (!all && steps < 6000) {
        all = true;
        for (int g = 1; g <= 6; g++) {
            all = all && snd_group_loaded(g) != 0;
        }
        snd_poll();
        port_ax_step();
        steps++;
    }
    printf("[selftest] battle banks (groups 1 to 6) loaded after %d AX frames\n", steps);
    check(all, "the six battle banks load into groups 1 to 6 through the game's interface");
    for (int g = 1; g <= 6; g++) {
        uint32_t before = port_ax_running_voices();

        snd_play_in_group(g, 0x9000);
        for (int i = 0; i < 4; i++) {
            port_ax_step();
        }
        if (port_ax_running_voices() > before) {
            started++;
        } else {
            printf("[selftest] battle bank 0x%X (group %d): sound 0 started no voice (%u running before, %u after)\n", banks[g - 1], g,
                   (unsigned)before, (unsigned)port_ax_running_voices());
        }
        /* Wait for the sound to end plus a short gap, so that each can be told apart in a dump. */
        for (int i = 0; i < 1000 && port_ax_running_voices() > before; i++) {
            port_ax_step();
        }
        for (int i = 0; i < 40; i++) {
            port_ax_step();
        }
    }
    check(started == 6, "sound 0 of each battle bank starts a voice");
}

/* Shut the driver down while sounds play (the title jingle's two streams from test_driver and a one-shot), then start it
 * again and wait until it is ready: the shutdown has to return (its wait loop needs AX frames to free fading voices) and
 * a second AXInit / sd_init has to work. */
void test_shutdown_restart()
{
    int steps = 0;
    int stopping = 0;
    uint32_t frames_before;
    int busy = 0;

    snd_play_in_group(0, 0);
    for (int i = 0; i < 20; i++) {
        port_ax_step();
    }
    printf("[selftest] before the shutdown: %u voices running of %u acquired\n", port_ax_running_voices(), port_ax_acquired_voices());
    check(port_ax_running_voices() >= 3, "sounds are playing before the shutdown (two jingle streams and a one-shot)");
    frames_before = port_ax_frame_count();
    snd_shutdown(); /* the game's shutdown of the sound interface: sd_shutdown inside */
    printf("[selftest] shutdown took %u AX frames\n", port_ax_frame_count() - frames_before);
    check(!snd_if.active && port_ax_frame_count() > frames_before, "the driver shutdown returns, and it ran AX frames to free the fading voices");
    check(port_ax_acquired_voices() == 0, "AXQuit released every voice");
    (void)stopping;
    (void)busy;

    /* The game restarts the driver only on a fresh boot (the shutdown is part of the soft reset), where snd_reset_state has
     * reset the interface's group table first; without it the interface believes the banks are still loaded. */
    snd_reset_state();
    snd_init(); /* start it again */
    while (!snd_if.ready && steps < 3000) {
        snd_poll();
        port_ax_step();
        steps++;
    }
    printf("[selftest] sound interface ready again after %d AX frames (pending completions %u, headers read %d, loaded %d, callback %p)\n", steps,
           (unsigned)port_snd_pending_completions(), sd_headers_ready(), snd_if.loaded, (void*)port_ax_get_callback());
    check(snd_if.active && snd_if.loaded && snd_if.ready, "a driver started a second time loads its common bank and becomes ready");
    snd_play_in_group(0, 0);
    for (int i = 0; i < 10; i++) {
        port_ax_step();
    }
    check(port_ax_running_voices() == 1, "and plays a one-shot again");
}

/* ---- the DSP model: decoder, converter, gains, timing ---- */

struct Rng {
    u32 s;
    u32 next()
    {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }
};

u8 g_ram[1 << 16]; /* a stand-in ARAM for the renderer, byte addressed */

/* A voice as the driver's sync would leave it: ADPCM, running, unity volume, centred, ratio 1.0. */
snd::DspVoice make_voice(u32 first_frame, u32 frames)
{
    static const s16 coefs[16] = { 0x0000, 0x0000, 0x0800, 0x0000, 0x0000, 0x0800, 0x0400, 0x0400,
                                   0x1000, (s16)0xF800, 0x0E00, (s16)0xFA00, 0x0C00, (s16)0xFC00, 0x0800, (s16)0xFC00 };
    snd::DspVoice d;

    memset(&d, 0, sizeof(d));
    d.state = snd::kStateRun;
    d.format = snd::kFormatAdpcm;
    d.cur_addr = first_frame * 16 + 2;
    d.end_addr = (first_frame + frames) * 16 - 1;
    d.loop_addr = 0x8002;
    d.ratio = 0x10000;
    d.volume = 0x8000;
    d.mixer_ctrl = snd::kCtrlL | snd::kCtrlR;
    d.mix[snd::kMixL] = d.mix[snd::kMixR] = 0x8000;
    memcpy(d.coef, coefs, sizeof(coefs));
    d.pred_scale = g_ram[first_frame * 8];
    return d;
}

/* The decoder written the other way round (by frame and byte, not by nibble address). ps_first replaces the header of
 * the first frame when it is not 0xFFFFFFFF. */
void ref_decode(u32 first_frame, u32 frames, u32 ps_first, const s16* coef, int y1, int y2, s16* out)
{
    for (u32 f = 0; f < frames; f++) {
        u32 base = (first_frame + f) * 8;
        u32 ps = (f == 0 && ps_first != 0xFFFFFFFFu) ? ps_first : g_ram[base];

        for (int k = 0; k < 14; k++) {
            u8 byte = g_ram[base + 1 + k / 2];
            int nib = k % 2 == 0 ? byte >> 4 : byte & 15;
            int idx = (ps >> 4) & 7;
            long long v;

            if (nib >= 8) {
                nib -= 16;
            }
            v = ((long long)nib << (ps & 15)) * 2048 + 1024 + (long long)coef[idx * 2] * y1 + (long long)coef[idx * 2 + 1] * y2;
            v >>= 11;
            v = v < -32768 ? -32768 : v > 32767 ? 32767 : v;
            y2 = y1;
            y1 = (int)v;
            out[f * 14 + k] = (s16)v;
        }
    }
}

void fill_ram(u32 seed)
{
    Rng rng = { seed };

    for (size_t i = 0; i < sizeof(g_ram); i++) {
        g_ram[i] = (u8)rng.next();
    }
    for (u32 f = 0; f < 4096; f++) {
        g_ram[f * 8] = (u8)(((rng.next() % 8) << 4) | (rng.next() % 9)); /* predictor 0 to 7, scale 0 to 8 */
    }
}

void test_dsp_decoder()
{
    s16 ref[100 * 14];
    float l[160], r[160];
    snd::DspVoice d;
    int mismatches = 0;
    int out_frames = 0;
    float got[20 * 160];
    int got_n = 0;

    fill_ram(0x12345678u);
    d = make_voice(4, 100);
    ref_decode(4, 100, 0xFFFFFFFFu, d.coef, 0, 0, ref);
    while (d.state == snd::kStateRun && out_frames < 20) {
        memset(l, 0, sizeof(l));
        memset(r, 0, sizeof(r));
        snd::render(d, g_ram, sizeof(g_ram), 0, l, r);
        memcpy(got + got_n, l, sizeof(l));
        got_n += 160;
        out_frames++;
    }
    /* The converter delays by three source samples; at ratio 1.0 it passes the decoded samples through unchanged. */
    /* The last three decoded samples are never output: the voice stops when it has decoded its last sample, and the
     * converter is three samples behind (a hold of the last output fills the rest of the frame). */
    for (int j = 3; j < got_n && j < 1400; j++) {
        if (got[j] != (float)ref[j - 3]) {
            if (mismatches == 0) {
                printf("[selftest] first decoder mismatch at output %d: got %.0f, reference %d\n", j, got[j], ref[j - 3]);
            }
            mismatches++;
        }
    }
    printf("[selftest] decoder: %d mismatches, %d AX frames, state %u, cur 0x%X\n", mismatches, out_frames, d.state, d.cur_addr);
    check(mismatches == 0 && d.state == snd::kStateStop && out_frames == 9,
          "ADPCM decoder: 1400 samples of random frames (all eight predictors, scales 0 to 8) equal an independent decoder, "
          "and the one-shot ends after 1400 samples (9 AX frames)");
    check(d.cur_addr == d.loop_addr, "an ended one-shot parks on its loop address");
}

void test_dsp_gain()
{
    float l[160], r[160], l1[160], r1[160];
    snd::DspVoice d = make_voice(4, 100);
    snd::DspVoice u = make_voice(4, 100);
    int bad = 0;

    d.volume = 0x4000;
    d.mix[snd::kMixL] = 0x8000;
    d.mix[snd::kMixR] = 0x4000;
    for (int frame = 0; frame < 3; frame++) {
        memset(l, 0, sizeof(l));
        memset(r, 0, sizeof(r));
        memset(l1, 0, sizeof(l1));
        memset(r1, 0, sizeof(r1));
        snd::render(d, g_ram, sizeof(g_ram), 0, l, r);
        snd::render(u, g_ram, sizeof(g_ram), 0, l1, r1);
        for (int j = 0; j < 160; j++) {
            if (l[j] != l1[j] * 0.5f || r[j] != l1[j] * 0.25f) {
                bad++;
            }
        }
    }
    check(bad == 0, "gains: envelope 0x4000 with mixer volumes 0x8000 / 0x4000 give 0.5 and 0.25 of the unity output");

    /* Surround is folded into both channels at -3 dB; a bus whose control bit is off is not mixed. */
    d = make_voice(4, 100);
    u = make_voice(4, 100);
    d.mixer_ctrl = snd::kCtrlS;
    d.mix[snd::kMixS] = 0x8000;
    d.mix[snd::kMixL] = 0x8000;
    memset(l, 0, sizeof(l));
    memset(r, 0, sizeof(r));
    memset(l1, 0, sizeof(l1));
    memset(r1, 0, sizeof(r1));
    snd::render(d, g_ram, sizeof(g_ram), 0, l, r);
    snd::render(u, g_ram, sizeof(g_ram), 0, l1, r1);
    bad = 0;
    for (int j = 0; j < 160; j++) {
        if (fabsf(l[j] - l1[j] * 0.70710678f) > 1e-3f || l[j] != r[j]) {
            bad++;
        }
    }
    check(bad == 0, "the surround bus goes to left and right at -3 dB, and a bus with its control bit off adds nothing");

    /* The volume envelope ramps per sample. */
    d = make_voice(4, 100);
    d.delta = -0x10;
    memset(l, 0, sizeof(l));
    memset(r, 0, sizeof(r));
    snd::render(d, g_ram, sizeof(g_ram), 0, l, r);
    u = make_voice(4, 100);
    memset(l1, 0, sizeof(l1));
    memset(r1, 0, sizeof(r1));
    snd::render(u, g_ram, sizeof(g_ram), 0, l1, r1);
    bad = 0;
    for (int j = 0; j < 160; j++) {
        float want = l1[j] * ((float)(0x8000 - 0x10 * j) / 32768.0f);

        if (fabsf(l[j] - want) > 0.01f) {
            bad++;
        }
    }
    check(bad == 0 && d.volume == 0x8000 - 0x10 * 160, "the volume envelope ramps by its delta per output sample, and the PB sees 160 steps");
}

void test_dsp_loop_and_pop()
{
    float l[160], r[160];
    snd::DspVoice d = make_voice(4, 3); /* 42 samples, loops back to frame 5 */
    float got[2 * 160];
    int got_n = 0;
    s16 ref_loop[200];
    int bad = 0;

    d.loop_flag = 1;
    d.loop_addr = 5 * 16 + 2;
    d.loop_pred_scale = 0x21; /* not the frame header in ARAM: the loop context has to win for the first frame */
    d.loop_yn1 = 1234;
    d.loop_yn2 = -777;
    for (int frame = 0; frame < 2; frame++) {
        memset(l, 0, sizeof(l));
        memset(r, 0, sizeof(r));
        snd::render(d, g_ram, sizeof(g_ram), 0, l, r);
        memcpy(got + got_n, l, sizeof(l));
        got_n += 160;
    }
    /* Samples 0..41 are frames 4 to 6; then the voice continues at frame 5 (frames 5 and 6 over and over), every pass
     * starting with the loop context. */
    {
        s16 first[42];
        s16 body[28];

        ref_decode(4, 3, 0xFFFFFFFFu, d.coef, 0, 0, first);
        ref_decode(5, 2, 0x21, d.coef, 1234, -777, body);
        for (int i = 0; i < 42; i++) {
            ref_loop[i] = first[i];
        }
        for (int i = 42; i < 200; i++) {
            ref_loop[i] = body[(i - 42) % 28];
        }
    }
    for (int j = 3; j < 200; j++) {
        if (got[j] != (float)ref_loop[j - 3]) {
            bad++;
        }
    }
    check(bad == 0 && d.state == snd::kStateRun,
          "a looping voice continues at its loop address with the loop context of the PB (predictor, scale, history), pass after pass");

    /* De-pop: a voice stopped from outside ramps its last output to zero over the next frame instead of a step. */
    d = make_voice(4, 100);
    memset(l, 0, sizeof(l));
    memset(r, 0, sizeof(r));
    snd::render(d, g_ram, sizeof(g_ram), 0, l, r);
    snd::begin_pop(d);
    d.state = snd::kStateStop;
    memset(l, 0, sizeof(l));
    memset(r, 0, sizeof(r));
    snd::render_pop(d, l, r);
    check(d.last_l == 0.0f && fabsf(l[159]) < 1e-3f && l[0] != 0.0f, "a stopped voice ramps its last output to zero over the next frame (no step)");
    memset(l, 0, sizeof(l));
    memset(r, 0, sizeof(r));
    snd::render_pop(d, l, r);
    {
        float sum = 0;

        for (int j = 0; j < 160; j++) {
            sum += fabsf(l[j]);
        }
        check(sum == 0.0f, "and only once");
    }
}

/* The timing-only path and the audio path move voices identically: same position, same state, same volume, frame by frame. */
void test_dsp_timing_equivalence()
{
    Rng rng = { 0xC0FFEE11u };
    int trials = 400;
    int bad = 0;
    int ended = 0;
    int wrapped = 0;

    fill_ram(0x2468ACE1u);
    for (int t = 0; t < trials && bad < 5; t++) {
        snd::DspVoice a;
        snd::DspVoice b;
        u32 fmt = rng.next() % 4 == 0 ? (rng.next() % 2 ? snd::kFormatPcm16 : snd::kFormatPcm8) : snd::kFormatAdpcm;
        u32 span = 40 + rng.next() % 3000;

        memset(&a, 0, sizeof(a));
        a.state = snd::kStateRun;
        a.format = (u16)fmt;
        if (fmt == snd::kFormatAdpcm) {
            /* Sample nibbles only (the two header nibbles of a frame never hold an address the driver uses; they are tested
             * on their own in test_dsp_header_addresses). */
            a.cur_addr = ((0x40 + rng.next() % 0x2000) & ~15u) + 2 + rng.next() % 14;
            a.end_addr = a.cur_addr + span * 2;
            a.end_addr = (a.end_addr & ~15u) + 2 + rng.next() % 14;
            a.loop_addr = ((0x40 + rng.next() % 0x2000) & ~15u) + 2 + rng.next() % 14;
            if (rng.next() % 20 == 0) {
                a.cur_addr &= ~15u; /* starts on the header nibbles of its frame (nibble 0 or 1) */
                a.cur_addr += rng.next() % 2;
            }
            if (rng.next() % 10 == 0) {
                a.end_addr = a.cur_addr > 0x80 ? a.cur_addr - 0x40 : 0; /* an end behind the current address */
            }
        } else {
            a.cur_addr = 0x40 + rng.next() % 0x1000;
            a.end_addr = a.cur_addr + span;
            a.loop_addr = 0x40 + rng.next() % 0x1000;
        }
        a.loop_flag = (u16)(rng.next() % 2);
        a.ratio = 0x1000 + rng.next() % 0x40000;
        a.frac = rng.next() & 0xFFFF;
        a.volume = (u16)(rng.next() % 0x8000);
        a.delta = (s16)((int)(rng.next() % 0x400) - 0x200);
        a.mixer_ctrl = 3;
        a.mix[snd::kMixL] = a.mix[snd::kMixR] = 0x4000;
        a.pred_scale = (u16)(rng.next() & 0x7F);
        a.coef[2] = 0x0800;
        b = a;
        for (int frame = 0; frame < 200; frame++) {
            float l[160] = {};
            float r[160] = {};
            u32 prev_cur = b.cur_addr;

            if (a.state != snd::kStateRun) {
                break;
            }
            snd::advance_timing(a, 0);
            snd::render(b, g_ram, sizeof(g_ram), 0, l, r);
            if (b.cur_addr < prev_cur && b.state == snd::kStateRun) {
                wrapped++;
            }
            if (a.state != b.state || a.cur_addr != b.cur_addr || a.volume != b.volume || (a.state == snd::kStateRun && a.frac != b.frac)) {
                printf("[selftest] trial %d frame %d: timing path state %u cur 0x%X vol 0x%X frac 0x%X, audio path state %u cur 0x%X vol 0x%X frac 0x%X "
                       "(format %u loop %u ratio 0x%X end 0x%X loop_addr 0x%X)\n",
                       t, frame, a.state, a.cur_addr, a.volume, a.frac, b.state, b.cur_addr, b.volume, b.frac, fmt, a.loop_flag, a.ratio,
                       a.end_addr, a.loop_addr);
                bad++;
                break;
            }
            if (a.state != snd::kStateRun) {
                ended++;
            }
        }
    }
    printf("[selftest] DSP timing equivalence: %d voices, %d ended, %d loop wraps\n", trials, ended, wrapped);
    check(bad == 0 && ended > 20 && wrapped > 20,
          "the timing-only path and the audio path move 400 random voices (ADPCM, PCM16, PCM8, loops, ratios 0.06 to 4, ramps) identically, frame by frame");
}

/* The driver's random range (sd_rand_range, sound/sd_master.cpp) takes the remainder of the next random number by
 * (hi - lo) + 1, which is zero for hi = lo - 1. On the console the Gekko's divw does not trap there (the remainder is the
 * dividend, so the result is lo + the raw number); the PC build goes through GAME_MOD (include/game/gdiv.h, port_selftest_div.c)
 * and must return the same instead of crashing. */
void test_random_range()
{
    int a = sd_rand_range(5, 4);       /* divisor 0 */
    int b = sd_rand_range(0, 9);       /* ordinary range */
    int c = sd_rand_range(7, 7);       /* divisor 1 */
    int d = sd_rand_range(-4, -5);     /* divisor 0, negative low end */
    check(a >= 5 && a <= 5 + 0x7FFF, "the driver's random range with hi = lo - 1 (divisor 0): lo + the raw number, no trap");
    check(b >= 0 && b <= 9 && c == 7, "and ordinary ranges still stay inside [lo, hi]");
    check(d >= -4 && d <= -4 + 0x7FFF, "a zero divisor with a negative low end");
}

} // namespace

extern "C" int port_selftest_snd(void)
{
    void (*saved)(void) = port_ax_get_callback();

    failures = 0;
    AXRegisterCallback(nullptr); /* drive voices by hand, without the driver's callback */
    AXInit();                    /* a clean pool (nothing has been acquired yet: no frame has run) */
    test_voices();
    test_acquire();
    test_completions();
    test_byte_order();
    test_dsp_decoder();
    test_dsp_gain();
    test_dsp_loop_and_pop();
    test_dsp_timing_equivalence();
    /* The same one-shot, loop and fade checks with the mixer running instead of the timing model. */
    port_audio_test_mixing(1);
    AXInit();
    test_voices();
    port_audio_test_mixing(0);
    AXInit();
    AXRegisterCallback(saved);
    test_driver();
    test_menu_sounds();
    test_shutdown_restart(); /* the title jingle's streams play until here; the next test wants a quiet driver */
    test_battle_banks();
    test_random_range();
    return failures;
}
