#pragma once
// The XDK's D3DRS indices (gpu/state.h's kRs*) are the XDK's, so they come from the image's config: the RS_* keys of
// xdk/<build>/layout.toml reach the program as XDK_ macros (XDK_<key>) in the image's generated image_symbols.h, as every other
// layout key does. A state the XDK lacks is -1 there, 0xFFFFFFFF here (gpu::kRsAbsent).
//
// SDK code built without an image (the checks and tools that include state.h) finds no image_symbols.h and names an XDK
// instead, with -DGREENLIGHT_STATE_XDK=<build>; none named is 4432. The headers it takes the numbers from are made from the
// layouts by tools/render_states.py, which --check compares with them.
#if __has_include("image_symbols.h")
#include "image_symbols.h"
#ifndef XDK_RS_Max
#error "this image's layout.toml has no RS_* render state keys: add the XDK's, as xdk/4432/layout.toml has"
#endif
#else
#ifndef GREENLIGHT_STATE_XDK
#define GREENLIGHT_STATE_XDK 4432
#endif
#if GREENLIGHT_STATE_XDK == 4432
#include "gpu/render_states_4432.h"
#elif GREENLIGHT_STATE_XDK == 5455
#include "gpu/render_states_5455.h"
#else
#error "GREENLIGHT_STATE_XDK names an XDK without render state keys: 4432 or 5455"
#endif
#endif
