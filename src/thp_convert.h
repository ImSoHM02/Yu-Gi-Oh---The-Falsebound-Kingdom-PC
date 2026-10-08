/*
 * Host-layout conversion of the THP movie files' own structures (port/docs/file-conversion.md, "THP movies").
 *
 * The movie player (src/game/thp.c) reads a THP 1.0 file in pieces through the game's loader (request category 5):
 *   - the 0x30-byte file header (MovieHeader),
 *   - the 0x14-byte component table (MovieCompInfo: a u32 count and 16 one-byte component kinds),
 *   - one MovieVideoInfo (8 bytes) and one MovieAudioInfo (0xC bytes) per component,
 *   - then one read per frame, whose size comes from the previous frame's first word.
 * Every one of those is a run of big-endian u32 words that the player copies into its state and uses as numbers
 * (thp.c:340-520 and :660-690), and each frame starts with eight-plus bytes of the same kind: the next frame's size, the
 * previous frame's size, and one size per component. The converter swaps exactly those words in place, right after the
 * read and before the request's callback, in the hook of dvd_host.c (the same place the other file kinds are converted).
 *
 * What is NOT converted: the components themselves (the compressed video frame and the audio frame). Aurora's
 * THPVideoDecode and THPAudioDecode read them as the big-endian byte streams they are. The bytes of the file stay as they
 * are everywhere except the words listed above, and a converted read has the size it had.
 */
#ifndef PORT_THP_CONVERT_H
#define PORT_THP_CONVERT_H

#include <stddef.h>
#include <stdint.h>

typedef enum PortThpPart {
    PORT_THP_OTHER = 0,    /* not a THP read, or a read whose place in the file is not known: left alone */
    PORT_THP_HEADER,       /* MovieHeader: offset 0, 0x30 bytes */
    PORT_THP_COMPONENTS,   /* MovieCompInfo: at the header's component offset, 0x14 bytes */
    PORT_THP_VIDEO_INFO,   /* MovieVideoInfo: 8 bytes, behind the component table */
    PORT_THP_AUDIO_INFO,   /* MovieAudioInfo: 0xC bytes, behind the component table */
    PORT_THP_FRAME,        /* one frame: the size words at its start are converted */
} PortThpPart;

/*
 * `path` is the request's path (any directory part, case ignored: *.thp), `offset` and `size` the request's own
 * (the size the player asked for, not the 32-byte rounded length the disc read used), `data` the buffer that was just
 * read. Returns what the read was and converts it; the header read also remembers the file's layout, which the later
 * reads are placed by (a movie is always opened header first: thp.c stage 3). `words` (optional) receives how many u32
 * words were swapped. Calling it twice on the same buffer swaps the words back: call it once per read.
 */
PortThpPart port_thp_convert_read(const char* path, void* data, size_t size, size_t offset, unsigned* words);

/* Forgets the layout of the movie that was open (the self test starts from nothing). */
void port_thp_forget(void);

/* Statistics for the status line and the self test: frames converted, and frames whose next-size word exceeded the header's
 * max_buffer_size (a damaged file: the player would read past its buffer). */
unsigned port_thp_frames_converted(void);
unsigned port_thp_bad_frames(void);

#endif
