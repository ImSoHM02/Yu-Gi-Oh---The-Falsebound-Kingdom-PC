/*
 * Host-layout conversion of the THP movie files' own structures. See thp_convert.h and port/docs/file-conversion.md.
 */
#include "thp_convert.h"

#include <stdio.h>
#include <string.h>

#include <game/thp.h>

_Static_assert(sizeof(MovieHeader) == 0x30, "MovieHeader is the 0x30-byte THP file header");
_Static_assert(sizeof(MovieCompInfo) == 0x14, "MovieCompInfo is the 0x14-byte component table");
_Static_assert(sizeof(MovieVideoInfo) == 8 && sizeof(MovieAudioInfo) == 0xC, "component info sizes of THP 1.0");
_Static_assert(offsetof(MovieHeader, component_offset) == 0x20 && offsetof(MovieHeader, first_frame_offset) == 0x28,
               "the header fields the later reads are placed by");

/* What the header read told us about the open movie; the reads that follow are placed by it. */
static struct {
    int valid;
    char path[96];
    uint32_t max_buffer_size;
    uint32_t num_frames;
    uint32_t comp_offset;
    uint32_t first_frame_offset;
    uint32_t num_components; /* 0 until the component table has been read */
    unsigned frames;
    unsigned bad_frames;
} g_movie;

static uint32_t rd32(const uint8_t* p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void conv32(uint8_t* p)
{
    uint32_t v = rd32(p);

    memcpy(p, &v, sizeof(v)); /* the host's own order: a no-op on a big-endian host */
}

static unsigned conv_words(uint8_t* p, size_t first, size_t count)
{
    size_t i;

    for (i = 0; i < count; i++) {
        conv32(p + first + 4 * i);
    }
    return (unsigned)count;
}

static int is_thp_path(const char* path)
{
    size_t n;

    if (path == NULL) {
        return 0;
    }
    n = strlen(path);
    return n >= 5 && path[n - 4] == '.' && (path[n - 3] | 0x20) == 't' && (path[n - 2] | 0x20) == 'h' && (path[n - 1] | 0x20) == 'p';
}

void port_thp_forget(void)
{
    memset(&g_movie, 0, sizeof(g_movie));
}

unsigned port_thp_frames_converted(void)
{
    return g_movie.frames;
}

unsigned port_thp_bad_frames(void)
{
    return g_movie.bad_frames;
}

PortThpPart port_thp_convert_read(const char* path, void* data, size_t size, size_t offset, unsigned* words)
{
    uint8_t* p = (uint8_t*)data;
    PortThpPart part = PORT_THP_OTHER;
    unsigned n = 0;

    if (!is_thp_path(path) || data == NULL) {
        return PORT_THP_OTHER;
    }
    if (offset == 0 && size == sizeof(MovieHeader)) {
        /* "THP\0" stays a string; every other word of the header is a big-endian u32 (fps is the bits of an f32). */
        n = conv_words(p, offsetof(MovieHeader, version), (sizeof(MovieHeader) - offsetof(MovieHeader, version)) / 4);
        memset(&g_movie, 0, sizeof(g_movie));
        snprintf(g_movie.path, sizeof(g_movie.path), "%s", path);
        memcpy(&g_movie.max_buffer_size, p + offsetof(MovieHeader, max_buffer_size), 4);
        memcpy(&g_movie.num_frames, p + offsetof(MovieHeader, num_frames), 4);
        memcpy(&g_movie.comp_offset, p + offsetof(MovieHeader, component_offset), 4);
        memcpy(&g_movie.first_frame_offset, p + offsetof(MovieHeader, first_frame_offset), 4);
        g_movie.valid = memcmp(p, "THP", 4) == 0;
        part = PORT_THP_HEADER;
    } else if (!g_movie.valid || strcmp(path, g_movie.path) != 0) {
        printf("[thp] \"%s\": a read at %zu (%zu bytes) before its header was read: left as read\n", path, offset, size);
        return PORT_THP_OTHER;
    } else if (offset == g_movie.comp_offset && size == sizeof(MovieCompInfo)) {
        /* u32 count, then 16 bytes naming the components (0 video, 1 audio, 0xFF unused). */
        n = conv_words(p, offsetof(MovieCompInfo, num_components), 1);
        memcpy(&g_movie.num_components, p, 4);
        part = PORT_THP_COMPONENTS;
    } else if (offset >= g_movie.comp_offset + sizeof(MovieCompInfo) && offset < g_movie.first_frame_offset
               && (offset & 3) == 0 && size == sizeof(MovieVideoInfo)) {
        n = conv_words(p, 0, 2); /* width, height */
        part = PORT_THP_VIDEO_INFO;
    } else if (offset >= g_movie.comp_offset + sizeof(MovieCompInfo) && offset < g_movie.first_frame_offset
               && (offset & 3) == 0 && size == sizeof(MovieAudioInfo)) {
        n = conv_words(p, 0, 3); /* channels, frequency, samples */
        part = PORT_THP_AUDIO_INFO;
    } else if (offset >= g_movie.first_frame_offset && g_movie.num_components != 0 && g_movie.num_components <= 16
               && size >= 8 + 4 * (size_t)g_movie.num_components) {
        /* A frame: u32 size of the next frame, u32 size of the previous one, then u32 size of each component. */
        uint32_t next;

        n = conv_words(p, 0, 2 + g_movie.num_components);
        memcpy(&next, p, 4);
        g_movie.frames++;
        if (next > g_movie.max_buffer_size) {
            g_movie.bad_frames++;
            if (g_movie.bad_frames <= 3) {
                printf("[thp] \"%s\": the frame at %zu names a next frame of %u bytes, over the header's maximum %u\n", path,
                       offset, (unsigned)next, (unsigned)g_movie.max_buffer_size);
            }
        }
        part = PORT_THP_FRAME;
    } else {
        printf("[thp] \"%s\": a read at %zu (%zu bytes) that is none of the file's parts: left as read\n", path, offset, size);
        return PORT_THP_OTHER;
    }
    if (words != NULL) {
        *words = n;
    }
    return part;
}
