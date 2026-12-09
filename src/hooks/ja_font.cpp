// Japanese characters for the Japanese release. The Europe build's two fonts
// (data/pack_lv5/fi_<f>.bin + fd_<f>.bin, f = s7 and me) are Latin only: an
// index of byte sequences ("A", "<'e>") with a width and a column each, and
// one 1bpp strip 12 rows tall holding every glyph side by side. They are
// loaded into a boot heap of 37 KB (0x02114EC4, size 0x9478) that has no
// room for more.
//
// A folder converted from the Japanese ROM carries the Japanese release's
// fonts at the end of data/pack/font.gp2 (scripts/ja-convert.py, font_ops),
// which the Europe build never reads from. Once the game has loaded its
// fonts, this builds a copy of each with the Japanese glyphs added after the
// Latin ones, keyed by their 2-byte Shift JIS codes (the converted text is
// Shift JIS), maps the copies into the ARM9's slot-2 ROM range
// (nds_bus_map_title_rom) and points the game's font table at them. The
// game's own code then lays out and draws them like any other glyph:
//
//   * me (message windows, menus): the 12 px glyphs (f12.mes, font12.mes,
//     the per-scene kanji sets), columns 1-11 of their 12 (column 0 is the
//     spacing), so with the game's 1 px gap they advance 12 px, as the
//     Japanese release lays its lines out;
//   * s7 (the narrow font): the 10 px ones, columns 1-9, a row down, where
//     there is one; else the 12 px one.
//
// The game keeps a glyph's index in a byte only for the kerning search
// (0x020425F4 takes prev & 0xFF and cur & 0xFF), so an index whose low byte
// is a glyph of the kerning table would pick up a Latin pair's adjustment.
// Those indices get filler entries ("\xFF\xFF", which no text holds).
//
// Names (the hero's, the companions') are kept as one byte per glyph index
// (0x020426CC text -> indices, 0x02042774 back; 0 ends, 0xFF is a space),
// through font 0 on the name keyboard and font 1 elsewhere. So both copies
// share their first 256 glyphs: the Latin ones a name may hold
// (kKeepLatin, at the index font 1 gives them, as saved names have them),
// then the kana of the Japanese name keyboard (kNameKana) in the free
// slots. The other Latin glyphs move past them, and the kerning pairs that
// name one of those are dropped.
//
// The glyph searches (0x020424F4 index, 0x0204255C entry) are linear scans
// with memcmp; with some 1800 glyphs they are done natively here
// (Dq9GlyphIndex, Dq9GlyphEntry), with the same result for every font.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "io.h"
#include "title_hooks.h"

#include "l5_archive.h"
#include "lang.h"

namespace {

using l5::Bytes;

constexpr uint32_t kIndexTable = 0x0210782Cu;   // fi_<f> per font: s7, me
constexpr uint32_t kBitmapTable = 0x02107834u;  // fd_<f> per font
constexpr int kFonts = 2;
constexpr uint32_t kRomBase = 0x09000000u;
constexpr int kRows = 12;
constexpr char kFontFile[] = "data/pack/font.gp2";
constexpr char kTrailer[8] = {'D', 'Q', '9', 'J', 'F', 'O', 'N', 'T'};

// Latin glyphs that keep their index below 256: font 1's first 70 (space,
// the arrows, digits and letters), the kerned ones and common punctuation.
constexpr const char* kKeepLatin[] = {
    "< >", "//", "/", ",", "'", "<capslock>", "<shift>", "<back>",
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9",
    "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
    "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z",
    "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l", "m",
    "n", "o", "p", "q", "r", "s", "t", "u", "v", "w", "x", "y", "z",
    ".", "<,>", "<`A>", "<'A>", "<^A>", "<:A>", "<AE>",
    "*", "!", "?", "-", "<->", ":", "&", "(", ")", "+", "=",
};

// The Shift JIS codes the Japanese name keyboard types (hiragana, their
// voiced forms, katakana, theirs, and the symbols), which a name byte must
// hold.
constexpr uint16_t kNameKana[] = {
    0x82A0, 0x82A2, 0x82A4, 0x82A6, 0x82A8, 0x82A9, 0x82AB, 0x82AD, 0x82AF,
    0x82B1, 0x82B3, 0x82B5, 0x82B7, 0x82B9, 0x82BB, 0x82BD, 0x82BF, 0x82C2,
    0x82C4, 0x82C6, 0x82C8, 0x82C9, 0x82CA, 0x82CB, 0x82CC, 0x82CD, 0x82D0,
    0x82D3, 0x82D6, 0x82D9, 0x82DC, 0x82DD, 0x82DE, 0x82DF, 0x82E0, 0x82E2,
    0x82E4, 0x82E6, 0x82E7, 0x82E8, 0x82E9, 0x82EA, 0x82EB, 0x82ED, 0x82F0,
    0x82F1, 0x829F, 0x82A1, 0x82A3, 0x82A5, 0x82A7, 0x82E1, 0x82E3, 0x82E5,
    0x82C1, 0x82AA, 0x82AC, 0x82AE, 0x82B0, 0x82B2, 0x82B4, 0x82B6, 0x82B8,
    0x82BA, 0x82BC, 0x82BE, 0x82C0, 0x82C3, 0x82C5, 0x82C7, 0x82CE, 0x82CF,
    0x82D1, 0x82D2, 0x82D4, 0x82D5, 0x82D7, 0x82D8, 0x82DA, 0x82DB, 0x8341,
    0x8343, 0x8345, 0x8347, 0x8349, 0x834A, 0x834C, 0x834E, 0x8350, 0x8352,
    0x8354, 0x8356, 0x8358, 0x835A, 0x835C, 0x835E, 0x8360, 0x8363, 0x8365,
    0x8367, 0x8369, 0x836A, 0x836B, 0x836C, 0x836D, 0x836E, 0x8371, 0x8374,
    0x8377, 0x837A, 0x837D, 0x837E, 0x8380, 0x8381, 0x8382, 0x8384, 0x8386,
    0x8388, 0x8389, 0x838A, 0x838B, 0x838C, 0x838D, 0x838F, 0x8392, 0x8393,
    0x8340, 0x8342, 0x8344, 0x8346, 0x8348, 0x8383, 0x8385, 0x8387, 0x8362,
    0x8394, 0x834B, 0x834D, 0x834F, 0x8351, 0x8353, 0x8355, 0x8357, 0x8359,
    0x835B, 0x835D, 0x835F, 0x8361, 0x8364, 0x8366, 0x8368, 0x836F, 0x8370,
    0x8372, 0x8373, 0x8375, 0x8376, 0x8378, 0x8379, 0x837B, 0x837C, 0x815B,
    0x8144, 0x8163, 0x8148, 0x8149,
};

// Voicing on the name keyboard: base kana, mark (1 = dakuten 0x814A,
// 2 = handakuten 0x814B), the voiced kana.
struct Voicing {
    uint16_t base;
    uint8_t mark;
    uint16_t voiced;
};
constexpr Voicing kVoicing[] = {
    {0x82A9, 1, 0x82AA}, {0x82AB, 1, 0x82AC}, {0x82AD, 1, 0x82AE}, {0x82AF, 1, 0x82B0},
    {0x82B1, 1, 0x82B2}, {0x82B3, 1, 0x82B4}, {0x82B5, 1, 0x82B6}, {0x82B7, 1, 0x82B8},
    {0x82B9, 1, 0x82BA}, {0x82BB, 1, 0x82BC}, {0x82BD, 1, 0x82BE}, {0x82BF, 1, 0x82C0},
    {0x82C2, 1, 0x82C3}, {0x82C4, 1, 0x82C5}, {0x82C6, 1, 0x82C7}, {0x82CD, 1, 0x82CE},
    {0x82CD, 2, 0x82CF}, {0x82D0, 1, 0x82D1}, {0x82D0, 2, 0x82D2}, {0x82D3, 1, 0x82D4},
    {0x82D3, 2, 0x82D5}, {0x82D6, 1, 0x82D7}, {0x82D6, 2, 0x82D8}, {0x82D9, 1, 0x82DA},
    {0x82D9, 2, 0x82DB}, {0x8345, 1, 0x8394}, {0x834A, 1, 0x834B}, {0x834C, 1, 0x834D},
    {0x834E, 1, 0x834F}, {0x8350, 1, 0x8351}, {0x8352, 1, 0x8353}, {0x8354, 1, 0x8355},
    {0x8356, 1, 0x8357}, {0x8358, 1, 0x8359}, {0x835A, 1, 0x835B}, {0x835C, 1, 0x835D},
    {0x835E, 1, 0x835F}, {0x8360, 1, 0x8361}, {0x8363, 1, 0x8364}, {0x8365, 1, 0x8366},
    {0x8367, 1, 0x8368}, {0x836E, 1, 0x836F}, {0x836E, 2, 0x8370}, {0x8371, 1, 0x8372},
    {0x8371, 2, 0x8373}, {0x8374, 1, 0x8375}, {0x8374, 2, 0x8376}, {0x8377, 1, 0x8378},
    {0x8377, 2, 0x8379}, {0x837A, 1, 0x837B}, {0x837A, 2, 0x837C},
};

// A Japanese glyph: rows of `width` pixels, bit c of row r = pixel
// (first + c, r) of the source.
struct Glyph {
    int width = 0;
    int top = 0;  // the strip row of its first row
    std::vector<uint16_t> rows;
};

using GlyphSet = std::map<uint16_t, Glyph>;  // by Shift JIS code

// A .mes font: u8 bytes per glyph, u8 0, u8 width, height, ?, u8 0, u16
// count, u32 offset of the codes (big-endian u16), u32 offset of the
// bitmaps (row-major, LSB first, rows not padded). Adds the glyphs of
// `size` x `size` fonts not in `out` yet, columns 1..size-1.
void AddMes(const Bytes& d, int size, int top, GlyphSet* out) {
    if (d.size() < 16) return;
    const size_t bpg = d[0];
    if (d[2] != size || d[3] != size || bpg * 8 < size_t(size * size)) return;
    const size_t count = l5::U16(&d[6]);
    const size_t codes = l5::U32(&d[8]), bitmaps = l5::U32(&d[12]);
    if (codes + count * 2 > d.size() || bitmaps + count * bpg > d.size()) return;
    for (size_t i = 0; i < count; ++i) {
        const uint16_t code = static_cast<uint16_t>(d[codes + 2 * i] << 8 | d[codes + 2 * i + 1]);
        if (!code || out->count(code)) continue;
        const uint8_t* b = &d[bitmaps + i * bpg];
        Glyph g;
        g.width = size - 1;
        g.top = top;
        for (int r = 0; r < size; ++r) {
            uint16_t row = 0;
            for (int c = 1; c < size; ++c) {
                const int bit = r * size + c;
                if (b[bit >> 3] >> (bit & 7) & 1) row |= uint16_t(1u << (c - 1));
            }
            g.rows.push_back(row);
        }
        (*out)[code] = std::move(g);
    }
}

// The members of a GPC2 or NARC, decoded, in name order.
std::vector<std::pair<std::string, Bytes>> Members(const Bytes& data) {
    l5::Archive a;
    a.data = data;
    std::vector<std::pair<std::string, Bytes>> out;
    const bool gpc2 = data.size() >= 4 && !std::memcmp(data.data(), "GPC2", 4);
    const bool narc = data.size() >= 4 && !std::memcmp(data.data(), "NARC", 4);
    if (!(gpc2 ? l5::ReadGpc2(&a) : narc && l5::ReadNarc(&a))) return out;
    for (const auto& [name, m] : a.members) {
        Bytes b;
        if (m.block) {
            if (!l5::Decompress(a.data, m.offset, &b, nullptr)) continue;
        } else {
            b.assign(a.data.begin() + m.offset, a.data.begin() + m.offset + m.size);
        }
        out.emplace_back(name, std::move(b));
    }
    std::sort(out.begin(), out.end(),
              [](const auto& x, const auto& y) { return x.first < y.first; });
    return out;
}

bool EndsWith(const std::string& s, const char* tail) {
    const size_t n = std::strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

// The `size` px glyphs of the Japanese release: its base fonts first
// (`base` names, in order), then the rest of font_lv5.gp2 (loose .mes,
// then those in its .pac NARCs), then font.gp2's per-scene sets. Where two
// fonts draw a code differently (a few icons) the first wins.
void Collect(const std::vector<std::pair<std::string, Bytes>>& lv5,
             const std::vector<std::pair<std::string, Bytes>>& scenes,
             int size, int top, std::initializer_list<const char*> base,
             GlyphSet* out) {
    for (const char* name : base)
        for (const auto& [n, d] : lv5)
            if (n == name) AddMes(d, size, top, out);
    for (const auto& [n, d] : lv5)
        if (EndsWith(n, ".mes")) AddMes(d, size, top, out);
    for (const auto& [n, d] : lv5) {
        if (!EndsWith(n, ".pac")) continue;
        for (const auto& [mn, md] : Members(d))
            if (EndsWith(mn, ".mes")) AddMes(md, size, top, out);
    }
    for (const auto& [n, d] : scenes)
        if (EndsWith(n, ".mes")) AddMes(d, size, top, out);
}

// The fonts as built, and per font the glyph indices by first byte of their
// sequence (in index order), for the native searches.
struct Built {
    uint32_t index = 0;   // guest address of the fi copy
    uint32_t bitmap = 0;  // and of the fd copy
    uint32_t count = 0;
    uint32_t entries = 0;
    std::array<std::vector<uint16_t>, 256> by_first;
};

Bytes g_rom;
Built g_built[kFonts];

void Put32(Bytes* b, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) (*b)[at + i] = uint8_t(v >> (8 * i));
}

void Put16(Bytes* b, size_t at, uint32_t v) {
    (*b)[at] = uint8_t(v);
    (*b)[at + 1] = uint8_t(v >> 8);
}

size_t Align(Bytes* b, size_t n) {
    b->resize((b->size() + n - 1) / n * n);
    return b->size();
}

// What each of the first 256 glyph indices holds in both fonts.
struct Slot {
    int kind = 0;  // 0 nothing (a filler), 1 a Latin glyph, 2 a kana
    Bytes seq;     // kind 1
    uint16_t code = 0;  // kind 2
};
using Layout = std::array<Slot, 256>;

// A glyph entry as built.
struct Entry {
    Bytes seq;
    int8_t width;
    uint8_t len_flags;
    uint32_t column;
};

Entry Filler() { return {{0xFF, 0xFF}, 0, 2, 0}; }

// The glyph entries of font `f` as the game loaded it.
std::vector<Entry> GameEntries(int f) {
    std::vector<Entry> out;
    const uint32_t fi = bus_read_u32(kIndexTable + 4u * f);
    if (!fi) return out;
    const uint32_t count = bus_read_u32(fi + 4u);
    const uint32_t entries = bus_read_u32(fi + 16u);
    if (count > 0x1000u) return out;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t e = entries + 8u * i;
        Entry x;
        const uint32_t seq = bus_read_u32(e);
        x.width = static_cast<int8_t>(bus_read_u8(e + 4u));
        x.len_flags = bus_read_u8(e + 5u);
        x.column = bus_read_u16(e + 6u);
        for (uint32_t k = 0; k < (x.len_flags & 0x3Fu); ++k) x.seq.push_back(bus_read_u8(seq + k));
        out.push_back(std::move(x));
    }
    return out;
}

// The shared first 256 glyphs: kKeepLatin where font 1 has them, kNameKana
// in the slots left (not 0, the end of a name, nor 0xFF, a space).
bool MakeLayout(const GlyphSet& kana, Layout* out) {
    const std::vector<Entry> me = GameEntries(1);
    for (const char* s : kKeepLatin) {
        const Bytes seq(s, s + std::strlen(s));
        for (size_t i = 0; i < me.size() && i < 256; ++i) {
            if (me[i].seq != seq) continue;
            (*out)[i].kind = 1;
            (*out)[i].seq = seq;
            break;
        }
    }
    size_t next = 0;
    for (int s = 1; s < 255 && next < std::size(kNameKana); ++s) {
        if ((*out)[s].kind) continue;
        while (next < std::size(kNameKana) && !kana.count(kNameKana[next])) ++next;
        if (next == std::size(kNameKana)) break;
        (*out)[s].kind = 2;
        (*out)[s].code = kNameKana[next++];
    }
    if (next < std::size(kNameKana)) {
        std::fprintf(stderr, "[ja-font] no room for %zu name kana\n", std::size(kNameKana) - next);
        return false;
    }
    return true;
}

// Appends to `rom` font `f` as the game loaded it plus `glyphs`, its first
// 256 glyphs as `layout` says, and records it in `built`. False (rom
// unchanged) if it does not fit.
bool BuildFont(int f, const GlyphSet& glyphs, const Layout& layout, Bytes* rom, Built* built) {
    const uint32_t fi = bus_read_u32(kIndexTable + 4u * f);
    const uint32_t fd = bus_read_u32(kBitmapTable + 4u * f);
    if (!fi || !fd) return false;
    const uint32_t count = bus_read_u32(fi + 4u);
    const uint32_t kerns = bus_read_u32(fi + 8u);
    const uint32_t kern_table = bus_read_u32(fi + 12u);
    const uint32_t width = bus_read_u16(fd + 4u);
    const uint32_t height = bus_read_u16(fd + 6u);
    const uint32_t bitmap = bus_read_u32(fd + 12u);
    if (height != kRows || (width & 7u) || count > 0x1000u || kerns > 0x1000u) return false;
    const std::vector<Entry> game = GameEntries(f);

    // The game's glyphs keep their columns of the strip; the Japanese ones
    // are added after it.
    uint32_t column = width;
    std::vector<std::pair<uint32_t, const Glyph*>> placed;
    const auto japanese = [&](uint16_t code, const Glyph& g) {
        placed.emplace_back(column, &g);
        Entry e{{uint8_t(code >> 8), uint8_t(code)}, int8_t(g.width), 2, column};
        column += g.width;
        return e;
    };

    // The first 256.
    std::vector<Entry> list(256, Filler());
    std::vector<int> moved(game.size(), -1);  // game index -> new index
    std::vector<bool> taken(game.size());
    std::vector<bool> done(65536);
    for (int s = 0; s < 256; ++s) {
        const Slot& slot = layout[s];
        if (slot.kind == 1) {
            for (size_t i = 0; i < game.size(); ++i) {
                if (taken[i] || game[i].seq != slot.seq) continue;
                taken[i] = true;
                moved[i] = s;
                list[s] = game[i];
                break;
            }
        } else if (slot.kind == 2) {
            const auto it = glyphs.find(slot.code);
            if (it == glyphs.end()) continue;
            list[s] = japanese(slot.code, it->second);
            done[slot.code] = true;
        }
    }

    // The kerning pairs between glyphs still below 256 (the kerning search
    // takes indices & 0xFF).
    Bytes kern;
    bool kerned[256] = {};
    for (uint32_t i = 0; i < kerns; ++i) {
        const uint32_t k = kern_table + 4u * i;
        const uint8_t a = bus_read_u8(k), b = bus_read_u8(k + 1u);
        if (a >= game.size() || b >= game.size() || moved[a] < 0 || moved[b] < 0) continue;
        kern.push_back(uint8_t(moved[a]));
        kern.push_back(uint8_t(moved[b]));
        kern.push_back(bus_read_u8(k + 2u));
        kern.push_back(bus_read_u8(k + 3u));
        kerned[moved[a]] = kerned[moved[b]] = true;
    }

    // The rest: the game's other glyphs, then the Japanese ones. An index
    // whose low byte is a kerned glyph's gets a filler instead.
    const auto room = [&] {
        while (kerned[list.size() & 0xFFu]) list.push_back(Filler());
    };
    for (size_t i = 0; i < game.size(); ++i) {
        if (taken[i]) continue;
        room();
        list.push_back(game[i]);
    }
    for (const auto& [code, g] : glyphs) {
        if (done[code]) continue;
        room();
        list.push_back(japanese(code, g));
    }
    const uint32_t new_width = (column + 7u) & ~7u;
    if (new_width > 0xFFFFu || list.size() > 0xFFFFu) return false;

    Bytes out = *rom;
    const auto guest = [&](size_t at) { return kRomBase + uint32_t(at); };
    // fi: header, kerning pairs, entries, sequences.
    const size_t at_fi = Align(&out, 4);
    out.resize(at_fi + 24);
    for (int i = 0; i < 4; ++i) out[at_fi + i] = bus_read_u8(fi + i);
    Put32(&out, at_fi + 4, uint32_t(list.size()));
    Put32(&out, at_fi + 8, uint32_t(kern.size() / 4));
    const size_t at_kern = out.size();
    out.insert(out.end(), kern.begin(), kern.end());
    const size_t at_entries = Align(&out, 4);
    out.resize(at_entries + 8 * list.size());
    const size_t at_pool = out.size();
    for (size_t i = 0; i < list.size(); ++i) {
        const size_t e = at_entries + 8 * i;
        Put32(&out, e, guest(out.size()));
        out[e + 4] = uint8_t(list[i].width);
        out[e + 5] = list[i].len_flags;
        Put16(&out, e + 6, list[i].column);
        // NUL-terminated as the game's: 0x020654C8 draws a cell by passing
        // its sequence to the string drawer 0x0204F42C.
        out.insert(out.end(), list[i].seq.begin(), list[i].seq.end());
        out.push_back(0);
    }
    Put32(&out, at_fi + 12, guest(at_kern));
    Put32(&out, at_fi + 16, guest(at_entries));
    Put32(&out, at_fi + 20, guest(at_pool));

    // fd: header, the strip (the game's columns, then the new ones).
    const size_t at_fd = Align(&out, 4);
    const uint32_t stride = width / 8u, new_stride = new_width / 8u;
    out.resize(at_fd + 16 + size_t{new_stride} * kRows);
    for (int i = 0; i < 4; ++i) out[at_fd + i] = bus_read_u8(fd + i);
    Put16(&out, at_fd + 4, new_width);
    Put16(&out, at_fd + 6, kRows);
    Put32(&out, at_fd + 8, new_stride * kRows);
    Put32(&out, at_fd + 12, guest(at_fd + 16));
    uint8_t* strip = &out[at_fd + 16];
    for (uint32_t r = 0; r < kRows; ++r)
        for (uint32_t x = 0; x < stride; ++x)
            strip[r * new_stride + x] = bus_read_u8(bitmap + r * stride + x);
    for (const auto& [col, g] : placed) {
        for (size_t r = 0; r < g->rows.size(); ++r) {
            const size_t y = size_t(g->top) + r;
            if (y >= kRows) break;
            for (int c = 0; c < g->width; ++c) {
                if (!(g->rows[r] >> c & 1)) continue;
                const uint32_t x = col + uint32_t(c);
                strip[y * new_stride + x / 8] |= uint8_t(0x80u >> (x & 7u));
            }
        }
    }

    *rom = std::move(out);
    built->index = guest(at_fi);
    built->bitmap = guest(at_fd);
    built->count = uint32_t(list.size());
    built->entries = guest(at_entries);
    for (auto& v : built->by_first) v.clear();
    for (size_t i = 0; i < list.size(); ++i) {
        const Bytes& s = list[i].seq;
        if (s.empty()) {
            for (auto& v : built->by_first) v.push_back(uint16_t(i));
        } else {
            built->by_first[s[0]].push_back(uint16_t(i));
        }
    }
    return true;
}

const Built* BuiltFor(uint32_t index) {
    if (index < kRomBase) return nullptr;
    for (const Built& b : g_built)
        if (b.index && b.index == index) return &b;
    return nullptr;
}

// memcmp(seq, guest str, len) == 0, as 0x02001AEC.
bool SameGuest(uint32_t seq, uint32_t str, uint32_t len) {
    for (uint32_t k = 0; k < len; ++k)
        if (bus_read_u8(seq + k) != bus_read_u8(str + k)) return false;
    return true;
}

// The index of the first glyph of font `font` whose sequence starts the
// text at `str`, or -1, as 0x020424F4 finds it.
int32_t FindGlyph(uint32_t str, uint32_t font) {
    const uint32_t index = bus_read_u32(kIndexTable + 4u * font);
    const uint32_t entries = bus_read_u32(index + 16u);
    if (const Built* b = BuiltFor(index)) {
        const uint8_t first = bus_read_u8(str);
        for (const uint16_t i : b->by_first[first]) {
            const uint32_t e = b->entries + 8u * i;
            if (SameGuest(bus_read_u32(e), str, bus_read_u8(e + 5u) & 0x3Fu)) return i;
        }
        return -1;
    }
    const uint32_t count = bus_read_u32(index + 4u);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t e = entries + 8u * i;
        if (SameGuest(bus_read_u32(e), str, bus_read_u8(e + 5u) & 0x3Fu))
            return static_cast<int32_t>(i);
    }
    return -1;
}

bool g_ja_fonts = false;

}  // namespace

namespace dq9 {
uint32_t TextLanguage() {
    return g_ja_fonts ? 6u : bus_read_u8(kGameTextLanguage);
}
}  // namespace dq9

// After the game loads its fonts (0x02042954, before its last call): adds
// the Japanese glyphs when the cartridge carries them.
NDS_TITLE_HOOK void Dq9JaFont() {
    for (Built& b : g_built) b = Built{};
    g_ja_fonts = false;
    nds_bus_map_title_rom(0, nullptr, 0);
    const uint8_t* file = nullptr;
    uint32_t size = 0;
    if (!nds_io_cartridge_file(kFontFile, &file, &size) || size < 16 ||
        std::memcmp(file + size - 16, kTrailer, 8) != 0)
        return;
    const uint32_t at = l5::U32(file + size - 8), base_size = l5::U32(file + size - 4);
    if (at > size - 16 || base_size > size - 16 - at) return;
    const Bytes scenes_file(file, file + at);
    const Bytes base_file(file + at, file + at + base_size);
    const auto scenes = Members(scenes_file);
    const auto base = Members(base_file);

    GlyphSet f12, f10;
    Collect(base, scenes, 12, 0, {"f12.mes", "font12.mes"}, &f12);
    Collect(base, scenes, 10, 1, {"f10.mes", "font10.mes"}, &f10);
    // The full-width space: no font draws it.
    Glyph space;
    space.width = 11;
    f12.emplace(uint16_t(0x8140), space);
    // The narrow font: the 10 px glyph where there is one.
    GlyphSet narrow = f12;
    for (const auto& [code, g] : f10) narrow[code] = g;
    narrow[0x8140].width = 9;

    Layout layout;
    if (!MakeLayout(f12, &layout)) return;
    // The name keyboard's first key (Dq9NameKeyboardFind).
    Bytes rom = {0x82, 0xA0, 0};
    const GlyphSet* sets[kFonts] = {&narrow, &f12};
    Built built[kFonts];
    for (int f = 0; f < kFonts; ++f) {
        if (!BuildFont(f, *sets[f], layout, &rom, &built[f])) {
            std::fprintf(stderr, "[ja-font] font %d: cannot add the glyphs\n", f);
            return;
        }
    }
    g_rom = std::move(rom);
    if (!nds_bus_map_title_rom(kRomBase, g_rom.data(), uint32_t(g_rom.size()))) return;
    for (int f = 0; f < kFonts; ++f) {
        g_built[f] = std::move(built[f]);
        bus_write_u32(kIndexTable + 4u * f, g_built[f].index);
        bus_write_u32(kBitmapTable + 4u * f, g_built[f].bitmap);
    }
    g_ja_fonts = true;
    std::fprintf(stderr, "[ja-font] %zu + %zu glyphs, %zu bytes at 0x%08X\n",
                 f12.size(), f10.size(), g_rom.size(), kRomBase);
}

// At the entry of 0x020424F4(str = r0, font = r1): r0 = the glyph's index
// or -1 (none, or a null str). Returns true (the bank then does `bx lr`);
// r1-r3, r12 and the flags are scratch to its callers.
NDS_TITLE_HOOK bool Dq9GlyphIndex(uint32_t* r0, uint32_t* r1) {
    *r0 = *r0 ? static_cast<uint32_t>(FindGlyph(*r0, *r1)) : 0xFFFFFFFFu;
    return true;
}

// At the entry of 0x0204255C(str = r0, font = r1): r0 = the glyph's entry
// (8 bytes in the font's table) or 0. As Dq9GlyphIndex.
NDS_TITLE_HOOK bool Dq9GlyphEntry(uint32_t* r0, uint32_t* r1) {
    if (!*r0) return true;
    const int32_t i = FindGlyph(*r0, *r1);
    if (i < 0) {
        *r0 = 0;
        return true;
    }
    const uint32_t index = bus_read_u32(kIndexTable + 4u * *r1);
    *r0 = bus_read_u32(index + 16u) + 8u * static_cast<uint32_t>(i);
    return true;
}

// In the message window's layout pass (0x02067CE4, r0 = the glyph's cell or
// -1, r10 = the manager): true (leave the pass, to resume there later) when
// the glyph needs a new cell and 0x020459C8 has no cell (use count 0 at
// mgr+0x17B8) or upload slot (clear bit at mgr+0x2CC) to give it.
NDS_TITLE_HOOK bool Dq9GlyphCellWait(uint32_t* r0, uint32_t* r10) {
    if (static_cast<int32_t>(*r0) >= 0) return false;
    const uint32_t mgr = *r10;
    bool slot = false;
    for (uint32_t i = 0; i < 4 && !slot; ++i) slot = bus_read_u8(mgr + 0x2CCu + i) != 0xFFu;
    if (!slot) return true;
    for (uint32_t i = 0; i < 128; ++i)
        if (bus_read_u8(mgr + 0x17B8u + i) == 0) return false;
    return true;
}

// The message word wrap 0x0206B984 breaks a line too wide for the window at
// its last break point: after a space-less glyph run that is the start of
// the line, so the break only adds an empty line and pushes the line down
// (Japanese text has no spaces: a line a few pixels wider than YDQP's limit
// lands one row lower, below the window). At its decision (0x0206BDE8,
// bge = no break), true (no break) when the break point's output position
// ([sp+0x20]) follows a line or page start: the newline code 0xFF18 (what
// "\n" became, and what the wrap itself writes), a raw "\n", or <PAGE>.
NDS_TITLE_HOOK bool Dq9WrapAtLineStart(uint32_t* sp) {
    const uint32_t out = bus_read_u32(*sp + 0x20u);
    if (out < 6) return false;
    const auto at = [out](uint32_t back) { return bus_read_u8(out - back); };
    if (at(2) == 0x18 && at(1) == 0xFF) return true;
    if (at(2) == '\\' && at(1) == 'n') return true;
    if (at(1) == '\n') return true;
    static const char kPage[] = "<PAGE>";
    for (uint32_t i = 0; i < 6; ++i)
        if (at(6 - i) != static_cast<uint8_t>(kPage[i])) return false;
    return true;
}

namespace {
// Japanese line breaking: none before these (punctuation, closing
// brackets, small kana, the long vowel mark)...
constexpr uint16_t kNoBreakBefore[] = {
    0x8141, 0x8142, 0x8143, 0x8144, 0x8145, 0x8146, 0x8147, 0x8148, 0x8149,
    0x814A, 0x814B, 0x8152, 0x8153, 0x8154, 0x8155, 0x8158, 0x815B, 0x8160,
    0x8163, 0x8164, 0x8166, 0x8168, 0x816A, 0x816C, 0x816E, 0x8170, 0x8172,
    0x8174, 0x8176, 0x8178, 0x817A, 0x829F, 0x82A1, 0x82A3, 0x82A5, 0x82A7,
    0x82C1, 0x82E1, 0x82E3, 0x82E5, 0x82EC, 0x8340, 0x8342, 0x8344, 0x8346,
    0x8348, 0x8362, 0x8383, 0x8385, 0x8387, 0x838E, 0x8395, 0x8396,
};
// ...nor after these (opening brackets).
constexpr uint16_t kNoBreakAfter[] = {
    0x8165, 0x8167, 0x8169, 0x816B, 0x816D, 0x816F, 0x8171, 0x8173, 0x8175,
    0x8177, 0x8179,
};

bool IsSjisLead(uint8_t c) { return (c >= 0x81 && c <= 0x9F) || (c >= 0xE0 && c <= 0xFC); }

template <size_t N>
bool Among(const uint16_t (&list)[N], uint16_t code) {
    for (uint16_t c : list)
        if (c == code) return true;
    return false;
}
}  // namespace

// The message word wrap 0x0206B984 takes a break point only after a space or
// a hyphen: a Japanese line, with neither (the full-width space is a glyph
// here), had none and ran past the window. After it copies a glyph
// (0x0206BEE0, r10 = the text that follows, r6 = the glyph's bytes): true
// (record a break point there) after a full-width glyph, unless the text
// that follows is one not to start a line with or the glyph opens a bracket.
NDS_TITLE_HOOK bool Dq9WrapAfterKanji(uint32_t* r6, uint32_t* r10) {
    if (!g_ja_fonts || *r6 != 2) return false;
    const uint32_t next = *r10;
    const uint8_t lead = bus_read_u8(next - 2u);
    if (!IsSjisLead(lead)) return false;
    if (Among(kNoBreakAfter, uint16_t(lead << 8 | bus_read_u8(next - 1u)))) return false;
    const uint8_t c = bus_read_u8(next);
    if (IsSjisLead(c) && Among(kNoBreakBefore, uint16_t(c << 8 | bus_read_u8(next + 1u))))
        return false;
    // ASCII punctuation, too ("!" "?" "." "," ")").
    if (c == '!' || c == '?' || c == '.' || c == ',' || c == ')') return false;
    return true;
}

// The battle records' play times (overlay 8, 0x0218712C): YDQJ's
// background has 時間 and 分 after the numbers' places, and its line
// (str_jr 0x6E) puts the hours left of 時間, the minutes left of 分, in a
// window 10 tiles wide from tile x 1, a tile higher than YDQP's (5 wide
// from x 7, where its hh:mm goes). Once the page has set a window's place
// (r0 = page + 0x100: +0xD0 width, +0xD4 x, +0xD6 y, in tiles), YDQJ's.
NDS_TITLE_HOOK void Dq9RecordsTimeWindow(uint32_t* r0) {
    if (!g_ja_fonts) return;
    const uint32_t w = *r0;
    bus_write_u16(w + 0xD0u, 10u);
    bus_write_u16(w + 0xD4u, 1u);
    bus_write_u16(w + 0xD6u, uint16_t(bus_read_u16(w + 0xD6u) - 1u));
}

// The battle records' counts (0x02187B20): YDQP draws row n's label and
// value at y 14n + 7, for its smaller font; YDQJ's rows are 15n + 1,
// between the background's lines. Before each place call (r2 = y, r7 = n).
NDS_TITLE_HOOK void Dq9RecordsRowY(uint32_t* r2, uint32_t* r7) {
    if (g_ja_fonts) *r2 = 15u * *r7 + 1u;
}

// The grotto name builders (0x020A51C0, 0x020A54E0) join three words from
// data/tmap/tdata.pac (0 prefix, 1 suffix, 2 noun) in the order at
// sp+0xF..0x11, which they set by the firmware language: 0 2 1 (Clay Cave
// of Woe) or 2 0 1 (noun first). Japanese reads 0 1 2 (はかなき花の洞くつ).
// After that switch.
NDS_TITLE_HOOK void Dq9GrottoNameOrder(uint32_t* sp) {
    if (!g_ja_fonts) return;
    bus_write_u8(*sp + 0xFu, 0u);
    bus_write_u8(*sp + 0x10u, 1u);
    bus_write_u8(*sp + 0x11u, 2u);
}

// The name keyboard (overlay 3; layouts data/bin/keyboard_cm.bin and
// keyboard_cs.bin, which the Japanese release's conversion replaces with
// its kana grid). Keyboard: +0 the key under the cursor, +4 the key list
// (+0 keys, 20 bytes each: +4 the string typed, +8 the shifted one, +15
// "not a character"; +6 s16 count), +8 the name typed (text), +30 the page,
// +32 shift.
//
// At the entry of 0x0215F41C(keyboard, str) (reset, cursor on the first key
// whose string starts with `str`) and 0x0215F4FC(keyboard, str) (the key
// whose string starts with `str`): the game asks for "1", the Europe
// layouts' first key. A layout with no such key gets its "あ" instead.
NDS_TITLE_HOOK void Dq9NameKeyboardFind(uint32_t* r0, uint32_t* r1) {
    if (!g_built[0].index || !*r0 || !*r1) return;
    if (bus_read_u8(*r1) != '1' || bus_read_u8(*r1 + 1u) != 0) return;
    const uint32_t list = bus_read_u32(*r0 + 4u);
    if (!list) return;
    const uint32_t keys = bus_read_u32(list);
    const int count = static_cast<int16_t>(bus_read_u16(list + 6u));
    for (int i = 0; i < count; ++i) {
        const uint32_t s = bus_read_u32(keys + 20u * uint32_t(i) + 4u);
        if (s && bus_read_u8(s) == '1') return;
    }
    *r1 = kRomBase;  // "あ", at the start of the mapped fonts
}

// At the entry of 0x0215EC90(keyboard), the action of a character key
// (r0 = 0 nothing, 2 typed, 3 typed and full): the kana keyboard's ゛ and ゜
// keys voice the last kana typed instead (か -> が, は -> ぱ; again: back),
// and return 2, or 0 when it has no such form.
NDS_TITLE_HOOK bool Dq9NameKeyboardVoice(uint32_t* r0) {
    if (!g_built[0].index || !*r0) return false;
    const uint32_t key = bus_read_u32(*r0);
    if (!key || bus_read_u8(key + 15u)) return false;
    const uint32_t s = bus_read_u32(key + 4u);
    if (!s || bus_read_u8(s) != 0x81 || bus_read_u8(s + 2u) != 0) return false;
    const uint8_t mark_byte = bus_read_u8(s + 1u);
    if (mark_byte != 0x4A && mark_byte != 0x4B) return false;
    const uint8_t mark = mark_byte == 0x4A ? 1 : 2;

    // The last character of the name.
    const uint32_t text = bus_read_u32(*r0 + 8u);
    uint32_t last = 0;
    for (uint32_t p = text; text && bus_read_u8(p);) {
        const uint8_t c = bus_read_u8(p);
        const bool two = ((c >= 0x81 && c <= 0x9F) || c >= 0xE0) && bus_read_u8(p + 1u);
        last = two ? p : 0;
        p += two ? 2u : 1u;
    }
    *r0 = 0;
    if (!last) return true;
    const uint16_t code = uint16_t(bus_read_u8(last) << 8 | bus_read_u8(last + 1u));
    uint16_t base = code;
    for (const Voicing& v : kVoicing)
        if (v.voiced == code) base = v.base;
    uint16_t to = 0;
    if (base != code) {
        // Voiced already: the same mark takes it back, the other one swaps.
        bool same = false;
        for (const Voicing& v : kVoicing)
            if (v.voiced == code && v.mark == mark) same = true;
        if (same) to = base;
    }
    if (!to)
        for (const Voicing& v : kVoicing)
            if (v.base == base && v.mark == mark) to = v.voiced;
    if (!to || to == code) return true;
    bus_write_u8(last, uint8_t(to >> 8));
    bus_write_u8(last + 1u, uint8_t(to));
    *r0 = 2;
    return true;
}
