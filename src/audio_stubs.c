/*
 * Silent stand-ins for the audio SDK that the Konami sound driver (src/sound) and the movie player
 * (thp.c) call and that Aurora does not provide: AX voices, AXFX reverb, AI (DMA and stream), and the
 * two ARAM calls Aurora declares but does not define.
 *
 * Link bring-up only: the driver runs against these with no voice ever acquired, so it makes no sound.
 * TODO(port-runtime/audio): a host backend replaces this file. What the game expects of it, from the
 * callers: AXInit/AXRegisterCallback start a 3 ms (5 ms on later SDKs) frame callback that the driver
 * uses to step its voices (fn_800DC1E8); AXAcquireVoice hands out 64 voices that the driver programs
 * with sample addresses inside ARAM (ARGetBaseAddress() + its own offsets), pitch, volume and loop
 * data; the aux callback feeds the reverb; THP streams its audio through AIInitDMA/AIStartDMA double
 * buffers and reads AIGetDMAStartAddr to see which half is playing (thp.c).
 * Pointers: several callers hand a host pointer to a u32 parameter (thp.c AIInitDMA, the sound
 * driver's ARStartDMA/ARQPostRequest sources), which truncates on x64; the backend task must fix
 * those call sites (rule 2) rather than rely on the values stubbed here.
 */
#include <dolphin/ai.h>
#include <dolphin/ar.h>
#include <dolphin/ax.h>
#include <dolphin/axfx.h>

/* ---- AI ------------------------------------------------------------------------- */

static AIDCallback ai_dma_callback;
static uintptr_t ai_dma_start;
static u32 ai_dma_length;

void AIInit(u8* stack)
{
    (void)stack;
}

AIDCallback AIRegisterDMACallback(AIDCallback callback)
{
    AIDCallback old = ai_dma_callback;

    ai_dma_callback = callback;
    return old;
}

void AIInitDMA(uintptr_t start_addr, u32 length)
{
    ai_dma_start = start_addr;
    ai_dma_length = length;
}

void AIStartDMA(void)
{
}

/* Physical address of the DMA buffer in progress (thp.c adds 0x80000000 to turn it into a cached one). */
u32 AIGetDMAStartAddr(void)
{
    return (u32)ai_dma_start & 0x3FFFFFFF;
}

static u32 ai_stream_play_state;
static u8 ai_stream_vol_left;
static u8 ai_stream_vol_right;

void AISetStreamPlayState(u32 state)
{
    ai_stream_play_state = state;
}

void AISetStreamVolLeft(u8 vol)
{
    ai_stream_vol_left = vol;
}

void AISetStreamVolRight(u8 vol)
{
    ai_stream_vol_right = vol;
}

/* ---- AR (the two calls Aurora's AR.cpp lacks) ------------------------------------- */

/* First ARAM byte the game may use (the SDK reserves the low 16 KiB for the DSP). */
u32 ARGetBaseAddress(void)
{
    return 0x4000;
}

/*
 * TODO(port-runtime/audio): the sound driver's ARAM loads. Aurora keeps ARAM as host memory
 * (ARGetStorageAddress), but the main-memory address arrives truncated to u32 here, so the copy is
 * not attempted.
 */
void ARStartDMA(u32 type, u32 mainmem_addr, u32 aram_addr, u32 length)
{
    (void)type;
    (void)mainmem_addr;
    (void)aram_addr;
    (void)length;
}

/* ---- AX ------------------------------------------------------------------------------ */

void AXInit(void)
{
}

void AXQuit(void)
{
}

void AXSetMode(u32 mode)
{
    (void)mode;
}

void AXRegisterCallback(void (*callback)())
{
    (void)callback;
}

void AXRegisterAuxACallback(void (*callback)(void*, void*), void* context)
{
    (void)callback;
    (void)context;
}

/* No voice is ever handed out: the driver treats a NULL AXVPB as an unused slot. */
AXVPB* AXAcquireVoice(u32 priority, void (*callback)(void*), u32 userContext)
{
    (void)priority;
    (void)callback;
    (void)userContext;
    return NULL;
}

void AXSetVoicePriority(AXVPB* p, u32 priority)
{
    (void)p;
    (void)priority;
}

void AXSetVoiceState(AXVPB* p, u16 state)
{
    (void)p;
    (void)state;
}

void AXSetVoiceMix(AXVPB* p, AXPBMIX* mix)
{
    (void)p;
    (void)mix;
}

void AXSetVoiceVe(AXVPB* p, AXPBVE* ve)
{
    (void)p;
    (void)ve;
}

void AXSetVoiceVeDelta(AXVPB* p, s16 delta)
{
    (void)p;
    (void)delta;
}

void AXSetVoiceLoop(AXVPB* p, u16 loop)
{
    (void)p;
    (void)loop;
}

void AXSetVoiceLoopAddr(AXVPB* p, u32 addr)
{
    (void)p;
    (void)addr;
}

void AXSetVoiceEndAddr(AXVPB* p, u32 addr)
{
    (void)p;
    (void)addr;
}

void AXSetVoiceAdpcmLoop(AXVPB* p, AXPBADPCMLOOP* adpcmloop)
{
    (void)p;
    (void)adpcmloop;
}

/* ---- AXFX ---------------------------------------------------------------------------- */

int AXFXReverbStdInit(struct AXFX_REVERBSTD* rev)
{
    (void)rev;
    return 1;
}

void AXFXReverbStdCallback(struct AXFX_BUFFERUPDATE* bufferUpdate, struct AXFX_REVERBSTD* reverb)
{
    (void)bufferUpdate;
    (void)reverb;
}
