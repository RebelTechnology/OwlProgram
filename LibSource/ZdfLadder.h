#ifndef __ZdfLadder_h__
#define __ZdfLadder_h__

#include "basicmaths.h"
#include "SignalProcessor.h"

#define ZDFLADDER_INLINE inline __attribute__((always_inline))
#define ZDFLADDER_LAMBDA __attribute__((always_inline))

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
 *   filter. The T factors are kept as fractions, their divisions folded
 *   into the solve's, so a step takes one division. Each stage's own
 *   saturation lowers its effective cutoff as the level rises
 *   (self-oscillating at 1 kHz and r = 1.1, 35 cents flat), so by default
 *   a tuning compensation divides each stage's g by its describing-function
 *   gain, <T y^2> / <y^2> smoothed over about 50 ms and applied every 16
 *   steps (setTracking(false) leaves the bare model). Self-oscillation pitch
 *   over 8 octaves (20..5120 Hz) is then within 0.5 cents up to 2.5 kHz
 *   and 4.4 cents at 5 kHz at r = 1.05; within 2.5 cents up to 2.5 kHz
 *   and 8.8 at 5 kHz at r = 1.1, where the prediction's error grows. At DC
 *   the stages pass the level through, so a loud slow input is not
 *   bounded by the drive as in STANDARD.
 *   The tracking is a musical choice, self-oscillation playable in tune
 *   with the cutoff; the circuit does not track. Against ngspice runs of a
 *   transistor ladder (owl-fx eval/cases/cm_c1_moogladder.mk, r = 1.1),
 *   which sustains 36.6 to 36.8 cents under its small-signal cutoff, the
 *   tracked model oscillates 37.1 to 37.3 cents sharp of the circuit
 *   (324.7 against 317.8 Hz at a 325 Hz cutoff, 3246.8 against 3177.6 Hz
 *   at 3246 Hz) and the bare one, setTracking(false), within 0.7 to 2.6
 *   cents: the circuit-faithful mode, for matching a transistor ladder's
 *   pitch.
 *
 * The saturation is sat(v) = tanh(d v) / d at drive d, tanh by the [5/4]
 * Pade approximant v (945 + 105 v^2 + v^4) / (945 + 420 v^2 + 15 v^4),
 * whose Taylor series is tanh's to v^9 (a transistor pair's harmonics
 * through the ninth), clamped at |v| = 3.6467, where it meets +-1 with a
 * slope of 0.005 (within 0.0014 of tanh).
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
 * rate. The saw above then aliases at -69.8 dB in STANDARD and -66.8 in
 * HQ, at 2.1 times the 1x mode's cost on the host bench in either.
 * Off by default.
 *
 * setStageHold(true) cheapens oversampled HQ: the input pair's T factor
 * is still taken at every step, the four stages' once a base-rate sample,
 * at their values predicted for the middle of the next two steps, so the
 * stages' coefficients are solved once for both. The input pair sees the
 * input's whole band; the stages see it lowpassed, so below the cutoff
 * their harmonics are small and holding them costs little: the saw above
 * aliases at -67.1 dB held, and the cost is 1.5 times the 1x HQ mode's.
 * Near and above a high cutoff it gives some of the alias back (a 7 kHz
 * sine into 10 kHz, resonance 0.9, drive 4: -27 dB at the sample rate,
 * -53 oversampled, -40 held). At 20 kHz, resonance 1.5 and drive 4 HQ
 * runs chaotic under loud noise, its peak a draw of the noise: over eight
 * 0.5 s full-scale bursts, +8.1 to +13.4 dBFS at the sample rate, +1.7 to
 * +5.6 oversampled and +8.9 to +14.7 held. Off by default.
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
 * sample: STANDARD 1 (the solve and the saturation share one), HQ 1 (the
 * stage denominators, the T factors and the loop inverted together); one
 * more with a cutoff per sample; oversampled, twice these and twelve
 * allpass sections, or HQ with its stages held 3 (the stages' once, the
 * loop's at each step); HQ's tracking takes four every 16 steps. The T
 * factors bottom out at 1 / (SAT_LIMIT SAT_SCALE_MAX) past
 * |drive v| = 365, which keeps the products the one division takes in
 * range. Host cost:
 * Tools/bench/ZdfLadderBench.cpp.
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
  /** Where the saturation's approximant meets 1, and is clamped */
  static constexpr float SAT_LIMIT = 3.64673860f;
  /** HQ's T factors bottom out at 1 / (SAT_LIMIT SAT_SCALE_MAX), keeping its solve in range */
  static constexpr float SAT_SCALE_MAX = 100.0f;
  /** Held stages: their T factors at the node values predicted this far past a pair's second step */
  static constexpr float HOLD_AHEAD = 1.5f;
  /**
   * HQ tracking: its averages' smoothing per base-rate sample (about 50 ms),
   * and its update interval in steps (oversampled, every 8 base-rate
   * samples: at 16 the steps of the tuning put sidebands on a tone)
   */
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
    satDrive = drive * (1.0f / SAT_LIMIT);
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
      setCutoff(fc);
      reset();
    }
  }
  bool getOversampling() const {
    return oversampled;
  }

  /**
   * Oversampled HQ with the four stages' T factors taken once a base-rate
   * sample, the input pair's still at every step: off by default
   */
  void setStageHold(bool on){
    stageHold = on;
  }
  bool getStageHold() const {
    return stageHold;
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
      num[i] = den[i] = SAT_C0;
      v[i] = 0;
    }
    trackCount = 0;
    ov = Oversampler();
    g = gTarget;
    G = GTarget;
    k = kTarget;
  }

  float process(float x){
    switch(kernel()){
    case STD_1X: return tick<STD_1X>(x, G, k);
    case STD_2X: return tick<STD_2X>(x, G, k);
    case HQ_1X: return tick<HQ_1X>(x, g, k);
    case HQ_2X: return tick<HQ_2X>(x, g, k);
    default: return tick<HQ_2X_HOLD>(x, g, k);
    }
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  /** A block, ramping cutoff and resonance to their set values */
  void process(const float* input, float* output, size_t len){
    if(len == 0)
      return;
    switch(kernel()){
    case STD_1X: ramped<STD_1X>(input, output, len); break;
    case STD_2X: ramped<STD_2X>(input, output, len); break;
    case HQ_1X: ramped<HQ_1X>(input, output, len); break;
    case HQ_2X: ramped<HQ_2X>(input, output, len); break;
    default: ramped<HQ_2X_HOLD>(input, output, len); break;
    }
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
    switch(kernel()){
    case STD_1X: modulated<STD_1X>(input, output, cutoff, len); break;
    case STD_2X: modulated<STD_2X>(input, output, cutoff, len); break;
    case HQ_1X: modulated<HQ_1X>(input, output, cutoff, len); break;
    case HQ_2X: modulated<HQ_2X>(input, output, cutoff, len); break;
    default: modulated<HQ_2X_HOLD>(input, output, cutoff, len); break;
    }
    setCutoff(cutoff[len - 1]);
    g = gTarget;
    G = GTarget;
    k = kTarget;
  }

  /** tanh(x) by the [5/4] Pade approximant, clamped to +-1 from |x| = SAT_LIMIT */
  static float saturate(float x){
    if(fabsf(x) >= SAT_LIMIT)
      return copysignf(1.0f, x);
    float x2 = x * x;
    return x * (945.0f + x2 * (105.0f + x2)) / (945.0f + x2 * (420.0f + 15.0f * x2));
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
  float drive = 1, invDrive = 1, satDrive = 1.0f / SAT_LIMIT;
  Mode mode = STANDARD;
  float g, gTarget, G, GTarget, k, kTarget;
  float s[4];
  // HQ: the T factors as num / den, the node values, tracking
  float num[5], den[5];
  float v[5];
  bool tracking = true;
  int trackCount = 0;
  bool oversampled = false;
  bool stageHold = false;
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

  int trackInterval() const {
    return oversampled ? TRACK_INTERVAL / 2 : TRACK_INTERVAL;
  }

  // the per-sample code for each mode and rate
  enum Kernel { STD_1X, STD_2X, HQ_1X, HQ_2X, HQ_2X_HOLD };
  Kernel kernel() const {
    if(mode != HQ)
      return oversampled ? STD_2X : STD_1X;
    return !oversampled ? HQ_1X : stageHold ? HQ_2X_HOLD : HQ_2X;
  }

  /**
   * One base-rate sample; c is g in HQ and G in STANDARD. Oversampled, the
   * halfband interpolates the even and odd phases, the ladder runs on both
   * with the same coefficients, the halfband decimates.
   */
  template<int K>
  inline float tick(float x, float c, float kk){
    if constexpr(K == STD_1X)
      return stepStandard(x, c, kk);
    if constexpr(K == HQ_1X)
      return stepHq<true>(x, c, kk);
    float even = allpass(HB_EVEN, ov.upEven, x), odd = allpass(HB_ODD, ov.upOdd, x);
    if constexpr(K == STD_2X){
      even = stepStandard(even, c, kk);
      odd = stepStandard(odd, c, kk);
    }else if constexpr(K == HQ_2X){
      // the tracking's averages once a base-rate sample
      even = stepHq<false>(even, c, kk);
      odd = stepHq<true>(odd, c, kk);
    }else{
      pairHq(even, odd, c, kk);
    }
    float out = 0.5f * (allpass(HB_EVEN, ov.downEven, even) + allpass(HB_ODD, ov.downOdd, ov.odd));
    ov.odd = odd;
    return out;
  }

  template<int K>
  void ramped(const float* input, float* output, size_t len){
    constexpr bool HQM = K == HQ_1X || K == HQ_2X || K == HQ_2X_HOLD;
    float c = HQM ? g : G, cTarget = HQM ? gTarget : GTarget;
    float dc = (cTarget - c) / len, dk = (kTarget - k) / len, kk = k;
    for(size_t i = 0; i < len; ++i){
      c += dc;
      kk += dk;
      output[i] = tick<K>(input[i], c, kk);
    }
  }

  template<int K>
  void modulated(const float* input, float* output, const float* cutoff, size_t len){
    constexpr bool HQM = K == HQ_1X || K == HQ_2X || K == HQ_2X_HOLD;
    float dk = (kTarget - k) / len, kk = k;
    float w = (float)M_PI / rate, lo = MIN_CUTOFF, hi = MAX_CUTOFF_RATIO * sr;
    float p, q;
    for(size_t i = 0; i < len; ++i){
      tanFraction(w * min(max(cutoff[i], lo), hi), p, q);
      kk += dk;
      output[i] = tick<K>(input[i], HQM ? p / q : p / (p + q), kk);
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

  /** f(0), ..., f(N - 1), unrolled */
  template<int N, int I = 0, class F>
  static ZDFLADDER_INLINE void unrolled(F f){
    if constexpr(I < N){
      f(I);
      unrolled<N, I + 1>(f);
    }
  }

  // saturate()'s numerator and denominator over x, in a^2 = (x / SAT_LIMIT)^2,
  // scaled to make the denominator 1 at the clamp
  static constexpr float SAT_L2 = SAT_LIMIT * SAT_LIMIT;
  static constexpr float SAT_NORM = 1.0f / (945.0f + SAT_L2 * (420.0f + 15.0f * SAT_L2));
  static constexpr float SAT_C0 = 945.0f * SAT_NORM;
  static constexpr float SAT_N1 = 105.0f * SAT_L2 * SAT_NORM;
  static constexpr float SAT_N2 = SAT_L2 * SAT_L2 * SAT_NORM;
  static constexpr float SAT_D1 = 420.0f * SAT_L2 * SAT_NORM;
  static constexpr float SAT_D2 = 15.0f * SAT_L2 * SAT_L2 * SAT_NORM;

  /**
   * T(w) = saturate(w) / w as n / d, of the scaled argument a = w /
   * SAT_LIMIT (the drive carries the scaling: satDrive), both 0.103 at
   * a = 0 and d 1 at the clamp, so that the solve's products of them stay
   * in range: past the clamp T = 1 / |w|, down to
   * 1 / (SAT_LIMIT SAT_SCALE_MAX)
   */
  static ZDFLADDER_INLINE void saturateGain(float a, float& n, float& d){
    float a2 = min(a * a, 1.0f);
    n = SAT_C0 + a2 * (SAT_N1 + a2 * SAT_N2);
    d = (SAT_C0 + a2 * (SAT_D1 + a2 * SAT_D2)) * min(max(fabsf(a), 1.0f), SAT_SCALE_MAX);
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
      float n2 = dn * dn, D2 = D * D, d4 = 945.0f * D2 * D2;
      u = N * (d4 + n2 * (105.0f * D2 + n2)) / (D * (d4 + n2 * (420.0f * D2 + 15.0f * n2)));
    }
    for(int i = 0; i < 4; ++i){
      float y = GG * u + a * s[i];
      s[i] = 2.0f * y - s[i];
      u = y;
    }
    return u;
  }

  /**
   * Stage i, with T_j = n_j / d_j: y_i (1 + g_i T_(i+1)) = g_i T_i y_(i-1)
   * + s_i. Times P_i = d_i e_i, e_i = d_(i+1) + g_i n_(i+1), it is y_i P_i =
   * g_i n_i d_(i+1) y_(i-1) + s_i d_i d_(i+1): the T factors' divisions
   * fold into the stages'. The loop's, 1 / (1 + k A) with A the product of
   * the stage gains, is P / (P + k M), P the product of the P_i and M of
   * the gains' numerators. One division inverts the P_i, d_4 (for the
   * tracking's T_4) and P + k M together. TRACK accumulates the tracking's
   * averages this step.
   */
  template<bool TRACK>
  ZDFLADDER_INLINE float stepHq(float x, float gg, float kk){
    float gi[4], e[4], p[4], a[4], b[4], t[4], acc[4];
    float M = 1;
    unrolled<4>([&](int i) ZDFLADDER_LAMBDA {
      gi[i] = gg * tune[i];
      e[i] = den[i + 1] + gi[i] * num[i + 1];
      p[i] = den[i] * e[i];
      a[i] = gi[i] * num[i] * den[i + 1];
      M *= a[i];
      acc[i] = i == 0 ? p[0] : acc[i - 1] * p[i];
    });
    float accd = acc[3] * den[4];
    float Q = acc[3] + kk * M;
    float r = 1.0f / (accd * Q);
    float loop = acc[3] * accd * r; // 1 / (1 + k A)
    r *= Q;
    float rd4 = r * acc[3];
    r *= den[4];
    // r is 1 / acc[i] here, and p[i] becomes 1 / P_i
    unrolled<3>([&](int j) ZDFLADDER_LAMBDA {
      int i = 3 - j;
      float ri = r * acc[i - 1];
      r *= p[i];
      p[i] = ri;
    });
    p[0] = r;
    float B = 0;
    unrolled<4>([&](int i) ZDFLADDER_LAMBDA {
      a[i] *= p[i];
      b[i] = s[i] * den[i] * den[i + 1] * p[i];
      B = a[i] * B + b[i];
      // this step's T_(i+1), with 1 / d_j = e_j / P_j
      if(TRACK)
        t[i] = num[i + 1] * (i < 3 ? e[i + 1] * p[i + 1] : rd4);
    });
    float u = ((1.0f + comp * kk) * x - kk * B) * loop;
    // the next step's T factors, at each node's value predicted from this
    // step's and the last
    saturateGain(satDrive * (2.0f * u - v[0]), num[0], den[0]);
    v[0] = u;
    float y = u;
    unrolled<4>([&](int i) ZDFLADDER_LAMBDA {
      y = a[i] * y + b[i];
      s[i] = 2.0f * y - s[i];
      if(TRACK){
        // each T factor with the value it was predicted from
        float pw = v[i + 1] * v[i + 1];
        power[i] += TRACK_RATE * (pw - power[i]);
        conductance[i] += TRACK_RATE * (t[i] * pw - conductance[i]);
      }
      saturateGain(satDrive * (2.0f * y - v[i + 1]), num[i + 1], den[i + 1]);
      v[i + 1] = y;
    });
    if(TRACK && tracking && ++trackCount >= trackInterval()){
      trackCount = 0;
      // one at a time: the product of four small powers would underflow
      for(int i = 0; i < 4; ++i)
        tune[i] = min((power[i] + TRACK_FLOOR) / (conductance[i] + TRACK_FLOOR), MAX_TUNE);
    }
    return y;
  }
  /**
   * Two HQ steps, oversampled, with the stages held (setStageHold), x0 and
   * x1 becoming their outputs. The input pair's T factor is taken at each
   * step, at u predicted from the step before, as in stepHq(); the four
   * stages' once a base-rate sample, at their nodes' values predicted
   * HOLD_AHEAD steps past the pair's second (1.5: the middle of the next
   * pair), so their coefficients, and B's weights, are solved once for
   * both steps. The input pair sees the input's full band, the stages the
   * ladder's lowpassed signal: held, the input pair's would alias most.
   */
  ZDFLADDER_INLINE void pairHq(float& x0, float& x1, float gg, float kk){
    // P_0 = e_0 here, P_i = d_i e_i: the stages' denominators and 1 / d_i
    float gi[4], e[4], p[4], r[4], a[4], acc[4];
    unrolled<4>([&](int i) ZDFLADDER_LAMBDA {
      gi[i] = gg * tune[i];
      e[i] = den[i + 1] + gi[i] * num[i + 1];
      p[i] = i == 0 ? e[0] : den[i] * e[i];
      acc[i] = i == 0 ? p[0] : acc[i - 1] * p[i];
    });
    float rr = 1.0f / (acc[3] * den[4]);
    float rd4 = rr * acc[3];
    rr *= den[4];
    unrolled<3>([&](int j) ZDFLADDER_LAMBDA {
      int i = 3 - j;
      float ri = rr * acc[i - 1];
      rr *= p[i];
      p[i] = ri;
    });
    p[0] = rr;
    // r_i = 1 / (1 + g_i T_(i+1)), a_i = g_i T_i r_i but a_0 = g_0 r_0, the
    // loop gain A = T_0 C, and the weights w_i of the states in B
    float C = 1, t[4], w[4];
    unrolled<4>([&](int i) ZDFLADDER_LAMBDA {
      r[i] = den[i + 1] * (i == 0 ? p[0] : den[i] * p[i]);
      a[i] = gi[i] * (i == 0 ? r[0] : num[i] * den[i + 1] * p[i]);
      C *= a[i];
      t[i] = num[i + 1] * (i < 3 ? e[i + 1] * p[i + 1] : rd4);
    });
    w[3] = r[3];
    float m = 1;
    unrolled<3>([&](int j) ZDFLADDER_LAMBDA {
      int i = 2 - j;
      m *= a[i + 1];
      w[i] = m * r[i];
    });
    float ys[2][4];
    auto step = [&](float x, float* nodes) ZDFLADDER_LAMBDA {
      // u = N / (1 + k A), and T_0 u, as T_0 = num[0] / den[0]
      float rD = 1.0f / (den[0] + kk * num[0] * C);
      float B = (w[0] * s[0] + w[1] * s[1]) + (w[2] * s[2] + w[3] * s[3]);
      float N = (1.0f + comp * kk) * x - kk * B;
      float q = N * rD;
      float u = den[0] * q;
      float y = num[0] * q;
      saturateGain(satDrive * (2.0f * u - v[0]), num[0], den[0]);
      v[0] = u;
      unrolled<4>([&](int i) ZDFLADDER_LAMBDA {
        y = (i == 0 ? a[0] * y : a[i] * y) + s[i] * r[i];
        s[i] = 2.0f * y - s[i];
        nodes[i] = y;
      });
      return y;
    };
    x0 = step(x0, ys[0]);
    x1 = step(x1, ys[1]);
    unrolled<4>([&](int i) ZDFLADDER_LAMBDA {
      float y = ys[1][i];
      saturateGain(satDrive * (y + HOLD_AHEAD * (y - ys[0][i])), num[i + 1], den[i + 1]);
      // each T factor with the value it was predicted from
      float pw = v[i + 1] * v[i + 1];
      v[i + 1] = y;
      power[i] += TRACK_RATE * (pw - power[i]);
      conductance[i] += TRACK_RATE * (t[i] * pw - conductance[i]);
    });
    if(tracking && ++trackCount >= trackInterval()){
      trackCount = 0;
      for(int i = 0; i < 4; ++i)
        tune[i] = min((power[i] + TRACK_FLOOR) / (conductance[i] + TRACK_FLOOR), MAX_TUNE);
    }
  }

};

#endif // __ZdfLadder_h__
