// Binary regression test for Dq9Blit4bpp (src/hooks/dq9_blit_4bpp.cpp).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "title_hooks.h"

extern "C" bool Dq9Blit4bpp(uint32_t* r0, uint32_t* r1, uint32_t* r2,
                            uint32_t* r3, uint32_t* r12, uint32_t* sp);

namespace {
constexpr uint32_t MAIN_BASE = 0x02000000u;
constexpr size_t MAIN_SIZE = 1u << 20;
constexpr uint32_t VRAM_BASE = 0x06000000u;
constexpr size_t VRAM_SIZE = 1u << 20;

uint8_t main_ram[MAIN_SIZE]{};
uint8_t main_written[MAIN_SIZE]{};
uint32_t main_gen[MAIN_SIZE / 4096]{};
uint64_t main_code_mask[MAIN_SIZE / 4096]{};

uint8_t vram[VRAM_SIZE]{};
}

extern "C" {
ArmCpuState g_cpu{};
NdsCpu g_nds_active = NDS_ARM9;
uint32_t g_runtime_deep_trace = 0;
NdsBusFastWin g_busf_main{};
NdsBusFastWin g_busf_wram_lo[2]{};
NdsBusFastWin g_busf_wram_hi[2]{};
NdsBusFastWin g_busf_itcm{};
NdsBusFastWin g_busf_dtcm{};
uint32_t g_busf_itcm_limit = 0;
uint32_t g_busf_dtcm_base = 0;
uint32_t g_busf_dtcm_limit = 0;

void runtime_note_code_write() {}
void runtime_note_code_write_pages(const uint32_t*, uint32_t) {}
void runtime_note_code_store(const NdsBusFastWin*, uint32_t, uint32_t) {}
void runtime_note_live_write(uint32_t, uint32_t, uint32_t, uint32_t) {}

uint32_t bus_read_u32_slow(uint32_t a) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        uint8_t b = 0;
        if (a + i >= MAIN_BASE && a + i < MAIN_BASE + MAIN_SIZE)
            b = main_ram[(a + i) - MAIN_BASE];
        else if (a + i >= VRAM_BASE && a + i < VRAM_BASE + VRAM_SIZE)
            b = vram[(a + i) - VRAM_BASE];
        v |= uint32_t(b) << (8 * i);
    }
    return v;
}
uint16_t bus_read_u16_slow(uint32_t a) {
    uint16_t v = 0;
    for (int i = 0; i < 2; i++) {
        uint8_t b = 0;
        if (a + i >= MAIN_BASE && a + i < MAIN_BASE + MAIN_SIZE)
            b = main_ram[(a + i) - MAIN_BASE];
        else if (a + i >= VRAM_BASE && a + i < VRAM_BASE + VRAM_SIZE)
            b = vram[(a + i) - VRAM_BASE];
        v |= uint16_t(b) << (8 * i);
    }
    return v;
}
uint8_t bus_read_u8_slow(uint32_t a) {
    if (a >= MAIN_BASE && a < MAIN_BASE + MAIN_SIZE)
        return main_ram[a - MAIN_BASE];
    if (a >= VRAM_BASE && a < VRAM_BASE + VRAM_SIZE)
        return vram[a - VRAM_BASE];
    return 0;
}
void bus_write_u8_slow(uint32_t a, uint8_t v) {
    if (a >= MAIN_BASE && a < MAIN_BASE + MAIN_SIZE)
        main_ram[a - MAIN_BASE] = v;
    else if (a >= VRAM_BASE && a < VRAM_BASE + VRAM_SIZE)
        vram[a - VRAM_BASE] = v;
}
}

namespace {
uint32_t rng_state = 0x9E3779B9u;
uint32_t rng() {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    return rng_state ^= rng_state << 5;
}

int g_failures = 0;
void fail(const char* what, int case_no) {
    if (g_failures < 20)
        std::printf("FAIL case %d: %s\n", case_no, what);
    ++g_failures;
}
}

int main() {
    g_busf_main = {main_ram, main_written, main_gen, (uint32_t)(MAIN_SIZE - 1),
                   main_code_mask, nullptr};

    int cases = 0;
    for (int t = 0; t < 3000; t++) {
        ++cases;
        int w = 1 + (int)(rng() % 16);
        int h = 1 + (int)(rng() % 16);
        int tiles_x = 8;
        int tiles_y = 8;
        int x_start = (int)(rng() % 8);
        int y_start = (int)(rng() % 8);
        uint32_t mask_odd = rng() & 0xFFu;
        uint32_t mask_even = rng() & 0xFFu;
        bool use_vram = (rng() & 1u) != 0u;

        uint32_t desc_addr = MAIN_BASE + 0x10000u;
        uint32_t src_addr  = MAIN_BASE + 0x20000u;
        uint32_t buf_addr  = use_vram
            ? VRAM_BASE
            : MAIN_BASE + 0x30000u;
        uint32_t sp_addr   = MAIN_BASE + 0x50000u;

        size_t buf_size = (size_t)tiles_x * tiles_y * 32u;

        main_ram[desc_addr - MAIN_BASE + 0xA8] = tiles_x & 0xFF;
        main_ram[desc_addr - MAIN_BASE + 0xA9] = (tiles_x >> 8) & 0xFF;
        main_ram[desc_addr - MAIN_BASE + 0xAA] = tiles_y & 0xFF;
        main_ram[desc_addr - MAIN_BASE + 0xAB] = (tiles_y >> 8) & 0xFF;
        for (int i = 0; i < 4; i++)
            main_ram[desc_addr - MAIN_BASE + 8 + i] = (buf_addr >> (8 * i)) & 0xFF;

        uint32_t vals[4] = {(uint32_t)w, (uint32_t)h, mask_odd, mask_even};
        for (int k = 0; k < 4; k++)
            for (int i = 0; i < 4; i++)
                main_ram[sp_addr - MAIN_BASE + k * 4 + i] =
                    (vals[k] >> (8 * i)) & 0xFF;

        size_t src_size = (size_t)w * h / 2 + 2;
        if (src_size > 1024) src_size = 1024;
        for (size_t i = 0; i < src_size; i++)
            main_ram[src_addr - MAIN_BASE + i] = (uint8_t)(rng() & 0xFF);

        uint8_t* buf_ptr = use_vram ? (vram + (buf_addr - VRAM_BASE))
                                    : (main_ram + (buf_addr - MAIN_BASE));
        for (size_t i = 0; i < buf_size; i++)
            buf_ptr[i] = (uint8_t)(rng() & 0xFF);

        uint8_t* buf_save = (uint8_t*)std::malloc(buf_size);
        std::memcpy(buf_save, buf_ptr, buf_size);
        uint8_t* src_save = (uint8_t*)std::malloc(src_size);
        std::memcpy(src_save, main_ram + (src_addr - MAIN_BASE), src_size);

        // Run 1: fast path enabled.
        g_runtime_deep_trace = 0;
        uint32_t r0 = desc_addr, r1 = src_addr, r2v = (uint32_t)x_start,
                 r3v = (uint32_t)y_start, r12 = 0, spv = sp_addr;
        Dq9Blit4bpp(&r0, &r1, &r2v, &r3v, &r12, &spv);
        uint8_t* fast_dst = (uint8_t*)std::malloc(buf_size);
        std::memcpy(fast_dst, buf_ptr, buf_size);
        uint32_t fast_r1 = r1, fast_r3 = r3v;

        // Restore.
        std::memcpy(buf_ptr, buf_save, buf_size);
        std::memcpy(main_ram + (src_addr - MAIN_BASE), src_save, src_size);

        // Run 2: bus path.
        g_runtime_deep_trace = 1;
        r0 = desc_addr; r1 = src_addr; r2v = (uint32_t)x_start;
        r3v = (uint32_t)y_start; r12 = 0; spv = sp_addr;
        Dq9Blit4bpp(&r0, &r1, &r2v, &r3v, &r12, &spv);

        bool ok = true;
        if (fast_r1 != r1) { fail("src pointer mismatch", t); ok = false; }
        if (fast_r3 != r3v) { fail("y mismatch", t); ok = false; }
        for (size_t i = 0; i < buf_size; i++) {
            if (fast_dst[i] != buf_ptr[i]) {
                fail("pixel mismatch", t);
                ok = false;
                break;
            }
        }
        if (!ok && g_failures < 5) {
            std::printf("   w=%d h=%d x=%d y=%d vram=%d\n",
                        w, h, x_start, y_start, use_vram);
        }

        std::free(buf_save);
        std::free(src_save);
        std::free(fast_dst);
    }

    if (g_failures) {
        std::printf("%d mismatch(es) over %d cases\n", g_failures, cases);
        return 1;
    }
    std::printf("ok: %d cases, fast path == bus path (incl. VRAM buffer)\n", cases);
    return 0;
}
