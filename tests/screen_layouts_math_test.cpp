// Exact-equivalence check for the second screen's composition arithmetic
// (src/hooks/screen_layouts_math.h, used by src/hooks/screen_layouts.cpp).
//
// The compositor runs over 256x192 pixels per presented frame, so its
// per-pixel spelling was made cheaper: a 256-entry alpha table instead of two
// divisions per pixel, and plain comparisons instead of std::min({...}) /
// std::max({...}) initializer lists. Those pixels are player output, so the
// cheaper spelling has to be bit-identical. This test proves that over the
// whole input space, with the original expressions kept verbatim as the
// reference:
//
//   * ChannelMin / ChannelMax over every 24-bit pixel (plus samples with the
//     alpha byte set, which the compositor masks before use);
//   * AlphaForLow and BuildAlphaTable over every darkest channel and every
//     fill value 0..255 (the settings produce fill = opacity * 255 / 100);
//   * the composed output alpha << 24 | rgb for the same space.
//
// No ROM, no generated banks and no framework are involved:
//
//   g++ -std=c++20 -O2 -I src/hooks tests/screen_layouts_math_test.cpp -o
//       build/dq9_layout_math_test && ./build/dq9_layout_math_test
//
// or through CMake: build the dq9_layout_math_test target and run ctest.
#include <algorithm>
#include <cstdint>
#include <cstdio>

#include "screen_layouts_math.h"

namespace {

int g_failures = 0;

void Expect(bool ok, const char* what, uint32_t a, uint32_t b, uint32_t c) {
    if (ok) return;
    if (g_failures < 20)
        std::printf("FAIL %s: a=%u b=%u c=%u\n", what, a, b, c);
    ++g_failures;
}

// ---- the original expressions, verbatim ------------------------------------

uint32_t OriginalMin(uint32_t rgb) {
    return std::min({rgb >> 16, (rgb >> 8) & 0xFFu, rgb & 0xFFu});
}

uint32_t OriginalMax(uint32_t rgb) {
    return std::max({rgb >> 16, (rgb >> 8) & 0xFFu, rgb & 0xFFu});
}

uint32_t OriginalAlpha(uint32_t low, uint32_t fill) {
    constexpr uint32_t kFrom = 204, kTo = 235;
    const uint32_t t = low <= kFrom ? 0
        : low >= kTo ? 256 : (low - kFrom) * 256 / (kTo - kFrom);
    const uint32_t smooth = t * t * (768 - 2 * t) / 65536;  // 0..256
    return fill + (255 - fill) * smooth / 256;
}

}  // namespace

int main() {
    // ---- channels, every 24-bit pixel --------------------------------------
    for (uint32_t rgb = 0; rgb <= 0xFFFFFFu; ++rgb) {
        Expect(dq9::layout::ChannelMin(rgb) == OriginalMin(rgb),
               "ChannelMin", rgb, dq9::layout::ChannelMin(rgb),
               OriginalMin(rgb));
        Expect(dq9::layout::ChannelMax(rgb) == OriginalMax(rgb),
               "ChannelMax", rgb, dq9::layout::ChannelMax(rgb),
               OriginalMax(rgb));
    }
    // The alpha byte: the compositor masks it first, and the header ignores it
    // the same way (r is masked, g and b already are).
    for (uint32_t high = 1; high < 256; ++high) {
        const uint32_t rgb = high << 24 | 0x123456u;
        Expect(dq9::layout::ChannelMin(rgb) == OriginalMin(rgb & 0xFFFFFFu),
               "ChannelMin alpha byte", rgb, dq9::layout::ChannelMin(rgb),
               OriginalMin(rgb & 0xFFFFFFu));
        Expect(dq9::layout::ChannelMax(rgb) == OriginalMax(rgb & 0xFFFFFFu),
               "ChannelMax alpha byte", rgb, dq9::layout::ChannelMax(rgb),
               OriginalMax(rgb & 0xFFFFFFu));
    }

    // ---- the alpha ramp, every darkest channel and every fill --------------
    for (uint32_t fill = 0; fill < 256; ++fill) {
        uint32_t table[256];
        dq9::layout::BuildAlphaTable(fill, table);
        for (uint32_t low = 0; low < 256; ++low) {
            const uint32_t want = OriginalAlpha(low, fill);
            Expect(dq9::layout::AlphaForLow(low, fill) == want,
                   "AlphaForLow", low, fill,
                   dq9::layout::AlphaForLow(low, fill));
            Expect(table[low] == want, "BuildAlphaTable", low, fill, table[low]);
            // What SeeThrough writes, for a pixel of this darkest channel.
            const uint32_t rgb = low << 16 | (low + 1) % 256 << 8 | (low + 2) % 256;
            const uint32_t composed = table[dq9::layout::ChannelMin(rgb)] << 24 | rgb;
            const uint32_t expected = OriginalAlpha(OriginalMin(rgb), fill) << 24 | rgb;
            Expect(composed == expected, "composed pixel", rgb, fill, composed);
        }
    }

    // ---- the compositor's settings give fill = opacity * 255 / 100 ----------
    // (Display > Screen layout > Map / Battle opacity, 0..100.)
    for (int opacity = 0; opacity <= 100; ++opacity) {
        const uint32_t fill = uint32_t(opacity) * 255 / 100;
        uint32_t table[256];
        dq9::layout::BuildAlphaTable(fill, table);
        for (uint32_t low = 0; low < 256; ++low)
            Expect(table[low] == OriginalAlpha(low, fill),
                   "settings fill", low, fill, table[low]);
    }

    if (g_failures) {
        std::printf("%d mismatch(es)\n", g_failures);
        return 1;
    }
    std::printf("ok: channels, alpha ramp and composed pixels are bit-identical\n");
    return 0;
}
