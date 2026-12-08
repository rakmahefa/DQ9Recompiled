// screen_layouts_math.h — the per-pixel arithmetic of the second screen's
// composition (screen_layouts.cpp).
//
// Kept in a header with no framework dependency so tests/ can prove, for every
// possible input, that the spellings the compositor now uses give exactly the
// numbers the original expressions gave. The compositor runs over 256x192
// pixels per presented frame, so a cheaper spelling of the same arithmetic is
// worth having, but only if it is bit-identical: these pixels are player
// output.
#pragma once

#include <cstdint>

namespace dq9::layout {

// The darkest channel of an RGB pixel (0xRRGGBB; the alpha byte is ignored, as
// the compositor masks it before every use). Was std::min({r, g, b}), whose
// initializer_list built a stack array per pixel.
inline uint32_t ChannelMin(uint32_t rgb) {
    const uint32_t r = (rgb >> 16) & 0xFFu;
    const uint32_t g = (rgb >> 8) & 0xFFu;
    const uint32_t b = rgb & 0xFFu;
    return r < g ? (r < b ? r : b) : (g < b ? g : b);
}

// The brightest channel, same contract. Was std::max({r, g, b}).
inline uint32_t ChannelMax(uint32_t rgb) {
    const uint32_t r = (rgb >> 16) & 0xFFu;
    const uint32_t g = (rgb >> 8) & 0xFFu;
    const uint32_t b = rgb & 0xFFu;
    return r > g ? (r > b ? r : b) : (g > b ? g : b);
}

// The see-through alpha of a pixel whose darkest channel is `low`, for a fill
// of `fill` (0..255): nothing on dark pixels, the fill on mid greys, solid on
// the near-white frames and letters. This is the original expression, kept
// verbatim as the single definition; SeeThrough applies it through a 256-entry
// table instead of per pixel (it no longer divides per pixel).
inline uint32_t AlphaForLow(uint32_t low, uint32_t fill) {
    constexpr uint32_t kFrom = 204, kTo = 235;
    const uint32_t t = low <= kFrom ? 0
        : low >= kTo ? 256 : (low - kFrom) * 256 / (kTo - kFrom);
    const uint32_t smooth = t * t * (768 - 2 * t) / 65536;  // 0..256
    return fill + (255 - fill) * smooth / 256;
}

// The table SeeThrough builds once per call: one entry per possible darkest
// channel.
inline void BuildAlphaTable(uint32_t fill, uint32_t table[256]) {
    for (uint32_t low = 0; low < 256; ++low) table[low] = AlphaForLow(low, fill);
}

}  // namespace dq9::layout
