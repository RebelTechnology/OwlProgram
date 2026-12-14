#ifndef __Ducker_h__
#define __Ducker_h__

#include <stddef.h>
#include "basicmaths.h"
#include "FloatArray.h"

/**
 * A ducker: turns a wet signal (a delay's echoes, a reverb's tail) down
 * while a sidechain (usually the dry input) is loud, and lets it back up as
 * the sidechain falls away.
 *
 * The sidechain level is followed by a branching peak detector (Giannoulis,
 * Massberg & Reiss 2012), with separate attack and release coefficients:
 *
 *   e[n] = e[n-1] + k (|x[n]| - e[n-1]),  k = attack if |x[n]| > e[n-1],
 *                                         k = release otherwise,
 *   k = 1 - exp(-1 / (tau sr))
 *
 * so a step in |x| moves e by 1 - exp(-t / tau) of the step, with tau the
 * attack time rising and the release time falling, exactly. An attack of 0
 * makes e jump to every new peak.
 *
 * On a noisy sidechain (a drum hit) e rises in corners, each new peak
 * turning it up at once, and a gain that follows those corners puts them on
 * the wet signal as clicks. So the gain follows v, e through a one-pole of
 * SMOOTH seconds (1 ms), across a knee that starts and ends with zero slope:
 *
 *   u = clamp((v - T) / (H - T), 0, 1),  H = T 10^(knee / 20)
 *   s = u^2 (3 - 2 u)
 *   g = 1 - (1 - 10^(-depth / 20)) s
 *
 * Below the threshold T the wet signal passes bit-exact; above the knee it
 * is turned down by the depth in dB. On eight noise onsets over a 233 Hz
 * sine (owl-fx eval rows blk_ducker-sweep-onsets-*) this ducks without a
 * click for attacks from 0.5 ms up, at 12 and 24 dB of depth; with the
 * detector's gain taken straight from e on a linear knee, attacks under
 * 10 ms click at every onset. An attack of 0 still clicks. The gain is
 * applied per sample, so there is no zipper. The smoothing adds about 1 ms
 * of lag to the gain; the attack and release times are e's.
 *
 * Settings take effect through one-pole ramps of PARAM_TIME seconds (per
 * sample, on 1 - 10^(-depth / 20) and on the knee's slope and offset), so a
 * knob turned while the wet signal is ducked moves the gain smoothly (a
 * threshold moved far past the sidechain level crosses the knee in part of
 * the ramp, so somewhat faster). The constructor and reset() start at the
 * settings, with no ramp.
 *
 * Gentle settings (the defaults): threshold -20 dBFS, a 12 dB knee, 12 dB
 * of depth, 10 ms attack, 250 ms release. Ripple: between the peaks of a
 * low sidechain tone the detector falls by about the half period over the
 * release time (2 % for 50 Hz at 250 ms), which modulates g only inside
 * the knee.
 *
 * Cost per sample: an fabsf, a select, about 9 multiply-adds, 3 multiplies
 * and 3 compares; no transcendental functions while processing. On the
 * host (Tools/bench/DuckerBench.cpp) about 5.5 ns a sample, mono or stereo,
 * set by the detector's serial dependency from one sample to the next,
 * against 0.6 ns for a bare gain multiply. State: the two detector stages
 * and the three ramps; the detector is flushed to 0 below FLUSH so a silent
 * sidechain leaves no denormals. Nothing is allocated; any memory
 * placement. One detector: for stereo, process() links both sidechain
 * channels (the larger of the two) and ducks both wet channels by the same
 * gain.
 */
class Ducker {
public:
  static constexpr float DEFAULT_THRESHOLD = 0.1f;
  static constexpr float DEFAULT_KNEE = 12.0f;
  static constexpr float DEFAULT_DEPTH = 12.0f;
  static constexpr float DEFAULT_ATTACK = 0.01f;
  static constexpr float DEFAULT_RELEASE = 0.25f;
  static constexpr float SMOOTH = 0.001f;
  static constexpr float PARAM_TIME = 0.02f;
  static constexpr float MIN_THRESHOLD = 1e-6f;
  static constexpr float MIN_KNEE = 0.01f;
  static constexpr float FLUSH = 1e-20f;

  Ducker(float sr = 48000) : sr(sr) {
    ramp = coefficient(PARAM_TIME);
    smooth = coefficient(SMOOTH);
    setThreshold(DEFAULT_THRESHOLD, DEFAULT_KNEE);
    setDepth(DEFAULT_DEPTH);
    setAttack(DEFAULT_ATTACK);
    setRelease(DEFAULT_RELEASE);
    reset();
  }

  /**
   * The sidechain level where ducking starts (linear, peak) and the knee in
   * dB above it where the full depth is reached.
   */
  void setThreshold(float level, float kneeDb = DEFAULT_KNEE){
    threshold = max(level, MIN_THRESHOLD);
    knee = max(kneeDb, MIN_KNEE);
    float hi = threshold * amplitude(knee);
    slopeTarget = 1.0f / (hi - threshold);
    offsetTarget = threshold * slopeTarget;
  }
  float getThreshold() const {
    return threshold;
  }
  float getKnee() const {
    return knee;
  }

  /** The most the wet signal is turned down, in dB (0: off) */
  void setDepth(float db){
    depth = max(db, 0.0f);
    amountTarget = 1.0f - amplitude(-depth);
  }
  float getDepth() const {
    return depth;
  }

  /** Attack and release time constants in seconds */
  void setAttack(float seconds){
    attackTime = max(seconds, 0.0f);
    att = coefficient(attackTime);
  }
  void setRelease(float seconds){
    releaseTime = max(seconds, 0.0f);
    rel = coefficient(releaseTime);
  }
  float getAttack() const {
    return attackTime;
  }
  float getRelease() const {
    return releaseTime;
  }

  /** Clear the detector and jump the ramps to the settings */
  void reset(){
    env = 0;
    level = 0;
    amount = amountTarget;
    slope = slopeTarget;
    offset = offsetTarget;
  }

  /** The detector's level e, with the attack and release times */
  float getEnvelope() const {
    return env;
  }
  /** The present gain: 1 when idle, 10^(-depth / 20) at full depth */
  float getGain() const {
    return law(level);
  }
  /** The gain for a smoothed level v, at the present (ramped) settings */
  float law(float v) const {
    float u = v * slope - offset;
    u = u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
    return 1.0f - amount * u * u * (3.0f - 2.0f * u);
  }

  /** Advance one sample of sidechain and return the gain for it */
  float gain(float sidechain){
    float a = fabsf(sidechain);
    env += (a > env ? att : rel) * (a - env);
    env = env < FLUSH ? 0.0f : env;
    level += smooth * (env - level);
    level = level < FLUSH ? 0.0f : level;
    amount += ramp * (amountTarget - amount);
    slope += ramp * (slopeTarget - slope);
    offset += ramp * (offsetTarget - offset);
    return law(level);
  }

  /** One sample: the wet signal ducked by the sidechain */
  float process(float sidechain, float wet){
    return wet * gain(sidechain);
  }

  /** The gains for a block of sidechain, to apply to any number of channels */
  void gains(const float* sidechain, float* g, size_t len){
    for(size_t i = 0; i < len; ++i)
      g[i] = gain(sidechain[i]);
  }

  /** Mono: out may be wet (in place) */
  void process(const float* sidechain, const float* wet, float* out, size_t len){
    for(size_t i = 0; i < len; ++i)
      out[i] = wet[i] * gain(sidechain[i]);
  }
  void process(FloatArray sidechain, FloatArray wet, FloatArray out){
    size_t len = min(sidechain.getSize(), min(wet.getSize(), out.getSize()));
    process(sidechain.getData(), wet.getData(), out.getData(), len);
  }

  /** Stereo linked, in place: the larger sidechain level ducks both channels */
  void process(const float* sidechainLeft, const float* sidechainRight,
               float* left, float* right, size_t len){
    for(size_t i = 0; i < len; ++i){
      float g = gain(max(fabsf(sidechainLeft[i]), fabsf(sidechainRight[i])));
      left[i] *= g;
      right[i] *= g;
    }
  }

  float getSampleRate() const {
    return sr;
  }

  static Ducker* create(float sr){
    return new Ducker(sr);
  }
  static void destroy(Ducker* obj){
    delete obj;
  }

private:
  float sr;
  float threshold, knee, depth, attackTime, releaseTime;
  float att, rel, smooth, ramp;
  float amountTarget, slopeTarget, offsetTarget;
  float amount, slope, offset;
  float env, level;

  // expm1f: 1 - expf(x) loses digits for long times (0.14 % at 1 s)
  float coefficient(float seconds) const {
    return seconds > 0.0f ? -expm1f(-1.0f / (seconds * sr)) : 1.0f;
  }

  // 10^(db / 20)
  static float amplitude(float db){
    return expf(db * 0.115129255f);
  }
};

#endif // __Ducker_h__
