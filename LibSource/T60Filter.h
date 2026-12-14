#ifndef __T60Filter_h__
#define __T60Filter_h__

#include <string.h>
#include "basicmaths.h"
#include "SignalProcessor.h"
#include "AudioBuffer.h" // BiquadFilter.h uses it without including it
#include "BiquadFilter.h"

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
 * | TwoStageT60Filter     | T60 per octave band, 31.25 Hz-16 kHz | shelf + 10 biquads  | every band within a few percent |
 *
 * The two-stage design (Valimaki, Prawda & Schlecht 2024) is a first-order
 * low shelf that sets the DC and Nyquist gains exactly, followed by an octave
 * graphic EQ, ten peaking biquads (Q 1), fitted to the remaining error at the
 * band centres and the geometric midpoints between them by least squares on
 * an interaction matrix (after Valimaki & Liski 2017, two passes). Over 1000
 * random octave T60 profiles (0.2-20 s, each octave 22% shorter to 10%
 * longer) with delays of 0.01-0.3 s at 48 kHz, the T60 error is within 1.5%
 * at 99% of the bands and within 6% at all (TestPatches/T60FilterTestPatch.hpp);
 * the largest errors come with short T60s on long delays, where the EQ gains
 * reach tens of dB.
 *
 * The one-pole and shelf designs take the lowest and highest octave band
 * targets as their DC and Nyquist targets (as the two-stage prefilter does),
 * so setT60(const float*) is common to all three.
 *
 * Every setter redesigns the filter (closed form for the one-pole and shelf;
 * for the two-stage, about 200 log10f and a 10 x 10 solve) and the
 * coefficients then move linearly, sample by sample, to the new design over
 * the ramp length (default 1024 samples), starting from wherever they are.
 * Direct-form coefficients interpolated linearly stay stable: first- and
 * second-order stability regions are convex. Nothing is allocated outside
 * create().
 *
 * T60 of INFINITY gives unity gain (freeze); target gains are limited to
 * MIN_GAIN_DB. The sample rate must exceed 32 kHz (the 16 kHz band).
 *
 * Memory: about 3 kB per TwoStageT60Filter, mostly the interaction tables;
 * a few words for the others. Any placement.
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
 * One-pole lowpass attenuation filter (Jot 1992):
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
    float t = tanf(float(M_PI) * crossover / sr);
    float g = gl / gh;
    float s = sqrtf(g);
    float norm = 1.0f / (t + s);
    c[0] = gh * (g * t + s) * norm;
    c[1] = gh * (g * t - s) * norm;
    c[2] = -(t - s) * norm;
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
 * Two-stage attenuation filter (Valimaki, Prawda & Schlecht 2024): a
 * first-order low shelf from the lowest and highest band targets, then an
 * octave graphic EQ of ten peaking biquads, Q = 1, at 31.25 Hz-16 kHz,
 * fitted to the residual. The EQ runs through BiquadFilter (CMSIS
 * biquad cascade on ARM) except while the coefficients ramp.
 */
class TwoStageT60Filter : public T60Filter {
public:
  using T60Filter::process;
  static constexpr float Q = 1.0f;
  /** Fit points: the band centres and the geometric midpoints between them */
  static constexpr size_t POINTS = 2 * BANDS - 1;
  static constexpr size_t STAGE = BIQUAD_COEFFICIENTS_PER_STAGE;
  /** Fit passes; more do not converge for large residuals */
  static constexpr size_t PASSES = 2;
private:
  static constexpr float PROTOTYPE_DB = 6.0f;
  float t60s[BANDS];
  float crossover;
  float shelfCur[3], shelfTgt[3], shelfInc[3];
  float shelfState = 0;
  BiquadFilter* geq;
  float geqTgt[BANDS * STAGE], geqInc[BANDS * STAGE];
  float bandGains[BANDS];
  float phis[POINTS];
  float omega2[POINTS * BANDS];  // warped frequency ratios of the fit points to the bands
  float protoDb[POINTS * BANDS]; // prototype interaction, dB per dB of band gain
  float pinv[BANDS * POINTS];    // its least-squares inverse

  static float pointFrequency(size_t i){
    return 31.25f * exp2f(0.5f * i);
  }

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

  void peak(float* c, size_t band, float db) const {
    FilterStage::setPeak(c, float(M_PI) * getBandFrequency(band) / sr, Q, db);
    // a peaking filter has unity gain at DC and Nyquist when b0 + b2 = 1 + a2
    // (b1 = a1); rounded, the lowest bands miss it by ~0.01 dB, so restore
    // it. 1 - b0 and a2 + (1 - b0) are exact in float for b0 near 1.
    c[2] = -c[4] + (1.0f - c[0]);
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

  /** The least-squares gains for residual r over interaction matrix x (POINTS x BANDS) */
  static void leastSquares(const float* x, const float* r, float* gains){
    float ata[BANDS * BANDS];
    for(size_t i = 0; i < BANDS; ++i){
      for(size_t j = 0; j < BANDS; ++j){
        float s = 0;
        for(size_t p = 0; p < POINTS; ++p)
          s += x[p * BANDS + i] * x[p * BANDS + j];
        ata[i * BANDS + j] = s;
      }
      float s = 0;
      for(size_t p = 0; p < POINTS; ++p)
        s += x[p * BANDS + i] * r[p];
      gains[i] = s;
    }
    solve(ata, gains, BANDS, 1);
  }

  void init(){
    for(size_t i = 0; i < POINTS; ++i){
      phis[i] = phi(2.0f * float(M_PI) * pointFrequency(i) / sr);
    }
    const float pv = v2(PROTOTYPE_DB);
    for(size_t i = 0; i < POINTS; ++i){
      for(size_t k = 0; k < BANDS; ++k){
        omega2[i * BANDS + k] = warped(pointFrequency(i), k);
        protoDb[i * BANDS + k] = peakDb(omega2[i * BANDS + k], pv, false) / PROTOTYPE_DB;
      }
    }
    // pinv = (B'B)^-1 B'
    float ata[BANDS * BANDS];
    for(size_t i = 0; i < BANDS; ++i){
      for(size_t j = 0; j < BANDS; ++j){
        float s = 0;
        for(size_t p = 0; p < POINTS; ++p)
          s += protoDb[p * BANDS + i] * protoDb[p * BANDS + j];
        ata[i * BANDS + j] = s;
      }
      for(size_t p = 0; p < POINTS; ++p)
        pinv[i * POINTS + p] = protoDb[p * BANDS + i];
    }
    solve(ata, pinv, BANDS, POINTS);
  }

  void design(bool snap){
    float target[BANDS];
    for(size_t k = 0; k < BANDS; ++k)
      target[k] = gainDb(t60s[k], delay, sr);
    ShelfT60Filter::designShelf(shelfTgt, exp10f(target[0] / 20.0f),
                                exp10f(target[BANDS - 1] / 20.0f), crossover, sr);
    // residual at the fit points; targets are linear in log frequency between bands
    float r[POINTS];
    for(size_t i = 0; i < POINTS; ++i){
      float t = (i & 1) ? 0.5f * (target[i / 2] + target[i / 2 + 1]) : target[i / 2];
      r[i] = t - 20.0f * log10f(firstOrderMagnitude(shelfTgt, phis[i]));
    }
    // first pass: the prototype interaction
    for(size_t k = 0; k < BANDS; ++k){
      float s = 0;
      for(size_t i = 0; i < POINTS; ++i)
        s += pinv[k * POINTS + i] * r[i];
      bandGains[k] = s;
    }
    // later passes: the interaction at the previous pass's gains
    float x[POINTS * BANDS];
    for(size_t pass = 1; pass < PASSES; ++pass){
    for(size_t k = 0; k < BANDS; ++k){
      float g = bandGains[k];
      if(fabsf(g) < 1e-3f){
        for(size_t i = 0; i < POINTS; ++i)
          x[i * BANDS + k] = protoDb[i * BANDS + k];
      }else{
        const float v = v2(g);
        const float scale = 1.0f / g;
        for(size_t i = 0; i < POINTS; ++i)
          x[i * BANDS + k] = peakDb(omega2[i * BANDS + k], v, g < 0) * scale;
      }
    }
    leastSquares(x, r, bandGains);
    }
    for(size_t k = 0; k < BANDS; ++k)
      peak(geqTgt + k * STAGE, k, bandGains[k]);
    if(snap || ramp == 0){
      memcpy(shelfCur, shelfTgt, sizeof(shelfTgt));
      memcpy(geq->getCoefficients().getData(), geqTgt, sizeof(geqTgt));
      remaining = 0;
    }else{
      float scale = 1.0f / ramp;
      const float* cur = geq->getCoefficients().getData();
      for(size_t i = 0; i < BANDS * STAGE; ++i)
        geqInc[i] = (geqTgt[i] - cur[i]) * scale;
      for(size_t i = 0; i < 3; ++i)
        shelfInc[i] = (shelfTgt[i] - shelfCur[i]) * scale;
      remaining = ramp;
    }
  }

  /** The EQ cascade with every coefficient moving by geqInc per sample */
  void rampGeq(float* io, size_t len){
    float* coeffs = geq->getCoefficients().getData();
    float* state = geq->getState().getData();
    for(size_t k = 0; k < BANDS; ++k){
      float* c = coeffs + k * STAGE;
      const float* dc = geqInc + k * STAGE;
      float b0 = c[0], b1 = c[1], b2 = c[2], a1 = c[3], a2 = c[4];
      float d1 = state[2 * k], d2 = state[2 * k + 1];
      for(size_t n = 0; n < len; ++n){
        b0 += dc[0];
        b1 += dc[1];
        b2 += dc[2];
        a1 += dc[3];
        a2 += dc[4];
        float x = io[n];
        float y = b0 * x + d1;
        d1 = b1 * x + a1 * y + d2;
        d2 = b2 * x + a2 * y;
        io[n] = y;
      }
      c[0] = b0; c[1] = b1; c[2] = b2; c[3] = a1; c[4] = a2;
      state[2 * k] = d1;
      state[2 * k + 1] = d2;
    }
  }

public:
  TwoStageT60Filter(float sr, float delay, const float* bands, float crossover, BiquadFilter* geq)
    : T60Filter(sr, delay), crossover(crossover), geq(geq) {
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
  void setCrossover(float hz){
    crossover = hz;
    design(false);
  }
  float getCrossover() const {
    return crossover;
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
  /** Target EQ coefficients, BANDS stages of {b0, b1, b2, -a1, -a2} */
  const float* getEqCoefficients() const {
    return geqTgt;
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
    memset(geq->getState().getData(), 0, BANDS * BIQUAD_STATE_VARIABLES_PER_STAGE * sizeof(float));
  }
  void process(float* input, float* output, size_t len) override {
    size_t n = 0;
    if(remaining > 0){
      n = min(len, remaining);
      firstOrder(input, output, n, shelfCur, shelfInc, shelfState);
      rampGeq(output, n);
      remaining -= n;
      if(remaining == 0){
        memcpy(shelfCur, shelfTgt, sizeof(shelfTgt));
        memcpy(geq->getCoefficients().getData(), geqTgt, sizeof(geqTgt));
      }
    }
    if(n < len){
      firstOrder(input + n, output + n, len - n, shelfCur, NULL, shelfState);
      geq->process(output + n, output + n, len - n);
    }
  }
  static TwoStageT60Filter* create(float sr, float delay, const float* bands,
                                   float crossover = DEFAULT_CROSSOVER){
    ASSERT(sr > 2.0f * getBandFrequency(BANDS - 1), "sample rate too low for the 16 kHz band");
    return new TwoStageT60Filter(sr, delay, bands, crossover, BiquadFilter::create(sr, BANDS));
  }
  static void destroy(TwoStageT60Filter* obj){
    BiquadFilter::destroy(obj->geq);
    delete obj;
  }
};

#endif // __T60Filter_h__
