#ifndef __T60Filter_h__
#define __T60Filter_h__

#include <string.h>
#include "basicmaths.h"
#include "SignalProcessor.h"
#include "DspHelpers.h"

/**
 * Attenuation filters for feedback delay lines, designed from reverberation
 * times: the filter after a delay of m samples needs a gain of
 * -60 m / (fs T60(f)) dB at each frequency f, for the loop to decay by 60 dB
 * in T60(f) seconds.
 *
 * | Design                | Controls                            | Cost per sample        | Exact at |
 * |-----------------------|-------------------------------------|------------------------|----------|
 * | OnePoleT60Filter      | T60 at DC and Nyquist                | 3 mul, 1 state      | DC, Nyquist |
 * | ShelfT60Filter        | T60 at DC and Nyquist, crossover     | 3 mul, 1 state      | DC, Nyquist; dB midpoint at the crossover |
 * | ThreeBandT60Filter    | T60 at DC, mid and Nyquist, two crossovers | 6 mul, 2 states | DC, Nyquist; mid where the shelves reach it |
 * | TwoStageT60Filter     | T60 per octave band, 31.25 Hz-16 kHz | shelf + 10 SVF bells: 53 mul, 21 states | every band within 0.2% |
 *
 * The two-stage design (Valimaki, Prawda & Schlecht 2024) is a first-order
 * low shelf that sets the DC and Nyquist gains exactly, followed by an octave
 * graphic EQ, ten peaking sections (Q 1), fitted to the remaining error at the
 * band centres through their interaction matrix (after Valimaki & Liski
 * 2017), re-evaluated at the fitted gains for up to four passes. Over 1000
 * random octave T60 profiles (0.2-20 s, each octave 22% shorter to 10%
 * longer) with delays of 0.01-0.3 s at 48 kHz, the T60 error is within 0.2%
 * at every band where no band needs more than 30 dB per pass, and within 1%
 * at 99% of all bands (TestPatches/T60FilterTestPatch.hpp). The fit
 * loosens, to about 10%, only for loops losing 40-60 dB per pass, where the
 * EQ gains reach tens of dB. Between band centres the response follows the
 * peaking filters' shape, not the log-frequency interpolation of the targets.
 * Where that shape rises above 0 dB (targets near 0 dB beside faster
 * decays, as frozen octaves beside finite ones), a loop would grow: the
 * design then lowers the bands beside each such peak and refits, and takes
 * what is left off the shelf, so that no frequency gains more than
 * TwoStageT60Filter::LIMIT_DB (2e-5 dB). Frozen bands beside such a peak
 * then decay slowly: five frozen octaves below five at 2 s lose up to
 * 0.11 dB per pass at FDN<8>'s delays, the 2 s octaves within 0.02%.
 *
 * The one-pole, shelf and three-band designs take the lowest and highest
 * octave band targets as their DC and Nyquist targets (as the two-stage
 * prefilter does), so setT60(const float*) is common to all four.
 *
 * Every setter redesigns the filter (closed form for the one-pole and shelf;
 * for the three-band, up to five designs of the two shelves; for the
 * two-stage, about 400 log10f and three 10 x 10 solves, then, unless the
 * gains rule out any above 0 dB, the response at about 60 frequencies,
 * a log10f each, and more where it nears 0 dB) and the
 * coefficients then move linearly, sample by sample, to the new design over
 * the ramp length (default 1024 samples), starting from wherever they are.
 * First-order coefficients interpolated linearly stay stable (|a1| < 1 is
 * convex); the EQ sections interpolate their damping and gain, with the
 * SVF coefficients recomputed from them every RAMP_CHUNK samples and
 * interpolated in between. Nothing is allocated outside create().
 *
 * T60 of INFINITY gives unity gain (freeze), the two-stage's within
 * LIMIT_DB of it where nothing above 0 dB is near; target gains are limited to
 * MIN_GAIN_DB. The sample rate must exceed 32 kHz (the 16 kHz band).
 *
 * Memory: 2.2 kB per TwoStageT60Filter, mostly the interaction tables; under
 * 150 bytes for the others. Any placement. No CMSIS path: the SVF sections
 * have none, and CMSIS's direct-form biquads lose about 1% of T60 to
 * rounding at 31-125 Hz.
 */
class T60Filter : public SignalProcessor {
public:
  static constexpr size_t BANDS = 10;
  static constexpr float MIN_GAIN_DB = -120.0f;
  static constexpr size_t DEFAULT_RAMP = 1024;
  static constexpr float DEFAULT_CROSSOVER = 1000.0f;

  /** Octave band centres: 31.25 Hz * 2^k */
  static float getBandFrequency(size_t band){
    return 31.25f * (float)(1u << band);
  }
  /** The loop gain in dB that a delay of `delay` samples needs for this T60 */
  static float gainDb(float t60, float delay, float sr){
    if(!(t60 > 0.0f))
      return MIN_GAIN_DB;
    return max(-60.0f * delay / (sr * t60), MIN_GAIN_DB);
  }
  /** The T60 that a loop gain of `db` (negative) gives a delay of `delay` samples */
  static float t60(float db, float delay, float sr){
    return -60.0f * delay / (sr * db);
  }

  float getSampleRate() const {
    return sr;
  }
  float getDelay() const {
    return delay;
  }
  void setRampLength(size_t samples){
    ramp = samples;
  }
  size_t getRampLength() const {
    return ramp;
  }
  /** True while the coefficients move to the latest design */
  bool isRamping() const {
    return remaining > 0;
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
  virtual void process(float* input, float* output, size_t len) = 0;
  /** Magnitude of the target design at hz (the response once any ramp has ended) */
  virtual float getMagnitude(float hz) const = 0;
  /** Clear the filter state, keeping the design */
  virtual void reset() = 0;

protected:
  float sr;
  float delay;
  size_t ramp = DEFAULT_RAMP;
  size_t remaining = 0;
  T60Filter(float sr, float delay): sr(sr), delay(delay) {}

  /** sin^2(w / 2): the responses below are written in it to stay accurate in float at low w */
  static float phi(float w){
    float s = sinf(0.5f * w);
    return s * s;
  }
  /** |b0 + b1 z^-1| / |1 - a1 z^-1| at w, from phi(w), with a1 in the negated (CMSIS) sign */
  static float firstOrderMagnitude(const float* c, float p){
    float b = c[0] + c[1], a = 1.0f - c[2];
    float num = b * b - 4.0f * c[0] * c[1] * p;
    float den = a * a + 4.0f * c[2] * p;
    return sqrtf(num / den);
  }

  /**
   * Start a ramp of n coefficients from cur to tgt, or jump there if the
   * ramp length is 0 or snap is set.
   */
  void startRamp(float* cur, const float* tgt, float* inc, size_t n, bool snap){
    if(snap || ramp == 0){
      memcpy(cur, tgt, n * sizeof(float));
      remaining = 0;
    }else{
      float scale = 1.0f / ramp;
      for(size_t i = 0; i < n; ++i)
        inc[i] = (tgt[i] - cur[i]) * scale;
      remaining = ramp;
    }
  }

  /**
   * One first-order TDF-II section, y = b0 x + s, s = b1 x + a1 y, over len
   * samples; c is {b0, b1, a1} and moves by inc per sample if inc is set.
   */
  static void firstOrder(const float* input, float* output, size_t len, float* c,
                         const float* inc, float& state){
    float b0 = c[0], b1 = c[1], a1 = c[2];
    float s = state;
    if(inc){
      const float db0 = inc[0], db1 = inc[1], da1 = inc[2];
      for(size_t n = 0; n < len; ++n){
        b0 += db0;
        b1 += db1;
        a1 += da1;
        float x = input[n];
        float y = b0 * x + s;
        s = b1 * x + a1 * y;
        output[n] = y;
      }
      c[0] = b0;
      c[1] = b1;
      c[2] = a1;
    }else{
      for(size_t n = 0; n < len; ++n){
        float x = input[n];
        float y = b0 * x + s;
        s = b1 * x + a1 * y;
        output[n] = y;
      }
    }
    state = s;
  }

  /** Shared by the shelf and one-pole designs: {b0, b1, a1} */
  void processFirstOrder(float* input, float* output, size_t len, float* cur,
                         const float* tgt, const float* inc, float& state){
    size_t n = 0;
    if(remaining > 0){
      n = min(len, remaining);
      firstOrder(input, output, n, cur, inc, state);
      remaining -= n;
      if(remaining == 0)
        memcpy(cur, tgt, 3 * sizeof(float));
    }
    if(n < len)
      firstOrder(input + n, output + n, len - n, cur, NULL, state);
  }
};

/**
 * One-pole lowpass attenuation filter (Jot & Chaigne 1991):
 * H(z) = g (1 - p) / (1 - p z^-1), with H(1) and H(-1) set exactly from the
 * T60 at DC and at Nyquist. The response between them is fixed by the pole;
 * use ShelfT60Filter to place the transition.
 */
class OnePoleT60Filter : public T60Filter {
private:
  float t60Low, t60High;
  float cur[3], tgt[3], inc[3];
  float state = 0;
  void design(bool snap){
    float g0 = exp10f(gainDb(t60Low, delay, sr) / 20.0f);
    float gn = exp10f(gainDb(t60High, delay, sr) / 20.0f);
    // |p| < 1 for any positive g0, gn
    float p = (g0 - gn) / (g0 + gn);
    tgt[0] = g0 * (1.0f - p);
    tgt[1] = 0.0f;
    tgt[2] = p;
    startRamp(cur, tgt, inc, 3, snap);
  }
public:
  using T60Filter::process;
  OnePoleT60Filter(float sr, float delay, float t60Low, float t60High)
    : T60Filter(sr, delay), t60Low(t60Low), t60High(t60High) {
    design(true);
  }
  void setDelay(float samples){
    delay = samples;
    design(false);
  }
  /** T60 at DC (low) and at Nyquist (high), in seconds */
  void setT60(float low, float high){
    t60Low = low;
    t60High = high;
    design(false);
  }
  /** Octave band T60s: the lowest band sets DC, the highest Nyquist */
  void setT60(const float* bands){
    setT60(bands[0], bands[BANDS - 1]);
  }
  float getT60Low() const {
    return t60Low;
  }
  float getT60High() const {
    return t60High;
  }
  /** The target coefficients {b0, b1, a1}, a1 with the CMSIS sign */
  const float* getCoefficients() const {
    return tgt;
  }
  float getMagnitude(float hz) const override {
    return firstOrderMagnitude(tgt, phi(2.0f * float(M_PI) * hz / sr));
  }
  void reset() override {
    state = 0;
  }
  void process(float* input, float* output, size_t len) override {
    processFirstOrder(input, output, len, cur, tgt, inc, state);
  }
  static OnePoleT60Filter* create(float sr, float delay, float t60Low, float t60High){
    return new OnePoleT60Filter(sr, delay, t60Low, t60High);
  }
  static void destroy(OnePoleT60Filter* obj){
    delete obj;
  }
};

/**
 * First-order low-shelf attenuation filter, the prefilter of Valimaki,
 * Prawda & Schlecht 2024: H(1) = GL and H(-1) = GH exactly, from the T60 at
 * DC and at Nyquist, with the dB midpoint sqrt(GL GH) at the crossover
 * frequency. The transition widens as GL / GH grows.
 */
class ShelfT60Filter : public T60Filter {
private:
  float t60Low, t60High;
  float crossover;
  float cur[3], tgt[3], inc[3];
  float state = 0;
  void design(bool snap){
    designShelf(tgt, exp10f(gainDb(t60Low, delay, sr) / 20.0f),
                exp10f(gainDb(t60High, delay, sr) / 20.0f), crossover, sr);
    startRamp(cur, tgt, inc, 3, snap);
  }
public:
  using T60Filter::process;
  /**
   * Low shelf {b0, b1, a1} (a1 with the CMSIS sign) with gain gl at DC and
   * gh at Nyquist, crossover in Hz.
   */
  static void designShelf(float* c, float gl, float gh, float crossover, float sr){
    firstOrderLowShelf(c, gl, gh, tanf(float(M_PI) * crossover / sr));
  }
  ShelfT60Filter(float sr, float delay, float t60Low, float t60High, float crossover)
    : T60Filter(sr, delay), t60Low(t60Low), t60High(t60High), crossover(crossover) {
    design(true);
  }
  void setDelay(float samples){
    delay = samples;
    design(false);
  }
  /** T60 at DC (low) and at Nyquist (high), in seconds */
  void setT60(float low, float high){
    t60Low = low;
    t60High = high;
    design(false);
  }
  /** Octave band T60s: the lowest band sets DC, the highest Nyquist */
  void setT60(const float* bands){
    setT60(bands[0], bands[BANDS - 1]);
  }
  float getT60Low() const {
    return t60Low;
  }
  float getT60High() const {
    return t60High;
  }
  void setCrossover(float hz){
    crossover = hz;
    design(false);
  }
  float getCrossover() const {
    return crossover;
  }
  const float* getCoefficients() const {
    return tgt;
  }
  float getMagnitude(float hz) const override {
    return firstOrderMagnitude(tgt, phi(2.0f * float(M_PI) * hz / sr));
  }
  void reset() override {
    state = 0;
  }
  void process(float* input, float* output, size_t len) override {
    processFirstOrder(input, output, len, cur, tgt, inc, state);
  }
  static ShelfT60Filter* create(float sr, float delay, float t60Low, float t60High,
                                float crossover = DEFAULT_CROSSOVER){
    return new ShelfT60Filter(sr, delay, t60Low, t60High, crossover);
  }
  static void destroy(ShelfT60Filter* obj){
    delete obj;
  }
};

/**
 * Three-band attenuation filter: two first-order shelves in series, a low
 * shelf from GL at DC to GM' at Nyquist with its dB midpoint at the low
 * crossover, then a shelf from unity to GH / GM' with its midpoint at the
 * high crossover. H(1) = GL and H(-1) = GH exactly, from the low and high
 * T60s; GM' is solved (secant, MID_PASSES steps) for |H| = GM, the mid T60's
 * gain, at the mid frequency, the geometric mean of the crossovers. GM' is
 * held between the lowest and highest of the three targets, so that |H|
 * stays within them; the mid target is then met only where the shelves'
 * slopes (6 dB per octave at most) can reach it from the band edges: with
 * crossovers 4 octaves apart, over 1000 random octave profiles as in
 * TestPatches/T60FilterTestPatch.hpp, 85% of mid bands within 0.1%, and
 * every mid band within 0.01% where the shelves can reach it.
 *
 * setT60(const float*) takes the lowest and highest octave bands as DC and
 * Nyquist, as the other designs do, and the mid T60 from the octave bands at
 * the mid frequency, interpolated in dB per pass over log frequency (with
 * the default crossovers, 250 Hz and 4 kHz, the 1 kHz band).
 *
 * A design before the first process() call applies at once, without a ramp:
 * there is no output yet to keep continuous.
 */
class ThreeBandT60Filter : public T60Filter {
public:
  using T60Filter::process;
  static constexpr float DEFAULT_LOW_CROSSOVER = 250.0f;
  static constexpr float DEFAULT_HIGH_CROSSOVER = 4000.0f;
  /** Secant steps for the mid gain */
  static constexpr size_t MID_PASSES = 4;
private:
  float t60Low, t60Mid, t60High;
  float lowCrossover, highCrossover;
  float pMid;                          // phi at the mid frequency
  float tLow, tHigh;                   // tan(pi fc / sr) of the crossovers
  float cur[6], tgt[6], inc[6];        // {b0, b1, a1} of the low, then the high shelf
  float state[2] = {0, 0};
  bool started = false;

  // a function of its own, so that -ffast-math does not reorder the design into midDb's arithmetic
  static void shelf(float* c, float gl, float gh, float t){
    firstOrderLowShelf(c, gl, gh, t);
  }

  /** |H| in dB at the mid frequency for an inner gain of x dB */
  float midDb(float* c, float gl, float gh, float x) const {
    float gm = exp10f(x / 20.0f);
    shelf(c, gl, gm, tLow);
    shelf(c + 3, 1.0f, gh / gm, tHigh);
    return 20.0f * log10f(firstOrderMagnitude(c, pMid) * firstOrderMagnitude(c + 3, pMid));
  }

  void design(bool snap){
    const float dl = gainDb(t60Low, delay, sr);
    const float dm = gainDb(t60Mid, delay, sr);
    const float dh = gainDb(t60High, delay, sr);
    const float gl = exp10f(dl / 20.0f), gh = exp10f(dh / 20.0f);
    const float lo = min(dl, min(dm, dh)), hi = max(dl, max(dm, dh));
    float c[6];
    float x0 = dm, h0 = midDb(c, gl, gh, x0);
    float bestX = x0, bestErr = fabsf(h0 - dm);
    // close enough: 0.001% of the mid T60
    const float tolerance = 1e-5f * fabsf(dm);
    float x1 = min(max(x0 + dm - h0, lo), hi);
    for(size_t pass = 0; pass < MID_PASSES && bestErr > tolerance && x1 != x0; ++pass){
      float h1 = midDb(c, gl, gh, x1);
      if(fabsf(h1 - dm) < bestErr){
        bestErr = fabsf(h1 - dm);
        bestX = x1;
      }
      if(h1 == h0)
        break;
      float x2 = x1 + (dm - h1) * (x1 - x0) / (h1 - h0);
      x0 = x1;
      h0 = h1;
      x1 = min(max(x2, lo), hi);
    }
    midDb(tgt, gl, gh, bestX);
    startRamp(cur, tgt, inc, 6, snap || !started);
  }

  void updateCrossovers(){
    pMid = phi(2.0f * float(M_PI) * getMidFrequency() / sr);
    tLow = tanf(float(M_PI) * lowCrossover / sr);
    tHigh = tanf(float(M_PI) * highCrossover / sr);
  }

  /** The two sections over len samples; c moves by dc per sample if dc is set */
  void shelves(const float* input, float* output, size_t len, const float* dc){
    float b0 = cur[0], b1 = cur[1], a1 = cur[2];
    float c0 = cur[3], c1 = cur[4], c2 = cur[5];
    float s1 = state[0], s2 = state[1];
    if(dc){
      for(size_t n = 0; n < len; ++n){
        b0 += dc[0];
        b1 += dc[1];
        a1 += dc[2];
        c0 += dc[3];
        c1 += dc[4];
        c2 += dc[5];
        float x = input[n];
        float y1 = b0 * x + s1;
        s1 = b1 * x + a1 * y1;
        float y = c0 * y1 + s2;
        s2 = c1 * y1 + c2 * y;
        output[n] = y;
      }
      cur[0] = b0;
      cur[1] = b1;
      cur[2] = a1;
      cur[3] = c0;
      cur[4] = c1;
      cur[5] = c2;
    }else{
      for(size_t n = 0; n < len; ++n){
        float x = input[n];
        float y1 = b0 * x + s1;
        s1 = b1 * x + a1 * y1;
        float y = c0 * y1 + s2;
        s2 = c1 * y1 + c2 * y;
        output[n] = y;
      }
    }
    state[0] = s1;
    state[1] = s2;
  }

public:
  ThreeBandT60Filter(float sr, float delay, float t60Low, float t60Mid, float t60High,
                     float lowCrossover, float highCrossover)
    : T60Filter(sr, delay), t60Low(t60Low), t60Mid(t60Mid), t60High(t60High),
      lowCrossover(min(lowCrossover, highCrossover)),
      highCrossover(max(lowCrossover, highCrossover)) {
    updateCrossovers();
    design(true);
  }
  /**
   * The mid T60 that setT60(const float*) takes from octave band T60s at hz:
   * the loss per pass interpolated linearly in log frequency between the
   * neighbouring band centres, held at the end bands outside them.
   */
  static float interpolateT60(const float* bands, float hz){
    float k = log2f(hz / getBandFrequency(0));
    if(!(k > 0.0f))
      return bands[0];
    if(k >= (float)(BANDS - 1))
      return bands[BANDS - 1];
    size_t i = (size_t)k;
    float f = k - (float)i;
    // dB per pass of one sample at a rate high enough that MIN_GAIN_DB
    // clips only T60s under a microsecond; 0 for a frozen band
    const float rate = 1e6f;
    float db = (1.0f - f) * gainDb(bands[i], 1.0f, rate) + f * gainDb(bands[i + 1], 1.0f, rate);
    return db < 0.0f ? t60(db, 1.0f, rate) : INFINITY;
  }
  void setDelay(float samples){
    delay = samples;
    design(false);
  }
  /** T60 at DC (low), at the mid frequency and at Nyquist (high), in seconds */
  void setT60(float low, float mid, float high){
    t60Low = low;
    t60Mid = mid;
    t60High = high;
    design(false);
  }
  /** Octave band T60s: the lowest band sets DC, the highest Nyquist, and the mid frequency's the mid */
  void setT60(const float* bands){
    setT60(bands[0], interpolateT60(bands, getMidFrequency()), bands[BANDS - 1]);
  }
  /** Delay and T60s together, with one design */
  void setT60(const float* bands, float samples){
    delay = samples;
    setT60(bands);
  }
  /** Crossovers in Hz, below Nyquist; their order does not matter */
  void setCrossovers(float low, float high){
    lowCrossover = min(low, high);
    highCrossover = max(low, high);
    updateCrossovers();
    design(false);
  }
  float getLowCrossover() const {
    return lowCrossover;
  }
  float getHighCrossover() const {
    return highCrossover;
  }
  /** Where the mid T60 is met: the geometric mean of the crossovers */
  float getMidFrequency() const {
    return sqrtf(lowCrossover * highCrossover);
  }
  float getT60Low() const {
    return t60Low;
  }
  float getT60Mid() const {
    return t60Mid;
  }
  float getT60High() const {
    return t60High;
  }
  /** The target coefficients, {b0, b1, a1} of the low shelf then of the high, a1 with the CMSIS sign */
  const float* getCoefficients() const {
    return tgt;
  }
  float getMagnitude(float hz) const override {
    float p = phi(2.0f * float(M_PI) * hz / sr);
    return firstOrderMagnitude(tgt, p) * firstOrderMagnitude(tgt + 3, p);
  }
  void reset() override {
    state[0] = 0;
    state[1] = 0;
  }
  void process(float* input, float* output, size_t len) override {
    started = true;
    size_t n = 0;
    if(remaining > 0){
      n = min(len, remaining);
      shelves(input, output, n, inc);
      remaining -= n;
      if(remaining == 0)
        memcpy(cur, tgt, sizeof(tgt));
    }
    if(n < len)
      shelves(input + n, output + n, len - n, NULL);
  }
  static ThreeBandT60Filter* create(float sr, float delay, float t60Low, float t60Mid, float t60High,
                                    float lowCrossover = DEFAULT_LOW_CROSSOVER,
                                    float highCrossover = DEFAULT_HIGH_CROSSOVER){
    ASSERT(max(lowCrossover, highCrossover) < 0.5f * sr, "crossover above Nyquist");
    return new ThreeBandT60Filter(sr, delay, t60Low, t60Mid, t60High, lowCrossover, highCrossover);
  }
  /**
   * DC and Nyquist T60s only (FDN's construction), the mid their geometric
   * mean; FDN's first setT60(bands) then replaces the design before any audio.
   */
  static ThreeBandT60Filter* create(float sr, float delay, float t60Low, float t60High){
    return create(sr, delay, t60Low, sqrtf(t60Low * t60High), t60High);
  }
  static ThreeBandT60Filter* create(float sr, float delay, const float* bands,
                                    float lowCrossover = DEFAULT_LOW_CROSSOVER,
                                    float highCrossover = DEFAULT_HIGH_CROSSOVER){
    ThreeBandT60Filter* f = create(sr, delay, bands[0], bands[BANDS - 1], bands[BANDS - 1],
                                   lowCrossover, highCrossover);
    f->setT60(bands);
    return f;
  }
  static void destroy(ThreeBandT60Filter* obj){
    delete obj;
  }
};

/**
 * Two-stage attenuation filter (Valimaki, Prawda & Schlecht 2024): a
 * first-order low shelf from the lowest and highest band targets, then an
 * octave graphic EQ of ten peaking sections, Q = 1, at 31.25 Hz-16 kHz,
 * fitted to the residual and held to at most LIMIT_DB above 0 dB at every
 * frequency (limit(); setLimit(false) for the fit alone). Each section is a trapezoidal (TPT) state-variable
 * filter (Simper 2013), out = x + m1 * bandpass, with the transfer function
 * of FilterStage::setPeak: (s^2 + s V / Q + 1) / (s^2 + s / Q + 1) for a
 * boost of V, its inverse for a cut. Direct-form biquads at these low
 * frequencies round to about 0.01 dB of error per pass in float; the SVF
 * keeps it below 0.001 dB.
 */
class TwoStageT60Filter : public T60Filter {
public:
  using T60Filter::process;
  static constexpr float Q = 1.0f;
  /** SVF coefficients per section: a1, a2, a3, m1 */
  static constexpr size_t STAGE = 4;
  /** Samples between exact SVF coefficients while ramping */
  static constexpr size_t RAMP_CHUNK = 32;
  /** Fit passes, of which the design keeps the best */
  static constexpr size_t PASSES = 4;
  /** The largest gain a design may have, dB: above it the fit is lowered */
  static constexpr float LIMIT_DB = 2e-5f;
  /** Refits that lower the bands under a peak above LIMIT_DB, before the shelf takes the rest */
  static constexpr size_t LIMIT_PASSES = 4;
  /**
   * designStep()'s work units, a third of one evaluation of the design's
   * response (ten divides and a log10f; about 60 x86 TSC ticks), and what
   * the design's actions cost in them, as measured on the host: a response
   * evaluation, each further log10f in it (for gains past float's range),
   * the shelf and targets, a column of a fit pass's interaction (ten
   * peaking responses), the pass's solve, a search's set-up (ten
   * exp10f), a grid interval, and one with its golden section search
   * (each point also an exp2f), the largest action
   */
  static constexpr size_t RESPONSE_COST = 3;
  static constexpr size_t LOG_COST = 1;
  static constexpr size_t START_COST = 32;
  static constexpr size_t COLUMN_COST = 24;
  static constexpr size_t SOLVE_COST = 48;
  static constexpr size_t SEARCH_COST = 10;
  static constexpr size_t SCAN_COST = 2;
  static constexpr size_t GOLDEN_COST = 112;
private:
  static constexpr float PROTOTYPE_DB = 6.0f;
  /**
   * The peak search grid: points per octave of warped frequency, octaves
   * beyond the band centres, tail points each side, and evenly spaced
   * points at most (the band centres span 9.7 warped octaves at 48 kHz,
   * 12 at 33.8 kHz; below that the points spread out)
   */
  static constexpr size_t GRID_STEPS = 3;
  static constexpr size_t GRID_OCTAVES = 3;
  static constexpr size_t TAIL = 5;
  static constexpr size_t UNIFORM_MAX = (12 + 2 * GRID_OCTAVES) * GRID_STEPS + 1;
  static constexpr size_t GRID = UNIFORM_MAX + 2 * TAIL;
  /**
   * How far a peak may rise above the grid points either side of it, dB
   * per dB of the sections' total gain (with a margin over what random
   * designs show)
   */
  static constexpr float GRID_SLACK = 0.05f;
  /** Golden section steps searching a grid interval, and the ratio */
  static constexpr size_t GOLDEN_STEPS = 12;
  static constexpr float GOLDEN = 0.618034f;
  /** Section gains beyond which the response is not evaluated, dB, and the largest gain reported for them */
  static constexpr float MAX_SECTION_DB = 200.0f;
  static constexpr float HUGE_DB = 1e6f;
  float t60s[BANDS];
  float crossover;
  bool limited = true;
  float shelfCur[3], shelfTgt[3], shelfInc[3];
  float shelfState = 0;
  float bandG[BANDS];                    // tan(pi fc / sr)
  float bandInv[BANDS];                  // 1 / bandG^2
  size_t uniformPoints;                  // largestDb's evenly spaced points at sr
  float uniformStep;                     // and their spacing, warped octaves
  float eqParams[2 * BANDS];             // current {k, m1} per section
  float eqTarget[2 * BANDS];
  float eqInc[2 * BANDS];                // per sample
  float eqCoeffs[STAGE * BANDS];         // current {a1, a2, a3, m1}
  float eqEnd[STAGE * BANDS];            // at the end of the current ramp chunk
  float eqDc[STAGE * BANDS];             // their per-sample steps over it
  size_t chunkLeft = 0;
  float eqState[2 * BANDS];              // {ic1eq, ic2eq}
  float bandGains[BANDS];
  float phis[BANDS];
  float omega2[BANDS * BANDS];  // warped frequency ratios of the band centres (rows) to the bands
  float protoDb[BANDS * BANDS]; // prototype interaction, dB per dB of band gain
  float protoInv[BANDS * BANDS];

  /**
   * The peaking response in dB at a warped frequency ratio o2 =
   * (tan(pi f / sr) / tan(pi fc / sr))^2, for v2 = 10^(|db| / 10): the
   * bilinear transform of (s^2 + s V / Q + 1) / (s^2 + s / Q + 1), inverted
   * for a cut. Direct-form coefficients are too ill-conditioned in float to
   * evaluate the lowest bands from.
   */
  static float peakDb(float o2, float v2, bool cut){
    float x = (1.0f - o2) * (1.0f - o2);
    float y = o2 * (1.0f / (Q * Q));
    float db = 10.0f * log10f((x + v2 * y) / (x + y));
    return cut ? -db : db;
  }
  static float v2(float db){
    return exp10f(fabsf(db) / 10.0f);
  }
  float warped(float hz, size_t band) const {
    float r = tanf(float(M_PI) * hz / sr) / tanf(float(M_PI) * getBandFrequency(band) / sr);
    return r * r;
  }

  /** Section damping k and bandpass gain m1 for a gain of db */
  static void sectionParams(float* p, float db){
    float v = exp10f(fabsf(db) / 20.0f);
    if(db >= 0){
      p[0] = 1.0f / Q;
      p[1] = (v - 1.0f) / Q;
    }else{
      p[0] = v / Q;
      p[1] = (1.0f - v) / Q;
    }
  }
  /** SVF coefficients {a1, a2, a3, m1} of band k from p = {k, m1} */
  void sectionCoefficients(size_t band, const float* p, float* c) const {
    float g = bandG[band];
    float a1 = 1.0f / (1.0f + g * (g + p[0]));
    c[0] = a1;
    c[1] = g * a1;
    c[2] = g * g * a1;
    c[3] = p[1];
  }
  /** One SVF section over len samples in place; c moves by dc per sample if dc is set */
  static void section(float* io, size_t len, float* c, const float* dc, float* state){
    float a1 = c[0], a2 = c[1], a3 = c[2], m1 = c[3];
    float ic1 = state[0], ic2 = state[1];
    if(dc){
      for(size_t n = 0; n < len; ++n){
        a1 += dc[0];
        a2 += dc[1];
        a3 += dc[2];
        m1 += dc[3];
        float x = io[n];
        float v3 = x - ic2;
        float v1 = a1 * ic1 + a2 * v3;
        float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        io[n] = x + m1 * v1;
      }
      c[0] = a1;
      c[1] = a2;
      c[2] = a3;
      c[3] = m1;
    }else{
      for(size_t n = 0; n < len; ++n){
        float x = io[n];
        float v3 = x - ic2;
        float v1 = a1 * ic1 + a2 * v3;
        float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        io[n] = x + m1 * v1;
      }
    }
    state[0] = ic1;
    state[1] = ic2;
  }

  /**
   * Solve a x = b for an n x n a (row major) with m right-hand sides in b
   * (n x m, row major), in place, by Gaussian elimination with partial
   * pivoting: x is left in b.
   */
  static void solve(float* a, float* b, size_t n, size_t m){
    for(size_t k = 0; k < n; ++k){
      size_t p = k;
      for(size_t i = k + 1; i < n; ++i)
        if(fabsf(a[i * n + k]) > fabsf(a[p * n + k]))
          p = i;
      if(p != k){
        for(size_t j = 0; j < n; ++j){
          float t = a[k * n + j]; a[k * n + j] = a[p * n + j]; a[p * n + j] = t;
        }
        for(size_t j = 0; j < m; ++j){
          float t = b[k * m + j]; b[k * m + j] = b[p * m + j]; b[p * m + j] = t;
        }
      }
      float d = 1.0f / a[k * n + k];
      for(size_t i = k + 1; i < n; ++i){
        float f = a[i * n + k] * d;
        for(size_t j = k; j < n; ++j)
          a[i * n + j] -= f * a[k * n + j];
        for(size_t j = 0; j < m; ++j)
          b[i * m + j] -= f * b[k * m + j];
      }
    }
    for(size_t k = n; k-- > 0;){
      float d = 1.0f / a[k * n + k];
      for(size_t j = 0; j < m; ++j){
        float s = b[k * m + j];
        for(size_t i = k + 1; i < n; ++i)
          s -= a[k * n + i] * b[i * m + j];
        b[k * m + j] = s * d;
      }
    }
  }

  void init(){
    const float pv = v2(PROTOTYPE_DB);
    memset(eqState, 0, sizeof(eqState));
    for(size_t i = 0; i < BANDS; ++i){
      bandG[i] = tanf(float(M_PI) * getBandFrequency(i) / sr);
      bandInv[i] = 1.0f / (bandG[i] * bandG[i]);
      phis[i] = phi(2.0f * float(M_PI) * getBandFrequency(i) / sr);
      for(size_t k = 0; k < BANDS; ++k){
        omega2[i * BANDS + k] = warped(getBandFrequency(i), k);
        protoDb[i * BANDS + k] = peakDb(omega2[i * BANDS + k], pv, false) / PROTOTYPE_DB;
        protoInv[i * BANDS + k] = i == k ? 1.0f : 0.0f;
      }
    }
    float a[BANDS * BANDS];
    memcpy(a, protoDb, sizeof(a));
    solve(a, protoInv, BANDS, BANDS);
    const float octaves = log2f(bandG[BANDS - 1] / bandG[0]) + 2 * GRID_OCTAVES;
    uniformPoints = min((size_t)ceilf(octaves * GRID_STEPS) + 1, UNIFORM_MAX);
    uniformStep = octaves / (uniformPoints - 1);
  }

public:
  /**
   * The working state of a design: design() works through one on its stack
   * in one call; beginT60() takes one from the caller, which designStep()
   * works through a slice at a time. The design is built here, so that a
   * ramp to the previous design runs on untouched until the new one is
   * done. One Design (1.3 kB) serves one design in progress at a time.
   */
  struct Design {
    enum Phase { IDLE, START, FIT_COLUMN, FIT_SOLVE, BOUND, GRID_POINTS, SCAN, FIRST_TOP,
                 LIMIT_LOOP, LIMIT_SEARCH, LIMIT_CHECK, LIMIT_END, FINISH };
    Phase phase = IDLE, fitThen, searchThen;
    float shelf[3];
    float gains[BANDS];
    float target[BANDS];
    float residual[BANDS];      // the fit's residual r
    float over[BANDS];          // largestDb's peaks beside each band
    float best[BANDS];          // limit()'s lowest-peak gains
    float lowest, shelfOnly;
    size_t limitPass;
    // fit(): the gains, their interaction, the best error, the pass and column next
    float fitG[BANDS], fitX[BANDS * BANDS], fitErr;
    size_t fitPass, fitColumn;
    // largestDb(): v2 of each gain, the grid, its points so far, the interval next
    float searchV[BANDS], searchU[GRID], searchY[GRID];
    float searchT2, searchStep, searchTotal, searchTop;
    size_t searchN, searchI;
    /** log10f calls past one in responseDb() since the last action, for its cost */
    size_t logs;
  };
private:
  /** The design in progress, or NULL */
  Design* job = NULL;

  /**
   * The EQ gains that put the cascade on the residual r at the band centres:
   * the prototype interaction first, then the interaction at the previous
   * pass's gains (it is not linear in them). The passes need not converge
   * when the gains reach tens of dB, so the best is kept. fitStart() takes
   * the prototype's, then each pass is one fitColumnStep() per band and a
   * fitSolveStep(); then the design goes on to then.
   */
  void fitStart(Design& d, Design::Phase then){
    const float* r = d.residual;
    for(size_t i = 0; i < BANDS; ++i){
      float s = 0;
      for(size_t k = 0; k < BANDS; ++k)
        s += protoInv[i * BANDS + k] * r[k];
      d.fitG[i] = s;
    }
    d.fitErr = INFINITY;
    d.fitPass = 0;
    d.fitColumn = 0;
    d.fitThen = then;
    d.phase = Design::FIT_COLUMN;
  }
  /** Column k of the interaction at the gains g: x[i][k], dB at band i per dB of band k */
  void interactionColumn(const float* g, float* x, size_t k) const {
    if(fabsf(g[k]) < 1e-3f){
      for(size_t i = 0; i < BANDS; ++i)
        x[i * BANDS + k] = protoDb[i * BANDS + k];
    }else{
      const float v = v2(g[k]);
      const float scale = 1.0f / g[k];
      for(size_t i = 0; i < BANDS; ++i)
        x[i * BANDS + k] = peakDb(omega2[i * BANDS + k], v, g[k] < 0) * scale;
    }
  }
  void fitColumnStep(Design& d){
    interactionColumn(d.fitG, d.fitX, d.fitColumn);
    if(++d.fitColumn == BANDS)
      d.phase = Design::FIT_SOLVE;
  }
  void fitSolveStep(Design& d){
    const float* r = d.residual;
    float* g = d.fitG;
    float* x = d.fitX;
    float next[BANDS];
    float err = 0;
    for(size_t i = 0; i < BANDS; ++i){
      float s = 0;
      for(size_t k = 0; k < BANDS; ++k)
        s += x[i * BANDS + k] * g[k];
      err = max(err, fabsf(s - r[i]));
      next[i] = r[i];
    }
    // A pass gone to NaN is never kept. The test is on the bits, since
    // -ffinite-math-only leaves a NaN's comparisons to the code generated.
    uint32_t bits;
    memcpy(&bits, &err, sizeof(bits));
    const bool nan = (bits & 0x7fffffffu) > 0x7f800000u;
    if(!nan && (d.fitPass == 0 ? err < INFINITY : err < d.fitErr)){
      d.fitErr = err;
      memcpy(d.gains, g, sizeof(d.gains));
    }
    if(d.fitPass + 1 < PASSES){
      solve(x, next, BANDS, 1);
      memcpy(g, next, sizeof(next));
    }
    d.fitColumn = 0;
    d.phase = ++d.fitPass == PASSES ? d.fitThen : Design::FIT_COLUMN;
  }

  /**
   * The design's response in dB at t2 = tan^2(w / 2), from v2(gain) of each
   * band: the product of the squared magnitudes, in one log10f unless it
   * leaves float's range.
   */
  float responseDb(Design& d, float t2, const float* v) const {
    const float p = t2 / (1.0f + t2);
    const float* c = d.shelf;
    float b = c[0] + c[1], a = 1.0f - c[2];
    float m = (b * b - 4.0f * c[0] * c[1] * p) / (a * a + 4.0f * c[2] * p);
    float db = 0;
    for(size_t k = 0; k < BANDS; ++k){
      const float o2 = t2 * bandInv[k];
      const float x = (1.0f - o2) * (1.0f - o2);
      const float y = o2 * (1.0f / (Q * Q));
      m *= d.gains[k] < 0 ? (x + y) / (x + v[k] * y) : (x + v[k] * y) / (x + y);
      if(m > 1e15f || m < 1e-15f){
        db += 10.0f * log10f(m);
        m = 1;
        ++d.logs;
      }
    }
    return db + 10.0f * log10f(m);
  }

  /** tan^2(w / 2) at u octaves of warped frequency above the lowest band */
  float warpedT2(float u) const {
    return bandG[0] * bandG[0] * exp2f(2.0f * u);
  }

  /**
   * The design's largest gain in dB, searched on a grid in the warped
   * frequency tan(w / 2), where each section's response has the same
   * shape: GRID_STEPS points per octave from GRID_OCTAVES below the lowest
   * band to GRID_OCTAVES above the highest, and beyond them points 1, 2, 4,
   * ... 2^(TAIL - 1) octaves further, for the tails of large gains (far
   * out the tails are monotonic, to DC's and Nyquist's gains). Between two
   * points within GRID_SLACK of LIMIT_DB, a golden section search finds
   * the peak. Where a peak is above LIMIT_DB, over[k] gets its height for
   * the band centres either side of it (the larger, for a band between
   * two). searchStart() sets it up, searchPointStep() takes a grid point,
   * searchIntervalStep() an interval; searchTop is then the gain, and the
   * design goes on to then.
   */
  void searchStart(Design& d, Design::Phase then){
    d.searchThen = then;
    memset(d.over, 0, sizeof(d.over));
    float total = 0;
    for(size_t k = 0; k < BANDS; ++k){
      // past float's range: no usable design
      if(!(fabsf(d.gains[k]) <= MAX_SECTION_DB)){
        d.searchTop = HUGE_DB;
        d.phase = then;
        return;
      }
      d.searchV[k] = v2(d.gains[k]);
      total += fabsf(d.gains[k]);
    }
    d.searchTotal = total;
    d.searchStep = exp2f(2.0f * uniformStep);
    d.searchT2 = warpedT2(-(float)GRID_OCTAVES);
    d.searchN = 0;
    d.phase = Design::GRID_POINTS;
  }
  void searchPointStep(Design& d){
    const float low = -(float)GRID_OCTAVES, high = low + uniformStep * (uniformPoints - 1);
    const size_t n = d.searchN;
    float* u = d.searchU;
    if(n < TAIL){
      u[n] = low - (float)(1u << (TAIL - 1 - n));
      d.searchY[n] = responseDb(d, warpedT2(u[n]), d.searchV);
    }else if(n < TAIL + uniformPoints){
      u[n] = low + uniformStep * (n - TAIL);
      d.searchY[n] = responseDb(d, d.searchT2, d.searchV);
      d.searchT2 *= d.searchStep;
    }else{
      u[n] = high + (float)(1u << (n - TAIL - uniformPoints));
      d.searchY[n] = responseDb(d, warpedT2(u[n]), d.searchV);
    }
    if(++d.searchN == uniformPoints + 2 * TAIL){
      d.searchTop = d.searchY[0];
      d.searchI = 0;
      d.phase = Design::SCAN;
    }
  }
  /** Whether searchIntervalStep() takes a golden section search in interval i */
  bool searched(const Design& d, size_t i) const {
    return max(d.searchY[i], d.searchY[i + 1]) + GRID_SLACK * d.searchTotal > LIMIT_DB;
  }
  void searchIntervalStep(Design& d){
    const size_t i = d.searchI;
    const float* u = d.searchU;
    const float* y = d.searchY;
    const float* v = d.searchV;
    const float slack = GRID_SLACK * d.searchTotal;
    float peak = max(y[i], y[i + 1]), at = y[i] > y[i + 1] ? u[i] : u[i + 1];
    if(peak + slack > LIMIT_DB){
      float lo = u[i], hi = u[i + 1];
      float a = hi - GOLDEN * (hi - lo), b = lo + GOLDEN * (hi - lo);
      float ya = responseDb(d, warpedT2(a), v), yb = responseDb(d, warpedT2(b), v);
      for(size_t it = 0; it < GOLDEN_STEPS; ++it){
        if(ya > yb){
          hi = b; b = a; yb = ya;
          a = hi - GOLDEN * (hi - lo);
          ya = responseDb(d, warpedT2(a), v);
        }else{
          lo = a; a = b; ya = yb;
          b = lo + GOLDEN * (hi - lo);
          yb = responseDb(d, warpedT2(b), v);
        }
      }
      if(max(ya, yb) > peak){
        peak = max(ya, yb);
        at = ya > yb ? a : b;
      }
    }
    d.searchTop = max(d.searchTop, peak);
    if(peak > LIMIT_DB){
      const float t2 = warpedT2(at);
      size_t hi = 0;
      while(hi + 1 < BANDS && t2 * bandInv[hi] > 1.0f)
        ++hi;
      const size_t lo = hi > 0 && t2 * bandInv[hi] < 1.0f ? hi - 1 : hi;
      d.over[lo] = max(d.over[lo], peak);
      d.over[hi] = max(d.over[hi], peak);
    }
    if(++d.searchI + 1 >= d.searchN)
      d.phase = d.searchThen;
  }

  /**
   * limit(), phases FIRST_TOP to LIMIT_END: bring a design whose largest
   * gain is above LIMIT_DB under it: between band centres the sections can
   * overshoot targets near 0 dB, and a loop would grow there. Lower the
   * bands beside each peak by its height and refit, up to LIMIT_PASSES
   * times, keep the fit with the lowest peak, and take that peak off the
   * shelf, which lowers every band by it. Where the shelf alone, r its
   * error at the band centres, is closer to the targets than that, the
   * shelf alone (it is no louder than its DC and Nyquist targets).
   */
  void limitEnd(Design& d){
    memcpy(d.gains, d.best, sizeof(d.best));
    if(d.lowest <= LIMIT_DB)
      return;
    float v[BANDS], err = 0;
    for(size_t k = 0; k < BANDS; ++k)
      v[k] = v2(d.gains[k]);
    for(size_t i = 0; i < BANDS; ++i)
      err = max(err, fabsf(responseDb(d, bandG[i] * bandG[i], v) - d.lowest - d.target[i]));
    if(err < d.shelfOnly){
      const float scale = exp10f(-d.lowest / 20.0f);
      d.shelf[0] *= scale;
      d.shelf[1] *= scale;
    }else{
      memset(d.gains, 0, sizeof(d.gains));
    }
  }

  /** The shelf, from the end band targets, and the fit's residual */
  void designStart(Design& d){
    for(size_t k = 0; k < BANDS; ++k)
      d.target[k] = gainDb(t60s[k], delay, sr);
    ShelfT60Filter::designShelf(d.shelf, exp10f(d.target[0] / 20.0f),
                                exp10f(d.target[BANDS - 1] / 20.0f), crossover, sr);
    float* r = d.residual;
    for(size_t i = 0; i < BANDS; ++i)
      r[i] = d.target[i] - 20.0f * log10f(firstOrderMagnitude(d.shelf, phis[i]));
    fitStart(d, Design::BOUND);
  }

  /** The bound on the fit's gain, and whether it needs largestDb */
  void designBound(Design& d){
    // the shelf is monotonic, a cut never above 0 dB, a boost never above its gain
    float bound = max(d.target[0], d.target[BANDS - 1]);
    for(size_t k = 0; k < BANDS; ++k)
      bound += max(d.gains[k], 0.0f);
    if(limited && bound > LIMIT_DB)
      searchStart(d, Design::FIRST_TOP);
    else
      d.phase = Design::FINISH;
  }

  /** The next action's cost in work units, but for any log10f past one in its responses */
  size_t actionCost(const Design& d) const {
    switch(d.phase){
    case Design::START:
      return START_COST;
    case Design::FIT_COLUMN:
      return COLUMN_COST;
    case Design::FIT_SOLVE:
      return SOLVE_COST;
    case Design::BOUND:
    case Design::LIMIT_SEARCH:
      return SEARCH_COST;
    case Design::GRID_POINTS:
      return RESPONSE_COST;
    case Design::SCAN:
      return searched(d, d.searchI) ? GOLDEN_COST : SCAN_COST;
    case Design::LIMIT_END:
      return BANDS * (RESPONSE_COST + LOG_COST);
    default:
      return 0;
    }
  }

  /**
   * Take the design d on by up to budget work units (the *_COST constants),
   * stopping before an action that would go past it, but at least one
   * action; it stops at FINISH
   */
  void work(Design& d, size_t budget){
    size_t spent = 0;
    while(d.phase != Design::FINISH){
      const size_t cost = actionCost(d);
      if(spent > 0 && spent + cost > budget)
        break;
      spent += cost;
      d.logs = 0;
      switch(d.phase){
      case Design::START:
        designStart(d);
        break;
      case Design::FIT_COLUMN:
        fitColumnStep(d);
        break;
      case Design::FIT_SOLVE:
        fitSolveStep(d);
        break;
      case Design::BOUND:
        designBound(d);
        break;
      case Design::GRID_POINTS:
        searchPointStep(d);
        break;
      case Design::SCAN:
        searchIntervalStep(d);
        break;
      case Design::FIRST_TOP:
        if(d.searchTop > LIMIT_DB){
          float s = 0;
          for(size_t i = 0; i < BANDS; ++i)
            s = max(s, fabsf(d.residual[i]));
          d.shelfOnly = s;
          memcpy(d.best, d.gains, sizeof(d.best));
          d.lowest = d.searchTop;
          d.limitPass = 0;
          d.phase = Design::LIMIT_LOOP;
        }else{
          d.phase = Design::FINISH;
        }
        break;
      case Design::LIMIT_LOOP:
        if(d.searchTop > LIMIT_DB && d.limitPass < LIMIT_PASSES){
          for(size_t i = 0; i < BANDS; ++i)
            d.residual[i] -= d.over[i];
          fitStart(d, Design::LIMIT_SEARCH);
        }else{
          d.phase = Design::LIMIT_END;
        }
        break;
      case Design::LIMIT_SEARCH:
        searchStart(d, Design::LIMIT_CHECK);
        break;
      case Design::LIMIT_CHECK:
        if(d.searchTop < d.lowest){
          d.lowest = d.searchTop;
          memcpy(d.best, d.gains, sizeof(d.best));
        }
        ++d.limitPass;
        d.phase = Design::LIMIT_LOOP;
        break;
      case Design::LIMIT_END:
        limitEnd(d);
        d.phase = Design::FINISH;
        break;
      default:
        d.phase = Design::FINISH;
        break;
      }
      spent += d.logs * LOG_COST;
    }
  }

  /** The finished design d becomes the target: the coefficients ramp to it, or snap */
  void commit(const Design& d, bool snap){
    job = NULL;
    memcpy(shelfTgt, d.shelf, sizeof(shelfTgt));
    memcpy(bandGains, d.gains, sizeof(bandGains));
    for(size_t k = 0; k < BANDS; ++k)
      sectionParams(eqTarget + 2 * k, bandGains[k]);
    if(snap || ramp == 0){
      endRamp();
    }else{
      float scale = 1.0f / ramp;
      for(size_t i = 0; i < 2 * BANDS; ++i)
        eqInc[i] = (eqTarget[i] - eqParams[i]) * scale;
      for(size_t i = 0; i < 3; ++i)
        shelfInc[i] = (shelfTgt[i] - shelfCur[i]) * scale;
      remaining = ramp;
      chunkLeft = 0;
    }
  }

  /**
   * The whole design at once, dropping any in progress. Its fit starts from
   * the gains now, as a NaN fit pass keeps them.
   */
  void design(bool snap){
    Design d;
    memcpy(d.gains, bandGains, sizeof(d.gains));
    d.phase = Design::START;
    job = &d;
    work(d, SIZE_MAX);
    commit(d, snap);
  }

  void endRamp(){
    memcpy(shelfCur, shelfTgt, sizeof(shelfTgt));
    memcpy(eqParams, eqTarget, sizeof(eqTarget));
    for(size_t k = 0; k < BANDS; ++k)
      sectionCoefficients(k, eqParams + 2 * k, eqCoeffs + STAGE * k);
    remaining = 0;
    chunkLeft = 0;
  }

  /**
   * Start a ramp chunk of len samples, the last if len == remaining: the
   * parameters advance by len steps (to the target on the last chunk), and
   * each section's coefficients will move linearly to the exact ones for
   * them. Chunks start every RAMP_CHUNK samples of the ramp whatever the
   * block size, so the output does not depend on it.
   */
  void startChunk(size_t len){
    const bool last = len == remaining;
    const float scale = 1.0f / len;
    for(size_t k = 0; k < BANDS; ++k){
      float* p = eqParams + 2 * k;
      if(last){
        p[0] = eqTarget[2 * k];
        p[1] = eqTarget[2 * k + 1];
      }else{
        p[0] += eqInc[2 * k] * len;
        p[1] += eqInc[2 * k + 1] * len;
      }
      float* end = eqEnd + STAGE * k;
      sectionCoefficients(k, p, end);
      for(size_t i = 0; i < STAGE; ++i)
        eqDc[STAGE * k + i] = (end[i] - eqCoeffs[STAGE * k + i]) * scale;
    }
    chunkLeft = len;
  }

public:
  TwoStageT60Filter(float sr, float delay, const float* bands, float crossover)
    : T60Filter(sr, delay), crossover(crossover) {
    for(size_t k = 0; k < BANDS; ++k)
      t60s[k] = bands[k];
    init();
    design(true);
  }
  void setDelay(float samples){
    delay = samples;
    design(false);
  }
  /** Octave band T60s in seconds, BANDS values, 31.25 Hz first */
  void setT60(const float* bands){
    memcpy(t60s, bands, sizeof(t60s));
    design(false);
  }
  /** Delay and T60s together, with one design */
  void setT60(const float* bands, float samples){
    delay = samples;
    setT60(bands);
  }
  /**
   * Delay and T60s together, designed over designStep() calls rather than
   * at once: the filter runs on at its current design and ramp until the
   * step that finishes the design starts the ramp to it, which is then the
   * design setT60(bands, samples) gives. getT60() returns the new T60s at
   * once, the design getters the current design until then. Any other
   * setter drops a design in progress for its own.
   */
  void beginT60(const float* bands, float samples, Design* work){
    delay = samples;
    memcpy(t60s, bands, sizeof(t60s));
    memcpy(work->gains, bandGains, sizeof(work->gains));
    work->phase = Design::START;
    job = work;
  }
  /**
   * Take a design begun by beginT60() on by about budget work units (see
   * RESPONSE_COST), at least one action of it; true once it is done (at
   * once if none is in progress)
   */
  bool designStep(size_t budget){
    if(job == NULL)
      return true;
    work(*job, budget);
    if(job->phase != Design::FINISH)
      return false;
    commit(*job, false);
    return true;
  }
  /** A design begun by beginT60() is still in progress */
  bool isDesigning() const {
    return job != NULL;
  }
  void setCrossover(float hz){
    crossover = hz;
    design(false);
  }
  float getCrossover() const {
    return crossover;
  }
  /**
   * Hold the design to LIMIT_DB above 0 dB (the default), as a filter in a
   * feedback loop must be; off, the fit alone, for a filter outside a loop
   * (an EQ), which saves the search and any refits
   */
  void setLimit(bool on){
    limited = on;
    design(false);
  }
  bool isLimit() const {
    return limited;
  }
  const float* getT60() const {
    return t60s;
  }
  /** The fitted EQ band gains of the target design, dB */
  const float* getBandGains() const {
    return bandGains;
  }
  /** Target shelf {b0, b1, a1} */
  const float* getShelfCoefficients() const {
    return shelfTgt;
  }
  /** Current EQ section coefficients, BANDS times {a1, a2, a3, m1} */
  const float* getEqCoefficients() const {
    return eqCoeffs;
  }
  /** The designed response: the shelf and the band gains, without coefficient rounding */
  float getMagnitude(float hz) const override {
    float db = 20.0f * log10f(firstOrderMagnitude(shelfTgt, phi(2.0f * float(M_PI) * hz / sr)));
    for(size_t k = 0; k < BANDS; ++k)
      db += peakDb(warped(hz, k), v2(bandGains[k]), bandGains[k] < 0);
    return exp10f(db / 20.0f);
  }
  void reset() override {
    shelfState = 0;
    memset(eqState, 0, sizeof(eqState));
  }
  void process(float* input, float* output, size_t len) override {
    size_t n = 0;
    while(remaining > 0 && n < len){
      if(chunkLeft == 0)
        startChunk(min(remaining, RAMP_CHUNK));
      size_t m = min(len - n, chunkLeft);
      firstOrder(input + n, output + n, m, shelfCur, shelfInc, shelfState);
      for(size_t k = 0; k < BANDS; ++k)
        section(output + n, m, eqCoeffs + STAGE * k, eqDc + STAGE * k, eqState + 2 * k);
      chunkLeft -= m;
      remaining -= m;
      if(chunkLeft == 0)
        memcpy(eqCoeffs, eqEnd, sizeof(eqEnd));
      if(remaining == 0)
        endRamp();
      n += m;
    }
    if(n < len){
      firstOrder(input + n, output + n, len - n, shelfCur, NULL, shelfState);
      for(size_t k = 0; k < BANDS; ++k)
        section(output + n, len - n, eqCoeffs + STAGE * k, NULL, eqState + 2 * k);
    }
  }
  static TwoStageT60Filter* create(float sr, float delay, const float* bands,
                                   float crossover = DEFAULT_CROSSOVER){
    ASSERT(sr > 2.0f * getBandFrequency(BANDS - 1), "sample rate too low for the 16 kHz band");
    return new TwoStageT60Filter(sr, delay, bands, crossover);
  }
  static void destroy(TwoStageT60Filter* obj){
    delete obj;
  }
};

#endif // __T60Filter_h__
