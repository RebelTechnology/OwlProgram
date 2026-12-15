#ifndef __Korg35_h__
#define __Korg35_h__

#include "basicmaths.h"
#include "SignalProcessor.h"

/**
 * The Korg35 (early MS-10/MS-20) 2-pole filter, low-pass or high-pass,
 * zero-delay feedback: three TPT (trapezoidal) one-pole stages, all tuned
 * to the cutoff, with feedback k = 2 r through a saturation, the resonance
 * r self-oscillating from 1.
 *
 *   LOWPASS:  y = LP2(LP1(x) + sat(k HP3(y)))
 *   HIGHPASS: y = HP2(HP1(x) + sat(k LP3(y)))
 *
 * With the saturation linear, LP HP = s / (1 + s)^2 gives the analog
 * prototypes
 *
 *   LOWPASS:  H(s) = 1 / (s^2 + (2 - k) s + 1)
 *   HIGHPASS: H(s) = s^2 / (s^2 + (2 - k) s + 1)
 *
 * a 2-pole of quality Q = 1 / (2 - k), DC (or Nyquist) gain 1 and peak
 * gain about Q. The cutoff is prewarped, g = tan(pi fc / fs), so the small
 * signal response is H mapped by the bilinear transform at fc, exactly,
 * and the loop (LP HP turns 0 degrees at fc) self-oscillates at fc
 * (TPT one-poles after Zavalishin, The Art of VA Filter Design; the
 * Korg35 as a Sallen-Key 2-pole with a nonlinear feedback path, after
 * Pirkle's Korg35 application notes, ideas only).
 *
 * The nonlinearity is in the feedback path only: at r = 0 the filter is
 * linear at any level, small signals see the linear filter at any r,
 * resonance adds distortion, and the saturation
 * holds self-oscillation at a level set by r and the drive (the feedback
 * bounded by 1 / drive). sat(v) = tanh(d v) / d at drive d, tanh by the
 * [3/2] Pade approximant v (27 + v^2) / (27 + 9 v^2), clamped at |v| = 3
 * (within 0.024 of tanh). Self-oscillating, the filter's own harmonics
 * round the loop (its bandpass LP HP passes the third at 0.3) pull the
 * pitch flat as r drives it harder into the saturation: at low cutoffs
 * 1 cent at r = 1.05, 4 at 1.1, 14 at 1.2, 61 at 1.5, whatever the drive
 * (which only scales the level); less towards fs / 4.
 *
 * The loop is solved for the saturated feedback v = sat(P v + Q)
 * (P = k G (1 - G) < 1, G = g / (1 + g), Q from the input and the states)
 * by NEWTON_STEPS Newton steps, one division each, from the linear
 * solution Q / (1 - P), with 1 / (1 - P) taken once a block at the set
 * cutoff and resonance. v - sat(P v + Q) is monotonic and convex on the
 * root's side of that start, so the steps close in on the root without
 * overshoot; while a ramp or a cutoff per sample moves P the start is
 * only near the linear solution, which the first step reaches for small
 * signals (where sat is linear) and the second refines. Against a loop
 * solved to convergence: 2e-4 of the peak at 15 kHz and r = 1.2 under
 * loud noise, 3e-6 at 300 Hz.
 *
 * Cutoff and resonance set by setCutoff() and setResonance() are reached
 * by a linear ramp (of the stage coefficient and k) over the next block,
 * so one update per block makes no zipper; process(in, out, cutoff, len)
 * takes a cutoff per sample instead, for audio-rate modulation, with tan
 * by the [5/4] Lambert continued fraction (one more division a sample:
 * three in all, two otherwise).
 * The cutoff is held to 5 Hz..0.45 fs.
 *
 * Single precision, nothing allocated outside create(). Host cost:
 * Tools/bench/Korg35Bench.cpp.
 */
class Korg35 : public SignalProcessor {
public:
  enum Mode {
    LOWPASS,
    HIGHPASS
  };
  static constexpr float MIN_CUTOFF = 5.0f;
  static constexpr float MAX_CUTOFF_RATIO = 0.45f;
  static constexpr float MAX_RESONANCE = 1.5f;
  static constexpr float SAT_LIMIT = 3.0f;
  static constexpr int NEWTON_STEPS = 2;

  Korg35(float sr = 48000): sr(sr) {
    setCutoff(1000);
    setResonance(0);
    reset();
  }

  void setSampleRate(float value){
    sr = value;
    setCutoff(fc);
  }
  float getSampleRate() const {
    return sr;
  }

  /** The cutoff in Hz, reached over the next block */
  void setCutoff(float hz){
    fc = min(max(hz, MIN_CUTOFF), MAX_CUTOFF_RATIO * sr);
    float g = tanf((float)M_PI * fc / sr);
    GTarget = g / (1.0f + g);
  }
  float getCutoff() const {
    return fc;
  }

  /** Resonance 0..1.5: feedback k = 2 r, Q = 1 / (2 - k), self-oscillation from 1 */
  void setResonance(float r){
    res = min(max(r, 0.0f), MAX_RESONANCE);
    kTarget = 2.0f * res;
  }
  float getResonance() const {
    return res;
  }

  /** Gain into the feedback saturation, at least 0.01; the feedback is scaled back */
  void setDrive(float d){
    drive = max(d, 0.01f);
    invDrive = 1.0f / drive;
  }
  float getDrive() const {
    return drive;
  }

  void setMode(Mode m){
    if(m != mode){
      mode = m;
      reset();
    }
  }
  Mode getMode() const {
    return mode;
  }

  /** Clear the state and jump to the set cutoff and resonance */
  void reset(){
    s1 = s2 = s3 = 0;
    settle();
  }

  float process(float x){
    return mode == HIGHPASS ? step<true>(x, G, k) : step<false>(x, G, k);
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  /** A block, ramping cutoff and resonance to their set values */
  void process(const float* input, float* output, size_t len){
    if(mode == HIGHPASS)
      processBlock<true>(input, output, len);
    else
      processBlock<false>(input, output, len);
  }

  /**
   * A block with a cutoff in Hz per sample (audio-rate modulation); the
   * resonance ramps as in process(). The last sample's cutoff becomes the
   * set one.
   */
  void process(const float* input, float* output, const float* cutoff, size_t len){
    if(mode == HIGHPASS)
      processModulated<true>(input, output, cutoff, len);
    else
      processModulated<false>(input, output, cutoff, len);
  }

  /** tanh(x) by the [3/2] Pade approximant, clamped to +-1 from |x| = 3 */
  static float saturate(float x){
    x = min(max(x, -SAT_LIMIT), SAT_LIMIT);
    float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
  }

  /** tan(x) by the [5/4] Lambert continued fraction, 0 <= x < pi / 2 */
  static float tanApprox(float x){
    float p, q;
    tanFraction(x, p, q);
    return p / q;
  }

  static Korg35* create(float sr){
    return new Korg35(sr);
  }
  static void destroy(Korg35* obj){
    delete obj;
  }

private:
  float sr;
  float fc, res;
  float drive = 1, invDrive = 1;
  Mode mode = LOWPASS;
  float G, GTarget, k, kTarget;
  // 1 / (1 - P) at G and k: the linear solution's gain
  float linear;
  float s1, s2, s3;

  void settle(){
    G = GTarget;
    k = kTarget;
    linear = 1.0f / (1.0f - k * G * (1.0f - G));
  }

  /** tan(x) = p / q */
  static void tanFraction(float x, float& p, float& q){
    float x2 = x * x;
    p = x * (945.0f + x2 * (-105.0f + x2));
    q = 945.0f + x2 * (-420.0f + 15.0f * x2);
  }

  template<bool HP>
  void processBlock(const float* input, float* output, size_t len){
    if(len == 0)
      return;
    float dG = (GTarget - G) / len, dk = (kTarget - k) / len;
    float GG = G, kk = k;
    for(size_t i = 0; i < len; ++i){
      GG += dG;
      kk += dk;
      output[i] = step<HP>(input[i], GG, kk);
    }
    settle();
  }

  template<bool HP>
  void processModulated(const float* input, float* output, const float* cutoff, size_t len){
    if(len == 0)
      return;
    float dk = (kTarget - k) / len, kk = k;
    float w = (float)M_PI / sr, lo = MIN_CUTOFF, hi = MAX_CUTOFF_RATIO * sr;
    float p, q;
    for(size_t i = 0; i < len; ++i){
      tanFraction(w * min(max(cutoff[i], lo), hi), p, q);
      kk += dk;
      output[i] = step<HP>(input[i], p / (p + q), kk);
    }
    setCutoff(cutoff[len - 1]);
    settle();
  }

  /**
   * One sample. A TPT one-pole with state s gives lp = G x + a s and
   * hp = a (x - s), a = 1 - G, and its state becomes 2 lp - s. The
   * stage in the loop and the feedback stage are linear, y = A u + B and
   * f = C y + E, so with u = in1 + v, v = sat(k f) is the root of
   * v = sat(P v + Q), P = k A C, Q = k (C (A in1 + B) + E).
   */
  template<bool HP>
  float step(float x, float GG, float kk){
    float a = 1.0f - GG;
    float in1, A, B, C, E;
    if(HP){
      in1 = a * (x - s1);
      A = a;
      B = -a * s2;
      C = GG;
      E = a * s3;
    }else{
      in1 = GG * x + a * s1;
      A = GG;
      B = a * s2;
      C = a;
      E = -a * s3;
    }
    float P = kk * A * C;
    float Q = kk * (C * (A * in1 + B) + E);
    float v = Q * linear;
    for(int n = 0; n < NEWTON_STEPS; ++n){
      // z = drive (P v + Q); with h = 3 + z^2, sat = z (27 + z^2) / (9 h drive)
      // and its slope (9 - z^2)^2 / (9 h^2)
      float z = drive * (P * v + Q);
      if(fabsf(z) >= SAT_LIMIT){
        v = copysignf(invDrive, z);
      }else{
        float z2 = z * z, h = 3.0f + z2, m = 9.0f - z2;
        float h9 = 9.0f * h * h;
        v -= (h9 * v - h * z * (27.0f + z2) * invDrive) / (h9 - P * m * m);
      }
    }
    float u = in1 + v;
    float y = A * u + B;
    // the states: each stage's lowpass output, lp = G in + a s
    float lp1 = HP ? x - in1 : in1;
    float lp2 = HP ? u - y : y;
    float lp3 = GG * y + a * s3;
    s1 = 2.0f * lp1 - s1;
    s2 = 2.0f * lp2 - s2;
    s3 = 2.0f * lp3 - s3;
    return y;
  }
};

#endif // __Korg35_h__
