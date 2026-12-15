#ifndef __Drift_h__
#define __Drift_h__

#include <stdint.h>
#include "basicmaths.h"
#include "FloatArray.h"
#include "Envelope.h"
#include "RandomLFO.h"

/**
 * Analog-style per-voice drift: a pitch detune and a filter cutoff slop,
 * each a bounded random walk, given as frequency ratios to multiply a
 * voice's oscillator and cutoff frequencies by.
 *
 * Each walk is an Ornstein-Uhlenbeck process (leaky integrated uniform
 * noise) stepped every CONTROL samples and linearly interpolated between
 * steps. Its spectrum is a one-pole lowpass at the rate: the autocorrelation
 * falls as exp(-2 pi rate t). Its standard deviation is SIGMA, a third, of
 * the bound, where it is reflected, so the detune stays within +-getDetune()
 * cents and the slop within +-getCutoffSlop() cents. A reflection at 3 sigma
 * leaves the rate and spread within a few % of the unbounded walk's (at
 * 2 sigma it would speed the walk up by a fifth).
 *
 * A change of amount takes effect at the next walk step, ramped over
 * CONTROL samples, so a new instance starts at a ratio of 1 and reaches its
 * walk within 2 CONTROL samples of the first setDetune().
 *
 * Every instance has its own seeded RandomSource: give each voice its own
 * seed and the voices drift apart, while the same seeds render the same
 * output whatever the block size. With both amounts 0 (the default) the
 * ratios are exactly 1, so a voice multiplied by them is bit-identical to
 * one without Drift.
 */
class Drift {
public:
  /** Samples per walk step */
  static constexpr int CONTROL = 32;
  /** The walk's standard deviation as a fraction of the bound */
  static constexpr float SIGMA = 1.0f / 3;
  /** The largest detune or slop bound, in cents */
  static constexpr float MAX_CENTS = 600;
  /** The fastest walk, in Hz */
  static constexpr float MAX_RATE = 50;
private:
  // ln(2) / 1200: cents to the natural-log exponent of a frequency ratio
  static constexpr float CENTS_TO_EXP = 5.776226505e-4f;
  RandomSource rng;
  float sr;
  float rate;
  float detune, slop;
  float pole, gain;
  float pitchWalk, cutoffWalk;
  float pitchFrom, pitchTo, pitchStep, cutoffFrom, cutoffTo, cutoffStep;
  int count;

  // exp(x) to 5th order, within 2.4e-6 relative for |x| <= ln(2) / 2 (600
  // cents), and exactly 1 at 0
  static float ratio(float x){
    return 1.0f + x * (1.0f + x * (0.5f + x * (1.0f / 6 + x * (1.0f / 24 + x * (1.0f / 120)))));
  }
  float walk(float x){
    x = pole * x + gain * rng.nextBipolar();
    // one reflection is enough: a step is at most SIGMA sqrt(3) < 1
    if(x > 1.0f)
      x = 2.0f - x;
    else if(x < -1.0f)
      x = -2.0f - x;
    return x;
  }
  void tick(){
    pitchWalk = walk(pitchWalk);
    cutoffWalk = walk(cutoffWalk);
    pitchFrom = pitchTo;
    cutoffFrom = cutoffTo;
    pitchTo = ratio(CENTS_TO_EXP * detune * pitchWalk);
    cutoffTo = ratio(CENTS_TO_EXP * slop * cutoffWalk);
    pitchStep = (pitchTo - pitchFrom) * (1.0f / CONTROL);
    cutoffStep = (cutoffTo - cutoffFrom) * (1.0f / CONTROL);
    count = CONTROL;
  }
  void restart(){
    // start each walk at a random point of about its stationary spread, so
    // voices differ from the first note
    const float spread = SIGMA * 1.732050808f;
    pitchWalk = spread * rng.nextBipolar();
    cutoffWalk = spread * rng.nextBipolar();
    pitchFrom = pitchTo = ratio(CENTS_TO_EXP * detune * pitchWalk);
    cutoffFrom = cutoffTo = ratio(CENTS_TO_EXP * slop * cutoffWalk);
    pitchStep = cutoffStep = 0;
    count = CONTROL;
  }
public:
  Drift(float sr = 48000, uint32_t seed = 0)
    : rng(seed), sr(sr), rate(0.5f), detune(0), slop(0), pole(1), gain(0) {
    setRate(rate);
    restart();
  }
  void setSampleRate(float value){
    sr = value;
    setRate(rate);
  }
  float getSampleRate() const {
    return sr;
  }
  /**
   * How fast the walks wander: the corner of their spectra, in Hz, 0 to
   * MAX_RATE. 0 holds them where they are.
   */
  void setRate(float hz){
    rate = min(max(hz, 0.0f), MAX_RATE);
    pole = expf(-2.0f * M_PI * rate * CONTROL / sr);
    // uniform [-1, 1) steps have variance 1/3
    gain = SIGMA * sqrtf(3.0f * (1.0f - pole * pole));
  }
  float getRate() const {
    return rate;
  }
  /** The pitch detune's bound in cents, 0 to MAX_CENTS; 0 is off */
  void setDetune(float cents){
    detune = min(max(cents, 0.0f), MAX_CENTS);
  }
  float getDetune() const {
    return detune;
  }
  /** The cutoff slop's bound in cents, 0 to MAX_CENTS; 0 is off */
  void setCutoffSlop(float cents){
    slop = min(max(cents, 0.0f), MAX_CENTS);
  }
  float getCutoffSlop() const {
    return slop;
  }
  /** Restart the walks from this seed */
  void setSeed(uint32_t seed){
    rng.setSeed(seed);
    restart();
  }
  /** Restart the walks at fresh random points, continuing the sequence */
  void reset(){
    restart();
  }
  /** The pitch ratio at the current sample, the next generate() gives */
  float getPitchRatio() const {
    return pitchFrom + pitchStep * (CONTROL - count);
  }
  float getCutoffRatio() const {
    return cutoffFrom + cutoffStep * (CONTROL - count);
  }
  /** Advance by samples, for a voice that reads the ratios once per block */
  void advance(size_t samples){
    while(samples > 0){
      size_t n = min(samples, (size_t)count);
      count -= n;
      samples -= n;
      if(count == 0)
        tick();
    }
  }
  /** Per-sample pitch ratios; the cutoff walk advances with it */
  void generate(FloatArray pitch){
    float* p = pitch.getData();
    size_t len = pitch.getSize();
    for(size_t i = 0; i < len; ++i){
      p[i] = pitchFrom + pitchStep * (CONTROL - count);
      if(--count == 0)
        tick();
    }
  }
  /** Per-sample pitch and cutoff ratios */
  void generate(FloatArray pitch, FloatArray cutoff){
    float* p = pitch.getData();
    float* c = cutoff.getData();
    size_t len = min(pitch.getSize(), cutoff.getSize());
    for(size_t i = 0; i < len; ++i){
      const float k = CONTROL - count;
      p[i] = pitchFrom + pitchStep * k;
      c[i] = cutoffFrom + cutoffStep * k;
      if(--count == 0)
        tick();
    }
  }
  static Drift* create(float sr, uint32_t seed = 0){
    return new Drift(sr, seed);
  }
  static void destroy(Drift* obj){
    delete obj;
  }
};

/**
 * ADSR envelope with analog RC curves: each stage is a capacitor charging
 * towards a target through a resistor, a one-pole step per sample.
 *
 * - Attack charges towards the overshoot target (above 1) and ends when it
 *   reaches 1, so its curve is the start of an exponential: nearly linear
 *   for a high target, more rounded as the target nears 1. The attack time
 *   is from 0 to 1; an attack from a higher level is shorter.
 * - Decay falls towards the sustain level; its time is to within 1/1000
 *   (-60 dB) of the distance from 1 to the sustain level.
 * - Release falls towards 0; its time is to fall by 60 dB from any level.
 *   Below IDLE_LEVEL the level snaps to 0 and the envelope idles.
 *
 * A gate on during the release (or a re-gate) attacks from the current
 * level, as an analog envelope does. trigger() plays attack, decay and then
 * release without a gate off.
 */
class RcEnvelope : public Envelope {
public:
  static constexpr float DEFAULT_OVERSHOOT = 1.5f;
  static constexpr float IDLE_LEVEL = 1e-5f; // -100 dB
  // ln(1000): the stage times are to -60 dB
  static constexpr float LN_1000 = 6.907755279f;
  enum Stage { kAttack, kDecay, kSustain, kRelease, kIdle };
private:
  float sr;
  float attackTime, decayTime, releaseTime;
  float sustain, overshoot;
  // the per-sample factors on the distance to each stage's target
  float attackKeep, decayKeep, releaseKeep;
  float level;
  // level - sustain in the decay and sustain stages, kept on its own so
  // that it decays all the way rather than stalling at float rounding
  float offset;
  Stage stage;
  bool gateState, triggered, regate;
  int gateDelay;
  // the per-sample factor that shrinks the distance to a target by ratio
  // (lnRatio its log) in seconds; 0, at once, for under a sample
  float keep(float seconds, float lnRatio) const {
    if(seconds * sr <= 1.0f)
      return 0.0f;
    return expf(-lnRatio / (seconds * sr));
  }
  void updateAttack(){
    attackKeep = keep(attackTime, logf(overshoot / (overshoot - 1.0f)));
  }
public:
  RcEnvelope(float sr = 48000)
    : sr(sr), attackTime(0), decayTime(0), releaseTime(0), sustain(1), overshoot(DEFAULT_OVERSHOOT),
      level(0), offset(0), stage(kIdle), gateState(false), triggered(false), regate(false), gateDelay(-1) {
    setAttack(0.01f);
    setDecay(0.1f);
    setRelease(0.1f);
  }
  using Envelope::process;
  using Envelope::trigger;
  using Envelope::gate;
  using SignalGenerator::generate;
  void setSampleRate(float value){
    sr = value;
    setAttack(attackTime);
    setDecay(decayTime);
    setRelease(releaseTime);
  }
  /** Seconds from 0 to 1 */
  void setAttack(float seconds){
    attackTime = max(seconds, 0.0f);
    updateAttack();
  }
  /** Seconds from 1 to within -60 dB of the sustain level */
  void setDecay(float seconds){
    decayTime = max(seconds, 0.0f);
    decayKeep = keep(decayTime, LN_1000);
  }
  /** Seconds to fall by 60 dB */
  void setRelease(float seconds){
    releaseTime = max(seconds, 0.0f);
    releaseKeep = keep(releaseTime, LN_1000);
  }
  /** A change in the decay or sustain stage glides there at the decay rate */
  void setSustain(float value){
    value = min(max(value, 0.0f), 1.0f);
    offset += sustain - value;
    sustain = value;
  }
  /**
   * The level the attack charges towards, above 1 (clamped to at least
   * 1.001). The attack time stays from 0 to 1.
   */
  void setOvershoot(float target){
    overshoot = max(target, 1.001f);
    updateAttack();
  }
  float getOvershoot() const {
    return overshoot;
  }
  /** If set, a gate on while the gate is on restarts the attack */
  void setRegate(bool state){
    regate = state;
  }
  void gate(bool state, int delay){
    if(gateState != state || (state && regate)){
      gateState = state;
      gateDelay = delay;
    }
    triggered = false;
  }
  void trigger(bool state, int delay){
    gate(state, delay);
    triggered = state;
  }
  float getLevel() const {
    return level;
  }
  void setLevel(float value){
    level = value;
    offset = value - sustain;
  }
  Stage getStage() const {
    return stage;
  }
  bool isIdle() const {
    return stage == kIdle;
  }
  float generate(){
    if(gateDelay == 0)
      stage = gateState ? kAttack : (stage == kIdle ? kIdle : kRelease);
    if(gateDelay >= 0)
      gateDelay--;
    switch(stage){
    case kAttack:
      level = overshoot - attackKeep * (overshoot - level);
      if(level >= 1.0f){
        level = 1.0f;
        offset = 1.0f - sustain;
        stage = kDecay;
      }
      break;
    case kDecay:
      offset *= decayKeep;
      level = sustain + offset;
      if(offset <= (1.0f - sustain) * (1.0f / 1000)){
        if(triggered){
          gateState = false;
          stage = kRelease;
        }else{
          stage = kSustain;
        }
      }
      break;
    case kSustain:
      offset *= decayKeep;
      level = sustain + offset;
      break;
    case kRelease:
      level *= releaseKeep;
      if(level < IDLE_LEVEL){
        level = 0;
        stage = kIdle;
      }
      break;
    case kIdle:
      break;
    }
    return level;
  }
  void generate(FloatArray output){
    float* out = output.getData();
    size_t len = output.getSize();
    for(size_t i = 0; i < len; ++i)
      out[i] = generate();
  }
  void process(FloatArray input, FloatArray output){
    const float* in = input.getData();
    float* out = output.getData();
    size_t len = min(input.getSize(), output.getSize());
    for(size_t i = 0; i < len; ++i)
      out[i] = in[i] * generate();
  }
  static RcEnvelope* create(float sr){
    return new RcEnvelope(sr);
  }
  static void destroy(RcEnvelope* obj){
    delete obj;
  }
};

#endif /* __Drift_h__ */
