/*
**   AVX2 kernel for eedi3, written for TIVTC24P6 (GPL-2.0-or-later).
**   Same results, bit for bit, as Eedi3Sse::interp_lines_full_pel with
**   cost3=true and without a mask, but far fewer operations:
**   see the comment at the top of Eedi3Avx2.cpp.
*/
#pragma once
#include <cstddef>
#include <cstdint>

struct Eedi3Avx2Params { float alpha, beta, gamma; int nrad, mdis; bool ucubic; };

enum { EEDI3_AVX2_LINES = 16 };

// Bytes of (32-byte aligned) scratch memory needed.
size_t eedi3_avx2_workspace(int width, int mdis);

// Interpolates up to 16 lines. The i-th interpolated line lies between
// p1[i] (above) and n1[i] (below); p3/n3 are the existing lines beyond those.
// Entries i >= lines are ignored. dst[i]: result, dmap[i]: direction per pixel.
void eedi3_avx2_lines(const uint8_t* const p3[16], const uint8_t* const p1[16],
  const uint8_t* const n1[16], const uint8_t* const n3[16],
  uint8_t* const dst[16], int16_t* const dmap[16], int lines, int width,
  const Eedi3Avx2Params& prm, void* workspace);
