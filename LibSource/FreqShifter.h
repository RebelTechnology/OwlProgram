#ifndef __FreqShifter_h__
#define __FreqShifter_h__

#include <stddef.h>
#include <stdint.h>
#include "basicmaths.h"
#include "FloatArray.h"
#include "SignalProcessor.h"

/**
 * A Hilbert transformer: two chains of allpass sections whose outputs are
 * 90 degrees apart over nearly the whole band, the real (I) and imaginary
 * (Q) parts of the analytic signal of the input.
 *
 * Each chain is six sections H(z) = (c - z^-2) / (1 - c z^-2), computed as
 * y[n] = c (x[n] + y[n-2]) - x[n-2], and the Q chain has one sample more
 * delay. The twelve coefficients are those of an elliptic polyphase IIR
 * halfband (Valenzuela and Constantinides 1983: two allpass branches in
 * z^2, alternate coefficients to each), rotated by a quarter of the sample
 * rate (z^-2 -> -z^-2), which turns the halfband's two branches from 0 and
 * 180 degrees apart in its pass and stop bands into 90 degrees apart
 * everywhere but near 0 and Nyquist. The transition bandwidth of the
 * halfband, TRANSITION = 20 / 48000 of the rate, sets those edges: from
 * TRANSITION to 0.5 - TRANSITION of the rate (20 Hz to 23.98 kHz at 48 kHz)
 * the phase difference is within 0.11 degrees of 90, so the analytic
 * signal's negative frequencies (the unwanted sideband of a frequency
 * shifter) are at least 60 dB down. The magnitudes are 1 at every
 * frequency: both chains are allpass. The phase of each chain is not
 * linear; its group delay is long near the edges (most at low
 * frequencies), so I is not the input delayed and a dry signal mixed with
 * it comb-filters.
 *
 * Cost: 12 multiplies and 24 adds per sample; 26 floats of state.
 */
class HilbertTransformer {
public:
  static constexpr int SECTIONS = 6;
  static constexpr float TRANSITION = 20.0f / 48000.0f;

  HilbertTransformer(){
    reset();
  }

  void reset(){
    for(int k = 0; k <= SECTIONS; ++k)
      i1[k] = i2[k] = q1[k] = q2[k] = 0;
  }

  /** One sample: re and im, the analytic signal's parts */
  void process(float x, float& re, float& im){
    im = q1[SECTIONS];
    re = chain(I_COEFFICIENTS, i1, i2, x);
    chain(Q_COEFFICIENTS, q1, q2, x);
  }

  /** A block; re or im may be in (in place) */
  void process(const float* in, float* re, float* im, size_t len){
    for(size_t n = 0; n < len; ++n){
      float r, q;
      process(in[n], r, q);
      re[n] = r;
      im[n] = q;
    }
  }
  void process(FloatArray in, FloatArray re, FloatArray im){
    size_t len = min(in.getSize(), min(re.getSize(), im.getSize()));
    process(in.getData(), re.getData(), im.getData(), len);
  }

  static HilbertTransformer* create(){
    return new HilbertTransformer();
  }
  static void destroy(HilbertTransformer* obj){
    delete obj;
  }

private:
  // from the halfband's coefficients (ascending, owl-fx
  // eval/checks/blk_freqshifter/hilbert_design.py) alternately: I takes the
  // first, third, ..., Q the second, fourth, ...
  static constexpr float I_COEFFICIENTS[SECTIONS] = {
    0.096349637f, 0.555920010f, 0.850850378f, 0.956310226f, 0.987831263f, 0.997074985f};
  static constexpr float Q_COEFFICIENTS[SECTIONS] = {
    0.320635992f, 0.735373663f, 0.918557095f, 0.976817236f, 0.993766588f, 0.999145269f};

  // the last two values of the signal into each section and out of the last
  float i1[SECTIONS + 1], i2[SECTIONS + 1];
  float q1[SECTIONS + 1], q2[SECTIONS + 1];

  // a section's input history is the previous section's output history
  static inline float chain(const float* c, float* d1, float* d2, float x){
    for(int k = 0; k < SECTIONS; ++k){
      float y = c[k] * (x + d2[k + 1]) - d2[k];
      d2[k] = d1[k];
      d1[k] = x;
      x = y;
    }
    d2[SECTIONS] = d1[SECTIONS];
    d1[SECTIONS] = x;
    return x;
  }
};

/**
 * A frequency shifter (single-sideband modulation, as in the Bode shifter;
 * Reid, Synth Secrets 33, for a bass drum's inharmonic partials): every
 * partial of the input moves by the same number of Hz, so harmonic sounds
 * turn inharmonic. With a HilbertTransformer's analytic signal I + jQ and
 * a quadrature oscillator at the shift f,
 *
 *   up   = I cos(2 pi f t) - Q sin(2 pi f t)    every partial at p + f
 *   down = I cos(2 pi f t) + Q sin(2 pi f t)    every partial at p - f
 *
 * and BOTH, their mean, I cos(2 pi f t): ring modulation by the
 * oscillator, both sidebands at half level. A negative shift swaps up and
 * down. Partials shifted below 0 Hz come back reflected (p - f < 0 sounds
 * at f - p), and partials shifted past Nyquist alias: neither is filtered.
 * In the Hilbert transformer's band (HilbertTransformer::TRANSITION to 0.5
 * - TRANSITION of the rate, 20 Hz to 23.98 kHz at 48 kHz) the other
 * sideband is at least 60 dB down; the shifted partials keep their level.
 *
 * The oscillator is a 32-bit phase accumulator. Its increment is the shift
 * times 2^32 / rate, in float, so the shift is within 1.2e-7 of its
 * setting (60 uHz at 500 Hz), and the phase never drifts from it. Its
 * cosine and sine come from odd and even polynomials (to t^9 and t^10) on
 * a quarter turn, within 2e-7 of sinf and cosf. A shift changed between
 * blocks keeps the oscillator's phase, so there is no click; with a shift
 * per sample (processWithShift()) it follows any modulation, through zero.
 * The shift is clamped to under half the rate.
 *
 * Feedback adds the output, one sample later and scaled by the feedback
 * (clamped to +-MAX_FEEDBACK), to the input: each pass shifts the sound
 * again, a barber-pole sweep of partials (the Shepard-flanger effect of
 * shifters with feedback). The output fed back is the mode's: up, down or
 * their mean. In the Hilbert transformer's band the shifter keeps power,
 * but near 0 Hz and Nyquist I and Q are in phase, not 90 degrees apart,
 * and up or down can reach sqrt(2) times the input's level (the energy of
 * I cos - Q sin is at most that of I and Q together, twice the input's).
 * MAX_FEEDBACK keeps the loop gain under 1 for any input and shift, so the
 * loop is stable; at 0.95, noise grows without bound.
 *
 * Cost per sample: the Hilbert transformer's 12 multiplies, the
 * oscillator's polynomial (about 12 multiply-adds and a quadrant select)
 * and 4 multiplies to modulate. On the host (x86-64, -O3, block 32;
 * Tools/bench/FreqShifterBench.cpp) about 13 ns a sample, up and down
 * both or a shift per sample, against 10 for the Hilbert transformer alone
 * and 7 for a ring modulator calling sinf and cosf; with feedback 21, each
 * sample waiting for the one before. No allocation and no transcendental
 * functions anywhere; any memory placement.
 */
class FreqShifter : public SignalProcessor {
public:
  enum Mode {
    UP,
    DOWN,
    BOTH
  };
  // under 1 / sqrt(2)
  static constexpr float MAX_FEEDBACK = 0.7f;

  FreqShifter(float sr = 48000) : sr(sr), shift(0), feedback(0), mode(UP),
    phase(0), increment(0), last(0) {
    setSampleRate(sr);
  }

  void setSampleRate(float rate){
    sr = rate;
    toIncrement = 4294967296.0f / sr;
    setShift(shift);
  }
  float getSampleRate() const {
    return sr;
  }

  /** The shift in Hz, negative for down; clamped to under half the rate */
  void setShift(float hz){
    shift = clampShift(hz);
    increment = (int32_t)(shift * toIncrement);
  }
  float getShift() const {
    return shift;
  }

  /** The output of process(in, out) and of process(x), and the one fed back */
  void setMode(Mode m){
    mode = m;
  }
  Mode getMode() const {
    return mode;
  }

  /** The output scaled and added to the input, clamped to +-MAX_FEEDBACK */
  void setFeedback(float amount){
    feedback = clamp(amount, -MAX_FEEDBACK, MAX_FEEDBACK);
  }
  float getFeedback() const {
    return feedback;
  }

  /** The oscillator's phase, in turns [0, 1) */
  void setPhase(float turns){
    turns -= floorf(turns);
    // a tiny negative turns rounds up to 1; and no 64-bit conversion, whose
    // libgcc helper computes in double
    phase = turns < 1.0f ? (uint32_t)(turns * 4294967296.0f) : 0;
  }
  float getPhase() const {
    return (float)phase * (1.0f / 4294967296.0f);
  }

  /** Clear the Hilbert transformer, the feedback and the phase */
  void reset(){
    hilbert.reset();
    phase = 0;
    last = 0;
  }

  /** One sample of the oscillator: its cosine and sine at the present phase */
  static inline void quadrature(uint32_t ph, float& c, float& s){
    // the nearest quarter turn q and the signed rest of the phase from it
    uint32_t q = (ph + (1u << 29)) >> 30;
    float t = (float)(int32_t)(ph - (q << 30)) * 1.46291808e-9f;
    float t2 = t * t;
    float sn = t * (1.0f + t2 * (-1.66666667e-1f + t2 * (8.33333333e-3f
      + t2 * (-1.98412698e-4f + t2 * 2.75573192e-6f))));
    float cs = 1.0f + t2 * (-0.5f + t2 * (4.16666667e-2f + t2 * (-1.38888889e-3f
      + t2 * (2.48015873e-5f + t2 * -2.75573192e-7f))));
    bool odd = q & 1;
    float x = odd ? -sn : cs;
    float y = odd ? cs : sn;
    bool neg = q & 2;
    c = neg ? -x : x;
    s = neg ? -y : y;
  }

  /** One sample in; up and down both out */
  void process(float x, float& up, float& down){
    last = modulate(x + feedback * last, up, down);
  }

  /** One sample in, the mode's output out */
  float process(float x) override {
    float up, down;
    process(x, up, down);
    return last;
  }

  // Without feedback the blocks skip the add of feedback * last, which
  // would make each sample wait for the one before (twice the time on the
  // host).

  /** A block, the mode's output; out may be in */
  void process(const float* in, float* out, size_t len){
    if(feedback == 0.0f){
      float u, d;
      for(size_t n = 0; n < len; ++n)
        out[n] = modulate(in[n], u, d);
      last = len ? out[len - 1] : last;
    }else{
      for(size_t n = 0; n < len; ++n)
        out[n] = process(in[n]);
    }
  }
  void process(FloatArray in, FloatArray out) override {
    process(in.getData(), out.getData(), min(in.getSize(), out.getSize()));
  }

  /** A block, up and down both; either may be in */
  void process(const float* in, float* up, float* down, size_t len){
    if(feedback == 0.0f){
      for(size_t n = 0; n < len; ++n){
        float u, d;
        last = modulate(in[n], u, d);
        up[n] = u;
        down[n] = d;
      }
    }else{
      for(size_t n = 0; n < len; ++n){
        float u, d;
        process(in[n], u, d);
        up[n] = u;
        down[n] = d;
      }
    }
  }
  void process(FloatArray in, FloatArray up, FloatArray down){
    size_t len = min(in.getSize(), min(up.getSize(), down.getSize()));
    process(in.getData(), up.getData(), down.getData(), len);
  }

  /**
   * A block with a shift per sample, in Hz (each clamped as setShift());
   * the mode's output; out may be in. getShift() keeps the setting and the
   * next block without an array runs at it.
   */
  void processWithShift(const float* in, float* out, const float* shiftHz, size_t len){
    int32_t inc = increment;
    bool fb = feedback != 0.0f;
    for(size_t n = 0; n < len; ++n){
      increment = (int32_t)(clampShift(shiftHz[n]) * toIncrement);
      float u, d;
      out[n] = fb ? process(in[n]) : (last = modulate(in[n], u, d));
    }
    increment = inc;
  }
  void processWithShift(FloatArray in, FloatArray out, FloatArray shiftHz){
    size_t len = min(in.getSize(), min(out.getSize(), shiftHz.getSize()));
    processWithShift(in.getData(), out.getData(), shiftHz.getData(), len);
  }

  HilbertTransformer& getHilbertTransformer(){
    return hilbert;
  }

  static FreqShifter* create(float sr){
    return new FreqShifter(sr);
  }
  static void destroy(FreqShifter* obj){
    delete obj;
  }

private:
  HilbertTransformer hilbert;
  float sr, toIncrement;
  float shift, feedback;
  Mode mode;
  uint32_t phase;
  int32_t increment;
  float last;

  // one sample without feedback: up and down, and the mode's output
  inline float modulate(float x, float& up, float& down){
    float re, im, c, s;
    hilbert.process(x, re, im);
    quadrature(phase, c, s);
    phase += (uint32_t)increment;
    float a = re * c;
    float b = im * s;
    up = a - b;
    down = a + b;
    return mode == UP ? up : mode == DOWN ? down : a;
  }

  // under half the rate, so the increment fits in an int32_t
  float clampShift(float hz) const {
    float most = 0.4999f * sr;
    return clamp(hz, -most, most);
  }
};

#endif // __FreqShifter_h__
