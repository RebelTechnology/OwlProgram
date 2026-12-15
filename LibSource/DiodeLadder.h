#ifndef __DiodeLadder_h__
#define __DiodeLadder_h__

/*
 * The topology, its constants (the stage coupling, the critical feedback of
 * 17, the cutoff-to-stage-rate ratio of sqrt(2) and the 150 Hz feedback
 * highpass) and the resonance law k = 17 r are from Open303's TeeBeeFilter
 * (its TB_303 mode, after mystran and kunn), ported to a zero-delay
 * trapezoidal solver with the tuning derived here:
 *
 *   Copyright (c) 2009 Robin Schmidt (www.rs-met.com)
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a
 *   copy of this software and associated documentation files (the
 *   "Software"), to deal in the Software without restriction, including
 *   without limitation the rights to use, copy, modify, merge, publish,
 *   distribute, sublicense, and/or sell copies of the Software, and to
 *   permit persons to whom the Software is furnished to do so, subject to
 *   the following conditions:
 *
 *   The above copyright notice and this permission notice shall be included
 *   in all copies or substantial portions of the Software.
 *
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
 *   OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 *   MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
 *   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
 *   CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 *   TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
 *   SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 */

#include <stddef.h>
#include "basicmaths.h"
#include "FloatArray.h"

/**
 * The TB-303's four-pole diode ladder lowpass.
 *
 * The analog prototype, at stage rate w (Open303's, after mystran and kunn;
 * Stinchcombe analyses the circuit it models):
 *
 *   x1' = 2 w (u - x1 + x2)
 *   x2' = w (x1 - 2 x2 + x3)
 *   x3' = w (x2 - 2 x3 + x4)
 *   x4' = w (x3 - 2 x4),            y = x4
 *   u = tanh(drive in - k HP(y)),   HP a one-pole highpass at fh
 *
 * Unlike the Moog ladder's buffered stages, each diode stage loads its
 * neighbours, so the stages are coupled both ways. The open loop is
 * L(s) = 2 / (S^4 + 8 S^3 + 20 S^2 + 16 S + 2), S = s / w: unity at DC, four
 * real poles (0.152, 1.235, 2.765 and 3.848 w), hence a slope well under
 * 24 dB/oct for the first octaves above the cutoff. Without the highpass it
 * oscillates at sqrt(2) w, with k = 17. The highpass keeps DC out of the
 * feedback, so the passband stays at unity gain whatever the resonance, and
 * it leads the loop's phase, which raises the oscillation frequency and the
 * k needed for it as the cutoff falls towards fh: below a few hundred Hz
 * the resonance fades, as on the 303.
 *
 * Discretisation: the trapezoidal rule on all four integrators and the
 * highpass at once (a zero-delay-feedback, TPT, solver), which is the
 * bilinear transform of the prototype: at small signal the response is the
 * prototype's, warped, exactly. Each sample solves the stages' tridiagonal
 * system (precomputed Thomas factors) and the feedback loop in closed form
 * with u linear, then applies the tanh (a clamped Pade form) to that
 * solution and updates the states with it: one nonlinearity, not iterated.
 * The states are driven by |u| <= 1 through a stable ladder, so the output
 * is bounded for any input and resonance.
 *
 * Tuning: the cutoff fc is where the loop's phase is -180 degrees, the
 * resonance's frequency and the self-oscillation's, at every fc and fh.
 * The integrators' gain is a = w / (2 fs) = tan(pi fc / fs) / W(q), with
 * q = tan(pi fh / fs) / tan(pi fc / fs) and W(q) the oscillation frequency
 * over w, solving the phase condition
 *
 *   sum_i atan(W / p_i) = pi + atan(q)
 *
 * (p_i the poles above), tabulated over q / (1 + q) in 33 points (within
 * 0.7 cents) and interpolated linearly. The prewarp makes the bilinear
 * transform map the analog resonance onto fc exactly. The resonance is
 * Open303's law, k = 17 r: r = 1 is the onset of oscillation where the
 * highpass is negligible (fc >> fh) and below it elsewhere; the 303 sits
 * just under r = 1; r above 1 self-oscillates (the Devil Fish range), the
 * tanh setting its level. setFeedbackHighpass(0) leaves the highpass out
 * (r = 1 the onset at every cutoff, but the passband then falls as
 * 1 / (1 + k)). The oscillation is on the cutoff within 1 cent up to
 * r = 1.25 and 2 cents at 1.5; harder saturation pulls it further (about
 * 15 cents at r = 2 and 7.7 kHz).
 *
 * Aliasing: the tanh runs at the sample rate, so its harmonics fold when
 * the ladder lets them through. Sines of 0.5 at drive 4 and resonance 0.95
 * alias at -70 dB or less with the cutoff at 1 kHz (up to 3.5 kHz tones);
 * with the cutoff swept to 5 kHz, -54 dB up to 1.76 kHz tones, -49 dB at
 * 2.5 kHz and -42 dB at 3.5 kHz (owl-fx eval rows blk_diodeladder-*).
 *
 * Changes take effect at the next process() call, whose block uses them
 * throughout; process() with a cutoff array updates the coefficients every
 * SUBBLOCK samples from it, for an envelope or audio-rate sweep. The states
 * are the integrators' own, so a coefficient change does not step them.
 *
 * Cost: about 35 floating-point operations a sample, one of them a divide,
 * on a serial chain through the loop; a coefficient update (a tangent, a
 * table lookup, six divides; a second tangent when fh changes) per block
 * after a change, or per SUBBLOCK samples in the modulated form. Memory:
 * the object alone (about 30 floats), allocated by create().
 */
class DiodeLadder {
public:
  static constexpr size_t SUBBLOCK = 8;
  static constexpr float K_CRITICAL = 17.0f;
  static constexpr float MAX_RESONANCE = 2.0f;
  static constexpr float MIN_CUTOFF = 5.0f;    // Hz
  static constexpr float MAX_CUTOFF = 0.49f;   // of fs
  static constexpr float DEFAULT_HIGHPASS = 150.0f;

private:
  static constexpr int TABLE_SIZE = 33;
  // 1 / W(q) at q / (1 + q) = i / 32
  static constexpr float RATIO[TABLE_SIZE] = {
    0.707106781f, 0.690228311f, 0.672803105f, 0.654848017f, 0.636389382f, 0.617464470f,
    0.598122846f, 0.578427479f, 0.558455429f, 0.538297893f, 0.518059414f, 0.497856064f,
    0.477812513f, 0.458058028f, 0.438721598f, 0.419926587f, 0.401785409f, 0.384394824f,
    0.367832341f, 0.352154115f, 0.337394431f, 0.323566692f, 0.310665596f, 0.298670102f,
    0.287546775f, 0.277253123f, 0.267740686f, 0.258957682f, 0.250851169f, 0.243368689f,
    0.236459476f, 0.230075260f, 0.224170765f};

  struct Coefficients {
    // Thomas factors of (I - aA): reciprocal pivots m, back-substitution e
    float a, m1, m2, m3, m4, e1, e2, e3;
    // (I - aA)^-1 [2a 0 0 0]: the stages' response to u
    float w1, w2, w3, w4;
    float hpGain;       // 1 / (1 + tan(pi fh / fs))
    float kh, loopInv;  // k hpGain, 1 / (1 + k hpGain w4)
    float drive;
  };
  // the integrators' trapezoidal states and the highpass's
  struct State {
    float s1, s2, s3, s4, sh;
  };

  float sr;
  float cutoff = 1000, resonance = 0, drive = 1, highpass = DEFAULT_HIGHPASS;
  float gh;  // tan(pi fh / fs)
  Coefficients c;
  State st = {};
  bool dirty = true;

  static float saturate(float x){
    x = x > 3.0f ? 3.0f : (x < -3.0f ? -3.0f : x);
    float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
  }

  void updateHighpass(){
    gh = highpass > 0 ? tanf(M_PI * highpass / sr) : 0.0f;
    c.hpGain = 1.0f / (1.0f + gh);
  }

  void updateCoefficients(float fc){
    fc = fc < MIN_CUTOFF ? MIN_CUTOFF : (fc > MAX_CUTOFF * sr ? MAX_CUTOFF * sr : fc);
    float wc = tanf(M_PI * fc / sr);
    float t = gh / (gh + wc) * (TABLE_SIZE - 1);
    int i = (int)t;
    if(i > TABLE_SIZE - 2)
      i = TABLE_SIZE - 2;
    float frac = t - i;
    float a = wc * (RATIO[i] + frac * (RATIO[i + 1] - RATIO[i]));
    float d = 1.0f + 2.0f * a;
    c.a = a;
    c.m1 = 1.0f / d;
    c.e1 = 2.0f * a * c.m1;
    c.m2 = 1.0f / (d - a * c.e1);
    c.e2 = a * c.m2;
    c.m3 = 1.0f / (d - a * c.e2);
    c.e3 = a * c.m3;
    c.m4 = 1.0f / (d - a * c.e3);
    // Thomas on [2a 0 0 0]
    float d1 = 2.0f * a * c.m1, d2 = a * d1 * c.m2, d3 = a * d2 * c.m3;
    c.w4 = a * d3 * c.m4;
    c.w3 = d3 + c.e3 * c.w4;
    c.w2 = d2 + c.e2 * c.w3;
    c.w1 = d1 + c.e1 * c.w2;
    c.kh = K_CRITICAL * resonance * c.hpGain;
    c.loopInv = 1.0f / (1.0f + c.kh * c.w4);
    c.drive = drive;
  }

  static inline float step(const Coefficients& c, State& s, float in){
    // forward elimination of (I - aA) x = s, then back substitution
    float d1 = s.s1 * c.m1;
    float d2 = (s.s2 + c.a * d1) * c.m2;
    float d3 = (s.s3 + c.a * d2) * c.m3;
    float y0 = (s.s4 + c.a * d3) * c.m4;
    // the loop with u linear, then the nonlinearity on its solution
    float u = saturate((c.drive * in - c.kh * (y0 - s.sh)) * c.loopInv);
    float x4 = y0 + u * c.w4;
    float x30 = d3 + c.e3 * y0;
    float x20 = d2 + c.e2 * x30;
    float x10 = d1 + c.e1 * x20;
    s.s1 = 2.0f * (x10 + u * c.w1) - s.s1;
    s.s2 = 2.0f * (x20 + u * c.w2) - s.s2;
    s.s3 = 2.0f * (x30 + u * c.w3) - s.s3;
    s.s4 = 2.0f * x4 - s.s4;
    // the highpass's lowpass state: lp = y - hp, s = 2 lp - s
    float hp = (x4 - s.sh) * c.hpGain;
    s.sh = 2.0f * (x4 - hp) - s.sh;
    return x4;
  }

  void run(const float* in, float* out, size_t len){
    // locals, so the loop keeps them in registers whatever out aliases
    const Coefficients k = c;
    State s = st;
    for(size_t n = 0; n < len; ++n)
      out[n] = step(k, s, in[n]);
    st = s;
  }

public:
  /** Applies the settings changed since the last call; process() calls it */
  void prepare(){
    if(dirty){
      updateHighpass();
      updateCoefficients(cutoff);
      dirty = false;
    }
  }

  DiodeLadder(float sr) : sr(sr) {
    prepare();
  }

  /** Cutoff in Hz: the resonance's frequency, clamped to [MIN_CUTOFF, MAX_CUTOFF fs] */
  void setCutoff(float hz){
    cutoff = hz;
    dirty = true;
  }

  float getCutoff() const {
    return cutoff;
  }

  /** Resonance r in [0, MAX_RESONANCE]: k = 17 r */
  void setResonance(float r){
    resonance = r < 0 ? 0 : (r > MAX_RESONANCE ? MAX_RESONANCE : r);
    dirty = true;
  }

  float getResonance() const {
    return resonance;
  }

  /** Input gain into the tanh; 1 by default */
  void setDrive(float gain){
    drive = gain;
    dirty = true;
  }

  float getDrive() const {
    return drive;
  }

  /** The feedback highpass's corner in Hz (Open303: 150); 0 leaves it out */
  void setFeedbackHighpass(float hz){
    highpass = hz < 0 ? 0 : (hz > MAX_CUTOFF * sr ? MAX_CUTOFF * sr : hz);
    dirty = true;
  }

  float getFeedbackHighpass() const {
    return highpass;
  }

  void reset(){
    st = State();
  }

  /** One sample, with the settings as of the last prepare() */
  float tick(float in){
    return step(c, st, in);
  }

  void process(const float* in, float* out, size_t len){
    prepare();
    run(in, out, len);
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  /** With the cutoff (Hz) per sample, taken every SUBBLOCK samples; the last
   * one stays set */
  void process(const float* in, float* out, const float* hz, size_t len){
    if(dirty){
      updateHighpass();
      dirty = false;
    }
    for(size_t n = 0; n < len; n += SUBBLOCK){
      updateCoefficients(hz[n]);
      run(in + n, out + n, len - n < SUBBLOCK ? len - n : SUBBLOCK);
    }
    if(len){
      cutoff = hz[((len - 1) / SUBBLOCK) * SUBBLOCK];
    }
  }

  void process(FloatArray input, FloatArray output, FloatArray hz){
    process(input.getData(), output.getData(), hz.getData(),
            min(min(input.getSize(), output.getSize()), hz.getSize()));
  }

  static DiodeLadder* create(float sr){
    return new DiodeLadder(sr);
  }

  static void destroy(DiodeLadder* obj){
    delete obj;
  }
};

#endif // __DiodeLadder_h__
