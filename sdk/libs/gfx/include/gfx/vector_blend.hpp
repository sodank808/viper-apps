#pragma once

// Blending a whole run of pixels toward one color, eight at a time with the
// ESP32-S3's vector instructions; everywhere else a plain loop. The results are
// gfx::blend()'s exactly: each channel is floor((d * (32 - a) + s * a) / 32).
//
// (FreeRTOS saves the vector registers with a task's others. Don't call these
// from an interrupt.)

#include <cstddef>
#include <cstdint>

#include "gfx/color.hpp"

namespace gfx {

namespace detail {

// gfx::blend() for each pixel, written out: most ELF apps are built for size
// (-Os), where it stays a call.
inline void blend_run_scalar(Pixel *p, int n, Pixel c, uint32_t a32) {
    const uint32_t s = (c | (static_cast<uint32_t>(c) << 16)) & 0x07E0F81Fu;
    for (int i = 0; i < n; i++) {
        uint32_t d = (p[i] | (static_cast<uint32_t>(p[i]) << 16)) & 0x07E0F81Fu;
        d = (d + (((s - d) * a32) >> 5)) & 0x07E0F81Fu;
        p[i] = static_cast<Pixel>(d | (d >> 16));
    }
}

inline void keep_run_scalar(Pixel *p, int n, uint32_t keep32) {
    for (int i = 0; i < n; i++) {
        uint32_t d = (p[i] | (static_cast<uint32_t>(p[i]) << 16)) & 0x07E0F81Fu;
        d = ((d * keep32) >> 5) & 0x07E0F81Fu;
        p[i] = static_cast<Pixel>(d | (d >> 16));
    }
}

#if defined(__XTENSA__)
// p is 16-byte aligned, in both. vmul.u16 multiplies and shifts right by SAR (5).

// Each channel times k / 32
inline void keep_blocks(Pixel *p, size_t blocks, uint32_t k) {
    const uint16_t c[4] = {0xF800, 0x07E0, 0x001F, static_cast<uint16_t>(k)};
    const uint16_t *cp = c;
    Pixel *out = p;
    asm volatile("ssai 5\n"
                 "ee.vldbc.16.ip q4, %[c], 2\n"
                 "ee.vldbc.16.ip q5, %[c], 2\n"
                 "ee.vldbc.16.ip q6, %[c], 2\n"
                 "ee.vldbc.16.ip q7, %[c], 2\n"
                 "loopnez %[n], 1f\n"
                 "ee.vld.128.ip q0, %[s], 16\n"
                 "ee.andq q1, q0, q4\n"
                 "ee.andq q2, q0, q5\n"
                 "ee.andq q3, q0, q6\n"
                 "ee.vmul.u16 q1, q1, q7\n"
                 "ee.vmul.u16 q2, q2, q7\n"
                 "ee.vmul.u16 q3, q3, q7\n"
                 "ee.andq q1, q1, q4\n"
                 "ee.andq q2, q2, q5\n"
                 "ee.orq q3, q3, q1\n"
                 "ee.orq q3, q3, q2\n"
                 "ee.vst.128.ip q3, %[d], 16\n"
                 "1:\n"
                 : [s] "+r"(p), [d] "+r"(out), [c] "+r"(cp)
                 : [n] "r"(blocks)
                 : "memory");
}

// Each channel d * (32 - a) + s * a, then / 32. The constants that don't fit in
// registers are reloaded every block.
inline void blend_blocks(Pixel *p, size_t blocks, Pixel s, uint32_t a) {
    const uint32_t k = 32 - a;
    // Red times 64, so its result lands on its own bits. It needs all 16 bits
    // and the only add is signed and saturates, so when s * a is under half, go
    // through the signed range: flip the top bit before and after.
    const uint32_t red = ((s >> 11) & 0x1F) * a * 64;
    const uint32_t flip = red < 0x8000 ? 0x8000 : 0;
    alignas(16) uint16_t c[5][8];
    const uint32_t v[5] = {flip, red, ((s >> 5) & 0x3F) * a, 0x001F, (s & 0x1F) * a};
    for (int i = 0; i < 5; i++) {
        for (int j = 0; j < 8; j++) {
            c[i][j] = static_cast<uint16_t>(v[i]);
        }
    }
    const uint16_t r[4] = {0xF800, 0x07E0, static_cast<uint16_t>(k), static_cast<uint16_t>(k * 32)};
    const uint16_t *rp = r;
    const uint16_t *cp = c[0];
    Pixel *out = p;
    asm volatile("ssai 5\n"
                 "ee.vldbc.16.ip q4, %[r], 2\n"
                 "ee.vldbc.16.ip q5, %[r], 2\n"
                 "ee.vldbc.16.ip q6, %[r], 2\n"
                 "ee.vldbc.16.ip q7, %[r], 2\n"
                 "loopnez %[n], 1f\n"
                 "ee.vld.128.ip q0, %[s], 16\n"
                 "ee.vld.128.ip q3, %[c], 16\n" // flip
                 "ee.andq q1, q0, q4\n"
                 "ee.vmul.u16 q1, q1, q6\n"
                 "ee.vld.128.ip q2, %[c], 16\n" // red
                 "ee.xorq q1, q1, q3\n"
                 "ee.vadds.s16 q1, q1, q2\n"
                 "ee.andq q2, q0, q5\n"
                 "ee.andq q1, q1, q4\n"
                 "ee.vmul.u16 q2, q2, q6\n"
                 "ee.xorq q1, q1, q3\n"
                 "ee.vld.128.ip q3, %[c], 16\n" // green
                 "ee.vadds.s16 q2, q2, q3\n"
                 "ee.vld.128.ip q3, %[c], 16\n" // 0x1F
                 "ee.andq q2, q2, q5\n"
                 "ee.andq q0, q0, q3\n"
                 "ee.orq q1, q1, q2\n"
                 "ee.vmul.u16 q0, q0, q7\n"
                 "ee.vld.128.ip q2, %[c], -64\n" // blue
                 "ee.vadds.s16 q0, q0, q2\n"
                 "ee.vsr.32 q0, q0\n"
                 "ee.andq q0, q0, q3\n"
                 "ee.orq q1, q1, q0\n"
                 "ee.vst.128.ip q1, %[d], 16\n"
                 "1:\n"
                 : [s] "+r"(p), [d] "+r"(out), [r] "+r"(rp), [c] "+r"(cp)
                 : [n] "r"(blocks)
                 : "memory");
}
#endif

// Pixels before p is 16-byte aligned
inline int unaligned(const Pixel *p) {
    return static_cast<int>((-reinterpret_cast<uintptr_t>(p) & 15) / 2);
}

} // namespace detail

// n pixels at p, each times keep32 / 32
inline void keep_run(Pixel *p, int n, uint32_t keep32) {
#if defined(__XTENSA__)
    const int before = detail::unaligned(p);
    if (n >= before + 16 && keep32 <= 32) {
        detail::keep_run_scalar(p, before, keep32);
        const int blocks = (n - before) / 8;
        detail::keep_blocks(p + before, blocks, keep32);
        p += before + blocks * 8;
        n -= before + blocks * 8;
    }
#endif
    detail::keep_run_scalar(p, n, keep32);
}

// n pixels at p, each toward c by a32 / 32
inline void blend_run(Pixel *p, int n, Pixel c, uint32_t a32) {
#if defined(__XTENSA__)
    const int before = detail::unaligned(p);
    if (n >= before + 24 && a32 <= 32) {
        detail::blend_run_scalar(p, before, c, a32);
        const int blocks = (n - before) / 8;
        if (c == 0) {
            detail::keep_blocks(p + before, blocks, 32 - a32);
        } else {
            detail::blend_blocks(p + before, blocks, c, a32);
        }
        p += before + blocks * 8;
        n -= before + blocks * 8;
    }
#endif
    detail::blend_run_scalar(p, n, c, a32);
}

} // namespace gfx
