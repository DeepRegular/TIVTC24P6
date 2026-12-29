/*
**   Vector kernel for eedi3, compiled for SSE4.1, AVX and AVX2, written for TIVTC24P6 (GPL-2.0-or-later).
**   Same results, bit for bit, as Eedi3Sse::interp_lines_full_pel with
**   cost3=true and without a mask, but far fewer operations:
**   see the comment at the top of Eedi3Simd.inl.
*/
#pragma once
#include <cstddef>
#include <cstdint>

struct Eedi3SimdParams { float alpha, beta, gamma; int nrad, mdis; bool ucubic; };

enum { EEDI3_SIMD_LINES = 16 };

struct Eedi3Kernel
{
  // Bytes of (32-byte aligned) scratch memory needed.
  size_t (*workspace)(int width, int mdis);

  // Interpolates up to 16 lines. The i-th interpolated line lies between
  // p1[i] (above) and n1[i] (below); p3/n3 are the existing lines beyond those.
  // Entries i >= lines are ignored. dst[i]: result, dmap[i]: direction per pixel.
  void (*lines)(const uint8_t* const p3[16], const uint8_t* const p1[16],
    const uint8_t* const n1[16], const uint8_t* const n3[16],
    uint8_t* const dst[16], int16_t* const dmap[16], int lines, int width,
    const Eedi3SimdParams& prm, void* workspace);
};

extern const Eedi3Kernel eedi3_sse41, eedi3_avx, eedi3_avx2;
