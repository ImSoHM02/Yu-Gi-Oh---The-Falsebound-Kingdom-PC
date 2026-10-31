/*
 * The SDK's own PADClamp, compiled from the decomp's src/dolphin/pad/PadClamp.c (the console's clamp, no copy): the port uses it
 * for scripted and recorded input (port_PADClamp_one in decomp_shims.c), while a real controller keeps Aurora's PADClamp, which
 * rescales the stick by max / (127 - min) before the octagon clamp (modern sticks reach 127, a GameCube stick about 100).
 * Renamed so that it sits beside Aurora's PADClamp; ClampStick and ClampTrigger are static in the file. port/docs/input.md,
 * "The stick clamp".
 */
#define PADClamp port_sdk_PADClamp
#define ClampRegion port_sdk_ClampRegion
#include "dolphin/pad/PadClamp.c"
