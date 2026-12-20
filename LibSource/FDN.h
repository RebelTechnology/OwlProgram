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
#include "VelvetMatrix.h"
#include "FDNDelays.h"
#include "FDNToneCorrector.h"
#include "FDNCoupling.h"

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
 * The tone corrector T (FDNToneCorrector.h) undoes the colour the
 * attenuation gives, so that the energy of every octave matches that of
 * the 1 kHz octave. setToneCorrection(false) leaves it out (and saves two
 * filters' cost).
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
 * Default delays (FDNDelays.h): primes free of low-order dependencies,
 * the same times in ms at 44.1-192 kHz.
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
 * setter's or one that a fade's end starts inside process(), is staged over the next N + 3 process()
 * calls, one filter (or the corrector's T60s) per call
 * (setStagedUpdate(), on by default): at N = 16, 19 calls, 13 ms at block
 * 32, before the last filter starts its ramp. On the host, the worst block
 * of a two-stage FDN<16> while its T60s or delays move falls from about
 * 260 to 50 us, the steady block's 27 us plus a stage (FDNBench). One
 * stage is one filter's whole design, which for designs past 0 dB at a
 * band (long T60s) runs to tens of plain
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
 * Grouped FDN (G > 1, GroupedFDN): the lines split into G groups of
 * GROUP_SIZE, each a room with its own octave T60s, coupled by a G x G
 * matrix (FDNCoupling.h). G = 1 is FDN<N> as above.
 *
 * Memory: line i takes the next power of two above m_i floats (the default
 * delays at 48 kHz: 48, 80 and 116 kB at N = 4, 8, 16, which land in SDRAM;
 * twice that at 96 kHz); the two-stage filters 2.2 kB each (N + 2 of them),
 * 1.3 kB of design state with setSlicedDesign(),
 * and the scratch (N + 1) * CHUNK floats; the object holds GROUP_SIZE^2
 * floats for a dense matrix (1 kB at N = 16); velvet stages, the next power of two above each stage delay
 * plus CHUNK floats per line and stage (K = 2 at 1/8: 3 kB at N = 4, 14 kB
 * at N = 8; K = 1 at 1/30, N = 16: 23 kB), taken
 * by setVelvetMatrix(). At rates
 * other than 48 kHz, create() also takes, and frees, 2 * DEPENDENCY_ORDER times the longest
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
  /** The T60 range the corrector designs for (FDNToneCorrector) */
  static constexpr float CORRECTOR_MAX_T60 = FDNToneCorrector::MAX_T60;
  static constexpr float MIN_T60 = FDNToneCorrector::MIN_T60;
  /** The highest order of dependency the default delays avoid */
  static constexpr int DEPENDENCY_ORDER = FDNDelays<N>::DEPENDENCY_ORDER;
  static constexpr size_t DEFAULT_FADE = 1024;
  /** The most dependency tests getDefaultDelays(sr) makes before it settles for co-prime */
  static constexpr int SEARCH_LIMIT = FDNDelays<N>::SEARCH_LIMIT;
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
  /** The corrector's make-up gain */
  FDNToneCorrector tone;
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
   * The corrector's octave T60s into t (FDNToneCorrector::design), from the
   * energy of every line, each at its group's T60s; returns the make-up
   * amplitude
   */
  float correctorDesign(float* t) const {
    float e[BANDS];
    for(size_t k = 0; k < BANDS; ++k){
      e[k] = 0;
      for(size_t i = 0; i < N; ++i)
        e[k] += FDNToneCorrector::lineEnergy(t60s[i / GROUP_SIZE][k], loopDelay(i), sr);
    }
    return FDNToneCorrector::design(e, REFERENCE_BAND, t);
  }

  /** Design line i's filter: a two-stage filter's design begun with work, to take in slices, if work is set */
  void designLine(size_t i, TwoStageT60Filter::Design* work = NULL){
    const float* t = t60s[i / GROUP_SIZE];
    const float delay = loopDelay(i);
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
    tone.setGain(correctorDesign(correctorT60), ramp, snap);
    correctorFresh = true;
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

  /** The chunk limit: the shortest delay, old or new */
  void updateMinDelay(){
    minDelay = min(delays[0], target[0]);
    for(size_t i = 1; i < N; ++i)
      minDelay = min(minDelay, min(delays[i], target[i]));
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
      // read before write: the sample m_i back from the one this chunk's write starts at
      lines[i]->read(bufs[i], len, DelayTime((int32_t)(delays[i] - (int)len), 0.0f));
      if(fading)
        lines[i]->read(fadeBuf, len, DelayTime((int32_t)(target[i] - (int)len), 0.0f));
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
        fdnCouple<G, GROUP_SIZE, CHUNK>(bufs, phi, len);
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

  void run(const float* in, float* left, float* right, size_t len, bool stereo, const float* s = NULL){
    // the output is written after the input is read: in may be left or right
    float x[CHUNK];
    silent = false;
    if(stageLeft > 0 || slicing)
      stageStep(sliceBudget(len));
    for(size_t n = 0; n < len;){
      // a fade ends on a chunk boundary, and the chunk limit changes with it
      size_t k = min(min(CHUNK, (size_t)minDelay), len - n);
      if(fading)
        k = min(k, fadeTotal - fadePosition);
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
          tone.applyGain(left + n, stereo ? right + n : NULL, k);
          hold(left + n, dl, s + n, k);
          if(stereo)
            hold(right + n, dr, s + n, k);
        }
      }else{
        corrector[0]->process(left, left, len);
        if(stereo)
          corrector[1]->process(right, right, len);
        tone.applyGain(left, stereo ? right : NULL, len);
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
    for(size_t i = 0; i < N; ++i){
      decayGain[i] = decayTarget[i] = 1;
      decayStep[i] = 0;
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
    fdnCouplingRotations<G>(angle, m);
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
   * at a band (long T60s) goes through limit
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
    return tone.getGain();
  }
  DelayLine<NO_INTERPOLATION>* getDelayLine(size_t i){
    return lines[i];
  }

  /**
   * Clear the lines and every filter state, keeping the design (a staged
   * redesign completes at once); a delay fade, or one waiting, ends at its
   * delays
   */
  void reset(){
    if(hasPending){
      hasPending = false;
      changeDelays(pending, false, pendingRedesign);
    }else if(fading){
      changeDelays(target, false, fadeDesigned);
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
  static void destroy(FDN<N, Attenuation, G>* obj){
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

#endif // __FDN_h__
