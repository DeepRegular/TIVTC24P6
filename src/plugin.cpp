/*
**   TIVTC24P6: TFM + TDecimate with an eedi3/nnedi3 based TDeint for the combed
**   frames, in one plugin and with a result that does not depend on the order in
**   which the frames are requested, so that it can run in several threads.
**
**   Same result, bit for bit, as this function played from the start in one thread:
**
**     function TIVTC24P6(clip clip) {
**       sclip   = clip.nnedi3(field=1)
**       Interp  = clip.AssumeTFF().eedi3(field=1, sclip=sclip)
**       Deinted = clip.TDeint(order=1, field=1, edeint=Interp)
**       clip    = clip.TFM(mode=6, order=1, PP=4, slow=2, mChroma=true, clip2=Deinted)
**       return clip.TDecimate(mode=1)
**     }
**
**   This program is free software; you can redistribute it and/or modify
**   it under the terms of the GNU General Public License as published by
**   the Free Software Foundation; either version 2 of the License, or
**   (at your option) any later version. See src/tivtc/gpl.txt.
*/
#include <windows.h>
#include <malloc.h>
#include "avisynth.h"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include "internal.h"
#include "tivtc/TFM.h"
#include "tivtc/Decider.h"
#include "tivtc/TDecimateASM.h"
#include "tdeint/TDeinterlace.h"
#include "nnedi3/nnedi3.h"
#include "eedi3/eedi3.h"

const AVS_Linkage* AVS_linkage = nullptr;

namespace {

using MatchTable = std::vector<std::atomic<signed char>>;

// Objects that keep state while they work: each one serves one thread at a time.
// As many are made as there are threads at work at the same time.
template<class T>
class Pool
{
  std::mutex mutex;
  std::vector<std::unique_ptr<T>> idle;
  const std::function<std::unique_ptr<T>(IScriptEnvironment*)> make;
public:
  explicit Pool(std::function<std::unique_ptr<T>(IScriptEnvironment*)> f) : make(std::move(f)) {}

  class Lease
  {
    Pool& pool;
    std::unique_ptr<T> item;
  public:
    Lease(Pool& p, IScriptEnvironment* env) : pool(p)
    {
      {
        std::lock_guard<std::mutex> lock(pool.mutex);
        if (!pool.idle.empty()) {
          item = std::move(pool.idle.back());
          pool.idle.pop_back();
        }
      }
      if (!item) item = pool.make(env);
    }
    ~Lease()
    {
      std::lock_guard<std::mutex> lock(pool.mutex);
      pool.idle.push_back(std::move(item));
    }
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    T* operator->() { return item.get(); }
  };
};

// The source as the inner filters see it: they are made while frames are already
// being served, so their cache requests must not reach the real cache.
class Source : public GenericVideoFilter
{
public:
  explicit Source(PClip c) : GenericVideoFilter(c) {}
  int __stdcall SetCacheHints(int, int) override { return 0; }
};

struct Matcher
{
  PClip clip;
  TFM* tfm;
  Matcher(PClip source, MatchTable& table, IScriptEnvironment* env)
  {
    tfm = new TFM(source, 1, -1, 6, 4, "", "", "", "", false, false, 2, true, 15, 9, 80, false,
      16, 16, 0, 0, "", 0, 4, 12.0, 0, 1, "", true, 0, false, true, true, 4, nullptr, env);
    clip = tfm;
    tfm->matchTable = table.data();
  }
};

struct Deinterlacer
{
  PClip clip;
  Deinterlacer(PClip source, IScriptEnvironment* env)
  {
    PClip sclip = new nnedi3(source, 1, false, true, true, true, true, 6, 1, 1, 0, 2,
      1, 0, 15, false, 1, false, true, env);
    PClip interp = new eedi3(source, 1, false, true, true, true, 0.2f, 0.25f, 20.0f, 2, 20, false,
      true, true, 2, 32.0f, 64.0f, 4.0f, sclip, 1, nullptr, 0, env);
    clip = new TDeinterlace(source, 0, 1, 1, 6, 6, 0, "", 0, 2, false, 1, true, false, nullptr, true,
      6, false, 64, false, 2, false, -1, 16, 16, 1, interp, nullptr, 0, 0, 1, nullptr, false, 4, env);
  }
};

// TFM(mode=6, order=1, PP=4, slow=2, mChroma=true, clip2=Deinted)
class FieldMatch : public GenericVideoFilter
{
  PClip source;
  MatchTable table;
  Pool<Matcher> matchers;
  Pool<Deinterlacer> deinterlacers;

public:
  FieldMatch(PClip c, IScriptEnvironment*) : GenericVideoFilter(c), source(new Source(c)), table(vi.num_frames),
    matchers([this](IScriptEnvironment* e) { return std::make_unique<Matcher>(source, table, e); }),
    deinterlacers([this](IScriptEnvironment* e) { return std::make_unique<Deinterlacer>(source, e); })
  {
    for (auto& t : table) t = -1;
  }

  PVideoFrame __stdcall GetFrame(int n, IScriptEnvironment* env) override
  {
    n = std::min(std::max(n, 0), vi.num_frames - 1);
    {
      Pool<Matcher>::Lease m(matchers, env);
      // In rare cases the choice depends on the match of the previous frame.
      // Go back as far as it takes, then forward again.
      PVideoFrame frame;
      for (int i = n; ; ) {
        m->tfm->needPrevMatch = false;
        frame = m->tfm->GetFrame(i, env);
        if (m->tfm->needPrevMatch) --i;
        else if (i == n) break;
        else ++i;
      }
      // what TFMPP does with PP=4 and clip2
      const AVSMap* props = env->getFramePropsRO(frame);
      const bool combed = env->propNumElements(props, PROP_TFMField) == 1 &&
        env->propNumElements(props, PROP_Combed) == 1 && env->propGetInt(props, PROP_Combed, 0, nullptr);
      if (!combed) return frame;
    }
    Pool<Deinterlacer>::Lease d(deinterlacers, env);
    return d->clip->GetFrame(n, env);
  }

  int __stdcall SetCacheHints(int cachehints, int) override
  {
    return cachehints == CACHE_GET_MTMODE ? MT_NICE_FILTER : 0;
  }
};

// What TDecimate wants to know about a frame
struct FrameInfo
{
  uint64_t diff = 0; // greatest block difference from the previous frame
  int match = -20;
  int d2vfilm = -20;
};

struct Metrics
{
  std::vector<FrameInfo> info;
  std::vector<std::atomic<uint8_t>> state; // 0: unknown, 1: being computed, 2: known
  std::mutex mutex;
  std::condition_variable changed;
  explicit Metrics(int n) : info(n), state(n) { for (auto& s : state) s = 0; }
};

// TDecimate::getHint
int get_match(const VideoInfo& vi, PVideoFrame& src, int& d2vfilm, IScriptEnvironment* env)
{
  auto by_field = [](int match, bool other) {
    if (other) {
      if (match == 0) return 3;
      if (match == 2) return 4;
      if (match == 3) return 0;
      if (match == 4) return 2;
    }
    return match;
  };
  const AVSMap* props = env->getFramePropsRO(src);
  int err;
  auto prop = [&](const char* name, int def) {
    const int64_t v = env->propGetInt(props, name, 0, &err);
    return err ? def : int(v);
  };
  int match = prop(PROP_TFMMATCH, -200);
  d2vfilm = prop(PROP_TFMD2VFilm, 0);
  if (match != -200) match = by_field(match, prop(PROP_TFMField, 0) != 0);
  if (match >= 0) return match;

  // hints in the picture, left by a TFM without frame properties
  d2vfilm = 0;
  if (vi.width < 64) return -200;
  const uint8_t* p = src->GetReadPtr(PLANAR_Y);
  uint32_t magic = 0, hint = 0;
  for (int i = 0; i < 32; ++i) magic |= uint32_t(p[i] & 1) << i;
  if (magic != MAGIC_NUMBER) return -200;
  for (int i = 0; i < 32; ++i) hint |= uint32_t(p[i + 32] & 1) << i;
  if (hint & 0xFFFF0000) return -200;
  if (hint & D2VFILM) d2vfilm = 1;
  match = hint & 7;
  return match > 6 ? -200 : by_field(match, (hint & TOP_FIELD) != 0);
}

// Passes the frames through and measures them on the way. On its own so that
// several threads can measure ahead of the decision (see threads=).
class Measure : public GenericVideoFilter
{
  std::shared_ptr<Metrics> metrics;
public:
  Measure(PClip c, std::shared_ptr<Metrics> m) : GenericVideoFilter(c), metrics(std::move(m)) {}

  PVideoFrame __stdcall GetFrame(int n, IScriptEnvironment* env) override
  {
    n = std::min(std::max(n, 0), vi.num_frames - 1);
    // this frame first: the previous one is likely in the hands of another thread
    PVideoFrame cur = child->GetFrame(n, env);
    if (metrics->state[n].load(std::memory_order_acquire) == 2) return cur;
    PVideoFrame prv = n > 0 ? child->GetFrame(n - 1, env) : cur;

    FrameInfo f;
    f.match = get_match(vi, cur, f.d2vfilm, env);
    const int xblocks4 = (((vi.width + 16) >> 5) + 1) << 2;
    const int size = xblocks4 * (((vi.height + 16) >> 5) + 1);
    std::unique_ptr<uint64_t, void (*)(void*)> diff(static_cast<uint64_t*>(_aligned_malloc(size * sizeof(uint64_t), 32)), [](void* p) { _aligned_free(p); });
    if (!diff) env->ThrowError("TIVTC24P6: out of memory");
    std::memset(diff.get(), 0, size * sizeof(uint64_t));
    for (int plane : { PLANAR_Y, PLANAR_U, PLANAR_V })
      calcDiffSAD_32x32_SSE2(prv->GetReadPtr(plane), cur->GetReadPtr(plane), prv->GetPitch(plane), cur->GetPitch(plane),
        cur->GetRowSize(plane), cur->GetHeight(plane), plane, xblocks4, diff.get(), true, vi);
    f.diff = *std::max_element(diff.get(), diff.get() + size);

    std::lock_guard<std::mutex> lock(metrics->mutex);
    if (metrics->state[n] != 2) {
      metrics->info[n] = f;
      metrics->state[n].store(2, std::memory_order_release);
      metrics->changed.notify_all();
    }
    return cur;
  }

  int __stdcall SetCacheHints(int cachehints, int) override
  {
    return cachehints == CACHE_GET_MTMODE ? MT_NICE_FILTER : 0;
  }
};

// TDecimate(mode=1)
class Decimate : public GenericVideoFilter
{
  enum { CYCLE = Decider::cycle, KEEP = CYCLE - Decider::cycleR, DECIDED = 1 << 30, AHEAD = 2 * CYCLE };
  PClip measured;
  std::shared_ptr<Metrics> metrics;
  const int total; // frames before decimation
  double max_diff;
  bool usehints, has_v9 = true;
  // per cycle: DECIDED | decimate2 << 8 | decimate, one bit per frame
  std::vector<std::atomic<uint32_t>> decisions;

  // Measures frame n unless somebody has or is about to. Returns the state it was in.
  uint8_t claim(int n, IScriptEnvironment* env)
  {
    uint8_t before = 0;
    if (metrics->state[n].compare_exchange_strong(before, 1)) {
      try {
        measured->GetFrame(n, env);
      }
      catch (...) {
        std::lock_guard<std::mutex> lock(metrics->mutex);
        if (metrics->state[n] == 1) metrics->state[n] = 0;
        metrics->changed.notify_all();
        throw;
      }
    }
    return before;
  }

  // Makes sure that the frames [from, to) are measured. Threads that need the
  // same frames share the work.
  void measure(int from, int to, IScriptEnvironment* env)
  {
    from = std::max(from, 0);
    to = std::min(to, total);
    for (;;) {
      bool all = true;
      for (int n = from; n < to; ++n)
        if (claim(n, env) == 1) all = false;
      if (all) return;
      // The rest is in the hands of other threads. Rather than wait, do one of
      // the frames that will be needed next.
      bool ahead = false;
      for (int n = to; n < std::min(to + int(AHEAD), total) && !ahead; ++n)
        ahead = claim(n, env) == 0;
      if (ahead) continue;
      std::unique_lock<std::mutex> lock(metrics->mutex);
      metrics->changed.wait(lock, [&] {
        bool waiting = false;
        for (int n = from; n < to; ++n) {
          if (metrics->state[n] == 0) return true; // the other one failed
          if (metrics->state[n] == 1) waiting = true;
        }
        return !waiting;
      });
    }
  }

  // TDecimate::calcMetricCycle
  void fill(Cycle& c, int index)
  {
    c.length = CYCLE;
    c.maxFrame = total - 1;
    c.setFrame(index * CYCLE);
    if (c.cycleS == c.cycleE) return;
    for (int i = c.cycleS; i < c.cycleE; ++i) {
      const FrameInfo& f = metrics->info[c.frame + i];
      c.match[i] = usehints ? f.match : -200;
      if (usehints) c.filmd2v[i] = f.d2vfilm;
      c.diffMetricsU[i] = f.diff;
      c.diffMetricsN[i] = (f.diff * 100.0) / max_diff;
    }
    c.mSet = true;
    c.setIsFilmD2V();
  }

  uint32_t decide(int index, IScriptEnvironment* env)
  {
    for (int k = index; ; ) {
      uint32_t d = decisions[k].load(std::memory_order_acquire);
      if (!d) {
        measure((k - 1) * CYCLE, (k + 2) * CYCLE, env);
        Cycle p(CYCLE, 0), c(CYCLE, 0), n(CYCLE, 0);
        fill(p, k - 1);
        fill(c, k);
        fill(n, k + 1);
        const uint32_t dp = k > 0 ? decisions[k - 1].load(std::memory_order_acquire) : uint32_t(DECIDED);
        if (dp) {
          for (int i = 0; i < CYCLE; ++i)
            if (dp >> (8 + i) & 1) p.decimate2[i] = 1;
          p.decSet = true;
        }
        Decider decider;
        decider.findDupStrings(p, c, n, env);
        if (decider.needPrevious) { --k; continue; }
        d = DECIDED;
        for (int i = 0; i < CYCLE; ++i) {
          // frames that do not exist count as dropped
          if (c.decimate[i] != 0) d |= 1u << i;
          if (c.decimate2[i] == 1) d |= 0x100u << i;
        }
        decisions[k].store(d, std::memory_order_release);
      }
      if (k == index) return d;
      ++k;
    }
  }

  void set_properties(PVideoFrame& frame, int index, IScriptEnvironment* env)
  {
    if (has_v9) env->MakePropertyWritable(&frame);
    else env->MakeWritable(&frame);
    AVSMap* props = env->getFramePropsRW(frame);
    static const char* const names[3][2] = {
      { PROP_TDecimateCycleFrameNumsPrev, PROP_TDecimateCycleMetricsPrev },
      { PROP_TDecimateCycleFrameNums, PROP_TDecimateCycleMetrics },
      { PROP_TDecimateCycleFrameNumsNext, PROP_TDecimateCycleMetricsNext } };
    for (int k = 0; k < 3; ++k) {
      int64_t num[CYCLE];
      double diff[CYCLE];
      for (int i = 0; i < CYCLE; ++i) {
        const int f = (index + k - 1) * CYCLE + i;
        num[i] = f;
        diff[i] = f >= 0 && f < total ? (metrics->info[f].diff * 100.0) / max_diff : -20.0;
      }
      env->propSetIntArray(props, names[k][0], num, CYCLE);
      env->propSetFloatArray(props, names[k][1], diff, CYCLE);
    }
    env->propSetInt(props, PROP_TDecimateCycleBlendStatus, 0, PROPAPPENDMODE_REPLACE);
  }

public:
  Decimate(PClip matched, PClip _measured, std::shared_ptr<Metrics> m, IScriptEnvironment* env)
    : GenericVideoFilter(matched), measured(_measured), metrics(std::move(m)), total(vi.num_frames),
    decisions((vi.num_frames + CYCLE - 1) / CYCLE)
  {
    try { env->CheckVersion(9); }
    catch (const AvisynthError&) { has_v9 = false; }
    for (auto& d : decisions) d = 0;
    max_diff = double(uint64_t(219.0 * 32 * 32 + 224.0 * 16 * 16 * 2.0));
    vi.num_frames = int(int64_t(vi.num_frames) * KEEP / CYCLE);
    vi.MulDivFPS(KEEP, CYCLE);
    // As in TDecimate: no hint in the first frame means no hints at all. TFM
    // leaves none in a frame that was deinterlaced.
    PVideoFrame first = child->GetFrame(0, env);
    int unused;
    usehints = get_match(child->GetVideoInfo(), first, unused, env) != -200;
  }

  PVideoFrame __stdcall GetFrame(int n, IScriptEnvironment* env) override
  {
    n = std::min(std::max(n, 0), vi.num_frames - 1);
    const int index = n / KEEP;
    const uint32_t d = decide(index, env);
    // the properties need the neighbours too, also when the decision was known
    measure((index - 1) * CYCLE, (index + 2) * CYCLE, env);
    int i = 0;
    for (int left = n % KEEP; i < CYCLE; ++i)
      if (!(d >> i & 1) && left-- == 0) break;
    if (i == CYCLE) env->ThrowError("TIVTC24P6: internal error (cycle %d)", index);
    PVideoFrame frame = child->GetFrame(index * CYCLE + i, env);
    set_properties(frame, index, env);
    return frame;
  }

  int __stdcall SetCacheHints(int cachehints, int) override
  {
    return cachehints == CACHE_GET_MTMODE ? MT_NICE_FILTER : 0;
  }
};

AVSValue __cdecl Create(AVSValue args, void*, IScriptEnvironment* env)
{
  PClip clip = args[0].AsClip();
  const int threads = args[1].AsInt(0);
  const VideoInfo& vi = clip->GetVideoInfo();
  if (!vi.HasVideo() || !vi.IsPlanar() || vi.BitsPerComponent() != 8 || !(vi.Is420() || vi.Is422() || vi.Is444()))
    env->ThrowError("TIVTC24P6: the clip must be 8-bit planar YUV (YV12, YV16 or YV24)");
  if (vi.IsFieldBased()) env->ThrowError("TIVTC24P6: the clip must be frame based");
  if ((vi.width & 1) || (vi.height & (vi.Is420() ? 3 : 1)) || vi.width < 64 || vi.height < 32)
    env->ThrowError("TIVTC24P6: unsupported frame size");
  if (vi.num_frames < Decider::cycle) env->ThrowError("TIVTC24P6: the clip is too short");
  if (threads < 0 || threads > 128) env->ThrowError("TIVTC24P6: threads must be between 0 and 128");

  auto cached = [&](PClip c, int frames) {
    PClip r = env->Invoke("InternalCache", c).AsClip();
    r->SetCacheHints(CACHE_SET_MIN_CAPACITY, frames);
    return r;
  };
  // The frames around the three cycles under consideration are asked for again
  // and again, from as many places as there are threads.
  PClip matched = cached(new FieldMatch(clip, env), 48);
  auto metrics = std::make_shared<Metrics>(vi.num_frames);
  PClip measured = new Measure(matched, metrics);
  if (threads > 1) {
    AVSValue prefetch[2] = { cached(measured, 0), threads };
    measured = env->Invoke("Prefetch", AVSValue(prefetch, 2)).AsClip();
  }
  return new Decimate(matched, measured, metrics, env);
}

#ifdef TIVTC24P6_TEST
// The inner filters one by one, to compare them with the original plugins
AVSValue __cdecl Part(AVSValue args, void* what, IScriptEnvironment* env)
{
  PClip c = new Source(args[0].AsClip());
  if (!what)
    return new nnedi3(c, 1, false, true, true, true, true, 6, 1, 1, 0, 2, 1, 0, 15, false, 1, false, true, env);
  return new eedi3(c, 1, false, true, true, true, 0.2f, 0.25f, 20.0f, 2, 20, false, true, true,
    args[3].AsInt(2), 32.0f, 64.0f, 4.0f, args[1].AsClip(), 1, nullptr, args[2].AsInt(0), env);
}
#endif

} // namespace

extern "C" __declspec(dllexport) const char* __stdcall AvisynthPluginInit3(IScriptEnvironment* env, const AVS_Linkage* const vectors)
{
  AVS_linkage = vectors;
  try { env->CheckVersion(8); }
  catch (const AvisynthError&) { env->ThrowError("TIVTC24P6: AviSynth+ 3.6 or later is needed"); }
  env->AddFunction("TIVTC24P6", "c[threads]i", Create, nullptr);
#ifdef TIVTC24P6_TEST
  env->AddFunction("T24_nnedi3", "c", Part, nullptr);
  env->AddFunction("T24_eedi3", "cc[opt]i[vcheck]i", Part, env);
#endif
  return "TIVTC24P6";
}
