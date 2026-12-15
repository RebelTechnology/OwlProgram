#ifndef __ZdfLadder_h__
#define __ZdfLadder_h__

#include "basicmaths.h"
#include "SignalProcessor.h"

/**
 * A 4-pole transistor-ladder lowpass, zero-delay feedback: four TPT
 * (trapezoidal) one-pole stages in a loop with feedback k = 4 r, the
 * resonance r self-oscillating from 1. The analog prototype is
 *
 *   H(s) = 1 / ((1 + s / wc)^4 + k)
 *
 * with the cutoff prewarped, g = tan(pi fc / fs), so the linear filter's
 * response is H mapped by the bilinear transform at fc, exactly, and it
 * self-oscillates at fc (each stage turns 45 degrees there). The loop is
 * solved for the summing node u in closed form each sample (Zavalishin,
 * The Art of VA Filter Design, ch. 5): with G = g / (1 + g) and the states
 * s_i, the last stage's output is y4 = G^4 u + S, S = sum G^(4-i) s_i /
 * (1 + g), so u = (x - k S) / (1 + k G^4).
 *
 * Two modes:
 *
 * - STANDARD (one nonlinearity): the input pair's saturation, sat(u),
 *   applied to the solved u before the linear stages (a Huovilainen-style
 *   ladder with the stage nonlinearities left out). Small signals see the
 *   exact linear filter; the saturation bounds the summing node by
 *   1 / drive (the output too, but for the overshoot of stages tuned above
 *   fs / 4, where the TPT pole turns negative: 1.7 / drive at 0.45 fs)
 *   and holds self-oscillation at a level set by r and the drive. Pitch is
 *   exact at any level: the stages are linear.
 * - HQ: the circuit model of D'Angelo and Valimaki (2013), the Moog ladder
 *   with a saturating input pair and a saturating transistor pair in every
 *   stage, dy_i/dt = wc (tanh(y_(i-1)) - tanh(y_i)), y_0 = x - k y4 (five
 *   nonlinearities). Discretised by TPT with each tanh(v) written v T(v),
 *   T = tanh(v) / v taken at the node's value linearly predicted from the
 *   two previous samples (Voipio's cheap zero-delay method, with the
 *   prediction in place of the previous value), which leaves a linear loop
 *   to solve in closed form; small signals again see the exact linear
 *   filter. Each stage's own saturation lowers its effective cutoff as the
 *   level rises (self-oscillating at 1 kHz and r = 1.1, 35 cents flat),
 *   so by default a tuning compensation divides each stage's g by its
 *   describing-function gain, <T y^2> / <y^2> smoothed over about 50 ms
 *   (setTracking(false) leaves the bare model). Self-oscillation pitch
 *   over 8 octaves (20..5120 Hz) is then within 0.5 cents up to 2.5 kHz
 *   and 4.4 cents at 5 kHz at r = 1.05; within 2.5 cents up to 2.5 kHz
 *   and 8.8 at 5 kHz at r = 1.1, where the prediction's error grows. At DC
 *   the stages pass the level through, so a loud slow input is not
 *   bounded by the drive as in STANDARD.
 *
 * The saturation is sat(v) = tanh(d v) / d at drive d, tanh by the [3/2]
 * Pade approximant v (27 + v^2) / (27 + 9 v^2), clamped at |v| = 3, where it
 * meets +-1 with zero slope (within 0.024 of tanh).
 *
 * Resonance compensation c (0..1) feeds c k x into the summing node with
 * the input, u = (1 + c k) x - k y4: the DC gain 1 / (1 + k) of the
 * uncompensated ladder (-14 dB at r = 1) becomes (1 + c k) / (1 + k), 0 dB
 * at c = 1, so the passband holds its level as the resonance rises. Being
 * ahead of the input pair, it drives the saturation harder too.
 *
 * Oversampling: both modes' nonlinearities run at the sample rate, so
 * their harmonics fold where the ladder lets them through (a resonant saw
 * at 55..880 Hz into a 1 kHz cutoff, resonance 0.9, drive 1: -50 dB in
 * STANDARD, -39 in HQ). setOversampling(true) runs either mode at twice
 * the sample rate, the cutoff prewarped at the doubled rate, between two
 * polyphase IIR halfbands (elliptic, after Valenzuela and Constantinides:
 * two allpass branches of three first-order sections each, flat to
 * 20.2 kHz at 48 kHz, 74.5 dB down from 27.8 kHz). The halfbands' phase is
 * not linear, and their passband edge rounds the response above 20 kHz;
 * below it the small-signal response is the bilinear map at the doubled
 * rate. The saw above then aliases at -69.5 dB in STANDARD and -66.8 in
 * HQ; the cost is 2.3 and 2.6 times the 1x mode's on the host bench.
 * Off by default.
 *
 * Cutoff and resonance set by setCutoff() and setResonance() are reached
 * by a linear ramp (of the stage coefficient and k) over the next block,
 * so one update per block makes no zipper; process(in, out, cutoff, len)
 * takes a cutoff per sample instead, for audio-rate modulation, with tan
 * by the [5/4] Lambert continued fraction (within 2.5e-5 relative up to
 * 0.45 fs, a twentieth of a cent of pitch). The cutoff is held to
 * 5 Hz..0.45 fs.
 *
 * Single precision, nothing allocated outside create(). Divisions a
 * sample: STANDARD 1 (the solve and the saturation share one), HQ 3 (the
 * stage denominators and the T factors each inverted together); one more
 * with a cutoff per sample; oversampled, twice these and twelve allpass
 * sections. Host cost: Tools/bench/ZdfLadderBench.cpp.
 */
class ZdfLadder : public SignalProcessor {
public:
  enum Mode {
    STANDARD,
    HQ
  };
  static constexpr float MIN_CUTOFF = 5.0f;
  static constexpr float MAX_CUTOFF_RATIO = 0.45f;
  static constexpr float MAX_RESONANCE = 1.5f;
  static constexpr float SAT_LIMIT = 3.0f;
  /** HQ tracking: smoothing per sample (about 50 ms; halved oversampled), update interval */
  static constexpr float TRACK_RATE = 4e-4f;
  static constexpr int TRACK_INTERVAL = 16;
  static constexpr float TRACK_FLOOR = 1e-12f;
  static constexpr float MAX_TUNE = 4.0f;

  ZdfLadder(float sr = 48000): sr(sr), rate(sr) {
    setCutoff(1000);
    setResonance(0);
    reset();
  }

  void setSampleRate(float value){
    sr = value;
    rate = oversampled ? 2 * sr : sr;
    setCutoff(fc);
  }
  float getSampleRate() const {
    return sr;
  }

  /** The cutoff in Hz, reached over the next block */
  void setCutoff(float hz){
    fc = clampCutoff(hz);
    gTarget = tanf((float)M_PI * fc / rate);
    GTarget = gTarget / (1.0f + gTarget);
  }
  float getCutoff() const {
    return fc;
  }

  /** Resonance 0..1.5: feedback k = 4 r, self-oscillation from 1 */
  void setResonance(float r){
    res = min(max(r, 0.0f), MAX_RESONANCE);
    kTarget = 4.0f * res;
  }
  float getResonance() const {
    return res;
  }

  /** Passband gain compensation, 0 (none, a Moog's) to 1 (0 dB at DC) */
  void setCompensation(float c){
    comp = min(max(c, 0.0f), 1.0f);
  }
  float getCompensation() const {
    return comp;
  }

  /** Gain into the saturation, at least 0.01; the output is scaled back */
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

  /** Either mode at twice the sample rate, between halfbands; clears the state */
  void setOversampling(bool on){
    if(on != oversampled){
      oversampled = on;
      rate = on ? 2 * sr : sr;
      trackRate = on ? 0.5f * TRACK_RATE : TRACK_RATE;
      setCutoff(fc);
      reset();
    }
  }
  bool getOversampling() const {
    return oversampled;
  }

  /** HQ's tuning compensation, on by default; off is the bare circuit model */
  void setTracking(bool on){
    tracking = on;
    if(!on)
      for(int i = 0; i < 4; ++i)
        tune[i] = 1;
  }
  bool getTracking() const {
    return tracking;
  }

  /** Clear the state and jump to the set cutoff and resonance */
  void reset(){
    for(int i = 0; i < 4; ++i){
      s[i] = 0;
      power[i] = conductance[i] = 0;
      tune[i] = 1;
    }
    for(int i = 0; i < 5; ++i){
      t[i] = 1;
      v[i] = 0;
    }
    trackCount = 0;
    ov = Oversampler();
    g = gTarget;
    G = GTarget;
    k = kTarget;
  }

  float process(float x){
    if(mode == HQ)
      return oversampled ? tick<true, true>(x, g, k) : tick<false, true>(x, g, k);
    return oversampled ? tick<true, false>(x, G, k) : tick<false, false>(x, G, k);
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  /** A block, ramping cutoff and resonance to their set values */
  void process(const float* input, float* output, size_t len){
    if(len == 0)
      return;
    if(mode == HQ)
      oversampled ? ramped<true, true>(input, output, len) : ramped<false, true>(input, output, len);
    else
      oversampled ? ramped<true, false>(input, output, len) : ramped<false, false>(input, output, len);
    g = gTarget;
    G = GTarget;
    k = kTarget;
  }

  /**
   * A block with a cutoff in Hz per sample (audio-rate modulation); the
   * resonance ramps as in process(). The last sample's cutoff becomes the
   * set one.
   */
  void process(const float* input, float* output, const float* cutoff, size_t len){
    if(len == 0)
      return;
    if(mode == HQ)
      oversampled ? modulated<true, true>(input, output, cutoff, len)
                  : modulated<false, true>(input, output, cutoff, len);
    else
      oversampled ? modulated<true, false>(input, output, cutoff, len)
                  : modulated<false, false>(input, output, cutoff, len);
    setCutoff(cutoff[len - 1]);
    g = gTarget;
    G = GTarget;
    k = kTarget;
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

  static ZdfLadder* create(float sr){
    return new ZdfLadder(sr);
  }
  static void destroy(ZdfLadder* obj){
    delete obj;
  }

private:
  // the halfband's allpass coefficients, its even and odd branches (an
  // elliptic polyphase IIR halfband: 6 coefficients, transition 0.04 of the
  // doubled rate, 74.5 dB stopband)
  static constexpr int HB_SECTIONS = 3;
  static constexpr float HB_EVEN[HB_SECTIONS] = {0.068204076f, 0.448676236f, 0.799997564f};
  static constexpr float HB_ODD[HB_SECTIONS] = {0.240270358f, 0.641122367f, 0.934482236f};
  // a chain of first-order allpasses (c + z^-1) / (1 + c z^-1) at the base
  // rate: z[0] the chain's last input, z[i + 1] section i's last output
  struct Allpasses {
    float z[HB_SECTIONS + 1];
  };
  // the polyphase branches, up and down, and the decimator's held odd sample
  struct Oversampler {
    Allpasses upEven, upOdd, downEven, downOdd;
    float odd;
  };

  float sr;
  float rate; // the stages': sr, or 2 sr oversampled
  float fc, res;
  float comp = 0;
  float drive = 1, invDrive = 1;
  Mode mode = STANDARD;
  float g, gTarget, G, GTarget, k, kTarget;
  float s[4];
  // HQ: T factors, node values, tracking
  float t[5];
  float v[5];
  bool tracking = true;
  float trackRate = TRACK_RATE;
  int trackCount = 0;
  bool oversampled = false;
  Oversampler ov = {};
  float power[4], conductance[4], tune[4];

  static inline float allpass(const float* c, Allpasses& a, float in){
    for(int i = 0; i < HB_SECTIONS; ++i){
      float out = c[i] * (in - a.z[i + 1]) + a.z[i];
      a.z[i] = in;
      in = out;
    }
    a.z[HB_SECTIONS] = in;
    return in;
  }

  /**
   * One base-rate sample; c is g in HQ and G in STANDARD. Oversampled, the
   * halfband interpolates the even and odd phases, the ladder runs on both
   * with the same coefficients, the halfband decimates.
   */
  template<bool OS, bool HQM>
  inline float tick(float x, float c, float kk){
    if(!OS)
      return HQM ? stepHq(x, c, kk) : stepStandard(x, c, kk);
    float even = tick<false, HQM>(allpass(HB_EVEN, ov.upEven, x), c, kk);
    float odd = tick<false, HQM>(allpass(HB_ODD, ov.upOdd, x), c, kk);
    float out = 0.5f * (allpass(HB_EVEN, ov.downEven, even) + allpass(HB_ODD, ov.downOdd, ov.odd));
    ov.odd = odd;
    return out;
  }

  template<bool OS, bool HQM>
  void ramped(const float* input, float* output, size_t len){
    float c = HQM ? g : G, cTarget = HQM ? gTarget : GTarget;
    float dc = (cTarget - c) / len, dk = (kTarget - k) / len, kk = k;
    for(size_t i = 0; i < len; ++i){
      c += dc;
      kk += dk;
      output[i] = tick<OS, HQM>(input[i], c, kk);
    }
  }

  template<bool OS, bool HQM>
  void modulated(const float* input, float* output, const float* cutoff, size_t len){
    float dk = (kTarget - k) / len, kk = k;
    float w = (float)M_PI / rate, lo = MIN_CUTOFF, hi = MAX_CUTOFF_RATIO * sr;
    float p, q;
    for(size_t i = 0; i < len; ++i){
      tanFraction(w * min(max(cutoff[i], lo), hi), p, q);
      kk += dk;
      output[i] = tick<OS, HQM>(input[i], HQM ? p / q : p / (p + q), kk);
    }
  }

  float clampCutoff(float hz) const {
    return min(max(hz, MIN_CUTOFF), MAX_CUTOFF_RATIO * sr);
  }

  /** tan(x) = p / q */
  static void tanFraction(float x, float& p, float& q){
    float x2 = x * x;
    p = x * (945.0f + x2 * (-105.0f + x2));
    q = 945.0f + x2 * (-420.0f + 15.0f * x2);
  }

  /** out[i] = 1 / in[i] for N positive values, with one division; out may be in */
  template<int N>
  static void reciprocals(const float* in, float* out){
    float acc[N];
    acc[0] = in[0];
    for(int i = 1; i < N; ++i)
      acc[i] = acc[i - 1] * in[i];
    float r = 1.0f / acc[N - 1];
    for(int i = N - 1; i > 0; --i){
      float ri = r * acc[i - 1];
      r *= in[i];
      out[i] = ri;
    }
    out[0] = r;
  }

  /** T(v) = saturate(v) / v as num / den */
  static void saturateGain(float v, float& num, float& den){
    float a = fabsf(v);
    if(a >= SAT_LIMIT){
      num = 1;
      den = a;
    }else{
      float v2 = v * v;
      num = 27.0f + v2;
      den = 27.0f + 9.0f * v2;
    }
  }

  float stepStandard(float x, float GG, float kk){
    float a = 1.0f - GG;
    float S = (((s[0] * GG + s[1]) * GG + s[2]) * GG + s[3]) * a;
    float G2 = GG * GG;
    // u = N / D, then sat(drive u) / drive in the same division
    float N = (1.0f + comp * kk) * x - kk * S;
    float D = 1.0f + kk * G2 * G2;
    float dn = drive * N;
    float u;
    if(fabsf(dn) >= SAT_LIMIT * D){
      u = copysignf(invDrive, N);
    }else{
      float n2 = dn * dn, d2 = 27.0f * D * D;
      u = N * (d2 + n2) / (D * (d2 + 9.0f * n2));
    }
    for(int i = 0; i < 4; ++i){
      float y = GG * u + a * s[i];
      s[i] = 2.0f * y - s[i];
      u = y;
    }
    return u;
  }

  float stepHq(float x, float gg, float kk){
    // stage i: y_i (1 + g_i t_(i+1)) = g_i t_i y_(i-1) + s_i
    float gi[4], e[4], r[4], a[4], b[4];
    for(int i = 0; i < 4; ++i){
      gi[i] = gg * tune[i];
      e[i] = 1.0f + gi[i] * t[i + 1];
    }
    reciprocals<4>(e, r);
    float A = 1, B = 0;
    for(int i = 0; i < 4; ++i){
      a[i] = gi[i] * t[i] * r[i];
      b[i] = s[i] * r[i];
      A *= a[i];
      B = a[i] * B + b[i];
    }
    float u = ((1.0f + comp * kk) * x - kk * B) / (1.0f + kk * A);
    float num[5], den[5];
    saturateGain(drive * (2.0f * u - v[0]), num[0], den[0]);
    v[0] = u;
    float y = u;
    for(int i = 0; i < 4; ++i){
      y = a[i] * y + b[i];
      s[i] = 2.0f * y - s[i];
      saturateGain(drive * (2.0f * y - v[i + 1]), num[i + 1], den[i + 1]);
      v[i + 1] = y;
    }
    reciprocals<5>(den, den);
    for(int i = 0; i < 5; ++i)
      t[i] = num[i] * den[i];
    for(int i = 0; i < 4; ++i){
      float p = v[i + 1] * v[i + 1];
      power[i] += trackRate * (p - power[i]);
      conductance[i] += trackRate * (t[i + 1] * p - conductance[i]);
    }
    if(tracking && ++trackCount == TRACK_INTERVAL){
      trackCount = 0;
      // one at a time: the product of four small powers would underflow
      for(int i = 0; i < 4; ++i)
        tune[i] = min((power[i] + TRACK_FLOOR) / (conductance[i] + TRACK_FLOOR), MAX_TUNE);
    }
    return y;
  }
};

#endif // __ZdfLadder_h__
