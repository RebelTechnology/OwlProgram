#ifndef __ParamResponse_h__
#define __ParamResponse_h__

#include <stddef.h>
#include <stdint.h>
#include "basicmaths.h"
#include "SmoothValue.h"
#include "TakeoverValue.h"
#include "DspHelpers.h"
// unused here: owl-fx main's Bucket, BucketLite and ModalPlate reach TimeChange<>::quarterSine through it
#include "TimeChange.h"

#define PARAMRESPONSE_INLINE inline __attribute__((always_inline))

/**
 * How a parameter moves to a new setting: the response mode each design
 * declares for each of its parameters.
 *
 * | Mode               | A change                                      | For |
 * |--------------------|-----------------------------------------------|-----|
 * | PARAM_GLIDE        | a one-pole glide, time constant in seconds    | gains, mix, feedback, tone, modulation depth and rate, tape-style delay time |
 * | PARAM_CROSSFADE    | two settings, faded between in a fixed time   | what can't move smoothly: delay time without pitch bend, sizes, algorithm or table switches |
 * | PARAM_SNAP         | at once, after hysteresis                     | selectors, divisions, on/off, anything quantised |
 */
enum ParamMode {
  PARAM_GLIDE,
  PARAM_CROSSFADE,
  PARAM_SNAP
};

/**
 * One parameter's response: maps a normalised setting in [0, 1] onto
 * [min, max] (skew as getFloatParameter: LIN 1, EXP 0.5, LOG 2; the value
 * is min + (max - min) x^(1/skew)) and moves the value to it by its
 * ParamMode. Its settings come from a knob (setControl(), with soft
 * takeover) or from a preset, macro or morph (setValue()).
 *
 * GLIDE wraps SmoothValue, on the distance d from the value to its target
 * x: d = lambda d per sample, lambda = exp(-1/(tau sr)), y = x + d, so a
 * step reaches 1 - 1/e of the way in tau seconds whatever the block size.
 * Smoothing y itself, y = lambda y + (1 - lambda) x, stalls in float short
 * of x once (1 - lambda)(x - y) is under half an ulp of y: by 0.3% of the
 * span for a glide of 1 s; d decays all the way. process() glides per
 * sample; next() moves a whole block in one update, lambda^len, and gives
 * the value the per-sample glide has at the block's end (the value then
 * steps once per block, as getFloatParameter's smoothing does). Within 1e-6
 * of the span of its target the glide lands on it exactly.
 *
 * CROSSFADE holds two values, getFrom() and getTo(), for a host that
 * renders both and mixes them by crossfade()'s gains (CrossfadeLaw, as
 * TimeChange: equal power by default). A fade takes getFadeLength()
 * samples whatever the block size, and ends at gains exactly 0 and 1. A
 * fade starts at a block start: a change during a fade waits for it to end,
 * and only the latest waiting change is kept. process() and next() give the
 * linear ramp from getFrom() to getTo() along the fade, for a value that may
 * move but has to arrive in a fixed time.
 *
 * SNAP wraps StiffValue: a knob's setting changes the value at the next
 * block start once it has moved more than the hysteresis (default
 * DEFAULT_HYSTERESIS of the knob's range); setValue() is taken as it is.
 * CROSSFADE uses the same hysteresis, so knob noise starts no fade.
 *
 * Takeover (on by default) wraps TakeoverValue: setValue() locks the knob,
 * which then changes nothing until it comes within the takeover threshold
 * of the value set, or crosses it between two readings, and from there
 * follows the knob. A preset or a morph thus never jumps to wherever the
 * knob happens to be.
 *
 * A design, per parameter, per block (one advancing call per block: next(),
 * process() or crossfade()):
 *
 *   // constructor
 *   mix = ParamResponse::create(PARAM_GLIDE, 0, 1, 0.5f, getSampleRate());
 *   time = ParamResponse::create(PARAM_CROSSFADE, 0.01f, 2.0f, 0.25f, getSampleRate(), Patch::EXP);
 *   time->setFadeTime(0.05f);
 *   // processAudio
 *   mix->setControl(getParameterValue(PARAMETER_A));
 *   mix->process(gain, len);                 // a gain per sample
 *   time->setControl(getParameterValue(PARAMETER_B));
 *   time->crossfade(gOut, gIn, len);         // then render getFrom() and getTo()
 *
 * A design that keeps getFloatParameter() for a glide gets a time constant
 * in seconds with parameterLambda(), as its lambda argument.
 *
 * Memory: create() allocates the object only; nothing is allocated while
 * processing. Any placement.
 */
class ParamResponse {
public:
  static constexpr float DEFAULT_GLIDE = 0.02f;
  static constexpr float DEFAULT_FADE = 0.05f;
  /** Of the knob's range: about 8 steps of a 12-bit reading */
  static constexpr float DEFAULT_HYSTERESIS = 0.002f;
  /**
   * Of the knob's range: how near the knob must come to pick a locked value
   * up, the largest jump at the pickup; a knob moving past it faster is
   * caught by crossing it
   */
  static constexpr float DEFAULT_TAKEOVER = 0.002f;
  static constexpr float SETTLE = 1e-6f;

private:
  ParamMode mode;
  float sr;
  float minimum, maximum, skew;
  float target;
  bool takeover;
  TakeoverValue<float> knob;
  float lastKnob;
  bool haveKnob;
  StiffValue<float> stiff;
  /** GLIDE: the value less its goal, which decays to 0 */
  SmoothValue<float> distance;
  float glideTime;
  float goal;
  float settle;
  size_t blockLength;
  float blockLambda;
  CrossfadeLaw law;
  size_t fadeLength;
  size_t fadePos;
  float from, to, pending;
  bool hasPending;

  float map(float x) const {
    float u = skew == 1.0f ? x : powf(x, 1.0f / skew);
    return minimum + (maximum - minimum) * u;
  }

  void updateSettle(){
    settle = SETTLE * fabsf(maximum - minimum);
  }

  void setGlideLambda(){
    distance.lambda = lambda(glideTime, sr);
    blockLength = 0;
  }

  /** Begin a waiting fade, at a block start, once the last one is over */
  void beginBlock(){
    if(fadePos < fadeLength)
      return;
    from = to;
    if(hasPending){
      to = pending;
      hasPending = false;
      fadePos = 0;
    }
  }

  PARAMRESPONSE_INLINE float fadeAt(size_t p) const {
    return p >= fadeLength ? 1.0f : (float)p / (float)fadeLength;
  }

  void apply(float x, bool fromKnob){
    x = x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
    target = x;
    switch(mode){
    case PARAM_GLIDE: {
      const float y = goal + distance.get();
      goal = map(x);
      distance.reset(y - goal);
      break;
    }
    case PARAM_SNAP:
    case PARAM_CROSSFADE:
      if(fromKnob)
        stiff.update(x);
      else
        stiff.reset(x);
      goal = map(stiff.get());
      if(mode == PARAM_CROSSFADE){
        hasPending = goal != to;
        pending = goal;
      }
      break;
    }
  }

  /** Every state at the target, nothing moving */
  void settleAll(){
    goal = map(target);
    stiff.reset(target);
    distance.reset(0.0f);
    from = to = pending = goal;
    hasPending = false;
    fadePos = fadeLength;
  }

public:
  ParamResponse(ParamMode mode, float min, float max, float init, float sr, float skew = 1.0f)
    : mode(mode), sr(sr), minimum(min), maximum(max), skew(skew), target(init),
      takeover(true), knob(DEFAULT_TAKEOVER, init), lastKnob(init), haveKnob(false),
      stiff(DEFAULT_HYSTERESIS, init), distance(0.0f, 0.0f), glideTime(DEFAULT_GLIDE),
      goal(0), settle(0), blockLength(0), blockLambda(0), law(XFADE_EQUAL_POWER),
      fadeLength(1), fadePos(1), from(0), to(0), pending(0), hasPending(false) {
    updateSettle();
    setGlideLambda();
    setFadeTime(DEFAULT_FADE);
    settleAll();
  }

  /**
   * One-pole coefficient for a time constant of seconds, per update of
   * samples samples: exp(-samples/(seconds sr)); 0 (no smoothing) when
   * seconds <= 0
   */
  static float lambda(float seconds, float sr, size_t samples = 1){
    return seconds > 0.0f ? expf(-(float)samples / (seconds * sr)) : 0.0f;
  }

  /**
   * getFloatParameter()'s lambda for a time constant of seconds: it
   * rescales lambda by SmoothValue::normal() from a block of 128 to the
   * patch's block size, so the time constant holds at any block size
   */
  static float parameterLambda(float seconds, float sr){
    return lambda(seconds, sr, 128);
  }

  ParamMode getMode() const {
    return mode;
  }

  /** Change the mode: the value goes to the current setting at once */
  void setMode(ParamMode m){
    mode = m;
    settleAll();
  }

  void setRange(float min, float max, float sk = 1.0f){
    minimum = min;
    maximum = max;
    skew = sk;
    updateSettle();
    apply(target, false);
  }

  float getMinimum() const {
    return minimum;
  }

  float getMaximum() const {
    return maximum;
  }

  /** GLIDE's time constant: a step is 1 - 1/e of the way after seconds */
  void setGlideTime(float seconds){
    if(seconds == glideTime)
      return;
    glideTime = seconds;
    setGlideLambda();
  }

  float getGlideTime() const {
    return glideTime;
  }

  /**
   * CROSSFADE's fade length in samples (0: a switch from one sample to the
   * next, which clicks); a fade under way keeps its position as a fraction
   */
  void setFadeLength(size_t len){
    size_t steps = len ? len : 1;
    if(steps == fadeLength)
      return;
    if(fadePos >= fadeLength)
      fadePos = steps;
    else
      fadePos = (size_t)(((uint64_t)fadePos * steps + fadeLength / 2) / fadeLength);
    fadeLength = steps;
  }

  void setFadeTime(float seconds){
    setFadeLength(seconds > 0 ? (size_t)(seconds * sr + 0.5f) : 0);
  }

  size_t getFadeLength() const {
    return fadeLength;
  }

  void setCrossfadeLaw(CrossfadeLaw l){
    law = l;
  }

  /** SNAP's and CROSSFADE's knob hysteresis, a fraction of the knob's range */
  void setHysteresis(float delta){
    stiff.delta = delta;
  }

  void setTakeover(bool on){
    takeover = on;
    if(!on)
      knob.setLocked(false);
  }

  /** The takeover threshold, a fraction of the knob's range */
  void setTakeoverThreshold(float threshold){
    const bool locked = knob.isLocked();
    knob = TakeoverValue<float>(threshold, knob.get());
    knob.setLocked(locked);
  }

  /** True while the knob is locked out after setValue() */
  bool isLocked(){
    return knob.isLocked();
  }

  /** A knob reading in [0, 1], at a block start */
  void setControl(float x){
    if(takeover && knob.isLocked() && haveKnob){
      const float held = knob.get();
      if((lastKnob - held) * (x - held) <= 0.0f)
        knob.setLocked(false);
    }
    knob.update(x);
    lastKnob = x;
    haveKnob = true;
    if(!knob.isLocked())
      apply(x, true);
  }

  /** A setting in [0, 1] from a preset, macro or morph; locks the knob out */
  void setValue(float x){
    if(takeover){
      knob.setLocked(false);
      knob.update(x);
      knob.setLocked(true);
    }
    apply(x, false);
  }

  /** Go to the current setting at once (a preset load that must not glide) */
  void reset(){
    settleAll();
  }

  /** The setting, in [0, 1] */
  float getTarget() const {
    return target;
  }

  /** The value the parameter is going to */
  float getTargetValue() const {
    return goal;
  }

  /** The value now: after the last sample given */
  float getValue(){
    switch(mode){
    case PARAM_GLIDE:
      return goal + distance.get();
    case PARAM_CROSSFADE:
      return fadePos >= fadeLength ? to : from + (to - from) * fadeAt(fadePos);
    default:
      return goal;
    }
  }

  /** CROSSFADE: the outgoing and incoming values, for the samples of the last crossfade() */
  float getFrom() const {
    return from;
  }

  float getTo() const {
    return to;
  }

  /** True while the value is still moving to its setting */
  bool isFading(){
    return mode == PARAM_CROSSFADE ? fadePos < fadeLength || hasPending
      : mode == PARAM_GLIDE ? distance.get() != 0.0f
      : false;
  }

  /** Advance len samples; the value at the last of them */
  float next(size_t len){
    switch(mode){
    case PARAM_GLIDE: {
      if(len != blockLength){
        blockLength = len;
        blockLambda = lambda(glideTime, sr, len);
      }
      const float l = distance.lambda;
      distance.lambda = blockLambda;
      distance.update(0.0f);
      distance.lambda = l;
      if(fabsf(distance.get()) <= settle)
        distance.reset(0.0f);
      return goal + distance.get();
    }
    case PARAM_CROSSFADE:
      beginBlock();
      fadePos = fadePos + len < fadeLength ? fadePos + len : fadeLength;
      return getValue();
    default:
      return goal;
    }
  }

  /** Advance len samples, writing each sample's value to out */
  void process(float* out, size_t len){
    switch(mode){
    case PARAM_GLIDE: {
      const float x = goal;
      size_t i = 0;
      for(; i < len && distance.get() != 0.0f; ++i){
        distance.update(0.0f);
        if(fabsf(distance.get()) <= settle)
          distance.reset(0.0f);
        out[i] = x + distance.get();
      }
      for(; i < len; ++i)
        out[i] = x;
      break;
    }
    case PARAM_CROSSFADE: {
      beginBlock();
      const float a = from, d = to - from;
      size_t i = 0;
      for(; i < len && fadePos < fadeLength; ++i){
        ++fadePos;
        out[i] = fadePos >= fadeLength ? to : a + d * fadeAt(fadePos);
      }
      for(; i < len; ++i)
        out[i] = to;
      break;
    }
    default:
      for(size_t i = 0; i < len; ++i)
        out[i] = goal;
      break;
    }
  }

  /**
   * CROSSFADE: advance len samples, writing the gains of getFrom() and
   * getTo() (read them after this call) for each sample; settled, 0 and 1.
   * In the other modes, all 0 and 1.
   */
  void crossfade(float* gainFrom, float* gainTo, size_t len){
    size_t i = 0;
    if(mode == PARAM_CROSSFADE){
      beginBlock();
      for(; i < len && fadePos < fadeLength; ++i){
        ++fadePos;
        if(fadePos >= fadeLength){
          gainFrom[i] = 0.0f;
          gainTo[i] = 1.0f;
          continue;
        }
        const float t = fadeAt(fadePos);
        switch(law){
        case XFADE_EQUAL_POWER:
          gainFrom[i] = quarterSine(1.0f - t);
          gainTo[i] = quarterSine(t);
          break;
        case XFADE_EQUAL_GAIN: {
          const float s = quarterSine(t);
          gainTo[i] = s * s;
          gainFrom[i] = 1.0f - s * s;
          break;
        }
        default:
          gainFrom[i] = 1.0f - t;
          gainTo[i] = t;
          break;
        }
      }
    }
    for(; i < len; ++i){
      gainFrom[i] = 0.0f;
      gainTo[i] = 1.0f;
    }
  }

  static ParamResponse* create(ParamMode mode, float min, float max, float init, float sr, float skew = 1.0f){
    return new ParamResponse(mode, min, max, init, sr, skew);
  }

  static void destroy(ParamResponse* obj){
    delete obj;
  }
};

/**
 * Two snapshots of up to N parameters' settings, and a position between
 * them: set(m) gives each parameter (1 - m) a + m b by setValue(), so m = 0
 * and m = 1 give the snapshots exactly. With an expression pedal on m it is
 * a two-snapshot morph; with snapshots fixed by the design and a knob on m,
 * a macro (ParamMacro) that moves several parameters at once, each over its
 * own range, inverted when b < a. The parameters' own modes then glide,
 * fade or snap to the morphed settings, and their knobs take over from
 * them.
 *
 * Memory: create() allocates the object only. Any placement.
 */
template<size_t N>
class ParamMorph {
  ParamResponse* params[N];
  float snapshots[2][N];
  size_t count;
  float position;

public:
  ParamMorph() : count(0), position(0) {}

  /** Add a parameter, both snapshots at its current setting; its index, or N if full */
  size_t add(ParamResponse* p){
    if(count >= N)
      return N;
    params[count] = p;
    snapshots[0][count] = snapshots[1][count] = p->getTarget();
    return count++;
  }

  /** Add a parameter going from a (m = 0) to b (m = 1) */
  size_t add(ParamResponse* p, float a, float b){
    size_t i = add(p);
    if(i < N){
      snapshots[0][i] = a;
      snapshots[1][i] = b;
    }
    return i;
  }

  size_t getSize() const {
    return count;
  }

  /** Snapshot slot (0 or 1) of parameter i */
  void setSnapshot(int slot, size_t i, float x){
    if(i < count)
      snapshots[slot & 1][i] = x;
  }

  float getSnapshot(int slot, size_t i) const {
    return snapshots[slot & 1][i];
  }

  /** Take the parameters' current settings into a snapshot */
  void store(int slot){
    for(size_t i = 0; i < count; ++i)
      snapshots[slot & 1][i] = params[i]->getTarget();
  }

  /** Morph position m in [0, 1] (clamped), at a block start */
  void set(float m){
    m = m < 0.0f ? 0.0f : m > 1.0f ? 1.0f : m;
    position = m;
    const float k = 1.0f - m;
    for(size_t i = 0; i < count; ++i)
      params[i]->setValue(k * snapshots[0][i] + m * snapshots[1][i]);
  }

  float getPosition() const {
    return position;
  }

  /**
   * A pedal or knob reading onto [0, 1] with a dead zone at each end, so
   * that the ends are reached: a 12-bit reading tops out at 4095/4096
   */
  static float pedal(float x, float dead = 1.0f / 64){
    x = (x - dead) / (1.0f - 2 * dead);
    return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
  }

  static ParamMorph<N>* create(){
    return new ParamMorph<N>();
  }

  static void destroy(ParamMorph<N>* obj){
    delete obj;
  }
};

template<size_t N>
using ParamMacro = ParamMorph<N>;

#endif // __ParamResponse_h__
