/*
 * Read access to Aurora's GX command stream (the FIFO buffer), for the frame-rate layer (port_framegen.c).
 *
 * Aurora's GX calls do not draw: they append real GX hardware commands (big-endian BP/CP/XF register writes, draws, display
 * lists inline) to one FIFO buffer, and a worker thread interprets them once the frame is active and the commands are
 * published (lib/gx/fifo.cpp, command_processor.cpp). The frame-rate layer holds a game tick's commands back (the frame is not
 * active while the tick runs, so nothing is published) and takes them out of the buffer at the end of the tick, to present them
 * more than once with interpolated matrices.
 *
 * The three functions below are Aurora's own non-inline functions of lib/gx/fifo.hpp; the header is internal to the library, so
 * they are declared here by hand. No Aurora source is changed. If Aurora renames them the link fails, which is the point.
 */
#include <cstdint>

namespace aurora::gx::fifo {
const uint8_t* get_buffer_data();
uint32_t get_buffer_size();
void clear_buffer();
} // namespace aurora::gx::fifo

extern "C" {

/* The bytes written to the FIFO since it was last drained, and how many. Valid until the next GX call or clear. */
const uint8_t* port_fifo_data(void)
{
    return aurora::gx::fifo::get_buffer_data();
}

uint32_t port_fifo_size(void)
{
    return aurora::gx::fifo::get_buffer_size();
}

/* Drops them without processing. Only valid while nothing is published (Aurora asserts it): the frame is not active. */
void port_fifo_discard(void)
{
    aurora::gx::fifo::clear_buffer();
}

} // extern "C"
