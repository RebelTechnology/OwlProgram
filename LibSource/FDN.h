#ifndef __FDN_h__
#define __FDN_h__

#include <string.h>
#include <type_traits>
#include "basicmaths.h"
#include "SignalProcessor.h"
#include "DelayLine.h"
#include "Mixer.h"
#include "T60Filter.h"
#include "DspHelpers.h"
#include "RandomLFO.h"
#include "VelvetMatrix.h"

// Code that FDN types share, out of line so that one copy serves them all
// (OWL2's PATCHRAM holds several), and not cloned per call site either:
// the modulated reads, for every N, and the delay search, per N
#if defined(__clang__)
#define FDN_SHARED __attribute__((noinline)) inline
#else
#define FDN_SHARED __attribute__((noinline, noclone)) inline
#endif

/** The weights of a read at fraction f: Hermite or, if lagrange, Lagrange-3 (as DelayLine's) */
static inline __attribute__((always_inline)) void fdnInterpolationWeights(float f, bool lagrange, float* w){
  if(lagrange)
    lagrange3Weights(f, w);
  else
    hermiteWeights(f, w);
}

/**
 * One line, data[mask + 1] with the next write at w: out[n] is the sample
 * at delay centre + o[n] (integer and fraction) from chunk sample n, whose
 * input is written at w + n, through Hermite or, if lagrange, Lagrange-3
 * weights
 */
FDN_SHARED void fdnFractionalRead(const float* data, size_t mask, size_t w, float* out,
                                                        int centre, const float* o, size_t len, bool lagrange){
  for(size_t n = 0; n < len; ++n){
    const float fl = floorf(o[n]);
    const float f = o[n] - fl;
    float k[4];
    fdnInterpolationWeights(f, lagrange, k);
    // the sample at delay base
    const size_t b = w + n - (size_t)(centre + (int)fl);
    out[n] = k[0] * data[(b + 1) & mask] + k[1] * data[b & mask]
      + k[2] * data[(b - 1) & mask] + k[3] * data[(b - 2) & mask];
  }
}

/**
 * One line's chunk of len <= 32 samples, control samples past the control
 * point whose offset was from, the next one's to, period samples apart:
 * the read at delay into out and, if fadeOut, the one at target into it
 */
FDN_SHARED void fdnModulatedRead(DelayLine<NO_INTERPOLATION>* line, float* out, float* fadeOut,
                                                       int delay, int target, float from, float to, size_t control,
                                                       size_t period, size_t len, bool lagrange){
  float o[32];
  const float slope = (to - from) / (float)period;
  for(size_t n = 0; n < len; ++n)
    o[n] = from + slope * (float)(control + n);
  const float* data = line->getData();
  const size_t mask = line->getSize() - 1, w = line->getWriteIndex();
  fdnFractionalRead(data, mask, w, out, delay, o, len, lagrange);
  if(fadeOut)
    fdnFractionalRead(data, mask, w, fadeOut, target, o, len, lagrange);
}

/**
 * The spans of n lines' offsets (the depth, or the offset already reached,
 * as far as the line holds: lo - 2 below and the line's size above the
 * delays lo .. hi, old and new) and their offsets clamped to them; returns
 * the chunk limit, bound less each span and the newer tap, at least 1
 */
FDN_SHARED int fdnModulationSpans(size_t n, DelayLine<NO_INTERPOLATION>* const* lines,
                                                        const int* delays, const int* target, float depth,
                                                        float* span, float* from, float* to, int bound){
  int limit = bound;
  for(size_t i = 0; i < n; ++i){
    const int lo = min(delays[i], target[i]), hi = max(delays[i], target[i]);
    const float room = (float)max(0, min(lo - 2, (int)lines[i]->getSize() - 3 - hi));
    const float reach = max(depth, max(fabsf(from[i]), fabsf(to[i])));
    span[i] = min(reach, room);
    from[i] = max(-span[i], min(span[i], from[i]));
    to[i] = max(-span[i], min(span[i], to[i]));
    limit = min(limit, lo - (int)ceilf(span[i]) - 1);
  }
  return max(limit, 1);
}

/**
 * The next control point of n lines: each offset moves towards depth
 * times its LFO, within its span, by at most step; true if depth is 0 and
 * every offset is 0 and was at the last point
 */
FDN_SHARED bool fdnModulationStep(size_t n, RandomLFO* wander, const float* span,
                                                        float* from, float* to, float depth, float step){
  bool still = depth == 0;
  for(size_t i = 0; i < n; ++i){
    const float aim = max(-span[i], min(span[i], depth * wander[i].generate()));
    from[i] = to[i];
    to[i] += max(-step, min(step, aim - to[i]));
    still = still && from[i] == 0 && to[i] == 0;
  }
  return still;
}

/**
 * Where, as a fraction of each octave band centre, fdnInterpolationLoss
 * takes the loss the line filters make up. The loss climbs steeply through
 * the top octaves (Hermite: 0.44 dB at 11 kHz, 1.5 at 16, 5.1 at 22), and
 * the filters' make-up follows the band centres smoothly, so made up at
 * the centres it overshoots in the lower half of each octave, whose slower
 * decay the octave's T60 follows: for T60s from 3 s at 31.25 Hz to 0.5 s at
 * 16 kHz the 16 kHz octave then decays 11-15% long. At 0.9 times the centre
 * the 8 and 16 kHz octaves land within 2.1% (calibrated at 0.3 ms, 2.5 Hz).
 */
constexpr float FDN_LOSS_FREQUENCY = 0.9f;

/**
 * The modulated reads' mean loss in dB per pass (positive) for each octave
 * band, at FDN_LOSS_FREQUENCY times its centre, into
 * loss[T60Filter::BANDS]: -20 log10 |H_f| averaged over the fractions f
 * that offsets spread evenly over [-depth, depth] samples pass through
 * (every fraction alike from a sample's depth up; near 0 and 1 only below
 * that). Above 0.45 sr, the loss at 0.45 sr.
 */
FDN_SHARED void fdnInterpolationLoss(float sr, float depth, bool lagrange, float* loss){
  constexpr size_t B = T60Filter::BANDS;
  constexpr size_t K = 32;
  float c1[B], s1[B], c2[B], s2[B];
  for(size_t k = 0; k < B; ++k){
    const float w = 2 * (float)M_PI * min(T60Filter::getBandFrequency(k) * FDN_LOSS_FREQUENCY, 0.45f * sr) / sr;
    c1[k] = cosf(w);
    s1[k] = sinf(w);
    c2[k] = cosf(2 * w);
    s2[k] = sinf(2 * w);
    loss[k] = 0;
  }
  float total = 0;
  for(size_t j = 0; j < K; ++j){
    const float f = ((float)j + 0.5f) * (1.0f / K);
    // how many whole-sample shifts of f lie in [-d, d]: 2 for every f at d = 1
    const float d = min(depth, 1.0f);
    const float count = max(0.0f, floorf(d - f) - ceilf(-d - f) + 1);
    if(count == 0)
      continue;
    total += count;
    float w[4];
    fdnInterpolationWeights(f, lagrange, w);
    for(size_t k = 0; k < B; ++k){
      // H = w0 z + w1 + w2 / z + w3 / z^2 at z = e^jw
      const float re = (w[0] + w[2]) * c1[k] + w[1] + w[3] * c2[k];
      const float im = (w[0] - w[2]) * s1[k] - w[3] * s2[k];
      loss[k] -= count * 10 * log10f(max(re * re + im * im, 1e-12f));
    }
  }
  if(total > 0)
    for(size_t k = 0; k < B; ++k)
      loss[k] /= total;
}

/** The state of ModulatedFDN's reads; nothing for FDN's */
template<size_t N, bool on>
struct FDNModulation {
  RandomLFO wander[N];
  // each line's offset at the last control point and the next
  float offsetFrom[N], offsetTo[N];
  /** How far each line's offset may go: the depth, or what the line holds */
  float span[N];
  float depth = 0;
  float maxStep = 0;
  uint32_t seed = 0;
  /** Samples since the last control point */
  size_t control = 32;
  bool active = false;
  InterpolationMethod interpolation = HERMITE_INTERPOLATION;
  /** Whether the line filters make up the interpolation's loss */
  bool compensate = true;
  /** The loss per pass the line filters make up, dB per band: 0 while the reads are integer */
  float loss[T60Filter::BANDS] = {};
  /**
   * fdnInterpolationLoss() at the depth, capped at 1 sample (on which
   * alone it depends; -1 for none yet) and interpolation it was last
   * taken at: a depth that moves above 1 sample computes no loss
   */
  float lossDepth = -1;
  InterpolationMethod lossInterpolation = HERMITE_INTERPOLATION;
  float lossAt[T60Filter::BANDS];
};
template<size_t N>
struct FDNModulation<N, false> {};

/**
 * FDN's default delays and their search, which depend on N only: a template
 * of N alone, so that the FDNs of one N, whatever their filter, groups or
 * modulation, link one copy (see FDN for the delays and the rule)
 */
template<size_t N>
class FDNDelays {
  static_assert(N == 4 || N == 8 || N == 16, "FDNDelays: N must be 4, 8 or 16");
public:
  /** The highest order of dependency the default delays avoid */
  static constexpr int DEPENDENCY_ORDER = N == 4 ? 4 : N == 8 ? 3 : 2;
  /** The most dependency tests getDefaultDelays(sr) makes before it settles for co-prime */
  static constexpr int SEARCH_LIMIT = 4096;

  /** The default delays at 48 kHz */
  static const int* getDefaultDelays(){
    static const int d4[] = {1231, 1627, 2243, 2909};
    static const int d8[] = {1063, 1217, 1361, 1543, 1747, 1973, 2269, 2543};
    static const int d16[] = {757, 769, 911, 1033, 1049, 1151, 1181, 1237,
                              1277, 1291, 1447, 1523, 1637, 1721, 1801, 1973};
    return N == 4 ? d4 : N == 8 ? d8 : d16;
  }

  /**
   * The default delays at sr, N values: for each line, a prime within 5% of
   * the 48 kHz delay times sr / 48000, nearest first, with the lines free of
   * dependencies of order up to DEPENDENCY_ORDER (a depth-first search over
   * the lines, of at most SEARCH_LIMIT tests); if the search fails, the
   * nearest primes not yet taken. The 48 kHz table at 48 kHz. Other rates
   * allocate (and free) scratch: for create(), not for the audio thread.
   * Out of line, so that create() calls the one copy rather than inlining
   * the search into every FDN instance.
   */
  static FDN_SHARED void getDefaultDelays(float sr, int* out){
    const int* ref = getDefaultDelays();
    if(sr == 48000.0f){
      memcpy(out, ref, N * sizeof(int));
      return;
    }
    const float ratio = sr / 48000.0f;
    // every candidate is below the longest target + 5% + a prime gap
    const size_t size = (size_t)(DEPENDENCY_ORDER * (ref[N - 1] * ratio * 1.05f + 512)) + 1;
    uint16_t* ways = new uint16_t[size];
    memset(ways, 0, size * sizeof(uint16_t));
    ways[0] = 1;
    // rank[i]: which of line i's candidates, nearest first, it tries
    int rank[N] = {};
    size_t i = 0;
    int tests = 0;
    while(i < N && tests < SEARCH_LIMIT){
      const float t = ref[i] * ratio;
      const int p = nearestPrime(t, max(2, (int)(0.05f * t)), rank[i]);
      if(p == 0){
        // line i is out of candidates: the line before takes its next one
        if(i == 0)
          break;
        rank[i] = 0;
        --i;
        removeDelay(ways, size, out[i]);
        continue;
      }
      ++rank[i];
      if(taken(out, i, p))
        continue;
      out[i] = p;
      addDelay(ways, size, p);
      ++tests;
      if(noDependency(out, i + 1, ways)){
        if(++i < N)
          rank[i] = 0;
      }else{
        removeDelay(ways, size, p);
      }
    }
    if(i < N)
      for(size_t j = 0; j < N; ++j){
        int k = 0;
        do
          out[j] = nearestPrime(ref[j] * ratio, INT32_MAX, k++);
        while(taken(out, j, out[j]));
      }
    delete[] ways;
  }

  /**
   * Whether the delays m[0..n) have no dependency of order up to
   * DEPENDENCY_ORDER: no sum of at most that many of them (repeats allowed)
   * is a sum of any other multiset of them. ways: scratch of size values, at
   * least DEPENDENCY_ORDER * max(m) + 1 (false if it is not).
   */
  static bool independent(const int* m, size_t n, uint16_t* ways, size_t size){
    int top = 0;
    for(size_t i = 0; i < n; ++i)
      top = max(top, m[i]);
    if((size_t)DEPENDENCY_ORDER * top >= size)
      return false;
    memset(ways, 0, size * sizeof(uint16_t));
    ways[0] = 1;
    for(size_t i = 0; i < n; ++i)
      addDelay(ways, size, m[i]);
    return noDependency(m, n, ways);
  }

private:
  /** The rank-th prime nearest to t (0 the nearest; ties go down) within span of it, or 0 */
  static int nearestPrime(float t, int span, int rank){
    const int c = (int)(t + 0.5f);
    for(int d = 0; d <= span; ++d){
      int cand[2] = {c - d, c + d};
      if(fabsf(cand[1] - t) < fabsf(cand[0] - t)){
        cand[0] = c + d;
        cand[1] = c - d;
      }
      for(int k = 0; k < (d ? 2 : 1); ++k)
        if(isPrime(cand[k]) && rank-- == 0)
          return cand[k];
    }
    return 0;
  }
  /*
   * ways[s]: how many multisets of the delays added sum to s. Counts wrap
   * at 2^16, but a sum of at most DEPENDENCY_ORDER delays is made of at most
   * DEPENDENCY_ORDER * max / min of them, and with these spreads no count
   * comes near it; the wrap keeps removeDelay() exact anyway.
   */
  static void addDelay(uint16_t* ways, size_t size, int m){
    for(size_t s = m; s < size; ++s)
      ways[s] += ways[s - m];
  }
  static void removeDelay(uint16_t* ways, size_t size, int m){
    for(size_t s = size - 1; s >= (size_t)m; --s)
      ways[s] -= ways[s - m];
  }
  /** No multiset of 1..DEPENDENCY_ORDER of m[0..n) has a sum with another multiset in ways */
  static bool noDependency(const int* m, size_t n, const uint16_t* ways){
    for(int k = 1; k <= DEPENDENCY_ORDER; ++k){
      // non-decreasing indices
      size_t idx[DEPENDENCY_ORDER] = {};
      while(true){
        int sum = 0;
        for(int j = 0; j < k; ++j)
          sum += m[idx[j]];
        if(ways[sum] > 1)
          return false;
        int j = k - 1;
        while(j >= 0 && idx[j] == n - 1)
          --j;
        if(j < 0)
          break;
        ++idx[j];
        for(int l = j + 1; l < k; ++l)
          idx[l] = idx[j];
      }
    }
    return true;
  }
  static bool taken(const int* m, size_t n, int p){
    for(size_t i = 0; i < n; ++i)
      if(m[i] == p)
        return true;
    return false;
  }
};

/**
 * A feedback delay network of N lines (Jot & Chaigne 1991): line i delays
 * by m_i samples, its output passes its attenuation filter, an orthogonal
 * N x N matrix mixes the filtered outputs, and the input, scaled by the
 * input gains b, is added before they go back into the lines:
 *
 *   y_i(n) = h_i * s_i(n - m_i),   s(n) = A y(n) + b x(n),   out(n) = T * (c^T y(n))
 *
 * Attenuation is the T60Filter design of every line, set from octave band
 * T60 targets: line i gets the gain -60 m_i / (fs T60(f)) dB per pass, so
 * every mode decays in T60(f) whatever line it lives in (OnePoleT60Filter,
 * ShelfT60Filter, ThreeBandT60Filter or TwoStageT60Filter; the default is
 * the two-stage, the one accurate at every band).
 *
 * The tone corrector T (Jot 1992) undoes the colour the attenuation gives:
 * the energy the loop returns at f is the sum of its per-pass energies,
 * E(f) = mean over lines of g_i^2 / (1 - g_i^2) with g_i line i's gain at f,
 * which Jot approximates as proportional to T60(f). T has
 * |T(f)|^2 = E(1 kHz) / E(f) at the octave band centres, built from the
 * same filter design as the lines (a T60Filter with gains of
 * -10 log10(E(f) / Emin) dB, and a scalar make-up), so the energy of every
 * octave matches that of the 1 kHz octave. For the corrector, T60s are
 * clamped to MIN_T60 .. CORRECTOR_MAX_T60. setToneCorrection(false) leaves
 * it out (and saves two filters' cost).
 *
 * Lossless mode bypasses the attenuation filters and the tone corrector:
 * with an orthogonal matrix the energy stored in the lines then holds to
 * float rounding (an infinite reverb). The matrix is a Mixer (Hadamard by
 * default; any MixerType, a circulant with phases set by setCirculantPhases,
 * or a dense matrix loaded with setMatrix(const float*)) or, with
 * setTimeVarying(true), the TVMatrix around it.
 *
 * Freeze and hold (processHeld; Freeze.h): a hold gain s per sample, in
 * [0, 1], blends each line's filtered output y with its input x, and the
 * corrected output with the uncorrected, as (1 - s) y + s x: s = 0 is
 * process(), to the bit, and s = 1 is lossless mode, to the bit, with the
 * filters still running so that a release picks up from their state. With
 * |H| <= 1, |(1 - s) H + s| <= 1, so the loop stays passive through the
 * fade, and a Freeze's hold gains move it from the design's decay to an
 * infinite one per sample, with no redesign. The input gain (FREEZE_MODE_FREEZE
 * mutes the input) is the caller's, on the input. It costs a copy and a
 * blend per line and sample, and the corrector's in chunks of CHUNK.
 * setDecayScale(scale) shortens every decay with no redesign either: an
 * extra broadband gain per line, ramped, for a ducked or level-dependent
 * decay; at 1 (the default) the lines take no extra multiply.
 *
 * Default delays are primes (so pairwise co-prime) spread log-uniformly, with
 * a geometric standard deviation of 1.32-1.39 and no dependency of order up
 * to DEPENDENCY_ORDER (Schlecht & Habets 2017; Schlecht's thesis, eq. 5.33):
 * no q1 != q2 counts of line visits with q1.m = q2.m and sum(q1) <= order,
 * whatever sum(q2). Two echo paths then never land on the same sample
 * unless one of them visits more than `order` lines. The thesis asks for
 * order 2 at every N and 4 for N <= 8; 4 is out of reach at N = 8 with this
 * spread, so N = 8 avoids order 3. At 48 kHz they are:
 *
 * | N  | Delays (samples)                                                         | Mean    | Order |
 * |----|--------------------------------------------------------------------------|---------|-------|
 * | 4  | 1231 1627 2243 2909                                                      | 41.7 ms | 4 |
 * | 8  | 1063 1217 1361 1543 1747 1973 2269 2543                                  | 35.7 ms | 3 |
 * | 16 | 757 769 911 1033 1049 1151 1181 1237 1277 1291 1447 1523 1637 1721 1801 1973 | 27.0 ms | 2 |
 *
 * At other sample rates each delay is scaled by sr / 48 kHz and moved to a
 * prime within 5%, the nearest that keeps the set free of those
 * dependencies (getDefaultDelays(sr, out)): the same times in ms, and the
 * same rule, at 44.1-192 kHz. Below 44.1 kHz the shorter delays leave no
 * such set within 5%, and the delays are the nearest primes (co-prime,
 * the order not kept). The search costs nothing at 48 kHz; on the host,
 * 0.1 ms at 96 kHz, up to 17 ms at 44.1 kHz (N = 16) and up to 30 ms where
 * it fails (FDNBench).
 *
 * Default gains are +-1/sqrt(N) sign patterns with flat Hadamard spectra, so
 * the Hadamard matrix spreads the input over every line on the first pass;
 * the two output patterns are orthogonal (decorrelated left and right).
 *
 * Changes: setT60() redesigns every line filter and the corrector (for the
 * two-stage, about 400 log10f and three 10 x 10 solves each: on a parameter
 * change, not every block); the coefficients then ramp over the filters'
 * ramp length (setRampLength, default 1024 samples), and so does the
 * corrector's make-up gain. create() leaves every filter at its design,
 * with no ramp. Once the FDN runs, a redesign, whether a
 * setter's or one that a fade's end or the modulation's return to integer
 * reads starts inside process(), is staged over the next N + 3 process()
 * calls, one filter (or the corrector's T60s) per call
 * (setStagedUpdate(), on by default): at N = 16, 19 calls, 13 ms at block
 * 32, before the last filter starts its ramp. On the host, the worst block
 * of a two-stage FDN<16> while its T60s or delays move falls from about
 * 260 to 50 us, the steady block's 27 us plus a stage (FDNBench). One
 * stage is one filter's whole design, which for designs past 0 dB at a
 * band (long T60s with ModulatedFDN's make-up) runs to tens of plain
 * blocks; setSlicedDesign() slices each design over calls instead, so
 * that no block's stage costs more than about a third of a plain block
 * (FDNBench: at most 1.5 times a plain block's worst at N = 4-16), the
 * design arriving later.
 * setDelays() crossfades every line from its old
 * read to the new one over setFadeLength() samples (default DEFAULT_FADE),
 * as TimeChange's XFADE does, and redesigns the filters for the new delays
 * at the fade's start, so a size control can move live without clicks. The
 * fade is equal gain (sin^2): a convex blend of the two reads is never
 * louder than the louder of them, where equal power would lift correlated
 * reads by up to 3 dB inside the loop, so a lossless or frozen FDN stays
 * bounded (a longer delay re-reads some samples once: 40 fades in lossless
 * mode move the stored energy by at most 5%); on uncorrelated reads the
 * blend dips by up to 3 dB mid-fade. A change during a fade waits for it
 * to end (only the latest is kept). Fading costs a second read and a blend
 * per line, besides the redesign; a fade length of 0, or an FDN that has
 * not run since create() or reset(), takes the new delays at once.
 * setDelays(samples, false) fades the same way but keeps the filter and
 * corrector design: no redesign cost, and each line's T60 is then off by
 * the relative change of its delay (a 2% move, 2%) until the next setT60()
 * or setDelays(samples), which design for the delays then set.
 *
 * Modulated reads (ModulatedFDN<N, A, G>, that is FDN<N, A, G, true>;
 * setModulation(depth, rate), off at depth 0, the default): line i is read at m_i + o_i(n) with a fractional offset o_i that follows
 * depth times a RandomLFO of its own (smoothed random knots at rate Hz,
 * in [-1, 1]; each line seeded apart, setModulationSeed()), through a rate
 * limit of r samples per sample (setModulationRateLimit, or
 * setModulationMaxCents; 100 cents by default, as ModulatedDelay), so
 * every echo's pitch moves by at most |1200 log2(1 - r)| cents. Unlike a
 * crossfaded move, the read passes every sample at gain one, so the
 * modulation takes no energy from the loop; only the interpolation's
 * lowpass does (Hermite, the default, or Lagrange-3: both passive, |H| <=
 * 1). Over the fractions the offsets pass through, Hermite loses a mean
 * 0.008 dB per pass at 4 kHz, 0.12 dB at 8 kHz and 1.5 dB at 16 kHz
 * (Lagrange-3 0.010, 0.14, 1.9), against the 2-5 dB per pass of a 0.5-1 s
 * T60: left alone, the 16 kHz octave's T60 would fall 13-21% short. So the
 * line filters make up that mean loss (setModulationCompensation, on by
 * default): each band's per-pass gain is the T60's plus the loss just
 * below its centre (FDN_LOSS_FREQUENCY), at most 0 dB (a band the loss
 * would need gain for, a frozen one say, keeps 0 dB and decays by the
 * loss alone). The loss is the mean of -20 log10 |H| over the fractions of
 * offsets spread evenly over [-depth, depth] (fdnInterpolationLoss); for
 * T60s from 3 s at 31.25 Hz to 0.5 s at 16 kHz the 8 and 16 kHz octaves'
 * T60s then come within 2.1% of their targets. That holds for the
 * two-stage filters only, which set each band's gain: a one-pole, shelf
 * or three-band filter sets only DC, Nyquist (and the three-band's mid),
 * and its slope above 1 kHz is too gentle for the loss's rise through the
 * top octaves. Such filters make up the 8 kHz octave's loss alone
 * (MAKEUP_BAND), raising the Nyquist gain until the gain at 8 kHz is the
 * T60's plus the loss: for the T60s above, at 0.3 ms and 2.5 Hz, the 4
 * and 8 kHz octaves land within 2% of the unmodulated FDN's (three-band
 * at N = 8 and 16, one-pole and shelf at N = 16; 0.7-5.8% short with the
 * loss left alone), and the 16 kHz octave stays 14-23% short, near the
 * loss left alone (made up at Nyquist instead, 16 kHz lands but 4 and 8
 * kHz decay 12-47% long). Making it up costs nothing per sample (a
 * redesign takes up to five designs of an end-band line filter); a change
 * of depth or interpolation redesigns the filters, as setT60() does, only if it moves the loss by more than LOSS_TOLERANCE,
 * and once the reads are integer again the filters return to the T60s'
 * design. The loop stays passive (filter gains at most 0 dB, |H| <= 1 at
 * every fraction); a fraction's loss differs from the mean (at 16 kHz, 0
 * to 3.3 dB), which the passes average out. The attenuation filters are
 * designed for the centre delays m_i: the offsets, a fraction of a
 * millisecond, move a line's T60 by depth / m_i at most. Control points
 * fall every CONTROL samples of the stream, whatever the block size; the
 * offset ramps linearly between them, so the pitch is constant within a
 * control period. The offsets are clamped to what the line holds (at most
 * m_i - 2 below the centre, and the line's size above), and a chunk is
 * then at most m_i - ceil(depth) - 1 samples, as the read needs. A delay
 * fade reads both delays with the same offset. Depth 0 glides the offsets
 * back to 0 at the rate limit, then the integer reads take over: at depth
 * 0 a ModulatedFDN renders as the FDN, to the bit. It costs, per line and
 * sample, a 4-tap read and the offset ramp in place of the block copy, and
 * a RandomLFO step per CONTROL samples. FDN itself (Modulated false) holds
 * none of it, neither code nor state: OWL2's PATCHRAM fits several FDN
 * types, and every one would grow by about 1.4 kB.
 *
 * Velvet feedback matrix (setVelvetMatrix(K, density); off by default;
 * Schlecht & Habets 2020): K VelvetMatrix stages of short delays and
 * Hadamards after each group's matrix make the feedback matrix a
 * paraunitary FIR matrix, so lossless mode stays lossless (the energy held
 * in the stage delays too) and each pass turns an echo into a velvet burst
 * of GROUP_SIZE^K pulses over the stages' spread, where the scalar matrix
 * gives one. The line filters and the corrector are designed for each
 * line's delay plus the stages' mean delay (a lumped design). For the T60s
 * above (3 s to 0.5 s) the mixing time (NED 0.9) falls from 514 to 160 ms at N = 4
 * and from 256 to 41 ms at N = 8 (K = 2, density 1/8), and from 66 to 28
 * ms at N = 16 (K = 1, 1/30), the worst band's T60 error staying under
 * 5.5%; K = 2 at N = 16 spreads an echo over more than a line's length,
 * and the lumped design's T60 error grows to 7-40%. It costs per line and
 * sample, per stage, a write and a read of the stage delay and the
 * Hadamard's log2 GROUP_SIZE adds and a multiply; with it off, a test per
 * group and chunk, and an FDN that never calls setVelvetMatrix() links
 * none of the stages' processing (only their clear and free).
 *
 * Processing runs in chunks of at most CHUNK samples and no longer than the
 * shortest delay (old or new while fading), so a delay of one sample works
 * (at one sample per chunk). Nothing is allocated outside create().
 *
 * Grouped FDN (G > 1, GroupedFDN; Das & Abel 2021, Das, Schlecht & De Sena
 * 2023): the lines split into G groups of M = N / G consecutive lines, each
 * a room with its own octave T60s (setGroupT60), so the response of coupled
 * rooms decays with G slopes ("chamber into hall"). The matrix is
 *
 *   A = (Phi (x) I_M) diag(M_1 .. M_G)
 *
 * each group mixed by its own M x M Mixer (or TVMatrix), then line j of
 * every group mixed with line j of the others by the G x G coupling matrix
 * Phi: A is orthogonal when Phi is, so lossless mode stays lossless.
 * setCoupling(angle) builds Phi as a cascade of rotations by angle between
 * neighbouring groups (0, the default, leaves the rooms apart; pi/4 at
 * G = 2 mixes them evenly); setCouplingMatrix() takes any Phi. A per-group
 * input gain and output gain scale the b and c of that group's lines:
 * input into the chamber only, say, and a listener position that moves
 * through the group output gains. Each line's filter is designed from its
 * group's T60s; the corrector sums every line's energy at its group's
 * T60s, which holds for equally fed, uncoupled groups and is an estimate
 * otherwise. The default delays are FDN<N>'s, so group 0 has the shortest
 * lines (the small room). The coupling costs G multiplies per line per
 * sample; G = 1 is FDN<N> as above.
 *
 * Memory: line i takes the next power of two above m_i floats (the default
 * delays at 48 kHz: 48, 80 and 116 kB at N = 4, 8, 16, which land in SDRAM;
 * twice that at 96 kHz); the two-stage filters 2.2 kB each (N + 2 of them),
 * 1.3 kB of design state with setSlicedDesign(),
 * and the scratch (N + 1) * CHUNK floats; the object holds GROUP_SIZE^2
 * floats for a dense matrix (1 kB at N = 16) and, in a ModulatedFDN, a
 * RandomLFO and three floats per line and 2 BANDS floats of loss (under 1 kB
 * at N = 16); velvet stages, the next power of two above each stage delay
 * plus CHUNK floats per line and stage (K = 2 at 1/8: 3 kB at N = 4, 14 kB
 * at N = 8; K = 1 at 1/30, N = 16: 23 kB), taken
 * by setVelvetMatrix(). At rates
 * other than 48 kHz, create() also takes, and frees, 2 * DEPENDENCY_ORDER times the longest
 * delay in bytes to pick the delays. create() allocates the FDN object
 * (matrix, gains) first, then the filters and scratch, then the lines, so
 * the hot state takes the fast heap segments. Host cycles per sample for each N:
 * Tools/bench/FDNBench.cpp.
 */
template<size_t N, class Attenuation = TwoStageT60Filter, size_t G = 1, bool Modulated = false>
class FDN : public SignalProcessor {
  static_assert(N == 4 || N == 8 || N == 16, "FDN: N must be 4, 8 or 16");
  static_assert(G == 1 || ((G & (G - 1)) == 0 && G <= N / 2), "FDN: G must be 1 or a power of two of at most N / 2");
public:
  /** Groups, and lines per group: group g holds lines g * GROUP_SIZE .. (g + 1) * GROUP_SIZE - 1 */
  static constexpr size_t GROUPS = G;
  static constexpr size_t GROUP_SIZE = N / G;
  static constexpr size_t BANDS = T60Filter::BANDS;
  static constexpr size_t CHUNK = 32;
  /** The corrector's reference band, 1 kHz, whose level it keeps */
  static constexpr size_t REFERENCE_BAND = 5;
  /** The T60 range the corrector designs for: a frozen band would need infinite correction */
  static constexpr float CORRECTOR_MAX_T60 = 60.0f;
  static constexpr float MIN_T60 = 1e-3f;
  /** The highest order of dependency the default delays avoid */
  static constexpr int DEPENDENCY_ORDER = FDNDelays<N>::DEPENDENCY_ORDER;
  static constexpr size_t DEFAULT_FADE = 1024;
  /** The most dependency tests getDefaultDelays(sr) makes before it settles for co-prime */
  static constexpr int SEARCH_LIMIT = FDNDelays<N>::SEARCH_LIMIT;
  /** Samples between two control points of the modulated reads */
  static constexpr size_t CONTROL = CHUNK;
  static_assert(CONTROL <= 32, "FDN: fdnModulatedRead reads at most 32 samples");
  /** The default rate limit of the modulated reads, in cents */
  static constexpr float DEFAULT_MAX_CENTS = 100.0f;
  /**
   * How far, in dB per pass in any band, the interpolation loss may move
   * before a depth change redesigns the line filters: 0.2% of a 0.5 s T60
   * on a 40 ms line
   */
  static constexpr float LOSS_TOLERANCE = 0.01f;
  /**
   * The octave band, 8 kHz, at which line filters that take only the end
   * bands (one-pole, shelf, three-band) make up the interpolation loss
   */
  static constexpr size_t MAKEUP_BAND = 8;
  /** Secant steps on the Nyquist gain for that make-up */
  static constexpr size_t MAKEUP_PASSES = 4;
  /** A staged redesign's stages, one per process() call: the lines, the corrector's T60s and gains, its two filters */
  static constexpr size_t STAGES = N + 3;

  /** The default delays at 48 kHz (FDNDelays<N>) */
  static const int* getDefaultDelays(){
    return FDNDelays<N>::getDefaultDelays();
  }
  /** The default delays at sr, N values (FDNDelays<N>): for create(), not for the audio thread */
  static void getDefaultDelays(float sr, int* out){
    FDNDelays<N>::getDefaultDelays(sr, out);
  }
  /** Whether the delays m[0..n) have no dependency of order up to DEPENDENCY_ORDER (FDNDelays<N>) */
  static bool independent(const int* m, size_t n, uint16_t* ways, size_t size){
    return FDNDelays<N>::independent(m, n, ways, size);
  }

private:
  float sr;
  DelayLine<NO_INTERPOLATION>* lines[N];
  Attenuation* filters[N];
  Attenuation* corrector[2];
  /** The delays read, the outgoing ones while fading */
  int delays[N];
  /** The delays set: the incoming ones while fading */
  int target[N];
  /** A change that arrived during a fade */
  int pending[N];
  bool hasPending = false;
  bool fading = false;
  /** Nothing has run since create() or reset(): the lines are silent */
  bool silent = true;
  size_t fadeLength = DEFAULT_FADE;
  /** The current fade's length and position */
  size_t fadeTotal = 0, fadePosition = 0;
  int minDelay;
  float t60s[G][BANDS];
  /** The gains set, and those applied: times the group gains */
  float b[N], cl[N], cr[N];
  float be[N], cle[N], cre[N];
  float groupIn[G], groupOut[G];
  /** The coupling matrix, row-major, and whether it is not the identity */
  float phi[G * G];
  bool coupled = false;
  Mixer<GROUP_SIZE> mixer;
  TVMatrix<GROUP_SIZE> tv[G];
  /** The dense matrix the Mixers point at: in the object, with the hot state */
  float dense[GROUP_SIZE * GROUP_SIZE];
  bool hasDense = false;
  bool timeVarying = false;
  bool lossless = false;
  bool correcting = true;
  float* scratch;
  float* bufs[N];
  /** The incoming read while fading */
  float* fadeBuf;
  // corrector make-up gain, ramped linearly over `gainLeft` samples
  float gain, gainTarget, gainStep;
  size_t gainLeft = 0;
  size_t ramp = T60Filter::DEFAULT_RAMP;
  /** Whether the pending change redesigns the filters */
  bool pendingRedesign = true;
  /** Whether the last change redesigned the filters */
  bool fadeDesigned = true;
  /**
   * The staged redesign (setStagedUpdate()): the stage the next process()
   * call takes, how many stages are left, and the corrector's T60s, valid
   * while correctorFresh (designed since the latest change)
   */
  bool staged = true;
  size_t stageNext = 0, stageLeft = 0;
  bool correctorFresh = true;
  float correctorT60[BANDS];
  /**
   * Sliced stages (setSlicedDesign()): the two-stage design's working
   * state, NULL while off, and the filter whose design is in progress
   */
  TwoStageT60Filter::Design* sliceWork = NULL;
  Attenuation* slicing = NULL;
  /** setDecayScale()'s scale, and each line's extra gain: as applied, its target and ramp step */
  float decayScale = 1;
  float decayGain[N], decayTarget[N], decayStep[N];
  size_t decayLeft = 0;
  /** Whether any line's extra gain is not 1 or still ramping */
  bool decaying = false;

  FDNModulation<N, Modulated> mod;

  /** Each group's velvet stages after its matrix, or NULL (the default: none) */
  VelvetMatrix<GROUP_SIZE>* velvet[G] = {};
  /**
   * How they run: set with them, so that an FDN that never takes them links
   * none of their code
   */
  void (*runVelvet)(VelvetMatrix<GROUP_SIZE>*, float* const*, size_t) = NULL;

  static void velvetProcess(VelvetMatrix<GROUP_SIZE>* v, float* const* x, size_t len){
    v->process(x, len);
  }

  /** Line i's loop delay for the design: its delay set, plus the velvet stages' mean */
  float loopDelay(size_t i) const {
    const VelvetMatrix<GROUP_SIZE>* v = velvet[i / GROUP_SIZE];
    return v ? (float)target[i] + v->getMeanDelay() : (float)target[i];
  }

  /** Whether the lines are read through the modulated reads: never in FDN */
  bool modulating() const {
    if constexpr(Modulated)
      return mod.active;
    else
      return false;
  }

  static Attenuation* makeFilter(TwoStageT60Filter*, float sr, float delay, const float* bands){
    return TwoStageT60Filter::create(sr, delay, bands);
  }
  static Attenuation* makeFilter(ThreeBandT60Filter*, float sr, float delay, const float* bands){
    return ThreeBandT60Filter::create(sr, delay, bands);
  }
  template<class F>
  static Attenuation* makeFilter(F*, float sr, float delay, const float* bands){
    return F::create(sr, delay, bands[0], bands[BANDS - 1]);
  }
  // The correctors sit outside the loop, so they may rise above 0 dB
  static void unlimit(TwoStageT60Filter* f){
    f->setLimit(false);
  }
  template<class F>
  static void unlimit(F*){}
  static void design(TwoStageT60Filter* f, const float* bands, float delay){
    f->setT60(bands, delay);
  }
  static void design(ThreeBandT60Filter* f, const float* bands, float delay){
    f->setT60(bands, delay);
  }
  template<class F>
  static void design(F* f, const float* bands, float delay){
    f->setDelay(delay);
    f->setT60(bands);
  }
  /** Begin f's design, to take in slices with work, or design it at once if work is NULL */
  static void beginDesign(TwoStageT60Filter* f, const float* bands, float delay,
                          TwoStageT60Filter::Design* work){
    if(work)
      f->beginT60(bands, delay, work);
    else
      f->setT60(bands, delay);
  }
  template<class F>
  static void beginDesign(F* f, const float* bands, float delay, TwoStageT60Filter::Design*){
    design(f, bands, delay);
  }
  /** Take f's design on by budget work units: true once done */
  static bool designStep(TwoStageT60Filter* f, size_t budget){
    return f->designStep(budget);
  }
  template<class F>
  static bool designStep(F*, size_t){
    return true;
  }

  /**
   * Energy of one octave band of the response, relative across bands: line
   * i returns g_i^2 + g_i^4 + ... = g_i^2 / (1 - g_i^2) of an echo's energy,
   * g_i its per-pass gain there, averaged over the lines. For small losses
   * this is proportional to T60 (Jot); at short T60s, the first pass's loss
   * counts as well. Each line at band k's T60 of its group.
   */
  float bandEnergy(size_t k) const {
    float e = 0;
    for(size_t i = 0; i < N; ++i){
      const float t60 = t60s[i / GROUP_SIZE][k];
      const float t = t60 > MIN_T60 ? min(t60, CORRECTOR_MAX_T60) : MIN_T60;
      float g2 = exp10f(T60Filter::gainDb(t, loopDelay(i), sr) / 10.0f);
      e += g2 / max(1.0f - g2, 1e-9f);
    }
    return e;
  }

  /**
   * The corrector's octave T60s for a T60Filter over a delay of sr samples
   * (gain -60 / t60 dB), giving -10 log10(E(f) / Emin) dB; returns the
   * make-up amplitude sqrt(E(1 kHz) / Emin).
   */
  float correctorDesign(float* t) const {
    float e[BANDS];
    float bottom = 0;
    for(size_t k = 0; k < BANDS; ++k){
      e[k] = bandEnergy(k);
      bottom = k == 0 ? e[k] : min(bottom, e[k]);
    }
    for(size_t k = 0; k < BANDS; ++k){
      float db = 10.0f * log10f(e[k] / bottom);
      t[k] = db > 0 ? 60.0f / db : INFINITY;
    }
    return sqrtf(e[REFERENCE_BAND] / bottom);
  }

  /**
   * Line i's design T60s: its group's, or in a ModulatedFDN the T60s whose
   * per-pass gain, less the interpolation loss being made up, gives them
   * (into c); infinite where that would take a gain above 0 dB
   */
  const float* lineT60s(size_t i, float* c) const {
    const float* t = t60s[i / GROUP_SIZE];
    if constexpr(Modulated){
      const float delay = loopDelay(i);
      for(size_t k = 0; k < BANDS; ++k){
        if(mod.loss[k] == 0){
          c[k] = t[k];
          continue;
        }
        const float db = T60Filter::gainDb(t[k], delay, sr) + mod.loss[k];
        c[k] = db < 0 ? T60Filter::t60(db, delay, sr) : INFINITY;
      }
      return c;
    }
    return t;
  }

  /**
   * Design line i's filter. An end-band filter makes up MAKEUP_BAND's loss
   * alone: its Nyquist gain raised, by secant steps from the plain design,
   * until its gain at that band's centre is the plain design's plus the
   * loss, at most 0 dB at Nyquist. A two-stage filter's design is begun
   * with work, to take in slices, if work is set.
   */
  void designLine(size_t i, TwoStageT60Filter::Design* work = NULL){
    float c[BANDS];
    const float* t = lineT60s(i, c);
    const float delay = loopDelay(i);
    if constexpr(Modulated && !std::is_same<Attenuation, TwoStageT60Filter>::value){
      if(mod.loss[MAKEUP_BAND] != 0){
        Attenuation* f = filters[i];
        const float* plain = t60s[i / GROUP_SIZE];
        const float hz = T60Filter::getBandFrequency(MAKEUP_BAND);
        design(f, plain, delay);
        float xa = T60Filter::gainDb(plain[BANDS - 1], delay, sr);
        float ha = 20 * log10f(f->getMagnitude(hz));
        const float want = ha + mod.loss[MAKEUP_BAND];
        float x = min(xa + mod.loss[MAKEUP_BAND], 0.0f);
        for(size_t pass = 0; pass < MAKEUP_PASSES; ++pass){
          c[BANDS - 1] = x < 0 ? T60Filter::t60(x, delay, sr) : INFINITY;
          design(f, c, delay);
          const float h = 20 * log10f(f->getMagnitude(hz));
          if(fabsf(h - want) <= 1e-3f * mod.loss[MAKEUP_BAND] || h == ha)
            break;
          const float next = min(x + (want - h) * (x - xa) / (h - ha), 0.0f);
          xa = x;
          ha = h;
          x = next;
        }
        return;
      }
    }
    beginDesign(filters[i], t, delay, work);
  }

  /**
   * Each line's extra gain for decayScale, for the delays set: line i's
   * 1 kHz per-pass gain in dB, at its group's T60, times 1 / scale - 1;
   * ramped over the ramp length unless snap
   */
  void updateDecay(bool snap){
    if(decayScale == 1 && !decaying)
      return;
    for(size_t i = 0; i < N; ++i){
      // an infinite T60 is 0 dB per pass: no extra loss
      const float db = T60Filter::gainDb(t60s[i / GROUP_SIZE][REFERENCE_BAND], loopDelay(i), sr);
      decayTarget[i] = decayScale == 1 ? 1.0f : exp10f(db * (1.0f / decayScale - 1) * 0.05f);
    }
    if(snap || ramp == 0){
      memcpy(decayGain, decayTarget, sizeof(decayGain));
      decayLeft = 0;
    }else{
      for(size_t i = 0; i < N; ++i)
        decayStep[i] = (decayTarget[i] - decayGain[i]) / ramp;
      decayLeft = ramp;
    }
    decaying = decayScale != 1 || decayLeft > 0;
  }

  /** Line i's extra gain over its chunk of len samples, a */
  void applyDecay(size_t i, float* a, size_t len){
    const size_t r = min(len, decayLeft);
    float g = decayGain[i];
    const float step = decayStep[i];
    for(size_t n = 0; n < r; ++n){
      g += step;
      a[n] *= g;
    }
    if(r == decayLeft)
      g = decayTarget[i];
    for(size_t n = r; n < len; ++n)
      a[n] *= g;
    decayGain[i] = g;
  }

  /** The chunk's end for the decay ramp */
  void advanceDecay(size_t len){
    if(decayLeft > len){
      decayLeft -= len;
      return;
    }
    decayLeft = 0;
    decaying = decayScale != 1;
  }

  /** a = s >= 1 ? dry : (1 - s) a + s dry, per sample */
  static void hold(float* a, const float* dry, const float* s, size_t len){
    for(size_t n = 0; n < len; ++n)
      a[n] = s[n] >= 1.0f ? dry[n] : s[n] > 0 ? a[n] + s[n] * (dry[n] - a[n]) : a[n];
  }

  /** The decay gains, the corrector's T60s and its make-up gain, for the parameters now */
  void designCorrectorGains(bool snap){
    updateDecay(snap);
    gainTarget = correctorDesign(correctorT60);
    correctorFresh = true;
    if(snap || ramp == 0){
      gain = gainTarget;
      gainLeft = 0;
    }else{
      gainStep = (gainTarget - gain) / ramp;
      gainLeft = ramp;
    }
  }

  /**
   * Design every filter for the parameters now; staged once running, unless
   * snap: stageStep() then takes the stages over the next process() calls
   */
  void redesign(bool snap){
    if(staged && !silent && !snap){
      // the stages go on round from where they are, so a change in every
      // call still reaches each of them every STAGES calls
      stageLeft = STAGES;
      correctorFresh = false;
      return;
    }
    // every design here is at once, and drops any sliced one in progress
    stageLeft = 0;
    slicing = NULL;
    for(size_t i = 0; i < N; ++i)
      designLine(i);
    designCorrectorGains(snap);
    for(size_t c = 0; c < 2; ++c)
      design(corrector[c], correctorT60, sr);
  }

  /** A sliced stage's work units for a call of len samples */
  static size_t sliceBudget(size_t len){
    return N * len;
  }

  /**
   * One stage of a staged redesign: line filter s for s < N, then the
   * corrector's T60s and the gains, then each corrector, which first takes
   * the T60s again if a change came after them. Sliced, a filter's design
   * takes budget units of each call until it is done (a corrector's starts
   * in the call after its T60s, if they were taken again); a change during
   * it leaves it to finish, and the stages that follow come round to its
   * filter again.
   */
  void stageStep(size_t budget){
    if(slicing){
      if(designStep(slicing, budget))
        slicing = NULL;
      return;
    }
    const size_t s = stageNext;
    stageNext = s + 1 == STAGES ? 0 : s + 1;
    --stageLeft;
    Attenuation* f;
    if(s < N){
      designLine(s, sliceWork);
      f = filters[s];
    }else{
      const bool fresh = correctorFresh;
      if(!fresh)
        designCorrectorGains(false);
      if(s == N)
        return;
      f = corrector[s - N - 1];
      beginDesign(f, correctorT60, sr, sliceWork);
      if(!fresh && sliceWork){
        slicing = f;
        return;
      }
    }
    if(sliceWork && !designStep(f, budget))
      slicing = f;
  }

  /** The stages left, at once */
  void finishStages(){
    while(stageLeft > 0 || slicing)
      stageStep(SIZE_MAX);
  }

  /** Scale by the make-up gain, ramping it; right may be NULL */
  void applyGain(float* left, float* right, size_t len){
    size_t n = 0;
    for(; n < len && gainLeft > 0; ++n, --gainLeft){
      gain += gainStep;
      left[n] *= gain;
      if(right)
        right[n] *= gain;
    }
    if(gainLeft == 0)
      gain = gainTarget;
    for(size_t i = n; i < len; ++i)
      left[i] *= gain;
    if(right)
      for(size_t i = n; i < len; ++i)
        right[i] *= gain;
  }

  /**
   * The chunk limit: the shortest delay, old or new; with modulated reads,
   * less the offset's reach and the interpolation's newer tap. Sets the
   * offsets' spans for the delays.
   */
  void updateMinDelay(){
    minDelay = min(delays[0], target[0]);
    for(size_t i = 1; i < N; ++i)
      minDelay = min(minDelay, min(delays[i], target[i]));
    if constexpr(Modulated)
      if(mod.active)
        minDelay = fdnModulationSpans(N, lines, delays, target, mod.depth, mod.span, mod.offsetFrom,
                                      mod.offsetTo, minDelay);
  }

  /** Fade to `to` (at once without fade), redesigning the filters for it if design */
  void changeDelays(const int* to, bool fade, bool design = true){
    if(to != target)
      memcpy(target, to, sizeof(target));
    if(!fade || memcmp(target, delays, sizeof(delays)) == 0){
      memcpy(delays, target, sizeof(delays));
      fading = false;
    }else{
      fading = true;
      fadeTotal = fadeLength;
      fadePosition = 0;
    }
    updateMinDelay();
    fadeDesigned = design;
    if(design)
      redesign(false);
  }

  void endFade(){
    memcpy(delays, target, sizeof(delays));
    fading = false;
    updateMinDelay();
    if(hasPending){
      hasPending = false;
      changeDelays(pending, true, pendingRedesign);
    }
  }

  uint32_t lineSeed(size_t i) const {
    return mod.seed * (uint32_t)N + (uint32_t)i;
  }

  /** Start the modulated reads from offset 0, a control point due */
  void startModulation(){
    for(size_t i = 0; i < N; ++i)
      mod.offsetFrom[i] = mod.offsetTo[i] = 0;
    mod.control = CONTROL;
    mod.active = true;
    updateMinDelay();
  }

  /** fdnInterpolationLoss() at the depth and interpolation now, into loss */
  void interpolationLoss(float* loss){
    const float d = min(mod.depth, 1.0f);
    if(d != mod.lossDepth || mod.interpolation != mod.lossInterpolation){
      fdnInterpolationLoss(sr, mod.depth, mod.interpolation == LAGRANGE3_INTERPOLATION, mod.lossAt);
      mod.lossDepth = d;
      mod.lossInterpolation = mod.interpolation;
    }
    memcpy(loss, mod.lossAt, sizeof(mod.lossAt));
  }

  /**
   * Redesign the line filters if the loss to make up has moved by more
   * than LOSS_TOLERANCE in any band: none while the reads are integer or
   * compensation is off, and while the offsets glide back to 0 the loss of
   * the depth they had
   */
  void updateCompensation(){
    float loss[BANDS] = {};
    if(mod.compensate && mod.active){
      if(mod.depth > 0)
        interpolationLoss(loss);
      else
        memcpy(loss, mod.loss, sizeof(loss));
    }
    bool moved = false;
    for(size_t k = 0; k < BANDS; ++k)
      moved = moved || (loss[k] == 0) != (mod.loss[k] == 0) || fabsf(loss[k] - mod.loss[k]) > LOSS_TOLERANCE;
    if(moved){
      memcpy(mod.loss, loss, sizeof(loss));
      redesign(false);
    }
  }

  /** The next control point; once depth is 0 and every offset has reached 0, the integer reads take over */
  void controlStep(){
    const bool still = fdnModulationStep(N, mod.wander, mod.span, mod.offsetFrom, mod.offsetTo, mod.depth,
                                         mod.maxStep * CONTROL);
    mod.control = 0;
    if(still){
      mod.active = false;
      updateMinDelay();
      updateCompensation();
    }
  }


  /** (Phi (x) I_M): line j of every group through Phi */
  void couple(size_t len){
    float m[G * G];
    memcpy(m, phi, sizeof(m));
    for(size_t j = 0; j < GROUP_SIZE; ++j){
      float* p[G];
      for(size_t h = 0; h < G; ++h)
        p[h] = bufs[h * GROUP_SIZE + j];
      if constexpr(G == 2){
        float* __restrict a = p[0];
        float* __restrict b = p[1];
        for(size_t n = 0; n < len; ++n){
          const float x = a[n], y = b[n];
          a[n] = m[0] * x + m[1] * y;
          b[n] = m[2] * x + m[3] * y;
        }
        continue;
      }
      float y[G][CHUNK];
      for(size_t g = 0; g < G; ++g){
        float* __restrict out = y[g];
        const float* __restrict in = p[0];
        const float k = m[g * G];
        for(size_t n = 0; n < len; ++n)
          out[n] = k * in[n];
        for(size_t h = 1; h < G; ++h){
          const float* __restrict x = p[h];
          const float kh = m[g * G + h];
          for(size_t n = 0; n < len; ++n)
            out[n] += kh * x[n];
        }
      }
      for(size_t g = 0; g < G; ++g)
        memcpy(p[g], y[g], len * sizeof(float));
    }
  }

  void updateGains(){
    for(size_t i = 0; i < N; ++i){
      be[i] = b[i] * groupIn[i / GROUP_SIZE];
      cle[i] = cl[i] * groupOut[i / GROUP_SIZE];
      cre[i] = cr[i] * groupOut[i / GROUP_SIZE];
    }
  }

  /** One chunk of len <= min(CHUNK, minDelay) samples; right and s, its hold gains, may be NULL */
  void processChunk(const float* in, float* left, float* right, size_t len, const float* s){
    float fade[CHUNK];
    if(fading){
      const float inc = 1.0f / fadeTotal;
      for(size_t n = 0; n < len; ++n){
        float g = quarterSine((fadePosition + n + 1) * inc);
        fade[n] = g * g;
      }
    }
    for(size_t i = 0; i < N; ++i){
      if(modulating()){
        if constexpr(Modulated)
          fdnModulatedRead(lines[i], bufs[i], fading ? fadeBuf : NULL, delays[i], target[i], mod.offsetFrom[i],
                           mod.offsetTo[i], mod.control, CONTROL, len, mod.interpolation == LAGRANGE3_INTERPOLATION);
      }else{
        // read before write: the sample m_i back from the one this chunk's write starts at
        lines[i]->read(bufs[i], len, DelayTime((int32_t)(delays[i] - (int)len), 0.0f));
        if(fading)
          lines[i]->read(fadeBuf, len, DelayTime((int32_t)(target[i] - (int)len), 0.0f));
      }
      if(fading){
        float* __restrict a = bufs[i];
        for(size_t n = 0; n < len; ++n)
          a[n] += fade[n] * (fadeBuf[n] - a[n]);
      }
      if(!lossless){
        if(s || decaying){
          float dry[CHUNK];
          if(s)
            memcpy(dry, bufs[i], len * sizeof(float));
          filters[i]->process(bufs[i], bufs[i], len);
          if(decaying)
            applyDecay(i, bufs[i], len);
          if(s)
            hold(bufs[i], dry, s, len);
        }else{
          filters[i]->process(bufs[i], bufs[i], len);
        }
      }
    }
    if(decaying && !lossless)
      advanceDecay(len);
    for(size_t n = 0; n < len; ++n){
      float l = 0, r = 0;
      for(size_t i = 0; i < N; ++i){
        l += cle[i] * bufs[i][n];
        r += cre[i] * bufs[i][n];
      }
      left[n] = l;
      if(right)
        right[n] = r;
    }
    for(size_t g = 0; g < G; ++g){
      float* const* group = bufs + g * GROUP_SIZE;
      if(timeVarying)
        tv[g].process(group, group, len);
      else
        mixer.process(group, group, len);
      if(velvet[g])
        runVelvet(velvet[g], group, len);
    }
    if constexpr(G > 1)
      if(coupled)
        couple(len);
    for(size_t i = 0; i < N; ++i){
      float* s = bufs[i];
      const float bi = be[i];
      for(size_t n = 0; n < len; ++n)
        s[n] += bi * in[n];
      lines[i]->write(s, len);
    }
    if constexpr(Modulated)
      if(mod.active)
        mod.control += len;
    if(fading){
      fadePosition += len;
      if(fadePosition >= fadeTotal)
        endFade();
    }
  }

  void run(const float* in, float* left, float* right, size_t len, bool stereo, const float* s = NULL){
    // the output is written after the input is read: in may be left or right
    float x[CHUNK];
    silent = false;
    if(stageLeft > 0 || slicing)
      stageStep(sliceBudget(len));
    for(size_t n = 0; n < len;){
      // a chunk ends at the next control point
      if constexpr(Modulated)
        if(mod.active && mod.control == CONTROL)
          controlStep();
      // a fade ends on a chunk boundary, and the chunk limit changes with it
      size_t k = min(min(CHUNK, (size_t)minDelay), len - n);
      if(fading)
        k = min(k, fadeTotal - fadePosition);
      if constexpr(Modulated)
        if(mod.active)
          k = min(k, CONTROL - mod.control);
      memcpy(x, in + n, k * sizeof(float));
      processChunk(x, left + n, stereo ? right + n : NULL, k, s ? s + n : NULL);
      n += k;
    }
    if(!lossless && correcting){
      if(s){
        // the corrected output blended with the uncorrected as the lines are
        float dl[CHUNK], dr[CHUNK];
        for(size_t n = 0; n < len; n += CHUNK){
          const size_t k = min(CHUNK, len - n);
          memcpy(dl, left + n, k * sizeof(float));
          corrector[0]->process(left + n, left + n, k);
          if(stereo){
            memcpy(dr, right + n, k * sizeof(float));
            corrector[1]->process(right + n, right + n, k);
          }
          applyGain(left + n, stereo ? right + n : NULL, k);
          hold(left + n, dl, s + n, k);
          if(stereo)
            hold(right + n, dr, s + n, k);
        }
      }else{
        corrector[0]->process(left, left, len);
        if(stereo)
          corrector[1]->process(right, right, len);
        applyGain(left, stereo ? right : NULL, len);
      }
    }
  }

  FDN(float sr, const float* bands): sr(sr) {
    for(size_t g = 0; g < G; ++g){
      memcpy(t60s[g], bands, sizeof(t60s[g]));
      tv[g].setSampleRate(sr);
      groupIn[g] = groupOut[g] = 1;
      for(size_t h = 0; h < G; ++h)
        phi[g * G + h] = g == h ? 1 : 0;
    }
    getDefaultDelays(sr, delays);
    memcpy(target, delays, sizeof(target));
    updateMinDelay();
    const float g = 1.0f / sqrtf((float)N);
    const char* pb = N == 4 ? "+-++" : N == 8 ? "+++++-+-" : "++++++--+-+--++-";
    const char* pl = N == 4 ? "+++-" : N == 8 ? "++++++--" : "++++++--+-+-+--+";
    const char* pr = N == 4 ? "++-+" : N == 8 ? "++++--++" : "++++++---+-+-++-";
    for(size_t i = 0; i < N; ++i){
      b[i] = pb[i] == '+' ? g : -g;
      cl[i] = pl[i] == '+' ? g : -g;
      cr[i] = pr[i] == '+' ? g : -g;
    }
    updateGains();
    gain = gainTarget = 1;
    gainStep = 0;
    for(size_t i = 0; i < N; ++i){
      decayGain[i] = decayTarget[i] = 1;
      decayStep[i] = 0;
    }
    if constexpr(Modulated){
      setModulationMaxCents(DEFAULT_MAX_CENTS);
      for(size_t i = 0; i < N; ++i){
        mod.offsetFrom[i] = mod.offsetTo[i] = mod.span[i] = 0;
        mod.wander[i].setSampleRate(sr / CONTROL);
        mod.wander[i].setFrequency(0);
        mod.wander[i].setSeed(lineSeed(i));
      }
    }
  }

public:
  float getSampleRate() const {
    return sr;
  }

  /** Octave band T60s in seconds, BANDS values, 31.25 Hz first, for every group; INFINITY freezes a band */
  void setT60(const float* bands){
    for(size_t g = 0; g < G; ++g)
      memcpy(t60s[g], bands, sizeof(t60s[g]));
    redesign(false);
  }
  /** The same T60 at every band and group */
  void setT60(float seconds){
    for(size_t g = 0; g < G; ++g)
      for(size_t k = 0; k < BANDS; ++k)
        t60s[g][k] = seconds;
    redesign(false);
  }
  /** Group 0's octave T60s */
  const float* getT60() const {
    return t60s[0];
  }
  /** Octave band T60s of one group's lines */
  void setGroupT60(size_t group, const float* bands){
    memcpy(t60s[group], bands, sizeof(t60s[group]));
    redesign(false);
  }
  void setGroupT60(size_t group, float seconds){
    for(size_t k = 0; k < BANDS; ++k)
      t60s[group][k] = seconds;
    redesign(false);
  }
  const float* getGroupT60(size_t group) const {
    return t60s[group];
  }

  /**
   * Phi, the G x G coupling matrix, row-major: line j of group g takes
   * sum over h of Phi[g][h] times line j of group h, after the groups'
   * own mixing. Orthogonal for a lossless loop (not checked).
   */
  void setCouplingMatrix(const float* matrix){
    memcpy(phi, matrix, sizeof(phi));
    coupled = false;
    for(size_t g = 0; g < G; ++g)
      for(size_t h = 0; h < G; ++h)
        coupled = coupled || phi[g * G + h] != (g == h ? 1.0f : 0.0f);
  }
  /**
   * Phi as rotations by angle radians of groups (0, 1), then (1, 2), ...,
   * (G - 2, G - 1): 0 decouples, and at G = 2 a pass moves sin^2(angle)
   * of a line's energy into the other group
   */
  void setCoupling(float angle){
    float m[G * G];
    for(size_t g = 0; g < G; ++g)
      for(size_t h = 0; h < G; ++h)
        m[g * G + h] = g == h ? 1 : 0;
    const float c = cosf(angle), s = sinf(angle);
    for(size_t g = 0; g + 1 < G; ++g)
      for(size_t h = 0; h < G; ++h){
        // rows g and g + 1 of R m
        const float u = m[g * G + h], v = m[(g + 1) * G + h];
        m[g * G + h] = c * u + s * v;
        m[(g + 1) * G + h] = c * v - s * u;
      }
    setCouplingMatrix(m);
  }
  const float* getCouplingMatrix() const {
    return phi;
  }

  /** Scale the input gains b of one group's lines (1 by default) */
  void setGroupInputGain(size_t group, float value){
    groupIn[group] = value;
    updateGains();
  }
  float getGroupInputGain(size_t group) const {
    return groupIn[group];
  }
  /** Scale the output gains c of one group's lines, both outputs (1 by default) */
  void setGroupOutputGain(size_t group, float value){
    groupOut[group] = value;
    updateGains();
  }
  float getGroupOutputGain(size_t group) const {
    return groupOut[group];
  }

  /**
   * Line lengths in samples, N values, each clamped to 1 .. getMaxDelay():
   * a crossfade of getFadeLength() samples to them, redesigning the line
   * filters for them; during a fade, the next fade, once it ends. At once
   * with a fade length of 0 or before the FDN has run.
   */
  void setDelays(const int* samples){
    setDelays(samples, true);
  }
  /**
   * As setDelays(samples), redesigning the filters and the corrector only
   * if redesign: a small move can keep the design for the old delays
   */
  void setDelays(const int* samples, bool redesign){
    int d[N];
    for(size_t i = 0; i < N; ++i)
      d[i] = max(1, min(samples[i], (int)getMaxDelay(i)));
    const bool fade = !silent && fadeLength > 0;
    if(fading && fade){
      memcpy(pending, d, sizeof(pending));
      // a superseded change that asked for a design passes it on
      pendingRedesign = redesign || (hasPending && pendingRedesign);
      hasPending = true;
    }else{
      hasPending = false;
      changeDelays(d, fade, redesign);
    }
  }
  /** Line i's delay as set: the incoming one while fading */
  int getDelay(size_t i) const {
    return hasPending ? pending[i] : target[i];
  }
  /** Length of later delay crossfades in samples; 0 changes delays at once */
  void setFadeLength(size_t samples){
    fadeLength = samples;
  }
  size_t getFadeLength() const {
    return fadeLength;
  }
  bool isFading() const {
    return fading;
  }
  /** The longest delay line i can hold */
  size_t getMaxDelay(size_t i) const {
    return lines[i]->getSize() - 1;
  }

  /** Input gains b, N values (applied times their group's input gain) */
  void setInputGains(const float* gains){
    memcpy(b, gains, sizeof(b));
    updateGains();
  }
  const float* getInputGains() const {
    return b;
  }
  /** Output gains c of the left (mono) and right outputs, N values each (times their group's output gain) */
  void setOutputGains(const float* left, const float* right){
    memcpy(cl, left, sizeof(cl));
    if(right)
      memcpy(cr, right, sizeof(cr));
    updateGains();
  }
  const float* getOutputGains(size_t channel) const {
    return channel ? cr : cl;
  }

  /** The static matrix, and the base of the time-varying one */
  void setMatrix(MixerType type){
    mixer.setType(type);
    for(size_t g = 0; g < G; ++g)
      tv[g].setType(type);
  }
  MixerType getMatrix() const {
    return mixer.getType();
  }
  /**
   * A dense GROUP_SIZE x GROUP_SIZE row-major matrix (N x N at G = 1) as the
   * static matrix, and the base of the time-varying one: setMatrix(MIXER_DENSE)
   * with these values, which are copied. Orthogonal for a lossless loop
   * (not checked). It costs GROUP_SIZE^2 multiply-adds per frame.
   */
  void setMatrix(const float* matrix){
    memcpy(dense, matrix, sizeof(dense));
    hasDense = true;
    mixer.setDenseMatrix(dense);
    for(size_t g = 0; g < G; ++g)
      tv[g].getBase().setDenseMatrix(dense);
  }
  /** The dense matrix last set, or NULL */
  const float* getDenseMatrix() const {
    return hasDense ? dense : NULL;
  }
  /**
   * The circulant's DFT phases (Mixer::setCirculantPhases, GROUP_SIZE / 2 - 1
   * values; NULL the defaults) of the static matrix and the time-varying
   * one's base, used while the matrix is MIXER_CIRCULANT. Calls cosf
   * GROUP_SIZE^2 / 2 times per Mixer: at setup, not per block.
   */
  void setCirculantPhases(const float* phases){
    mixer.setCirculantPhases(phases);
    for(size_t g = 0; g < G; ++g)
      tv[g].getBase().setCirculantPhases(phases);
  }
  /** Mix through getTVMatrix() (rate and depth set there) instead of the static Mixer */
  void setTimeVarying(bool value){
    timeVarying = value;
  }
  bool isTimeVarying() const {
    return timeVarying;
  }
  /** Group group's time-varying matrix (the whole matrix at G = 1) */
  TVMatrix<GROUP_SIZE>& getTVMatrix(size_t group = 0){
    return tv[group];
  }

  /**
   * Velvet feedback matrix stages (VelvetMatrix) after every group's matrix:
   * K stages of density pulses per sample, group g's drawn from seed + g;
   * K = 0 removes them (the default). The line filters and the corrector
   * are redesigned for the loops lengthened by the stages' mean delay (the
   * filters ramp as for setT60(); the make-up and decay gains, whose loop
   * changes at once, do not). Allocates (and frees) the
   * stage delays: at setup, not on the audio thread; the stages start
   * silent.
   */
  void setVelvetMatrix(size_t stages, float density = VelvetMatrix<GROUP_SIZE>::DEFAULT_DENSITY,
                       uint32_t seed = 0){
    for(size_t g = 0; g < G; ++g){
      if(velvet[g])
        VelvetMatrix<GROUP_SIZE>::destroy(velvet[g]);
      velvet[g] = stages ? VelvetMatrix<GROUP_SIZE>::create(stages, density, seed + (uint32_t)g) : NULL;
    }
    runVelvet = stages ? velvetProcess : NULL;
    redesign(true);
  }
  /** Group group's velvet stages (the whole matrix's at G = 1), or NULL */
  VelvetMatrix<GROUP_SIZE>* getVelvetMatrix(size_t group = 0){
    return velvet[group];
  }

  /** Bypass the attenuation filters and the tone corrector */
  void setLossless(bool value){
    lossless = value;
  }
  bool isLossless() const {
    return lossless;
  }

  /**
   * Shorten the decay without a redesign: scale in (0, 1] multiplies the
   * 1 kHz T60 of every group (1, the default, leaves the design alone).
   * Each line takes an extra broadband gain, its 1 kHz per-pass gain in dB
   * times 1 / scale - 1, which adds 60 (1 / scale - 1) / T60(1 kHz) dB/s to
   * every band's decay rate: a band of T60 T then decays in
   * 1 / (1 / T + (1 / scale - 1) / T60(1 kHz)). The gains ramp over the
   * ramp length from where they are, cost N exp10f per call and a multiply
   * per line and sample while not 1; the line filters and the tone
   * corrector keep their design. Values above 1 are 1, below 1e-3 1e-3.
   */
  void setDecayScale(float scale){
    decayScale = max(1e-3f, min(scale, 1.0f));
    updateDecay(false);
  }
  float getDecayScale() const {
    return decayScale;
  }

  /** Switch the tone corrector (on by default) */
  void setToneCorrection(bool value){
    correcting = value;
  }
  bool isToneCorrection() const {
    return correcting;
  }

  /**
   * Modulated reads (ModulatedFDN only): each line's offset follows depth
   * samples times its RandomLFO, at rate Hz (knots per second, at most
   * sr / CONTROL). Depth 0 glides the offsets back to 0, then turns the
   * modulated reads off.
   */
  void setModulation(float samples, float hz){
    setModulationRate(hz);
    setModulationDepth(samples);
  }
  /** The offsets' peak excursion in samples, either side of the delays */
  void setModulationDepth(float samples){
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    mod.depth = max(samples, 0.0f);
    if(mod.depth > 0 && !mod.active)
      startModulation();
    else
      updateMinDelay();
    updateCompensation();
  }
  float getModulationDepth() const {
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    return mod.depth;
  }
  void setModulationRate(float hz){
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    for(size_t i = 0; i < N; ++i)
      mod.wander[i].setFrequency(hz);
  }
  float getModulationRate() const {
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    return mod.wander[0].getFrequency();
  }
  /** The rate limit, samples per sample, in [0, 0.5] */
  void setModulationRateLimit(float samplesPerSample){
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    mod.maxStep = max(0.0f, min(samplesPerSample, 0.5f));
  }
  float getModulationRateLimit() const {
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    return mod.maxStep;
  }
  /** The rate limit as the largest pitch deviation, in cents (at most 1200) */
  void setModulationMaxCents(float cents){
    setModulationRateLimit(1.0f - expf(-cents * (0.693147181f / 1200.0f)));
  }
  float getModulationMaxCents() const {
    return -1200.0f * logf(1.0f - getModulationRateLimit()) * (1.0f / 0.693147181f);
  }
  /** HERMITE_INTERPOLATION (the default) or LAGRANGE3_INTERPOLATION; any other is Hermite */
  void setModulationInterpolation(InterpolationMethod im){
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    mod.interpolation = im == LAGRANGE3_INTERPOLATION ? LAGRANGE3_INTERPOLATION : HERMITE_INTERPOLATION;
    updateCompensation();
  }
  InterpolationMethod getModulationInterpolation() const {
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    return mod.interpolation;
  }
  /**
   * Whether the line filters make up the interpolation's mean loss while
   * the reads are modulated (true, the default); false leaves the filters
   * designed for the T60s alone, the top octaves then decaying faster
   */
  void setModulationCompensation(bool value){
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    mod.compensate = value;
    updateCompensation();
  }
  bool isModulationCompensation() const {
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    return mod.compensate;
  }
  /**
   * The interpolation loss at band k, dB per pass (0 while not
   * compensating): what two-stage line filters make up there; end-band
   * filters make up MAKEUP_BAND's alone
   */
  float getModulationLoss(size_t k) const {
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    return mod.loss[k];
  }
  /** Restart every line's LFO sequence from this seed (line i from seed * N + i) */
  void setModulationSeed(uint32_t value){
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    mod.seed = value;
    for(size_t i = 0; i < N; ++i)
      mod.wander[i].setSeed(lineSeed(i));
  }
  /** Whether the lines are read through the modulated reads (also while gliding back to 0); never in FDN */
  bool isModulated() const {
    return modulating();
  }
  /** Line i's read offset in samples at the next sample */
  float getModulationOffset(size_t i) const {
    static_assert(Modulated, "FDN: modulated reads need ModulatedFDN");
    if(!mod.active)
      return 0;
    return mod.offsetFrom[i] + (mod.offsetTo[i] - mod.offsetFrom[i]) * (float)mod.control * (1.0f / CONTROL);
  }

  /**
   * Spread a redesign made while running over the process() calls that
   * follow, one of STAGES per call (on, the default): each line filter,
   * then the corrector's T60s with its make-up and decay gains, then each
   * corrector. A change during the stages restarts the count but not the
   * order, so every filter takes the latest parameters within STAGES calls
   * however often they move, and the stages end at the design one call
   * would give. Before the first process() after create() or reset(), a
   * redesign applies at once; reset() and turning it off complete a
   * staged one at once.
   */
  void setStagedUpdate(bool on){
    staged = on;
    if(!on)
      finishStages();
  }
  bool isStagedUpdate() const {
    return staged;
  }
  /**
   * Slice each stage's two-stage design over process() calls (off by
   * default): N x len work units of each call (TwoStageT60Filter::
   * designStep(); about a third of a plain block's cost on the host), a
   * filter's design spanning as many calls as it needs, where unsliced
   * a stage is one filter's whole design in one call. A design past 0 dB
   * at a band (long T60s with ModulatedFDN's make-up) goes through limit
   * refits that cost tens of plain blocks in one call; sliced, no call
   * takes more than its units and the largest action of the design (a
   * golden section search, 112 units). The staged result is the one
   * design at once gives; it arrives later (on the host, a long-T60
   * line's design is about 10k units: 40 calls of N = 8 at block 32).
   * On, it allocates the design's working state (1.3 kB); off, it
   * finishes a design in progress at once. Two-stage filters only: for
   * others, nothing.
   */
  void setSlicedDesign(bool on){
    if constexpr(std::is_same<Attenuation, TwoStageT60Filter>::value){
      if(on && !sliceWork)
        sliceWork = new TwoStageT60Filter::Design();
      if(!on && sliceWork){
        if(slicing)
          designStep(slicing, SIZE_MAX);
        slicing = NULL;
        delete sliceWork;
        sliceWork = NULL;
      }
    }
  }
  bool isSlicedDesign() const {
    return sliceWork != NULL;
  }
  /** A staged redesign is still being worked through */
  bool isStaging() const {
    return stageLeft > 0 || slicing;
  }

  /** Ramp length of later coefficient changes, in samples */
  void setRampLength(size_t samples){
    ramp = samples;
    for(size_t i = 0; i < N; ++i)
      filters[i]->setRampLength(samples);
    corrector[0]->setRampLength(samples);
    corrector[1]->setRampLength(samples);
  }

  Attenuation* getFilter(size_t i){
    return filters[i];
  }
  Attenuation* getCorrector(size_t channel){
    return corrector[channel];
  }
  /** The corrector's make-up gain (target) */
  float getCorrectorGain() const {
    return gainTarget;
  }
  DelayLine<NO_INTERPOLATION>* getDelayLine(size_t i){
    return lines[i];
  }

  /**
   * Clear the lines and every filter state, keeping the design (a staged
   * redesign completes at once); a delay
   * fade, or one waiting, ends at its delays; the modulation restarts from
   * offset 0 and its LFOs from their seeds
   */
  void reset(){
    if(hasPending){
      hasPending = false;
      changeDelays(pending, false, pendingRedesign);
    }else if(fading){
      changeDelays(target, false, fadeDesigned);
    }
    if constexpr(Modulated){
      for(size_t i = 0; i < N; ++i)
        mod.wander[i].setSeed(lineSeed(i));
      if(mod.depth > 0)
        startModulation();
      else if(mod.active){
        mod.active = false;
        updateMinDelay();
      }
      updateCompensation();
    }
    // a redesign staged here or before ends now, as before any process()
    finishStages();
    silent = true;
    for(size_t i = 0; i < N; ++i){
      lines[i]->clear();
      filters[i]->reset();
    }
    corrector[0]->reset();
    corrector[1]->reset();
    for(size_t g = 0; g < G; ++g){
      tv[g].reset();
      if(velvet[g])
        velvet[g]->clear();
    }
    updateDecay(true);
  }

  using SignalProcessor::process;
  float process(float input) override {
    float output;
    process(&input, &output, 1);
    return output;
  }
  void process(FloatArray input, FloatArray output) override {
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }
  /** Mono in, the left output out; out may be in */
  void process(const float* in, float* out, size_t len){
    run(in, out, NULL, len, false);
  }
  /** Mono in, both outputs; in may be left or right */
  void process(const float* in, float* left, float* right, size_t len){
    run(in, left, right, len, true);
  }
  /**
   * As process(in, out, len), the loop held by hold, len gains in [0, 1]
   * (Freeze::getHoldGains): each line's filtered output y and the corrected
   * output blend with what they filter, x, as (1 - s) y + s x; NULL is
   * process(). hold may be in unless in is out; never an output.
   */
  void processHeld(const float* in, float* out, const float* hold, size_t len){
    run(in, out, NULL, len, false, hold);
  }
  /** As process(in, left, right, len), held by hold (as processHeld(in, out, hold, len)) */
  void processHeld(const float* in, float* left, float* right, const float* hold, size_t len){
    run(in, left, right, len, true, hold);
  }

  /**
   * An FDN with lines long enough for maxDelay samples (0: the default
   * delays), designed for the octave T60s `bands` (NULL: 2 s everywhere)
   */
  static FDN<N, Attenuation, G, Modulated>* create(float sr, const float* bands = NULL, size_t maxDelay = 0){
    float t[BANDS], c[BANDS];
    for(size_t k = 0; k < BANDS; ++k){
      t[k] = bands ? bands[k] : 2.0f;
      c[k] = INFINITY;
    }
    // what every sample touches first, the long lines last
    FDN<N, Attenuation, G, Modulated>* obj = new FDN<N, Attenuation, G, Modulated>(sr, t);
    for(size_t i = 0; i < N; ++i)
      obj->filters[i] = makeFilter((Attenuation*)NULL, sr, (float)obj->delays[i], t);
    for(size_t ch = 0; ch < 2; ++ch)
      obj->corrector[ch] = makeFilter((Attenuation*)NULL, sr, sr, c);
    // the first design applies at once, the correctors' from flat included:
    // there is no output yet to keep continuous
    obj->setRampLength(0);
    for(size_t ch = 0; ch < 2; ++ch)
      unlimit(obj->corrector[ch]);
    obj->scratch = new float[(N + 1) * CHUNK];
    obj->fadeBuf = obj->scratch + N * CHUNK;
    for(size_t i = 0; i < N; ++i){
      obj->bufs[i] = obj->scratch + i * CHUNK;
      obj->lines[i] = DelayLine<NO_INTERPOLATION>::create(max((size_t)obj->delays[i], maxDelay) + 1);
    }
    obj->redesign(true);
    obj->setRampLength(T60Filter::DEFAULT_RAMP);
    return obj;
  }
  static void destroy(FDN<N, Attenuation, G, Modulated>* obj){
    for(size_t i = 0; i < N; ++i){
      DelayLine<NO_INTERPOLATION>::destroy(obj->lines[i]);
      Attenuation::destroy(obj->filters[i]);
    }
    Attenuation::destroy(obj->corrector[0]);
    Attenuation::destroy(obj->corrector[1]);
    for(size_t g = 0; g < G; ++g)
      if(obj->velvet[g])
        VelvetMatrix<GROUP_SIZE>::destroy(obj->velvet[g]);
    delete[] obj->scratch;
    delete obj->sliceWork;
    delete obj;
  }
};

/** N lines in G coupled groups (see FDN) */
template<size_t N, size_t G = 2, class Attenuation = TwoStageT60Filter>
using GroupedFDN = FDN<N, Attenuation, G>;

/** An FDN whose lines can be read through modulated reads (see FDN) */
template<size_t N, class Attenuation = TwoStageT60Filter, size_t G = 1>
using ModulatedFDN = FDN<N, Attenuation, G, true>;

#endif // __FDN_h__
