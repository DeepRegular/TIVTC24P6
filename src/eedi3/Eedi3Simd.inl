/*
**   Vector kernel for eedi3, compiled for SSE4.1, AVX and AVX2, written for TIVTC24P6 (GPL-2.0-or-later).
**   The algorithm is that of eedi3 by Kevin Stone and of the SSE2 version by
**   Firesledge; the results are identical bit for bit. What changes is how they
**   are computed:
**
**   - A connection cost is a sum of absolute differences between a pixel at a on
**     one line and a pixel at b on another one, over a window of 2*nrad+1 pixels.
**     For a direction u, all three sums of cost3 lie on the same diagonal
**     b - a = 2u, at a = x-u, x-2u and x. So one sliding sum per direction
**     gives all of them, instead of 3 * 3 * (2*nrad+1) differences per pixel.
**   - These sums are integers below 65536: 16 lines fit in a register.
**   - The SSE2 version works on pixels multiplied by 256. Here they are not,
**     which divides every float by exactly 256: a power of two, so each rounding
**     is the same and so is each comparison.
**   - Only the previous column of path costs is kept, and the backtrack needs
**     2 bits per line. Everything stays in the L2 cache.
**
**   Do not build with fast-math or FMA contraction, and use no standard templates
**   here: the linker could pick their AVX2 copies for the rest of the plugin.
*/
#include "Eedi3Simd.h"
#include "simd256.h"
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {

inline int imin(int a, int b) { return a < b ? a : b; }
inline int imax(int a, int b) { return a > b ? a : b; }

enum { L = EEDI3_SIMD_LINES, RING = 128, WIN = 8 };

struct Layout {
  int width, mdis, pad, nu;
  size_t cols;     // columns of one packed line, with padding
  __m256i* src[4]; // p3, p1, n1, n3
  __m256i* sum;    // [nu][RING] sliding sums
  __m256i* win;    // [nu][WIN]  last differences
  __m256i* acc;    // [nu]       current sum
  __m256* cost[2]; // [nu + 4][2] path costs of the previous and current columns
  uint32_t* back;  // [width][nu]
  size_t bytes;

  Layout(int w, int m, void* mem) : width(w), mdis(m), pad(2 * m + 16), nu(2 * m + 1)
  {
    cols = size_t(w) + 2 * pad;
    char* p = static_cast<char*>(mem);
    char* const base = p;
    for (auto& s : src) { s = reinterpret_cast<__m256i*>(p) + pad; p += cols * 32; }
    sum = reinterpret_cast<__m256i*>(p); p += size_t(nu) * RING * 32;
    win = reinterpret_cast<__m256i*>(p); p += size_t(nu) * WIN * 32;
    acc = reinterpret_cast<__m256i*>(p); p += size_t(nu) * 32;
    for (auto& c : cost) { c = reinterpret_cast<__m256*>(p) + 4; p += size_t(nu + 4) * 64; }
    back = reinterpret_cast<uint32_t*>(p); p += size_t(w) * nu * 4;
    bytes = p - base;
  }
};

inline __m256i absdiff(__m256i a, __m256i b) { return _mm256_abs_epi16(_mm256_sub_epi16(a, b)); }

// 16 lines of 16 bytes -> 16 columns of 16 lines
inline void transpose16(const __m128i in[16], __m128i out[16])
{
  __m128i a[16], b[16];
  for (int i = 0; i < 8; ++i) {
    a[2 * i] = _mm_unpacklo_epi8(in[i], in[i + 8]);
    a[2 * i + 1] = _mm_unpackhi_epi8(in[i], in[i + 8]);
  }
  for (int i = 0; i < 8; ++i) {
    b[2 * i] = _mm_unpacklo_epi8(a[i], a[i + 8]);
    b[2 * i + 1] = _mm_unpackhi_epi8(a[i], a[i + 8]);
  }
  for (int i = 0; i < 8; ++i) {
    a[2 * i] = _mm_unpacklo_epi8(b[i], b[i + 8]);
    a[2 * i + 1] = _mm_unpackhi_epi8(b[i], b[i + 8]);
  }
  for (int i = 0; i < 8; ++i) {
    out[2 * i] = _mm_unpacklo_epi8(a[i], a[i + 8]);
    out[2 * i + 1] = _mm_unpackhi_epi8(a[i], a[i + 8]);
  }
}

void pack(const uint8_t* const in[16], __m256i* dst, int width, int pad)
{
  __m128i r[16], c[16];
  int x = 0;
  for (; x + 16 <= width; x += 16) {
    for (int i = 0; i < 16; ++i) r[i] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in[i] + x));
    transpose16(r, c);
    for (int k = 0; k < 16; ++k) _mm256_store_si256(dst + x + k, _mm256_cvtepu8_epi16(c[k]));
  }
  for (; x < width; ++x) {
    alignas(16) uint8_t t[16];
    for (int i = 0; i < 16; ++i) t[i] = in[i][x];
    _mm256_store_si256(dst + x, _mm256_cvtepu8_epi16(_mm_load_si128(reinterpret_cast<const __m128i*>(t))));
  }
  // mirrored margins, as in Eedi3Sse::prepare_lines_8bits (what lies more than
  // nrad pixels outside is computed but never used)
  for (x = 0; x < pad; ++x) {
    dst[-1 - x] = dst[imin(x, width - 1)];
    dst[width + x] = dst[imax(width - 1 - x, 0)];
  }
}

// The SSE2 version means to skip the sums that leave the picture, but its test for
// u > 0 is x < width + 2 * u, which is always true. Near the right edge it thus
// reads past the 12 pixels of margin, that is, into the left margin of the line
// that follows in its buffer. What it finds there is well defined, and it does
// influence the result; so put the same pixels in the same place.
void margin_overrun(const Layout& m, int width)
{
  enum { MARGIN = 12 }; // Eedi3Sse::MARGIN_H
  for (int l = 0; l < 3; ++l) // the sums concerned never read the fourth line there
    for (int x = MARGIN; x < m.pad; ++x) {
      const int from = x - 2 * MARGIN;
      m.src[l][width + x] = m.src[l + 1][imin(from, width - 1)];
    }
}

size_t workspace_size(int width, int mdis) { return Layout(width, mdis, nullptr).bytes; }

void interpolate(const uint8_t* const p3[16], const uint8_t* const p1[16],
  const uint8_t* const n1[16], const uint8_t* const n3[16],
  uint8_t* const dst[16], int16_t* const dmap[16], int lines, int width,
  const Eedi3SimdParams& prm, void* workspace)
{
  const int mdis = prm.mdis, nrad = prm.nrad;
  Layout m(width, mdis, workspace);
  const int nu = m.nu;
  pack(p3, m.src[0], width, m.pad);
  pack(p1, m.src[1], width, m.pad);
  pack(n1, m.src[2], width, m.pad);
  pack(n3, m.src[3], width, m.pad);
  margin_overrun(m, width);
  const __m256i *const s3p = m.src[0], *const s1p = m.src[1], *const s1n = m.src[2], *const s3n = m.src[3];

  // difference between a on the line below and b = a + t on the line above
  auto diff = [&](int a, int t) {
    const int b = a + t;
    return _mm256_add_epi16(_mm256_add_epi16(absdiff(s3p[b], s1p[a]), absdiff(s1p[b], s1n[a])), absdiff(s1n[b], s3n[a]));
  };
  // The sum of direction u is computed up to a = x + ahead(u) when at column x.
  auto ahead = [](int u) { return u < 0 ? -2 * u : 0; };

  // start one column early; the main loop adds a difference and drops one
  for (int u = -mdis; u <= mdis; ++u) {
    const int i = u + mdis, a = ahead(u) - 1;
    __m256i acc = _mm256_setzero_si256();
    for (int k = -nrad; k <= nrad; ++k) {
      const __m256i d = diff(a + k, 2 * u);
      m.win[i * WIN + ((a + k) & (WIN - 1))] = d;
      acc = _mm256_add_epi16(acc, d);
    }
    m.acc[i] = acc;
  }

  const __m256 alpha = _mm256_set1_ps(prm.alpha / 3.f);
  const __m256 ab = _mm256_set1_ps((1.0f - prm.alpha - prm.beta) * 0.5f); // v is counted in half pixels
  const __m256 gamma = _mm256_set1_ps(prm.gamma);
  const __m256 inf = _mm256_set1_ps(HUGE_VALF);
  for (auto& c : m.cost)
    for (int i = -4; i < 2 * nu + 4; ++i) c[i] = inf;

  __m256* prev = m.cost[0];
  __m256* cur = m.cost[1];

  for (int x = 0; x < width; ++x) {
    const int umax = imin(imin(x, width - 1 - x), mdis);
    // sums at the new position, for every direction still to be used
    for (int i = 0; i < nu; ++i) {
      const int u = i - mdis, a = x + ahead(u);
      __m256i* const w = m.win + i * WIN;
      const __m256i old = w[(a - nrad - 1) & (WIN - 1)];
      // past the right edge the values are never used: stay inside the padding
      const int in = a + nrad;
      const __m256i d = (in < width + m.pad && in + 2 * u < width + m.pad) ? diff(in, 2 * u) : _mm256_setzero_si256();
      w[in & (WIN - 1)] = d;
      const __m256i s = _mm256_sub_epi16(_mm256_add_epi16(m.acc[i], d), old);
      m.acc[i] = s;
      m.sum[i * RING + (a & (RING - 1))] = s;
    }

    const __m256i c1p = _mm256_slli_epi16(s1p[x], 1), c1n = _mm256_slli_epi16(s1n[x], 1);
    uint32_t* const back = m.back + size_t(x) * nu; // choice made in column x, to go back to x - 1
    for (int u = -umax; u <= umax; ++u) {
      const int i = u + mdis;
      const __m256i* const ring = m.sum + i * RING;
      const bool f1 = x - 2 * u >= 0 && x - 2 * u < width;
      const bool f2 = x + 2 * u >= 0; // no test against the width: see margin_overrun
      const __m256i s0 = ring[(x - u) & (RING - 1)];
      __m256i s1 = s0, s2 = s0;
      if (f1) s1 = ring[(x - 2 * u) & (RING - 1)];
      if (f2) s2 = ring[x & (RING - 1)];
      if (!f1 && f2) s1 = s2;
      if (!f2 && f1) s2 = s1;
      const __m256i s = _mm256_add_epi16(_mm256_add_epi16(s0, s1), s2);
      const __m256i ip = _mm256_add_epi16(s1p[x + u], s1n[x - u]);
      const __m256i v = _mm256_add_epi16(absdiff(c1p, ip), absdiff(c1n, ip));
      const __m256 b = _mm256_set1_ps(prm.beta * float(abs(u)));

      uint32_t choice = 0;
      for (int h = 0; h < 2; ++h) {
        const __m256 sf = _mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(h ? _mm256_extracti128_si256(s, 1) : _mm256_castsi256_si128(s)));
        const __m256 vf = _mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(h ? _mm256_extracti128_si256(v, 1) : _mm256_castsi256_si128(v)));
        const __m256 cc = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(sf, alpha), b), _mm256_mul_ps(vf, ab));
        if (x == 0) { cur[2 * i + h] = cc; continue; }
        // the three predecessors in the order u-1, u, u+1; the first lowest wins
        __m256 best = _mm256_add_ps(prev[2 * (i - 1) + h], gamma);
        const __m256 p0 = prev[2 * i + h];
        const __m256 m0 = _mm256_cmp_ps(p0, best, _CMP_LT_OQ);
        best = _mm256_min_ps(p0, best);
        const __m256 p2 = _mm256_add_ps(prev[2 * (i + 1) + h], gamma);
        const __m256 m2 = _mm256_cmp_ps(p2, best, _CMP_LT_OQ);
        best = _mm256_min_ps(p2, best);
        choice |= (uint32_t(_mm256_movemask_ps(m0)) | uint32_t(_mm256_movemask_ps(m2)) << 16) << (8 * h);
        cur[2 * i + h] = _mm256_add_ps(best, cc);
      }
      back[i] = choice;
    }
    // directions that are not possible in this column
    const int out[2] = { mdis - umax - 1, mdis + umax + 1 };
    for (int e : out)
      cur[2 * e] = cur[2 * e + 1] = inf;
    { __m256* const t = prev; prev = cur; cur = t; }
  }

  // backtrack and interpolate
  for (int l = 0; l < lines; ++l) {
    const uint8_t *const a3 = p3[l], *const a1 = p1[l], *const b1 = n1[l], *const b3 = n3[l];
    uint8_t* const d = dst[l];
    int16_t* const dm = dmap[l];
    int dir = 0;
    for (int x = width - 1; x >= 0; --x) {
      dm[x] = int16_t(dir);
      const int ad = abs(dir);
      const int s1 = a1[x + dir] + b1[x - dir];
      if (prm.ucubic && x >= ad * 3 && x <= width - 1 - ad * 3) {
        const int s3 = a3[x + dir * 3] + b3[x - dir * 3];
        const int v = imin(imax((9 * 256 * s1 - 256 * s3 + 8) >> 4, 0), 65535);
        d[x] = uint8_t(imin((v + 0x80) >> 8, 255));
      }
      else
        d[x] = uint8_t((s1 + 1) >> 1);
      if (x > 0) {
        const uint32_t c = m.back[size_t(x) * nu + dir + mdis] >> l;
        dir += (c & 0x10000) ? 1 : (c & 1) ? 0 : -1;
      }
    }
  }
}

} // namespace

extern const Eedi3Kernel KERNEL = { workspace_size, interpolate };
