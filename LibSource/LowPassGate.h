#ifndef __LowPassGate_h__
#define __LowPassGate_h__

#include "basicmaths.h"
#include "SignalProcessor.h"

/**
 * A low-pass gate: a vactrol model driving a zero-delay feedback 2-pole
 * low-pass and a VCA, after the Buchla 292 (Parker and D'Angelo, A Digital
 * Model of the Buchla Lowpass-Gate, DAFx-13, ideas only).
 *
 * The vactrol is the paper's heuristic: a one-pole on the control c,
 * 0..1, whose state v, 0..1, is the light on the photoresistor. Its time
 * constant switches on the direction, the attack's while c > v and the
 * decay's otherwise (12 ms and 250 ms by default, the paper's figures for
 * the VTL5C3/2), and shortens as v rises, by 1 + depth v (depth 3 by
 * default), so it opens fast and falls away quickly from bright, then
 * slowly as it darkens:
 *
 *   dv/dt = (c - v) (1 + depth v) / tau
 *
 * Its closed forms: from v = 0 with c = 1,
 * ln((1 + depth v) / (1 - v)) = (1 + depth) t / tau_attack; with c = 0,
 * v / (1 + depth v) falls as exp(-t / tau_decay), so the gain (v) takes
 * tau_decay (ln(v0 / v1) + ln((1 + depth v1) / (1 + depth v0))) to fall
 * from v0 to v1. Each sample steps it by 1 - exp(-x), x = (1 + depth v) /
 * (tau fs) taken at the last v, by x (1 - x / 2 (1 - x / 3)) with x held
 * to 1, so time constants under (1 + depth) / fs (0.08 ms at the
 * defaults) act as that; against the closed forms the step is within 0.2%
 * of the time at the default attack, 0.004% at the default decay.
 *
 * The light sets the cutoff, fc = fmin + (fmax - fmin) v^2 (the
 * photoresistor's conductance rises faster than the light; with v
 * falling exponentially the cutoff falls exponentially to fmin), and the
 * VCA's gain, v. The 2-pole is a TPT state-variable low-pass (Zavalishin,
 * The Art of VA Filter Design) at quality Q, its cutoff prewarped per
 * sample by the [5/4] Lambert continued fraction for tan, whose division
 * is folded into the filter's own: one division a sample (VCA mode none).
 *
 * Modes, as the 292's switch:
 *   LOWPASS  the filter only, at Q set by setQ() (0.5..10, default
 *            1 / sqrt(2)), unity gain: closing to fmin it darkens but
 *            doesn't silence.
 *   VCA      the VCA only: the input times v.
 *   BOTH     the filter at Q = 0.4 (BOTH_Q: two real poles, a factor 4
 *            apart, the 292's non-coincident pair with its gentler slope)
 *            and the VCA: darkening as it falls quiet.
 *
 * The control is held, setControl(), or given per sample,
 * process(in, out, control, len); ping(level) adds a pulse of level for
 * the ping time (8 ms by default; the larger of it and the control drives
 * the vactrol), the 292's strike: with the defaults a ping of 1 peaks at
 * v = 0.77 and its gain falls 20 dB in 328 ms.
 *
 * Single precision, nothing allocated outside create(). Host cost:
 * Tools/bench/LowPassGateBench.cpp.
 */
class LowPassGate : public SignalProcessor {
public:
  enum Mode {
    LOWPASS,
    VCA,
    BOTH
  };
  static constexpr float BOTH_Q = 0.4f;
  static constexpr float MIN_Q = 0.5f;
  static constexpr float MAX_Q = 10.0f;
  static constexpr float MAX_CUTOFF_RATIO = 0.45f;
  static constexpr float MIN_CUTOFF = 5.0f;
  // below this the vactrol is dark: v is set to 0, so its decay never reaches denormals
  static constexpr float DARK = 1e-9f;

  LowPassGate(float sr = 48000): sr(sr) {
    setRange(30, 16000);
    updateTimes();
    setQ(M_SQRT1_2);
    reset();
  }

  void setSampleRate(float value){
    sr = value;
    setRange(fmin, fmax);
    updateTimes();
    setPingTime(pingMs);
  }
  float getSampleRate() const {
    return sr;
  }

  void setMode(Mode m){
    if(m != mode){
      mode = m;
      updateDamping();
      s1 = s2 = 0;
    }
  }
  Mode getMode() const {
    return mode;
  }

  /** Attack time constant (ms) of the vactrol, at v = 0 */
  void setAttack(float ms){
    attackMs = max(ms, 0.0f);
    updateTimes();
  }
  float getAttack() const {
    return attackMs;
  }

  /** Decay time constant (ms) of the vactrol, at v = 0 */
  void setDecay(float ms){
    decayMs = max(ms, 0.0f);
    updateTimes();
  }
  float getDecay() const {
    return decayMs;
  }

  /** How much faster the vactrol moves when bright: the rate times 1 + depth v, depth >= 0 */
  void setLevelDependence(float depth){
    this->depth = max(depth, 0.0f);
  }
  float getLevelDependence() const {
    return depth;
  }

  /** The cutoffs (Hz) at v = 0 and v = 1, held to 5 Hz..0.45 fs */
  void setRange(float lo, float hi){
    float top = MAX_CUTOFF_RATIO * sr;
    fmin = min(max(lo, MIN_CUTOFF), top);
    fmax = min(max(hi, fmin), top);
    w0 = (float)M_PI * fmin / sr;
    wspan = (float)M_PI * (fmax - fmin) / sr;
  }
  float getMinCutoff() const {
    return fmin;
  }
  float getMaxCutoff() const {
    return fmax;
  }

  /** The low-pass's quality in LOWPASS mode, 0.5..10 */
  void setQ(float value){
    q = min(max(value, MIN_Q), MAX_Q);
    updateDamping();
  }
  float getQ() const {
    return q;
  }

  /** The held control, 0..1 */
  void setControl(float c){
    control = min(max(c, 0.0f), 1.0f);
  }
  float getControl() const {
    return control;
  }

  /** The ping's length in ms */
  void setPingTime(float ms){
    pingMs = max(ms, 0.0f);
    pingSamples = (int)(pingMs * 0.001f * sr + 0.5f);
  }
  float getPingTime() const {
    return pingMs;
  }

  /** Strike: a control pulse of level (0..1) for the ping time, from the next sample */
  void ping(float level = 1){
    pingLevel = min(max(level, 0.0f), 1.0f);
    pingLeft = pingSamples;
  }

  /** The vactrol's light v, 0..1: the VCA's gain */
  float getLevel() const {
    return v;
  }
  /** Set the light v, 0..1, at once */
  void setLevel(float value){
    v = min(max(value, 0.0f), 1.0f);
  }
  /** The cutoff (Hz) at the present light */
  float getCutoff() const {
    return fmin + (fmax - fmin) * v * v;
  }

  /** Dark, the filter cleared and any ping ended */
  void reset(){
    v = 0;
    s1 = s2 = 0;
    pingLeft = 0;
  }

  /** One sample at the held control */
  float process(float x){
    return step(x, drive(control));
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  /** A block at the held control */
  void process(const float* input, float* output, size_t len){
    for(size_t i = 0; i < len; ++i)
      output[i] = step(input[i], drive(control));
  }

  /** A block with a control (0..1) per sample; the last becomes the held one */
  void process(const float* input, float* output, const float* ctrl, size_t len){
    if(len == 0)
      return;
    for(size_t i = 0; i < len; ++i)
      output[i] = step(input[i], drive(min(max(ctrl[i], 0.0f), 1.0f)));
    control = min(max(ctrl[len - 1], 0.0f), 1.0f);
  }

  /** tan(x) by the [5/4] Lambert continued fraction, 0 <= x < pi / 2 */
  static float tanApprox(float x){
    float p, r;
    tanFraction(x, p, r);
    return p / r;
  }

  static LowPassGate* create(float sr){
    return new LowPassGate(sr);
  }
  static void destroy(LowPassGate* obj){
    delete obj;
  }

private:
  float sr;
  Mode mode = BOTH;
  float attackMs = 12, decayMs = 250, depth = 3;
  // the vactrol's x at v = 0: 1 / (tau fs)
  float attackX, decayX;
  float fmin, fmax, w0, wspan;
  float q;
  // the filter's damping, 1 / (2 Q), in the present mode
  float R;
  float control = 0;
  float pingMs = 8, pingLevel = 0;
  int pingSamples = 0, pingLeft = 0;
  float v, s1, s2;

  void updateTimes(){
    attackX = attackMs > 0 ? 1000.0f / (attackMs * sr) : 1.0f;
    decayX = decayMs > 0 ? 1000.0f / (decayMs * sr) : 1.0f;
    setPingTime(pingMs);
  }

  void updateDamping(){
    R = 0.5f / (mode == BOTH ? BOTH_Q : q);
  }

  /** The control into the vactrol: c, or the ping's level while it lasts, whichever is larger */
  float drive(float c){
    if(pingLeft > 0){
      --pingLeft;
      c = max(c, pingLevel);
    }
    return c;
  }

  static void tanFraction(float x, float& p, float& r){
    float x2 = x * x;
    p = x * (945.0f + x2 * (-105.0f + x2));
    r = 945.0f + x2 * (-420.0f + 15.0f * x2);
  }

  float step(float x, float c){
    float rate = (c > v ? attackX : decayX) * (1.0f + depth * v);
    rate = min(rate, 1.0f);
    v += rate * (1.0f - 0.5f * rate * (1.0f - rate * (1.0f / 3.0f))) * (c - v);
    v = v < DARK ? 0.0f : v;
    if(mode == VCA)
      return x * v;
    // g = p / r, h = 1 / (1 + 2 R g + g^2): with E = r^2 + 2 R p r + p^2
    // and D = 1 / (r E), g = p E D and h = r^3 D
    float p, r;
    tanFraction(w0 + wspan * v * v, p, r);
    float E = r * r + 2.0f * R * p * r + p * p;
    float D = 1.0f / (r * E);
    float g = p * E * D;
    float h = r * r * r * D;
    float hp = (x - (2.0f * R + g) * s1 - s2) * h;
    float bp = g * hp + s1;
    s1 = g * hp + bp;
    float lp = g * bp + s2;
    s2 = g * bp + lp;
    return mode == BOTH ? lp * v : lp;
  }
};

#endif // __LowPassGate_h__
