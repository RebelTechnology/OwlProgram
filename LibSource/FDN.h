#ifndef __FDN_h__
#define __FDN_h__

#include <string.h>
#include "basicmaths.h"
#include "SignalProcessor.h"
#include "DelayLine.h"
#include "Mixer.h"
#include "T60Filter.h"
#include "TimeChange.h"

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
 * ShelfT60Filter or TwoStageT60Filter; the default is the two-stage, the
 * one accurate at every band).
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
 * corrector's make-up gain. setDelays() crossfades every line from its old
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
 * twice that at 96 kHz); the two-stage filters 2.2 kB each (N + 2 of them)
 * and the scratch (N + 1) * CHUNK floats; the object holds GROUP_SIZE^2
 * floats for a dense matrix (1 kB at N = 16). At rates other than 48 kHz,
 * create() also takes, and frees, 2 * DEPENDENCY_ORDER times the longest
 * delay in bytes to pick the delays. create() allocates the FDN object
 * (matrix, gains) first, then the filters and scratch, then the lines, so
 * the hot state takes the fast heap segments. Host cycles per sample for each N:
 * Tools/bench/FDNBench.cpp.
 */
template<size_t N, class Attenuation = TwoStageT60Filter, size_t G = 1>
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
  static constexpr int DEPENDENCY_ORDER = N == 4 ? 4 : N == 8 ? 3 : 2;
  static constexpr size_t DEFAULT_FADE = 1024;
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
   */
  static void getDefaultDelays(float sr, int* out){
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
  static bool isPrime(int p){
    if(p < 2)
      return false;
    for(int d = 2; d * d <= p; ++d)
      if(p % d == 0)
        return false;
    return true;
  }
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

  float sr;
  DelayLine<DELAY_INTEGER>* lines[N];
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

  static Attenuation* makeFilter(TwoStageT60Filter*, float sr, float delay, const float* bands){
    return TwoStageT60Filter::create(sr, delay, bands);
  }
  template<class F>
  static Attenuation* makeFilter(F*, float sr, float delay, const float* bands){
    return F::create(sr, delay, bands[0], bands[BANDS - 1]);
  }
  static void design(TwoStageT60Filter* f, const float* bands, float delay){
    f->setT60(bands, delay);
  }
  template<class F>
  static void design(F* f, const float* bands, float delay){
    f->setDelay(delay);
    f->setT60(bands);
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
      float g2 = exp10f(T60Filter::gainDb(t, (float)target[i], sr) / 10.0f);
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

  void redesign(bool snap){
    for(size_t i = 0; i < N; ++i)
      design(filters[i], t60s[i / GROUP_SIZE], (float)target[i]);
    float t[BANDS];
    gainTarget = correctorDesign(t);
    for(size_t c = 0; c < 2; ++c)
      design(corrector[c], t, sr);
    if(snap || ramp == 0){
      gain = gainTarget;
      gainLeft = 0;
    }else{
      gainStep = (gainTarget - gain) / ramp;
      gainLeft = ramp;
    }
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

  void updateMinDelay(){
    minDelay = min(delays[0], target[0]);
    for(size_t i = 1; i < N; ++i)
      minDelay = min(minDelay, min(delays[i], target[i]));
  }

  /** Fade to `to` (at once without fade), redesigning the filters for it */
  void changeDelays(const int* to, bool fade){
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
    redesign(false);
  }

  void endFade(){
    memcpy(delays, target, sizeof(delays));
    fading = false;
    updateMinDelay();
    if(hasPending){
      hasPending = false;
      changeDelays(pending, true);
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

  /** One chunk of len <= min(CHUNK, minDelay) samples; right may be NULL */
  void processChunk(const float* in, float* left, float* right, size_t len){
    float fade[CHUNK];
    if(fading){
      const float inc = 1.0f / fadeTotal;
      for(size_t n = 0; n < len; ++n){
        float g = TimeChange<DELAY_INTEGER>::quarterSine((fadePosition + n + 1) * inc);
        fade[n] = g * g;
      }
    }
    for(size_t i = 0; i < N; ++i){
      // read before write: the sample m_i back from the one this chunk's write starts at
      lines[i]->read(bufs[i], len, DelayTime((int32_t)(delays[i] - (int)len), 0.0f));
      if(fading){
        lines[i]->read(fadeBuf, len, DelayTime((int32_t)(target[i] - (int)len), 0.0f));
        float* __restrict a = bufs[i];
        for(size_t n = 0; n < len; ++n)
          a[n] += fade[n] * (fadeBuf[n] - a[n]);
      }
      if(!lossless)
        filters[i]->process(bufs[i], bufs[i], len);
    }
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
    if(fading){
      fadePosition += len;
      if(fadePosition >= fadeTotal)
        endFade();
    }
  }

  void run(const float* in, float* left, float* right, size_t len, bool stereo){
    // the output is written after the input is read: in may be left or right
    float x[CHUNK];
    silent = false;
    for(size_t n = 0; n < len;){
      // a fade ends on a chunk boundary, and the chunk limit changes with it
      size_t k = min(min(CHUNK, (size_t)minDelay), len - n);
      if(fading)
        k = min(k, fadeTotal - fadePosition);
      memcpy(x, in + n, k * sizeof(float));
      processChunk(x, left + n, stereo ? right + n : NULL, k);
      n += k;
    }
    if(!lossless && correcting){
      corrector[0]->process(left, left, len);
      if(stereo)
        corrector[1]->process(right, right, len);
      applyGain(left, stereo ? right : NULL, len);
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
    int d[N];
    for(size_t i = 0; i < N; ++i)
      d[i] = max(1, min(samples[i], (int)getMaxDelay(i)));
    const bool fade = !silent && fadeLength > 0;
    if(fading && fade){
      memcpy(pending, d, sizeof(pending));
      hasPending = true;
    }else{
      hasPending = false;
      changeDelays(d, fade);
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

  /** Bypass the attenuation filters and the tone corrector */
  void setLossless(bool value){
    lossless = value;
  }
  bool isLossless() const {
    return lossless;
  }

  /** Switch the tone corrector (on by default) */
  void setToneCorrection(bool value){
    correcting = value;
  }
  bool isToneCorrection() const {
    return correcting;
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
  DelayLine<DELAY_INTEGER>* getDelayLine(size_t i){
    return lines[i];
  }

  /** Clear the lines and every filter state, keeping the design; a delay fade, or one waiting, ends at its delays */
  void reset(){
    if(hasPending){
      hasPending = false;
      changeDelays(pending, false);
    }else if(fading){
      changeDelays(target, false);
    }
    silent = true;
    for(size_t i = 0; i < N; ++i){
      lines[i]->clear();
      filters[i]->reset();
    }
    corrector[0]->reset();
    corrector[1]->reset();
    for(size_t g = 0; g < G; ++g)
      tv[g].reset();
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
   * An FDN with lines long enough for maxDelay samples (0: the default
   * delays), designed for the octave T60s `bands` (NULL: 2 s everywhere)
   */
  static FDN<N, Attenuation, G>* create(float sr, const float* bands = NULL, size_t maxDelay = 0){
    float t[BANDS], c[BANDS];
    for(size_t k = 0; k < BANDS; ++k){
      t[k] = bands ? bands[k] : 2.0f;
      c[k] = INFINITY;
    }
    // what every sample touches first, the long lines last
    FDN<N, Attenuation, G>* obj = new FDN<N, Attenuation, G>(sr, t);
    for(size_t i = 0; i < N; ++i)
      obj->filters[i] = makeFilter((Attenuation*)NULL, sr, (float)obj->delays[i], t);
    for(size_t ch = 0; ch < 2; ++ch)
      obj->corrector[ch] = makeFilter((Attenuation*)NULL, sr, sr, c);
    obj->scratch = new float[(N + 1) * CHUNK];
    obj->fadeBuf = obj->scratch + N * CHUNK;
    for(size_t i = 0; i < N; ++i){
      obj->bufs[i] = obj->scratch + i * CHUNK;
      obj->lines[i] = DelayLine<DELAY_INTEGER>::create(max((size_t)obj->delays[i], maxDelay) + 1);
    }
    obj->redesign(true);
    return obj;
  }
  static void destroy(FDN<N, Attenuation, G>* obj){
    for(size_t i = 0; i < N; ++i){
      DelayLine<DELAY_INTEGER>::destroy(obj->lines[i]);
      Attenuation::destroy(obj->filters[i]);
    }
    Attenuation::destroy(obj->corrector[0]);
    Attenuation::destroy(obj->corrector[1]);
    delete[] obj->scratch;
    delete obj;
  }
};

/** N lines in G coupled groups (see FDN) */
template<size_t N, size_t G = 2, class Attenuation = TwoStageT60Filter>
using GroupedFDN = FDN<N, Attenuation, G>;

#endif // __FDN_h__
