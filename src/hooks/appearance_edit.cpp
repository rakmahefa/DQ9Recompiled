// Profile Settings, opened from the camp menu (Misc.), gets an "Appearance"
// row, before Confirm. It leaves Profile Settings as Confirm does, then runs
// the game's own character editor (ov9, the one Patty's "create a
// character" uses) on the player's character: the editor starts on its
// looks and name, and its last step writes them back to that character
// instead of adding one to the character list, gender included. Then the game goes on
// in the field.
//
// Patty's menu gets an "Edit a Friend" row that runs the same editor on a
// party member or a stored character (see the section at the end).
//
// Profile Settings (ov12, the field task 0x2F at 0x021C17FC): its menu
// window (state 1, 0x02186A7C) is laid out by 0x0218943C from the window
// table 0x0218B008 (state 1: 15 tiles high, 11 lines) and filled by
// 0x021894B4: <N=i>text</N> rows separated by the scene's line break, with
// <WH=3,3> before the last one, Confirm (row 5). The chosen row is switched
// on at 0x02186B3C, where 5 (Confirm) and B leave the scene (state 15).
// When the task ends and it came from the camp menu, it either queues the
// camp menu again (0x021A5530) or, with scene+0x14BC set, goes back to the
// field (0x020397D0, 0x020A28C0, 0x0203B4F8: the field's display and
// flags back). The editor needs the field's display, as at Patty's: with
// the camp menu's still in place both screens come out broken. So
// Appearance takes the way back to the field.
//
// The editor is Patty's field task 0x18 (code in ov3, which the task 0x2F
// keeps loaded when it comes from the camp menu): its node is field+0x3B04,
// set up as 0x0217E630 does; 0x0217E5DC queues it. Its handler 0x0217E6B0
// loads ov9 and makes its object (cc) with a new blank character at
// cc+0xD88, mode 1 (Patty's) at cc+0xD95. It first fades both screens to
// black; the editor fades them in only if both are. Afterwards (step 5, 0x0217ED6C)
// it queues the bar's menu (0x021B66B8 / 0x021B66F0), skipped here; at its
// end it lets the field go on (0x020397D0, 0x0203B4F8).
//
// The editor (ov9): cc+0xC58 the page (state), set by 0x021855DC, which
// also raises cc+0xDA0[gender], the furthest page the tabs reach. Pages: 1
// gender, 2 body, 3..7 the other looks, 8 the name, 9 the confirmation, 11
// the exit. The choices, per gender g = cc+0xDA3: +0xDA4 body (the height
// and width of table 0x0218AA70), +0xDA6 face, +0xDA8 and +0xDAA two colour
// fields, +0xDAC hairstyle, +0xDAE hair colour. The first page's code
// (0x02185940) turns them into the character's looks, at character+0x488:
//   +0x04 u16  face: 9020 + face map[choice] (0x02188B14 kind 5)
//   +0x06 u16  hair: 9000 + hair map[choice] (kind 3)
//   +0x14 u8   bit 0 gender, bits 1-3 cc+0xDAA, bits 4-7 cc+0xDA8
//   +0x15 u8   low nibble: hair colour
//   +0x18 s16  height, +0x1A s16 width
// (the rest of the 20 bytes from +0 are the equipment's looks, reset to
// none for the preview). The gender is also bit 30 of the character's
// u32 at +120.
//
// The name page (8) types into cc+0xDB0 -> u32[2], a 0x48-byte buffer per
// gender (0x021843C0, empty at first); leaving it for the confirmation
// prints it into the character's name at +0x3C (0x0218731C). The buffers
// start with the player's name here.
//
// The editor's title and its last question are pictures about Patty's
// companions; they get this row's own text (see "Title and question").
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "lang.h"
#include "title_hooks.h"
#include "vram.h"

namespace {

// ---- Field ---------------------------------------------------------------

constexpr uint32_t kFieldPointer = 0x021D82E4u;  // 0x0218B5B0
constexpr uint32_t kFieldQueue = 0x36FCu;        // {head, tail}
constexpr uint32_t kFieldProfileTask = 0x3B54u;  // the task 0x2F's node
constexpr uint32_t kFieldEditorTask = 0x3B04u;   // the task 0x18's node
constexpr uint32_t kProfileFromCamp = 0x1Du;     // u8 in the 0x2F node
// The field starts with its screen fader (0x0203AEF0), per engine (A at
// +0x0C, B at +0x18): the brightness (f32), its target (s32, -16 = black)
// and the frames left (s32, done when <= 0); 0x0203B550 writes the
// brightness to MASTER_BRIGHT.
constexpr uint32_t kFaderB = 0x18u;
constexpr uint32_t kBlackF32 = 0xC1800000u;  // -16.0f
constexpr int32_t kBlack = -16;

// The slot-0 overlay stack's pop (r0 != 0: reload the one under it).
constexpr uint32_t kOverlayPop = 0x020A1E64u;

// A queued node: +0 type, +1 done, +2 queued, +3 started, +4 next.
constexpr uint8_t kTaskEditor = 0x18u;

// ---- Profile Settings (ov12) --------------------------------------------

constexpr uint32_t kSceneState = 0x1371u;
constexpr uint32_t kSceneLineBreak = 0x1378u;  // u32: its text
constexpr uint32_t kStateMenu = 1u;
// The menu window's next size (window manager at scene+0xAC, + 0xA2 and
// + 0xAA): 3 tiles + 2 per row, and its lines.
constexpr uint32_t kMenuHeight = 0xACu + 0xA2u;
constexpr uint32_t kMenuLines = 0xACu + 0xAAu;
constexpr uint32_t kConfirmRow = 5u;  // the game's; Appearance takes it
constexpr uint32_t kRowPixels = 0x10u;

// ---- Character editor (ov9) ----------------------------------------------

constexpr uint32_t kCcCharacter = 0xD88u;
constexpr uint32_t kClothesVariant = 0x56Au;  // character byte
constexpr uint32_t kCcReach = 0xDA0u;  // s8 per gender
constexpr uint32_t kCcGender = 0xDA3u;
constexpr uint32_t kCcBody = 0xDA4u, kCcFace = 0xDA6u, kCcColourA = 0xDA8u,
                   kCcColourB = 0xDAAu, kCcHair = 0xDACu, kCcHairColour = 0xDAEu;
constexpr uint32_t kBodyTable = 0x0218AA70u;  // s16 height, width; 5 per gender
constexpr uint32_t kBodies = 5u;
constexpr uint32_t kPageName = 8u;  // the last the tabs reach
constexpr uint32_t kCcNames = 0xDB0u;  // u32 -> u32[2] -> 0x48 bytes
constexpr uint32_t kNameBuffer = 0x48u;

// A character's looks.
constexpr uint32_t kLooks = 0x488u;
constexpr uint32_t kName = 0x3Cu;  // up to the flags
constexpr uint32_t kCharacterFlags = 120u;
constexpr uint32_t kNameSize = kCharacterFlags - kName;
constexpr uint32_t kFlagsFemale = 1u << 30;
constexpr uint32_t kLooksFace = 0x04u, kLooksHair = 0x06u, kLooksBits = 0x14u,
                   kLooksHairColour = 0x15u, kLooksHeight = 0x18u,
                   kLooksWidth = 0x1Au;
constexpr uint32_t kFaceBase = 9020u, kHairBase = 9000u;
constexpr uint8_t kFaceMap[2][10] = {{4, 0, 1, 2, 3, 5, 6, 7, 8, 9},
                                     {1, 0, 2, 3, 4, 5, 6, 7, 8, 9}};
constexpr uint8_t kHairMap[2][10] = {{0, 1, 2, 3, 4, 5, 6, 7, 8, 9},
                                     {6, 0, 1, 2, 3, 4, 5, 7, 8, 9}};

// The player's character (as discord_presence.cpp finds it).
constexpr uint32_t kCtx = 0x020F33D8u;
constexpr uint32_t kCtxEntities = kCtx + 8u;
constexpr uint32_t kCtxOwnId = kCtx + 940u;
constexpr uint32_t kEntityCharacter = 336u;

// The inventory object (ctx + 0x2A04): the stored characters' records
// (572 bytes each) and their count.
constexpr uint32_t kInv = 0x020F5DDCu;
constexpr uint32_t kInvRecords = 3968u, kInvStored = 11404u;
constexpr uint32_t kRecordSize = 572u;
// A record (0x020830DC makes one from a character, 0x02082D7C the other
// way): +1 bit 4 female; +319 bits 0-2 a status (0: here at Patty's);
// +320 the name, 12 bytes of glyph indices of font 1 (0 ends; 0x020426CC
// / 0x02042774); +352 the character's 28 bytes of looks (character+0x488).
constexpr uint32_t kRecordFlags = 1u, kRecordStatus = 319u, kRecordName = 320u,
                   kRecordLooks = 352u;
constexpr uint8_t kRecordFemale = 0x10u;
constexpr uint32_t kRecordNameSize = 12u;
// A party character's status (character+1387, high nibble; 0x02162BA8
// lets none but 0 leave the party): the others are guests and the like.
constexpr uint32_t kCharacterStatus = 1387u;

// ---- State ---------------------------------------------------------------

bool g_pending = false;  // Appearance was chosen in Profile Settings
bool g_editing = false;  // the editor task runs for it
bool g_pop = false;      // its overlay pop is due, at the handler's return

// What the editor runs on for Patty's "Edit a Friend" row.
enum class Friend { kNone, kCharacter, kRecord };
struct FriendTarget {
    Friend kind = Friend::kNone;
    uint32_t address = 0;  // the party character or the stored record
};
FriendTarget g_friend;
bool g_friend_launch = false;  // the editor task is to be queued
bool g_friend_active = false;  // the editor runs for it
bool g_friend_applied = false; // Yes was chosen
bool g_friend_done = false;    // back at Patty's after it


// ---- Texture memory ------------------------------------------------------
//
// The preview's two models (ov23 0x021E4FD8) take each of their 10 parts'
// texture and palette space through 0x0207DE58, from the NitroSystem frame
// managers: textures 0x020BB598 (5 regions at 0x020F1F14, 0x18 bytes each:
// lo, hi (taken from the top), enabled, 4x4 half; 0x020BB524 resets them to
// 0 / 0x20000, or 0x10000 for the 4x4 one), palettes 0x020BB7DC ({lo, hi}
// at 0x0210CF88, + 8 the size). A part that gets no space is left out, and
// in a town or on the overworld the field's models hold much of it. The
// field's texture banks and the managers' state are saved before the
// editor, the managers emptied, and both put back before the field shows
// again.
constexpr uint32_t kTexRegions = 0x020F1F14u;
constexpr uint32_t kTexRegionCount = 5u, kTexRegionSize = 0x18u;
constexpr uint32_t kTexRegionEnabled = 0x08u, kTexRegionHalf = 0x0Cu;
constexpr uint32_t kTexRegionFull = 0x20000u, kTexRegionHalfFull = 0x10000u;
constexpr uint32_t kPlttManager = 0x0210CF88u;  // lo, hi, size
constexpr unsigned kVramBanks = 7u;  // A..G: those that take textures or palettes

struct SavedVram {
    bool saved = false;
    uint32_t tex[kTexRegionCount][2] = {};
    uint32_t pltt[2] = {};
    uint8_t cnt[kVramBanks] = {};
    std::vector<uint8_t> bank[kVramBanks];
};
SavedVram g_vram;

// The bank holds texture images (A-D) or texture palettes (E-G).
bool TextureBank(unsigned bank, uint8_t cnt) {
    if (!(cnt & 0x80u)) return false;
    const unsigned mst = bank < 2u ? (cnt & 3u) : (cnt & 7u);
    return mst == 3u;
}

constexpr uint32_t kBankBytes[kVramBanks] = {0x20000u, 0x20000u, 0x20000u, 0x20000u,
                                             0x10000u, 0x4000u, 0x4000u};

bool InMainRam(uint32_t address, uint32_t size) {
    return address >= 0x02000000u && address + size <= 0x02400000u;
}

uint32_t Field() {
    const uint32_t field = bus_read_u32(kFieldPointer);
    return InMainRam(field, 0x4000u) ? field : 0u;
}

// Profile Settings runs as the task the camp menu queued.
bool FromCamp() {
    const uint32_t field = Field();
    if (!field) return false;
    const uint32_t node = bus_read_u32(field + kFieldProfileTask);
    return InMainRam(node, 0x40u) && bus_read_u8(node + kProfileFromCamp) != 0;
}

uint32_t PlayerCharacter() {
    const uint32_t id = bus_read_u32(kCtxOwnId);
    if (id >= 4u) return 0;
    const uint32_t entity = bus_read_u32(kCtxEntities + 4u * id);
    if (!InMainRam(entity, 0x200u)) return 0;
    const uint32_t character = bus_read_u32(entity + kEntityCharacter);
    return InMainRam(character, 0x964u) ? character : 0u;
}

uint32_t StrLen(uint32_t address, uint32_t max) {
    uint32_t n = 0;
    while (n < max && bus_read_u8(address + n)) ++n;
    return n;
}

void Append(uint32_t buffer, uint32_t size, const std::string& text) {
    uint32_t at = StrLen(buffer, size);
    for (const char c : text) {
        if (at + 1u >= size) break;
        bus_write_u8(buffer + at++, static_cast<uint8_t>(c));
    }
    bus_write_u8(buffer + at, 0u);
}

// A string of at most size - 1 bytes and its 0.
void CopyString(uint32_t to, uint32_t from, uint32_t size) {
    const uint32_t n = StrLen(from, size - 1u);
    for (uint32_t i = 0; i < n; ++i) bus_write_u8(to + i, bus_read_u8(from + i));
    bus_write_u8(to + n, 0u);
}

uint8_t Inverse(const uint8_t (&map)[10], int value) {
    for (uint8_t i = 0; i < 10; ++i)
        if (map[i] == value) return i;
    return 0;
}

// ---- Title and question ---------------------------------------------------
//
// Both are BG pictures with the text drawn in, chosen by the editor's mode
// (cc+0xD95, 1 = Patty's): the top screen's map cm_mainscr_npc.bnsc
// ("Create a companion"; mode 0's is cm_mainscr.bnsc, "Create your
// character."), tiles cm_mainscr_chara.bncg, in data/ani/bg_cm_ms_<LG>.pac;
// page 9's window cm_save_mes_npc.bnsc ("Add this character to your
// character list?"; mode 0's cm_save_mes.bnsc), tiles cm_win_chara.bncg,
// in bg_cm_nm_<LG>.pac. The editor walks an opened pac's members
// (0x02046800) and uploads a CHAR's tiles to VRAM as it meets it
// (0x0204A858), so the pac is changed in memory first: the text's cells go
// back to the picture behind it, and the new text, laid out and drawn as
// the game's font does it, goes into tiles none of that CHAR's maps use
// (the SCRN members after it; mode 0's map aside, which mode 1 never
// shows). Doing it again on a changed pac gives the same result.
//
// A member: +0 its name (0x18 bytes, no 0 when it fills them), +0x40 its
// data's offset, +0x44 its size, +0x48 the next member's (0: none). CHAR:
// +0x0C the size, +0x10 the 4bpp tiles. SCRN: +4 u16 width, +6 height (in
// tiles), +0x10 the entries (bits 0-9 tile, 10 h-flip, 11 v-flip, 12-15
// palette). PALT: +0x0C the colours (BGR555, 16 per palette).

constexpr uint32_t kCcMode = 0xD95u;
constexpr uint8_t kModeCompanion = 1u;
constexpr uint32_t kPacOpened = 0x34u;  // [sp]: the pac, at both hooks

constexpr uint32_t kMemberName = 0x18u, kMemberData = 0x40u, kMemberSize = 0x44u,
                   kMemberNext = 0x48u;
constexpr uint16_t kTileMask = 0x3FFu, kHFlip = 0x400u, kVFlip = 0x800u;
constexpr uint32_t kTileBytes = 32u;

// The game's fonts: per font a u32, fi (+4 glyph count, +8 kerning pairs,
// +0x0C their table: u8 previous, u8 next, s8 adjustment, pad; +0x10 the
// glyphs: u32 sequence, s8 width, u8 sequence length (low 6 bits), u16
// column of the strip) and fd (+4 the strip's width, +6 its rows, +0x0C
// the strip, 1bpp, MSB first); a space's width is the low byte of
// 0x020E7AA4's entry. Font 1 ("me") is the menus' one.
constexpr uint32_t kFontIndex = 0x0210782Cu, kFontBitmap = 0x02107834u,
                   kFontSpace = 0x020E7AA4u;
constexpr uint32_t kFontMenu = 1u;
constexpr int kGlyphRows = 12;

// The title's band: map rows 1 and 2, the glyphs' top at row 1's.
constexpr int kTitleRow = 1, kTitleRows = 2;
constexpr int kBandRight = 24;  // columns 24-30: the half's 7 tiles mirrored
// The question: the game's lines start at (14, 14), 20 pixels apart.
constexpr int kQuestionX = 14, kQuestionY = 14, kQuestionLine = 20;

struct Member {
    std::string name;
    uint32_t data = 0, size = 0;
};

std::vector<Member> Members(uint32_t pac) {
    std::vector<Member> out;
    for (uint32_t at = pac; out.size() < 64u && InMainRam(at, kMemberNext + 4u);) {
        if (!bus_read_u8(at)) break;
        Member m;
        for (uint32_t i = 0; i < kMemberName; ++i) {
            const uint8_t c = bus_read_u8(at + i);
            if (!c) break;
            m.name += static_cast<char>(c);
        }
        m.data = at + bus_read_u32(at + kMemberData);
        m.size = bus_read_u32(at + kMemberSize);
        if (!InMainRam(m.data, m.size)) break;
        out.push_back(std::move(m));
        const uint32_t next = bus_read_u32(at + kMemberNext);
        if (!next) break;
        at += next;
    }
    return out;
}

bool Is(const Member& m, const char* magic) {
    if (m.size < 0x10u) return false;
    for (uint32_t i = 0; i < 4; ++i)
        if (bus_read_u8(m.data + i) != static_cast<uint8_t>(magic[i])) return false;
    return true;
}

// The member named `name` (as far as the 0x18 bytes of a name go).
int FindMember(const std::vector<Member>& members, const std::string& name) {
    for (size_t i = 0; i < members.size(); ++i)
        if (members[i].name == name.substr(0, kMemberName)) return static_cast<int>(i);
    return -1;
}

struct Tiles {
    uint32_t guest = 0;  // the first tile
    std::vector<uint8_t> bytes;
    uint32_t count() const { return static_cast<uint32_t>(bytes.size() / kTileBytes); }
    int Pixel(uint32_t tile, int x, int y) const {
        const uint8_t b = bytes[tile * kTileBytes + y * 4 + x / 2];
        return (x & 1) ? b >> 4 : b & 0xF;
    }
};

bool ReadTiles(const Member& m, Tiles* out) {
    if (!Is(m, "CHAR")) return false;
    const uint32_t size = bus_read_u32(m.data + 0x0Cu);
    if (size < kTileBytes || size > m.size - 0x10u) return false;
    out->guest = m.data + 0x10u;
    out->bytes.resize(size);
    for (uint32_t i = 0; i < size; ++i) out->bytes[i] = bus_read_u8(out->guest + i);
    return true;
}

struct Map {
    uint32_t guest = 0;
    int w = 0, h = 0;
    std::vector<uint16_t> e;
    uint16_t& at(int row, int col) { return e[row * w + col]; }
};

bool ReadMap(const Member& m, Map* out) {
    if (!Is(m, "SCRN")) return false;
    out->w = bus_read_u16(m.data + 4u);
    out->h = bus_read_u16(m.data + 6u);
    const uint32_t n = static_cast<uint32_t>(out->w * out->h);
    if (!n || 0x10u + 2u * n > m.size) return false;
    out->guest = m.data + 0x10u;
    out->e.resize(n);
    for (uint32_t i = 0; i < n; ++i) out->e[i] = bus_read_u16(out->guest + 2u * i);
    return true;
}

void WriteMap(const Map& map) {
    for (size_t i = 0; i < map.e.size(); ++i)
        bus_write_u16(map.guest + 2u * static_cast<uint32_t>(i), map.e[i]);
}

using Palettes = std::array<uint16_t, 256>;

bool ReadPalettes(const Member& m, Palettes* out) {
    if (!Is(m, "PALT")) return false;
    const uint32_t n = std::min<uint32_t>(256u, (m.size - 0x0Cu) / 2u);
    out->fill(0);
    for (uint32_t i = 0; i < n; ++i) (*out)[i] = bus_read_u16(m.data + 0x0Cu + 2u * i);
    return true;
}

int Brightness(uint16_t c) { return (c & 31) + ((c >> 5) & 31) + ((c >> 10) & 31); }

// The brightest colour of palette `pal` (the last of equals).
int Brightest(const Palettes& p, int pal) {
    int best = 1;
    for (int i = 1; i < 16; ++i)
        if (Brightness(p[pal * 16 + i]) >= Brightness(p[pal * 16 + best])) best = i;
    return best;
}

// Palette `from`'s colours as their nearest in palette `to` (0 stays 0:
// transparent).
std::array<uint8_t, 16> Remap(const Palettes& p, int from, int to) {
    std::array<uint8_t, 16> out{};
    for (int i = 1; i < 16; ++i) {
        const uint16_t c = p[from * 16 + i];
        int best = 1, best_d = -1;
        for (int j = 1; j < 16; ++j) {
            const uint16_t t = p[to * 16 + j];
            int d = 0;
            for (int s = 0; s < 15; s += 5) {
                const int k = ((c >> s) & 31) - ((t >> s) & 31);
                d += k * k;
            }
            if (best_d < 0 || d < best_d) {
                best = j;
                best_d = d;
            }
        }
        out[i] = static_cast<uint8_t>(from == to ? i : best);
    }
    return out;
}

// Every palette's colours as their nearest in palette `to`.
using Remaps = std::array<std::array<uint8_t, 16>, 16>;
Remaps RemapAll(const Palettes& p, int to) {
    Remaps out;
    for (int from = 0; from < 16; ++from) out[from] = Remap(p, from, to);
    return out;
}

// What a map entry shows at (x, y) of its cell, in the palette of `r`.
int EntryPixel(const Tiles& t, const Remaps& r, uint16_t e, int x, int y) {
    const uint32_t tile = e & kTileMask;
    if (tile >= t.count()) return 0;
    const int px = t.Pixel(tile, (e & kHFlip) ? 7 - x : x, (e & kVFlip) ? 7 - y : y);
    return r[e >> 12][px];
}

struct Font {
    uint32_t count = 0, glyphs = 0, kerns = 0, kern_table = 0;
    uint32_t stride = 0, strip = 0;
    int space = 0;
};

bool LoadFont(uint32_t font, Font* f) {
    const uint32_t fi = bus_read_u32(kFontIndex + 4u * font);
    const uint32_t fd = bus_read_u32(kFontBitmap + 4u * font);
    if (!fi || !fd) return false;
    f->count = bus_read_u32(fi + 4u);
    f->kerns = bus_read_u32(fi + 8u);
    f->kern_table = bus_read_u32(fi + 0x0Cu);
    f->glyphs = bus_read_u32(fi + 0x10u);
    f->stride = bus_read_u16(fd + 4u) / 8u;
    f->strip = bus_read_u32(fd + 0x0Cu);
    f->space = bus_read_u32(kFontSpace + 4u * font) & 0xFFu;
    return f->count && f->count < 0x10000u && bus_read_u16(fd + 6u) == kGlyphRows;
}

struct Glyph {
    int index = -1, width = 0;
    uint32_t column = 0, length = 1;
};

// The first glyph whose sequence starts text[at], as 0x020424F4 finds it.
Glyph FindGlyph(const Font& f, const std::string& text, size_t at) {
    Glyph g;
    for (uint32_t i = 0; i < f.count; ++i) {
        const uint32_t e = f.glyphs + 8u * i;
        const uint32_t len = bus_read_u8(e + 5u) & 0x3Fu;
        if (!len || at + len > text.size()) continue;
        const uint32_t seq = bus_read_u32(e);
        bool same = true;
        for (uint32_t k = 0; k < len && same; ++k)
            same = bus_read_u8(seq + k) == static_cast<uint8_t>(text[at + k]);
        if (!same) continue;
        g.index = static_cast<int>(i);
        g.width = static_cast<int8_t>(bus_read_u8(e + 4u));
        g.column = bus_read_u16(e + 6u);
        g.length = len;
        return g;
    }
    return g;
}

// 0x020425F4: the adjustment between two glyphs (their indices' low bytes).
int Kern(const Font& f, int prev, int next) {
    for (uint32_t i = 0; i < f.kerns; ++i) {
        const uint32_t k = f.kern_table + 4u * i;
        if (bus_read_u8(k) == (prev & 0xFF) && bus_read_u8(k + 1u) == (next & 0xFF))
            return static_cast<int8_t>(bus_read_u8(k + 2u));
    }
    return 0;
}

// A record's name (glyph indices of font 1) as text, as 0x02042774 makes
// it; an index past the font is a space.
std::string DecodeName(const Font& f, uint32_t name) {
    std::string out;
    for (uint32_t i = 0; i < kRecordNameSize; ++i) {
        const uint32_t b = bus_read_u8(name + i);
        if (!b) break;
        if (b >= f.count) {
            out += ' ';
            continue;
        }
        const uint32_t e = f.glyphs + 8u * b;
        const uint32_t seq = bus_read_u32(e);
        const uint32_t len = bus_read_u8(e + 5u) & 0x3Fu;
        for (uint32_t k = 0; k < len; ++k) out += static_cast<char>(bus_read_u8(seq + k));
    }
    return out;
}

// Text as a record's name, as 0x020426CC makes it: per glyph its index, a
// space without one 0xFF.
void EncodeName(const Font& f, const std::string& text, uint32_t name) {
    uint32_t n = 0;
    for (size_t at = 0; at < text.size() && n < kRecordNameSize;) {
        const Glyph g = FindGlyph(f, text, at);
        uint32_t b = 0;
        if (g.index > 0 && g.index < 0xFF) {
            b = static_cast<uint32_t>(g.index);
        } else if (text[at] == ' ') {
            b = 0xFFu;
        }
        at += g.index >= 0 ? g.length : 1u;
        if (b) bus_write_u8(name + n++, static_cast<uint8_t>(b));
    }
    while (n < kRecordNameSize) bus_write_u8(name + n++, 0u);
}

// Lays a line out as 0x020420F8 measures it (a glyph advances its width,
// 1 and the kerning with the one before; a byte no glyph starts, a
// space), calling put(glyph, x) for each; returns the line's width.
template <class Put>
int LayOut(const Font& f, const std::string& line, Put put) {
    int x = 0, prev = 0xFF;
    for (size_t at = 0; at < line.size();) {
        const Glyph g = FindGlyph(f, line, at);
        if (g.index < 0) {
            x += f.space + 1;
            prev = 0xFF;
            ++at;
            continue;
        }
        x += Kern(f, prev, g.index);
        put(g, x);
        x += g.width + 1;
        prev = g.index;
        at += g.length;
    }
    return std::max(x - 1, 0);
}

int Width(const Font& f, const std::string& line) {
    return LayOut(f, line, [](const Glyph&, int) {});
}

// The text's lines: at its line breaks, and at its spaces past `width`.
std::vector<std::string> Lines(const Font& f, const std::string& text, int width) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line;
        size_t at = start;
        while (at < end) {
            size_t word = text.find(' ', at);
            if (word == std::string::npos || word > end) word = end;
            const std::string next = line.empty() ? text.substr(at, word - at)
                                                  : line + text.substr(at - 1, word - at + 1);
            if (!line.empty() && Width(f, next) > width) {
                out.push_back(line);
                line = text.substr(at, word - at);
            } else {
                line = next;
            }
            at = word + 1;
        }
        out.push_back(line);
        start = end + 1;
    }
    return out;
}

// Pixels over a map's cells, in one palette.
struct Canvas {
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    uint8_t& at(int x, int y) { return px[y * w + x]; }
};

void DrawLine(const Font& f, const std::string& line, int x0, int y0, int colour,
              int left, int top, int right, int bottom, Canvas* c) {
    LayOut(f, line, [&](const Glyph& g, int x) {
        for (int y = 0; y < kGlyphRows; ++y) {
            for (int gx = 0; gx < g.width; ++gx) {
                const uint32_t col = g.column + static_cast<uint32_t>(gx);
                if (!(bus_read_u8(f.strip + y * f.stride + col / 8u) & (0x80u >> (col & 7u))))
                    continue;
                const int px = x0 + x + gx, py = y0 + y;
                if (px >= left && px < right && py >= top && py < bottom) c->at(px, py) = colour;
            }
        }
    });
}

// The tiles of `tiles` that no map after it in the pac uses (`target`'s
// entries are `map`'s, `cells` aside; the member named `unseen` is not
// shown), tile 0 aside.
std::vector<uint32_t> FreeTiles(const std::vector<Member>& members, int chr, int target,
                                const char* unseen, const Tiles& tiles, const Map& map,
                                const std::set<int>& cells) {
    std::vector<bool> used(tiles.count());
    used[0] = true;
    const auto use = [&](uint16_t e) {
        if ((e & kTileMask) < used.size()) used[e & kTileMask] = true;
    };
    for (size_t i = 0; i < map.e.size(); ++i)
        if (!cells.count(static_cast<int>(i))) use(map.e[i]);
    for (size_t i = static_cast<size_t>(chr) + 1; i < members.size(); ++i) {
        if (Is(members[i], "CHAR")) break;
        Map other;
        if (static_cast<int>(i) == target || members[i].name == unseen ||
            !ReadMap(members[i], &other))
            continue;
        for (const uint16_t e : other.e) use(e);
    }
    std::vector<uint32_t> out;
    for (uint32_t t = 0; t < used.size(); ++t)
        if (!used[t]) out.push_back(t);
    return out;
}

// Gives the cells of `map` (indices into its entries) whose canvas pixels
// changed a tile of their own, in palette `pal`: the canvas covers the map
// from (col0, row0). Identical tiles are shared when `share`.
void PlaceTiles(const Canvas& before, const Canvas& after, int col0, int row0, int pal,
                bool share, const std::vector<Member>& members, int chr, int target,
                const char* unseen, Tiles* tiles, Map* map) {
    std::set<int> cells;
    for (int cy = 0; cy < after.h / 8; ++cy)
        for (int cx = 0; cx < after.w / 8; ++cx)
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x) {
                    const size_t i = static_cast<size_t>((cy * 8 + y) * after.w + cx * 8 + x);
                    if (before.px[i] != after.px[i])
                        cells.insert((row0 + cy) * map->w + col0 + cx);
                }
    std::vector<uint32_t> free =
        FreeTiles(members, chr, target, unseen, *tiles, *map, cells);
    std::map<std::array<uint8_t, kTileBytes>, uint32_t> made;
    size_t next = 0;
    for (const int cell : cells) {
        const int cx = cell % map->w - col0, cy = cell / map->w - row0;
        std::array<uint8_t, kTileBytes> tile{};
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; x += 2) {
                const size_t i = static_cast<size_t>((cy * 8 + y) * after.w + cx * 8 + x);
                tile[y * 4 + x / 2] = static_cast<uint8_t>(after.px[i] | after.px[i + 1] << 4);
            }
        uint32_t index;
        if (const auto it = made.find(tile); share && it != made.end()) {
            index = it->second;
        } else if (next < free.size()) {
            index = free[next++];
            made.emplace(tile, index);
            for (uint32_t b = 0; b < kTileBytes; ++b) {
                tiles->bytes[index * kTileBytes + b] = tile[b];
                bus_write_u8(tiles->guest + index * kTileBytes + b, tile[b]);
            }
        } else {
            continue;  // no room: the cell stays without its text
        }
        map->e[cell] = static_cast<uint16_t>(index | static_cast<uint32_t>(pal) << 12);
    }
    WriteMap(*map);
}

// The top screen's title, on its band of ornament (rows 1-2): in each half
// (columns 1-14, 17-30) seven tiles then their mirror, with two columns
// between the halves; columns 24-30 hold no text in any language. A cell
// whose tile the map shows nowhere else held text: it gets the band's tile
// for its place, rebuilt from those columns.
void PatchTitle(const std::vector<Member>& members, const std::string& text, const Font& f) {
    const int chr = FindMember(members, "cm_mainscr_chara.bncg");
    const int scr = FindMember(members, "cm_mainscr_npc.bnsc");
    const int plt = FindMember(members, "cm_mainscr_npc_pltt.bncl");
    Tiles tiles;
    Map map;
    Palettes p;
    if (chr < 0 || scr < 0 || plt < 0 || !ReadTiles(members[chr], &tiles) ||
        !ReadMap(members[scr], &map) || !ReadPalettes(members[plt], &p) || map.w != 32 ||
        map.h < kTitleRow + kTitleRows)
        return;
    std::map<uint32_t, int> uses;
    for (const uint16_t e : map.e) ++uses[e & kTileMask];
    for (int r = kTitleRow; r < kTitleRow + kTitleRows; ++r) {
        uint16_t right[7];
        for (int j = 0; j < 7; ++j) right[j] = map.at(r, kBandRight + j);
        for (int c = 1; c <= 30; ++c) {
            if (uses[map.at(r, c) & kTileMask] != 1) continue;
            const int h = c <= 14 ? c - 1 : c >= 17 ? c - 17 : -1;
            uint16_t e;
            if (h < 0) {
                e = c == 15 ? right[6] ^ kHFlip : right[6];
            } else if (h >= 7) {
                e = right[h - 7];
            } else {
                e = right[6 - h] ^ kHFlip;
            }
            map.at(r, c) = e;
        }
    }
    // The text's palette: the band's with the brightest colour.
    int pal = map.at(kTitleRow, 1) >> 12;
    for (int r = kTitleRow; r < kTitleRow + kTitleRows; ++r)
        for (int c = 1; c <= 30; ++c) {
            const int q = map.at(r, c) >> 12;
            if (Brightness(p[q * 16 + Brightest(p, q)]) > Brightness(p[pal * 16 + Brightest(p, pal)]))
                pal = q;
        }
    Canvas canvas{32 * 8, kTitleRows * 8, {}};
    canvas.px.resize(static_cast<size_t>(canvas.w * canvas.h));
    const Remaps remaps = RemapAll(p, pal);
    for (int y = 0; y < canvas.h; ++y)
        for (int x = 0; x < canvas.w; ++x)
            canvas.at(x, y) = static_cast<uint8_t>(
                EntryPixel(tiles, remaps, map.at(kTitleRow + y / 8, x / 8), x % 8, y % 8));
    const Canvas before = canvas;
    const int x0 = (canvas.w - Width(f, text)) / 2;
    DrawLine(f, text, x0, 0, Brightest(p, pal), 8, 0, canvas.w - 8, canvas.h, &canvas);
    PlaceTiles(before, canvas, 0, kTitleRow, pal, false, members, chr, scr, "cm_mainscr.bnsc",
               &tiles, &map);
}

// Page 9's window: its inside becomes its most common tile, the question
// is written in from where the game's starts.
void PatchQuestion(const std::vector<Member>& members, const std::string& text, const Font& f) {
    const int chr = FindMember(members, "cm_win_chara.bncg");
    const int scr = FindMember(members, "cm_save_mes_npc.bnsc");
    const int plt = FindMember(members, "cm_name_npc_pltt.bncl");
    Tiles tiles;
    Map map;
    Palettes p;
    if (chr < 0 || scr < 0 || plt < 0 || !ReadTiles(members[chr], &tiles) ||
        !ReadMap(members[scr], &map) || !ReadPalettes(members[plt], &p) || map.w < 4 ||
        map.h < 4)
        return;
    std::map<uint16_t, int> uses;
    for (int r = 1; r < map.h - 1; ++r)
        for (int c = 1; c < map.w - 1; ++c) ++uses[map.at(r, c)];
    uint16_t blank = 0;
    int most = 0;
    for (const auto& [e, n] : uses)
        if (n > most) {
            blank = e;
            most = n;
        }
    for (int r = 1; r < map.h - 1; ++r)
        for (int c = 1; c < map.w - 1; ++c) map.at(r, c) = blank;
    const int pal = blank >> 12;
    Canvas canvas{map.w * 8, map.h * 8, {}};
    canvas.px.resize(static_cast<size_t>(canvas.w * canvas.h));
    const Remaps remaps = RemapAll(p, pal);
    for (int y = 0; y < canvas.h; ++y)
        for (int x = 0; x < canvas.w; ++x)
            canvas.at(x, y) = static_cast<uint8_t>(
                EntryPixel(tiles, remaps, map.at(y / 8, x / 8), x % 8, y % 8));
    const Canvas before = canvas;
    const std::vector<std::string> lines = Lines(f, text, canvas.w - 2 * kQuestionX);
    for (size_t i = 0; i < lines.size(); ++i)
        DrawLine(f, lines[i], kQuestionX, kQuestionY + kQuestionLine * static_cast<int>(i),
                 Brightest(p, pal), 8, 8, canvas.w - 8, canvas.h - 8, &canvas);
    PlaceTiles(before, canvas, 0, 0, pal, true, members, chr, scr, "cm_save_mes.bnsc", &tiles,
               &map);
}

}  // namespace

// ---- Profile Settings ------------------------------------------------------

// 0x0218945C in 0x0218943C, after the window's size is read from the table:
// r4 = the scene. The menu gets a row: 2 tiles and a line more.
NDS_TITLE_HOOK void Dq9AppearanceMenuSize(uint32_t* r4) {
    if (bus_read_u8(*r4 + kSceneState) != kStateMenu) return;
    g_pending = false;
    if (!FromCamp()) return;
    bus_write_u16(*r4 + kMenuHeight,
                  static_cast<uint16_t>(bus_read_u16(*r4 + kMenuHeight) + 2u));
    bus_write_u16(*r4 + kMenuLines,
                  static_cast<uint16_t>(bus_read_u16(*r4 + kMenuLines) + 1u));
}

// 0x02189594 in the menu's text builder, after a row's line break: r6 = the
// row about to be written, r9 = the text (0x960 bytes), r10 = the scene.
// Before Confirm: our row, then the line break and the gap the game puts
// before Confirm, which becomes row 6.
NDS_TITLE_HOOK void Dq9AppearanceMenuRow(uint32_t* r6, uint32_t* r9, uint32_t* r10) {
    if (*r6 != kConfirmRow || !FromCamp()) return;
    const uint32_t line_break = bus_read_u32(*r10 + kSceneLineBreak);
    std::string text = "<N=5>";
    text += dq9::Tr("profile_settings", "appearance", dq9::TextLanguage());
    text += "</N>";
    if (InMainRam(line_break, 1u)) {
        for (uint32_t i = 0, n = StrLen(line_break, 64u); i < n; ++i)
            text += static_cast<char>(bus_read_u8(line_break + i));
    }
    text += "<WH=3,3>";
    Append(*r9, 0x960u, text);
    *r6 = kConfirmRow + 1u;
}

// 0x021895EC in the menu's text builder: the horizontal line under the
// rows (0x02041D04, y on the stack, 0x66: under the fifth row) goes under
// Appearance, one row (16 pixels) lower.
NDS_TITLE_HOOK void Dq9AppearanceMenuLine(uint32_t* sp) {
    if (!FromCamp()) return;
    bus_write_u32(*sp, bus_read_u32(*sp) + kRowPixels);
}

// 0x02189604: the line between the columns (0x02041D58, its length on the
// stack, 0x66) reaches down to it, past Appearance.
NDS_TITLE_HOOK void Dq9AppearanceMenuColumnLine(uint32_t* sp) {
    if (!FromCamp()) return;
    bus_write_u32(*sp, bus_read_u32(*sp) + kRowPixels);
}

// 0x02186B3C, the switch on the chosen row (r1). Appearance leaves as
// Confirm does, and Confirm, now row 6, is the game's row 5.
NDS_TITLE_HOOK void Dq9AppearanceMenuChoose(uint32_t* r1) {
    if (!FromCamp()) return;
    if (*r1 == kConfirmRow) {
        g_pending = true;
    } else if (*r1 == kConfirmRow + 1u) {
        *r1 = kConfirmRow;
    }
}

// 0x021C1980 in the task 0x2F's end, from the camp menu: r7 = back to the
// field instead of the camp menu, r6 = the field. Appearance goes back to
// the field, with the editor task next.
NDS_TITLE_HOOK void Dq9AppearanceQueue(uint32_t* r7, uint32_t* r6) {
    if (!g_pending) return;
    g_pending = false;
    *r7 = 1u;
    const uint32_t field = *r6;
    const uint32_t node = bus_read_u32(field + kFieldEditorTask);
    const uint32_t queue = bus_read_u32(field + kFieldQueue);
    if (!InMainRam(node, 0xB8u) || !InMainRam(queue, 8u)) return;
    // 0x0217E630(node, 0)
    bus_write_u8(node + 0u, kTaskEditor);
    bus_write_u8(node + 1u, 0u);
    bus_write_u8(node + 2u, 0u);
    bus_write_u8(node + 3u, 0u);
    bus_write_u32(node + 0x20u, 0u);
    bus_write_u32(node + 0x1Cu, 0u);
    bus_write_u32(node + 0x08u, 0u);
    bus_write_u8(node + 0xB4u, 0u);
    bus_write_u16(node + 0xA0u, 0u);
    for (uint32_t o = 0xA4u; o <= 0xB0u; o += 4u) bus_write_u32(node + o, 0u);
    // 0x02046A4C(queue, node): after the head.
    const uint32_t head = bus_read_u32(queue);
    if (head && bus_read_u32(queue + 4u)) {
        bus_write_u32(node + 4u, bus_read_u32(head + 4u));
        bus_write_u32(head + 4u, node);
        if (!bus_read_u32(node + 4u)) bus_write_u32(queue + 4u, node);
    } else {
        bus_write_u32(queue, node);
        bus_write_u32(queue + 4u, node);
        bus_write_u32(node + 4u, 0u);
    }
    bus_write_u8(node + 2u, 1u);
    g_editing = true;
    g_friend_active = false;
}

// ---- The editor task (ov3) -------------------------------------------------

// 0x0217ED74, step 5: true skips queueing the bar's menu.
NDS_TITLE_HOOK bool Dq9AppearanceNoBarMenu() { return g_editing; }

// 0x0217EE30, the task done.
NDS_TITLE_HOOK void Dq9AppearanceDone() {
    if (g_editing) g_pop = true;
    g_editing = false;
    if (g_friend_active) g_friend_done = true;
    g_friend_active = false;
}

// 0x0217EE6C, the handler's epilogue (add sp, #0x2C; pop {r4-r7, pc}),
// once the task is done: Profile Settings left ov3 on the overlay stack
// (0x021C1A4C), so it is popped now, reloading what was under it (the
// battle overlay on the overworld; nothing in towns). The epilogue is done
// here and the pop (0x020A1E64, r0 = 1) entered through a veneer's bx r12,
// so it returns to the dispatcher (lr) and not into the replaced overlay.
NDS_TITLE_HOOK bool Dq9AppearancePopOverlay(uint32_t* r0, uint32_t* r4, uint32_t* r5,
                                            uint32_t* r6, uint32_t* r7, uint32_t* r12,
                                            uint32_t* sp, uint32_t* lr) {
    if (!g_pop) return false;
    g_pop = false;
    const uint32_t frame = *sp + 0x2Cu;
    *r4 = bus_read_u32(frame + 0u);
    *r5 = bus_read_u32(frame + 4u);
    *r6 = bus_read_u32(frame + 8u);
    *r7 = bus_read_u32(frame + 12u);
    *lr = bus_read_u32(frame + 16u);
    *sp = frame + 20u;
    *r0 = 1u;
    *r12 = kOverlayPop;
    return true;
}

// 0x021C1A4C in Profile Settings' end: true skips its overlay pop when
// Appearance was chosen (the editor task's end does it).
NDS_TITLE_HOOK bool Dq9AppearanceKeepOverlay() { return g_pending; }

// 0x0217E750, step 1: the task's fade to black done (r7 = the field). The
// camp menu's way out fades engine B back in meanwhile, and the editor
// fades in (ov9 0x021863F4) only when both engines are black: else the top
// screen stays black. Engine B is set black as Patty's way leaves it.
//
// The field's display is still in place here: its texture memory is saved
// and the managers emptied for the editor (see SavedVram).
NDS_TITLE_HOOK void Dq9AppearanceFadedOut(uint32_t* r7) {
    if (!g_editing || !InMainRam(*r7, 0x4000u)) return;
    const uint32_t b = *r7 + kFaderB;
    bus_write_u32(b + 0u, kBlackF32);
    bus_write_u32(b + 4u, static_cast<uint32_t>(kBlack));
    bus_write_u32(b + 8u, 0u);

    if (g_vram.saved) return;
    g_vram.saved = true;
    for (uint32_t i = 0; i < kTexRegionCount; ++i) {
        const uint32_t region = kTexRegions + kTexRegionSize * i;
        g_vram.tex[i][0] = bus_read_u32(region + 0u);
        g_vram.tex[i][1] = bus_read_u32(region + 4u);
        bus_write_u32(region + 0u, 0u);
        bus_write_u32(region + 4u, bus_read_u32(region + kTexRegionHalf)
                                       ? kTexRegionHalfFull : kTexRegionFull);
    }
    g_vram.pltt[0] = bus_read_u32(kPlttManager + 0u);
    g_vram.pltt[1] = bus_read_u32(kPlttManager + 4u);
    bus_write_u32(kPlttManager + 0u, 0u);
    bus_write_u32(kPlttManager + 4u, bus_read_u32(kPlttManager + 8u));
    for (unsigned bank = 0; bank < kVramBanks; ++bank) {
        g_vram.cnt[bank] = nds_vramcnt(bank);
        g_vram.bank[bank].clear();
        if (!TextureBank(bank, g_vram.cnt[bank])) continue;
        const uint8_t* data = nds_vram_bank_data(bank);
        g_vram.bank[bank].assign(data, data + kBankBytes[bank]);
    }
}

// 0x0217EDE4, step 6: the editor gone, before the field's display comes
// back: the field's texture memory and the managers' state are put back.
NDS_TITLE_HOOK void Dq9AppearanceRestoreVram() {
    if (!g_vram.saved) return;
    g_vram.saved = false;
    for (uint32_t i = 0; i < kTexRegionCount; ++i) {
        const uint32_t region = kTexRegions + kTexRegionSize * i;
        bus_write_u32(region + 0u, g_vram.tex[i][0]);
        bus_write_u32(region + 4u, g_vram.tex[i][1]);
    }
    bus_write_u32(kPlttManager + 0u, g_vram.pltt[0]);
    bus_write_u32(kPlttManager + 4u, g_vram.pltt[1]);
    for (unsigned bank = 0; bank < kVramBanks; ++bank) {
        if (g_vram.bank[bank].empty()) continue;
        std::copy(g_vram.bank[bank].begin(), g_vram.bank[bank].end(),
                  nds_vram_bank_data(bank));
        g_vram.bank[bank].clear();
    }
    nds_vram_note_capture_write();
}

// ---- The editor (ov9) ------------------------------------------------------

// 0x02185940 on the first page, the choices just set to their defaults
// (r9 = cc): the player's character's instead, with its name in the name
// page's buffers, and every page up to the name open for both genders.
NDS_TITLE_HOOK void Dq9AppearanceLoad(uint32_t* r9) {
    uint32_t looks = 0;
    std::string name;
    const auto read_name = [](uint32_t at) {
        std::string s;
        for (uint32_t i = 0; i + 1u < kNameSize; ++i) {
            const uint8_t c = bus_read_u8(at + i);
            if (!c) break;
            s += static_cast<char>(c);
        }
        return s;
    };
    if (g_editing) {
        const uint32_t character = PlayerCharacter();
        if (!character) return;
        looks = character + kLooks;
        name = read_name(character + kName);
    } else if (g_friend_active && g_friend.kind == Friend::kCharacter) {
        looks = g_friend.address + kLooks;
        name = read_name(g_friend.address + kName);
    } else if (g_friend_active && g_friend.kind == Friend::kRecord) {
        looks = g_friend.address + kRecordLooks;
        Font font;
        if (LoadFont(kFontMenu, &font)) name = DecodeName(font, g_friend.address + kRecordName);
    } else {
        return;
    }
    const uint32_t cc = *r9;
    const uint8_t bits = bus_read_u8(looks + kLooksBits);
    const uint32_t g = bits & 1u;
    bus_write_u8(cc + kCcGender, static_cast<uint8_t>(g));
    const int height = static_cast<int16_t>(bus_read_u16(looks + kLooksHeight));
    const int width = static_cast<int16_t>(bus_read_u16(looks + kLooksWidth));
    uint32_t body = 0;
    int best = -1;
    for (uint32_t i = 0; i < kBodies; ++i) {
        const uint32_t entry = kBodyTable + g * 4u * kBodies + 4u * i;
        const int d = std::abs(static_cast<int16_t>(bus_read_u16(entry)) - height) +
                      std::abs(static_cast<int16_t>(bus_read_u16(entry + 2u)) - width);
        if (best < 0 || d < best) {
            best = d;
            body = i;
        }
    }
    bus_write_u8(cc + kCcBody + g, static_cast<uint8_t>(body));
    bus_write_u8(cc + kCcFace + g, Inverse(kFaceMap[g],
        static_cast<int>(bus_read_u16(looks + kLooksFace)) - static_cast<int>(kFaceBase)));
    bus_write_u8(cc + kCcHair + g, Inverse(kHairMap[g],
        static_cast<int>(bus_read_u16(looks + kLooksHair)) - static_cast<int>(kHairBase)));
    bus_write_u8(cc + kCcColourA + g, static_cast<uint8_t>(bits >> 4));
    bus_write_u8(cc + kCcColourB + g, static_cast<uint8_t>((bits >> 1) & 7u));
    bus_write_u8(cc + kCcHairColour + g,
                 static_cast<uint8_t>(bus_read_u8(looks + kLooksHairColour) & 0xFu));
    // The preview's default clothes are d_b<790 + character+0x56A> (ov23
    // 0x021E5C98), and chara_pd.gp2 only has 790, 791 and 793. The new
    // character here can carry another value from the memory it was made
    // in: then the body (with the skeleton) does not load, so the preview
    // has no torso or head and no animation. Patty's editor shows variant
    // 0 until Yes picks one; the player's own is left as it is.
    const uint32_t made = bus_read_u32(cc + kCcCharacter);
    if (InMainRam(made, 0x964u)) bus_write_u8(made + kClothesVariant, 0u);
    bus_write_u8(cc + kCcReach + 0u, static_cast<uint8_t>(kPageName));
    bus_write_u8(cc + kCcReach + 1u, static_cast<uint8_t>(kPageName));
    const uint32_t names = bus_read_u32(cc + kCcNames);
    if (!InMainRam(names, 8u)) return;
    for (uint32_t i = 0; i < 2u; ++i) {
        const uint32_t buffer = bus_read_u32(names + 4u * i);
        if (!InMainRam(buffer, kNameBuffer)) continue;
        uint32_t n = 0;
        for (; n < name.size() && n + 1u < std::min(kNameBuffer, kNameSize); ++n)
            bus_write_u8(buffer + n, static_cast<uint8_t>(name[n]));
        bus_write_u8(buffer + n, 0u);
    }
}

// 0x02185D38 (the top screen's pac, bg_cm_ms_<LG>.pac) and 0x021851F8 (a
// page's; page 8's is bg_cm_nm_<LG>.pac): the pac just opened, at
// [sp+0x34], before its members are read (r9 = cc). The title and the
// question get this row's text.
NDS_TITLE_HOOK void Dq9AppearancePacOpened(uint32_t* r9, uint32_t* sp) {
    if (!(g_editing || g_friend_active) || bus_read_u8(*r9 + kCcMode) != kModeCompanion)
        return;
    const uint32_t pac = bus_read_u32(*sp + kPacOpened);
    if (!InMainRam(pac, kMemberNext + 4u)) return;
    Font font;
    if (!LoadFont(kFontMenu, &font)) return;
    const std::vector<Member> members = Members(pac);
    const uint32_t language = dq9::TextLanguage();
    const char* section = g_editing ? "profile_settings" : "patty";
    PatchTitle(members, dq9::Tr(section, "editor_title", language), font);
    PatchQuestion(members, dq9::Tr(section, "editor_confirm", language), font);
}

// 0x021876AC, Yes on the confirmation in Patty's mode (r10 = cc): the looks
// go to the player's character, and true skips adding a character to the
// list (on to 0x02187A1C: "created", then the exit).
NDS_TITLE_HOOK bool Dq9AppearanceApply(uint32_t* r10) {
    uint32_t character = 0, record = 0;
    if (g_editing) {
        character = PlayerCharacter();
    } else if (g_friend_active && g_friend.kind == Friend::kCharacter) {
        character = g_friend.address;
    } else if (g_friend_active && g_friend.kind == Friend::kRecord) {
        record = g_friend.address;
    } else {
        return false;
    }
    const uint32_t made = bus_read_u32(*r10 + kCcCharacter);
    if ((character || record) && InMainRam(made, 0x964u)) {
        const uint32_t from = made + kLooks;
        const uint32_t to = character ? character + kLooks : record + kRecordLooks;
        bus_write_u16(to + kLooksFace, bus_read_u16(from + kLooksFace));
        bus_write_u16(to + kLooksHair, bus_read_u16(from + kLooksHair));
        const uint8_t bits = bus_read_u8(from + kLooksBits);
        bus_write_u8(to + kLooksBits, bits);
        bus_write_u8(to + kLooksHairColour, static_cast<uint8_t>(
            (bus_read_u8(to + kLooksHairColour) & 0xF0u) |
            (bus_read_u8(from + kLooksHairColour) & 0x0Fu)));
        bus_write_u16(to + kLooksHeight, bus_read_u16(from + kLooksHeight));
        bus_write_u16(to + kLooksWidth, bus_read_u16(from + kLooksWidth));
        if (character) {
            const uint32_t flags = bus_read_u32(character + kCharacterFlags);
            bus_write_u32(character + kCharacterFlags,
                          (bits & 1u) ? flags | kFlagsFemale : flags & ~kFlagsFemale);
            if (bus_read_u8(made + kName))
                CopyString(character + kName, made + kName, kNameSize);
        } else {
            const uint8_t f = bus_read_u8(record + kRecordFlags);
            bus_write_u8(record + kRecordFlags, static_cast<uint8_t>(
                (bits & 1u) ? f | kRecordFemale : f & ~kRecordFemale));
            Font font;
            if (bus_read_u8(made + kName) && LoadFont(kFontMenu, &font)) {
                std::string name;
                for (uint32_t i = 0; i + 1u < kNameSize; ++i) {
                    const uint8_t c = bus_read_u8(made + kName + i);
                    if (!c) break;
                    name += static_cast<char>(c);
                }
                EncodeName(font, name, record + kRecordName);
            }
        }
        if (!g_editing) g_friend_applied = true;
    }
    return true;
}

// ---- Patty's "Edit a Friend" row -------------------------------------------
//
// Patty's menu (ov3, the scene's state 1, 0x0216201C) is a layout menu
// loaded from data/bin/menu/bm_lui.gp2 (0x0207F924): bm_lui_txt.bin holds
// its items, bm_lui_wnd.bin its windows, bm_lui_<LG>.bin their text. Both
// are record tables (scripts/dq9_text_table.py) read by 0x0207F534 /
// 0x0207EF84; their first record (kind 100) gives the count, and exactly
// that many items (48 bytes) or windows (24 bytes) are allocated. An item:
// +4 id, +6 x, +8 y (pixels in its window), +0x0E its text id, +0x18,
// +0x1C, +0x20, +0x24 the items up, down, left and right (ids until
// 0x0207F73C, at the end of the items' parse, makes them pointers). A
// window: +0 its item ids (u16, allocated 4 bytes per item), +8 id, +10 x,
// +12 y, +14 width, +16 height (tiles), +19 its item count. The menu is
// window 30 (Call Up 183, Drop Off 184, Recruit 191, Part With 185, Cancel
// 186; listed 183, 191, 184, 185, 186, shown in their y order), or 29 when
// the hero is alone (180, 190, 181, 182).
//
// The files' counts get room for five more items and a window, and after
// the parse: the row "Edit a Friend" (196 in window 30, 197 in 29) goes
// between Recruit and Part With, the windows a row taller; window 31 is
// the choice it opens (198 a party member, 199 someone else, 214 Cancel),
// its item ids kept in window 30's spare room. Their text is ours
// (0x0208167C, the item's string).
//
// Choosing (0x0216214C, the switch on the chosen item, scene+0x48A): 196
// shows window 31 in place of the menu (state 1 again from step 0, which
// opens window scene+0x488). A party member runs Drop Off's code (0xB8,
// state 3) to the chosen member (scene+0x482, 0x02162D3C), someone else
// Part With's (0xB9, state 5: the stored characters, 0x02163608 has the
// chosen record), with our own messages. The editor is then started as
// Recruit starts it (state 4 step 1, 0x02162FE8: 0x0217E5DC queues the
// editor task, the scene ends) and runs on that character or record (the
// editor hooks above). When Patty's scene comes back (0x02161E2C, the
// scene's first step done) it goes to the menu with a message of ours
// instead of Recruit's next steps.

namespace {

constexpr uint32_t kTxtSize = 7088u, kTxtCount = 146u;
constexpr uint32_t kWndSize = 2064u, kWndCount = 29u;
constexpr uint32_t kNewItems = 5u;
constexpr uint32_t kWndContainer = 0x02108EDCu;  // the windows being parsed

constexpr uint32_t kItemSize = 48u, kItemId = 4u, kItemY = 8u, kItemText = 0x0Eu,
                   kItemUp = 0x18u, kItemDown = 0x1Cu;
constexpr uint32_t kWinSize = 24u, kWinItems = 0u, kWinId = 8u, kWinX = 10u,
                   kWinW = 14u, kWinH = 16u, kWinCount = 19u;
constexpr int kItemX = 12;  // the rows' x in their window

constexpr int kWinMenu = 30, kWinAlone = 29, kWinChoice = 31;
constexpr int kCallUp = 183, kDropOff = 184, kRecruit = 191, kPartWith = 185, kCancel = 186;
constexpr int kCallUpAlone = 180, kRecruitAlone = 190, kPartWithAlone = 181,
              kCancelAlone = 182;
constexpr int kRow = 196, kRowAlone = 197, kChoiceParty = 198, kChoiceOther = 199,
              kChoiceCancel = 214;
constexpr int kTextRow = 300, kTextParty = 301, kTextOther = 302;
constexpr int kTextRecruit = 190, kTextPartWith = 187;
// The lists' titles: Part With's (window 24) and Drop Off's (window 18).
constexpr int kTitleStored = 165, kTitleParty = 84;
// Rows 13 pixels apart, from 5.
constexpr int kRowY0 = 5, kRowStep = 13;

// The scene (ov3, 0x021615BC's object).
constexpr uint32_t kPState = 0x4A3u, kPStep = 0x4A4u, kPStep2 = 0x4A5u;
constexpr uint32_t kPMessage = 0x484u, kPMessageNext = 0x486u;  // s16 ids
constexpr uint32_t kPWindow = 0x488u, kPChosen = 0x48Au, kPRecruitPick = 0x490u;
constexpr uint32_t kPPartyChosen = 0x482u;
constexpr uint8_t kStateMenu1 = 1u, kStateRecruit = 4u;
constexpr int kCaseDropOff = 0xB8, kCasePartWith = 0xB9;
constexpr int kRecruitFirst = 37;  // the vocation items: 37 + vocation
// Patty's messages (str_lui_<LG>.nat): 2 "anything else?", 10 "who to drop
// off?", 87 "you can't do that!"; 900.. are ours.
constexpr int kMsgElse = 2, kMsgDropOffWho = 10, kMsgNoWay = 87;
constexpr int kMsgAsk = 900, kMsgNone = 901, kMsgDone = 902;

// Our text in guest memory: past ov3's image and bss (0x02180D40), in
// overlay slot 0, which ov3 holds while Patty's scene runs.
constexpr uint32_t kMessageText = 0x02182000u, kMessageTextSize = 0x200u;
constexpr uint32_t kLabelText = kMessageText + kMessageTextSize, kLabelTextSize = 0x80u;

enum class Pick { kNone, kParty, kStored };
Pick g_pick = Pick::kNone;
bool g_choice = false;      // window 31 is the menu
std::string g_speaker;      // "//Patty// ", from her last message

void WriteText(uint32_t at, uint32_t size, const std::string& text) {
    const size_t n = std::min<size_t>(text.size(), size - 1u);
    for (size_t i = 0; i < n; ++i) bus_write_u8(at + static_cast<uint32_t>(i), static_cast<uint8_t>(text[i]));
    bus_write_u8(at + static_cast<uint32_t>(n), 0u);
}

std::string Patty(const char* key) {
    return dq9::Tr("patty", key, dq9::TextLanguage());
}

// The first record of a table, kind 100 with one argument, from `from`
// to `to` when the file is the one expected.
void PatchCount(uint32_t data, uint32_t size, uint32_t want_size, uint32_t from,
                uint32_t to) {
    if (size != want_size || !InMainRam(data, 24u)) return;
    if (bus_read_u16(data + 16u) != 100u || bus_read_u8(data + 18u) != 1u) return;
    if (bus_read_u32(data + 20u) == from) bus_write_u32(data + 20u, to);
}

struct Container {
    uint32_t base = 0, at = 0;
    int count = 0, cap = 0;
};

bool ReadContainer(uint32_t c, uint32_t entry, Container* out) {
    if (!InMainRam(c, 8u)) return false;
    out->at = c;
    out->base = bus_read_u32(c);
    out->count = static_cast<int16_t>(bus_read_u16(c + 4u));
    out->cap = static_cast<int16_t>(bus_read_u16(c + 6u));
    return out->count >= 0 && out->cap >= out->count &&
           InMainRam(out->base, entry * static_cast<uint32_t>(std::max(out->cap, 1)));
}

uint32_t Find(const Container& c, uint32_t entry, uint32_t id_at, int id) {
    for (int i = 0; i < c.count; ++i) {
        const uint32_t e = c.base + entry * static_cast<uint32_t>(i);
        if (static_cast<int16_t>(bus_read_u16(e + id_at)) == id) return e;
    }
    return 0;
}

int ItemText(uint32_t item) { return static_cast<int16_t>(bus_read_u16(item + kItemText)); }

void SetLink(uint32_t item, uint32_t at, int id) {
    bus_write_u16(item + at, static_cast<uint16_t>(id));
}

uint32_t PartyCharacter(int id) {
    if (id < 0 || id >= 0xE9) return 0;
    const uint32_t entity = bus_read_u32(kCtxEntities + 4u * static_cast<uint32_t>(id));
    if (!InMainRam(entity, 0x200u)) return 0;
    const uint32_t character = bus_read_u32(entity + kEntityCharacter);
    return InMainRam(character, 0x964u) ? character : 0u;
}

int LabelWidth(const std::string& text) {
    Font f;
    if (LoadFont(kFontMenu, &f)) return Width(f, text);
    return static_cast<int>(text.size()) * 6;
}

// Widens a window, keeping its right edge, so a row of `pixels` fits.
void Fit(uint32_t window, int pixels) {
    const int w = static_cast<int16_t>(bus_read_u16(window + kWinW));
    const int need = (kItemX + pixels + 12 + 7) / 8;
    if (need <= w) return;
    const int x = static_cast<int16_t>(bus_read_u16(window + kWinX));
    bus_write_u16(window + kWinW, static_cast<uint16_t>(need));
    bus_write_u16(window + kWinX, static_cast<uint16_t>(std::max(0, x + w - need)));
}

void Say(uint32_t scene, int message, int next) {
    bus_write_u16(scene + kPMessage, static_cast<uint16_t>(message));
    bus_write_u16(scene + kPMessageNext, static_cast<uint16_t>(next));
}

void BackToMenu(uint32_t scene, int message, int next) {
    bus_write_u8(scene + kPState, kStateMenu1);
    bus_write_u8(scene + kPStep, 0u);
    Say(scene, message, next);
}

// The editor runs next on the friend picked: Recruit's step 1, which
// queues it (see Dq9FriendLaunch).
void Launch(uint32_t scene, Friend kind, uint32_t address) {
    g_friend = {kind, address};
    g_friend_launch = true;
    g_pick = Pick::kNone;
    bus_write_u8(scene + kPState, kStateRecruit);
    bus_write_u8(scene + kPStep, 1u);
}

}  // namespace

// 0x0207F584 in the items' parse (r5 = the file, r4 its size): bm_lui_txt
// gets room for our items.
NDS_TITLE_HOOK void Dq9FriendItemsData(uint32_t* r5, uint32_t* r4) {
    PatchCount(*r5, *r4, kTxtSize, kTxtCount, kTxtCount + kNewItems);
}

// 0x0207F58C, the items parsed, before their links become pointers (r6 =
// the items): ours are added, the rows below Recruit move down a row.
NDS_TITLE_HOOK void Dq9FriendItems(uint32_t* r6) {
    Container c;
    if (!ReadContainer(*r6, kItemSize, &c) || c.cap - c.count < static_cast<int>(kNewItems))
        return;
    const uint32_t call = Find(c, kItemSize, kItemId, kCallUp);
    const uint32_t drop = Find(c, kItemSize, kItemId, kDropOff);
    const uint32_t recruit = Find(c, kItemSize, kItemId, kRecruit);
    const uint32_t part = Find(c, kItemSize, kItemId, kPartWith);
    const uint32_t cancel = Find(c, kItemSize, kItemId, kCancel);
    const uint32_t call1 = Find(c, kItemSize, kItemId, kCallUpAlone);
    const uint32_t recruit1 = Find(c, kItemSize, kItemId, kRecruitAlone);
    const uint32_t part1 = Find(c, kItemSize, kItemId, kPartWithAlone);
    const uint32_t cancel1 = Find(c, kItemSize, kItemId, kCancelAlone);
    if (!call || !drop || !recruit || !part || !cancel || !call1 || !recruit1 || !part1 ||
        !cancel1 || ItemText(recruit) != kTextRecruit || ItemText(part) != kTextPartWith ||
        ItemText(recruit1) != kTextRecruit || ItemText(part1) != kTextPartWith ||
        Find(c, kItemSize, kItemId, kRow))
        return;
    const auto add = [&](uint32_t like, int id, int row, int text, int up, int down) {
        const uint32_t e = c.base + kItemSize * static_cast<uint32_t>(c.count++);
        for (uint32_t i = 0; i < kItemSize; i += 4u) bus_write_u32(e + i, bus_read_u32(like + i));
        bus_write_u16(e + kItemId, static_cast<uint16_t>(id));
        bus_write_u16(e + kItemY, static_cast<uint16_t>(kRowY0 + kRowStep * row));
        bus_write_u16(e + kItemText, static_cast<uint16_t>(text));
        SetLink(e, kItemUp, up);
        SetLink(e, kItemDown, down);
    };
    add(part, kRow, 3, kTextRow, kRecruit, kPartWith);
    add(part1, kRowAlone, 2, kTextRow, kRecruitAlone, kPartWithAlone);
    add(call1, kChoiceParty, 0, kTextParty, -1, kChoiceOther);
    add(call1, kChoiceOther, 1, kTextOther, kChoiceParty, kChoiceCancel);
    add(cancel1, kChoiceCancel, 2, ItemText(cancel1), kChoiceOther, -1);
    bus_write_u16(c.at + 4u, static_cast<uint16_t>(c.count));
    SetLink(recruit, kItemDown, kRow);
    SetLink(part, kItemUp, kRow);
    bus_write_u16(part + kItemY, static_cast<uint16_t>(kRowY0 + kRowStep * 4));
    bus_write_u16(cancel + kItemY, static_cast<uint16_t>(kRowY0 + kRowStep * 5));
    SetLink(recruit1, kItemDown, kRowAlone);
    SetLink(part1, kItemUp, kRowAlone);
    bus_write_u16(call1 + kItemY, static_cast<uint16_t>(kRowY0));
    bus_write_u16(recruit1 + kItemY, static_cast<uint16_t>(kRowY0 + kRowStep));
    bus_write_u16(part1 + kItemY, static_cast<uint16_t>(kRowY0 + kRowStep * 3));
    bus_write_u16(cancel1 + kItemY, static_cast<uint16_t>(kRowY0 + kRowStep * 4));
}

// 0x0207EFD4 in the windows' parse (r5 = the file, r4 its size): bm_lui_wnd
// gets room for window 31.
NDS_TITLE_HOOK void Dq9FriendWindowsData(uint32_t* r5, uint32_t* r4) {
    PatchCount(*r5, *r4, kWndSize, kWndCount, kWndCount + 1u);
}

// 0x0207EFDC, the windows parsed: our rows in the menus, window 31 added.
NDS_TITLE_HOOK void Dq9FriendWindows() {
    Container c;
    if (!ReadContainer(bus_read_u32(kWndContainer), kWinSize, &c)) return;
    const uint32_t menu = Find(c, kWinSize, kWinId, kWinMenu);
    const uint32_t alone = Find(c, kWinSize, kWinId, kWinAlone);
    if (!menu || !alone || Find(c, kWinSize, kWinId, kWinChoice)) return;
    const auto ids = [](uint32_t w) {
        std::vector<int> out;
        const uint32_t items = bus_read_u32(w + kWinItems);
        if (!InMainRam(items, 2u * bus_read_u8(w + kWinCount))) return out;
        for (uint32_t i = 0; i < bus_read_u8(w + kWinCount); ++i)
            out.push_back(static_cast<int16_t>(bus_read_u16(items + 2u * i)));
        return out;
    };
    if (ids(menu) != std::vector<int>{kCallUp, kRecruit, kDropOff, kPartWith, kCancel} ||
        ids(alone) != std::vector<int>{kCallUpAlone, kRecruitAlone, kPartWithAlone, kCancelAlone})
        return;
    // Item ids get 4 bytes each: window 30's room holds 10, so its 6 and
    // window 31's 3; window 29's holds 8 for its 5.
    const auto put = [](uint32_t w, const std::vector<int>& list) {
        const uint32_t items = bus_read_u32(w + kWinItems);
        for (size_t i = 0; i < list.size(); ++i)
            bus_write_u16(items + 2u * static_cast<uint32_t>(i), static_cast<uint16_t>(list[i]));
        bus_write_u8(w + kWinCount, static_cast<uint8_t>(list.size()));
    };
    const uint32_t menu_items = bus_read_u32(menu + kWinItems);
    put(menu, {kCallUp, kRecruit, kDropOff, kRow, kPartWith, kCancel});
    put(alone, {kCallUpAlone, kRecruitAlone, kRowAlone, kPartWithAlone, kCancelAlone});
    // Window 30 was 9 tiles high for 5 rows; 29 7 for 4 rows 12 pixels apart.
    bus_write_u16(menu + kWinH, static_cast<uint16_t>(bus_read_u16(menu + kWinH) + 2u));
    bus_write_u16(alone + kWinH, static_cast<uint16_t>(bus_read_u16(menu + kWinH) - 2u));
    const int row = LabelWidth(Patty("row"));
    Fit(menu, row);
    Fit(alone, row);
    if (c.count >= c.cap) return;
    const uint32_t choice = c.base + kWinSize * static_cast<uint32_t>(c.count);
    for (uint32_t i = 0; i < kWinSize; i += 4u) bus_write_u32(choice + i, bus_read_u32(alone + i));
    bus_write_u16(choice + kWinId, static_cast<uint16_t>(kWinChoice));
    bus_write_u32(choice + kWinItems, menu_items + 2u * 6u);
    put(choice, {kChoiceParty, kChoiceOther, kChoiceCancel});
    bus_write_u16(choice + kWinH, static_cast<uint16_t>(bus_read_u16(alone + kWinH) - 3u));
    Fit(choice, std::max(LabelWidth(Patty("party")), LabelWidth(Patty("other"))));
    bus_write_u16(c.at + 4u, static_cast<uint16_t>(c.count + 1));
}

// 0x020816C8 in a text item's drawing, after its string's lookup (r0 =
// the string, r7 = the item): ours, and the lists' titles while picking.
NDS_TITLE_HOOK void Dq9FriendItemText(uint32_t* r0, uint32_t* r7) {
    if (!InMainRam(*r7, kItemSize)) return;
    const int id = static_cast<int16_t>(bus_read_u16(*r7 + kItemId));
    const int text = ItemText(*r7);
    const char* key = nullptr;
    uint32_t slot = 0;
    if ((id == kRow || id == kRowAlone) && text == kTextRow) {
        key = "row";
    } else if (id == kChoiceParty && text == kTextParty) {
        key = "party";
        slot = 1;
    } else if (id == kChoiceOther && text == kTextOther) {
        key = "other";
        slot = 2;
    } else if ((id == kTitleStored && g_pick == Pick::kStored) ||
               (id == kTitleParty && g_pick == Pick::kParty)) {
        key = "list_title";
        slot = 3;
    } else {
        return;
    }
    const uint32_t at = kLabelText + kLabelTextSize * slot;
    WriteText(at, kLabelTextSize, Patty(key));
    *r0 = at;
}

// 0x02161104, Patty's message looked up (r0 = its text or 0, r6 = the
// scene, scene+0x484 its id): ours, with her name as her messages start.
NDS_TITLE_HOOK void Dq9FriendMessage(uint32_t* r0, uint32_t* r6) {
    const int id = static_cast<int16_t>(bus_read_u16(*r6 + kPMessage));
    if (InMainRam(*r0, 4u) && bus_read_u8(*r0) == '/' && bus_read_u8(*r0 + 1u) == '/') {
        std::string s;
        for (uint32_t i = 0; i < 64u; ++i) {
            const uint8_t ch = bus_read_u8(*r0 + i);
            if (!ch) break;
            s += static_cast<char>(ch);
        }
        const size_t end = s.find("//", 2);
        if (end != std::string::npos) {
            size_t n = end + 2;
            if (n < s.size() && s[n] == ' ') ++n;
            g_speaker = s.substr(0, n);
        }
    }
    const char* key = nullptr;
    const char* tail = "<PAD_WAIT><ADD>";
    if (id == kMsgAsk || (id == kMsgDropOffWho && g_pick == Pick::kParty)) {
        key = "ask";
        tail = "<ADD>";
    } else if (id == kMsgNone) {
        key = "none";
    } else if (id == kMsgDone) {
        key = "done";
    } else {
        return;
    }
    WriteText(kMessageText, kMessageTextSize, g_speaker + Patty(key) + tail);
    *r0 = kMessageText;
}

// 0x02162094, the menu's first step (r8 = the scene): window 31 when it
// is the one shown; nothing is being picked.
NDS_TITLE_HOOK void Dq9FriendMenuWindow(uint32_t* r8) {
    g_pick = Pick::kNone;
    if (g_choice) bus_write_u16(*r8 + kPWindow, static_cast<uint16_t>(kWinChoice));
}

// 0x0216214C, an item chosen (r8 = the scene): ours. True goes on to the
// menu's step end (0x0216247C); false runs the game's case for what
// scene+0x48A now holds.
NDS_TITLE_HOOK bool Dq9FriendChoose(uint32_t* r8) {
    const uint32_t scene = *r8;
    const int chosen = static_cast<int16_t>(bus_read_u16(scene + kPChosen));
    switch (chosen) {
    case kRow:
        g_choice = true;
        bus_write_u8(scene + kPStep, 0u);
        return true;
    case kRowAlone:
    case kChoiceOther:
        g_choice = false;
        if (!bus_read_u8(kInv + kInvStored)) {
            BackToMenu(scene, kMsgNone, kMsgElse);
            return true;
        }
        g_pick = Pick::kStored;
        bus_write_u16(scene + kPChosen, static_cast<uint16_t>(kCasePartWith));
        return false;
    case kChoiceParty:
        g_choice = false;
        g_pick = Pick::kParty;
        bus_write_u16(scene + kPChosen, static_cast<uint16_t>(kCaseDropOff));
        return false;
    case kChoiceCancel:
        g_choice = false;
        BackToMenu(scene, kMsgElse, -1);
        return true;
    default:
        return false;
    }
}

// 0x0216249C, the menu left with B (r0 != 0; r8 = the scene): from window
// 31, back to the menu instead of leaving Patty.
NDS_TITLE_HOOK void Dq9FriendMenuBack(uint32_t* r0, uint32_t* r8) {
    if (!g_choice || !*r0) return;
    g_choice = false;
    *r0 = 0;
    BackToMenu(*r8, kMsgElse, -1);
}

// 0x021623DC, Part With's case done (r8 = the scene): picking someone
// else goes straight to the list (no warning about parting), with our
// question.
NDS_TITLE_HOOK void Dq9FriendStoredList(uint32_t* r8) {
    if (g_pick != Pick::kStored) return;
    bus_write_u8(*r8 + kPStep, 0u);
    Say(*r8, kMsgAsk, -1);
}

// 0x021622BC, Drop Off's case: true skips its check for room in the list.
NDS_TITLE_HOOK bool Dq9FriendPartyRoom() { return g_pick == Pick::kParty; }

// 0x02163608, a stored character chosen in Part With's list (r4 = its
// record, r5 = the scene): one at Patty's (status 0) is edited; true
// returns.
NDS_TITLE_HOOK bool Dq9FriendStoredChosen(uint32_t* r4, uint32_t* r5) {
    if (g_pick != Pick::kStored) return false;
    const uint32_t record = *r4;
    const uint32_t first = kInv + kInvRecords;
    if (record < first || record >= first + kRecordSize * bus_read_u8(kInv + kInvStored) ||
        (bus_read_u8(record + kRecordStatus) & 7u))
        return false;
    Launch(*r5, Friend::kRecord, record);
    return true;
}

// 0x02162D3C, a party member chosen in Drop Off's list (scene+0x482 its
// id; r6 = the scene): edited when its status is 0 (not a guest); true
// returns.
NDS_TITLE_HOOK bool Dq9FriendPartyChosen(uint32_t* r6) {
    if (g_pick != Pick::kParty) return false;
    const uint32_t scene = *r6;
    const uint32_t character =
        PartyCharacter(static_cast<int16_t>(bus_read_u16(scene + kPPartyChosen)));
    if (!character || (bus_read_u8(character + kCharacterStatus) >> 4)) {
        g_pick = Pick::kNone;
        BackToMenu(scene, kMsgNoWay, kMsgElse);
        return true;
    }
    Launch(scene, Friend::kCharacter, character);
    return true;
}

// 0x02162FE8 in Recruit's step 1 (r0 = an item was chosen, r6 = the
// scene): for our friend, chosen, with the first vocation (the editor's
// new character is only its preview).
NDS_TITLE_HOOK void Dq9FriendLaunch(uint32_t* r0, uint32_t* r6) {
    if (!g_friend_launch) return;
    g_friend_launch = false;
    *r0 = 1u;
    bus_write_u16(*r6 + kPRecruitPick, static_cast<uint16_t>(kRecruitFirst + 1));
    g_friend_active = true;
    g_friend_applied = false;
}

// 0x02161E2C, Patty's scene set up again after the editor (r10 = the
// scene): the menu, with our message when the looks changed. True goes on
// to the setup's end (0x02161FC4).
NDS_TITLE_HOOK bool Dq9FriendBack(uint32_t* r10) {
    if (!g_friend_done) return false;
    g_friend_done = false;
    g_friend = {};
    BackToMenu(*r10, g_friend_applied ? kMsgDone : kMsgElse,
               g_friend_applied ? kMsgElse : -1);
    bus_write_u8(*r10 + kPStep2, 0u);
    return true;
}
