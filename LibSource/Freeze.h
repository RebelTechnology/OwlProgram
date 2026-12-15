#ifndef __Freeze_h__
#define __Freeze_h__

#include <stddef.h>
#include <stdint.h>
#include <type_traits>
#include "TimeChange.h"

#define FREEZE_INLINE inline __attribute__((always_inline))

/**
 * What a Freeze does to its loop while engaged.
 *
 * | Mode                 | Input            | Feedback | Sounds like |
 * |----------------------|------------------|----------|-------------|
 * | FREEZE_MODE_INFINITE | kept             | to 1.0   | the tail stops decaying and new input piles onto it |
 * | FREEZE_MODE_FREEZE   | crossfaded to 0  | to 1.0   | the tail holds as it was; new input is not heard in it |
 */
enum FreezeMode {
  FREEZE_MODE_INFINITE,
  FREEZE_MODE_FREEZE
};

/**
 * Freeze and infinite sustain for any feedback structure: a controller that
 * gives, per sample, the gain pair the host's loop applies, an input gain
 * on what enters the loop and a feedback gain on what goes round it, and
 * moves them with an equal-power crossfade when the freeze is engaged or
 * released (or the mode changes while engaged). It holds no audio.
 *
 * Two fade positions, each counted in whole samples from 0 to the fade
 * length: the hold position h (to 1 while engaged) and the mute position m
 * (to 1 while engaged in FREEZE_MODE_FREEZE). The gains are
 *
 *   hold gain      s = sin(pi/2 h)
 *   input gain     c = cos(pi/2 m)
 *   feedback gain  g = base + (1 - base) s     (feedbackGain(base, s))
 *
 * so in freeze mode, where m = h, c^2 + s^2 = 1 at every sample (to 5e-7,
 * TimeChange's quarterSine), and at the fade's end the gains are exactly 0
 * and 1.0. The feedback gain is monotonic between the loop's own base gain
 * and 1.0, never above 1.0, so the fade itself adds no energy.
 *
 * Three ways to use it:
 * - getGains(): input and feedback gains for a loop whose feedback gain is
 *   one number, setFeedback();
 * - getHoldGains(): input and hold gains, for a loop with a base gain per
 *   line (an FDN): each line applies feedbackGain(base_i, s). A loop that
 *   damps with filters can blend the filtered and unfiltered feedback by s,
 *   (1 - s) H + s, whose magnitude stays within 1 when |H| <= 1;
 * - process(): the summing junction of one loop, input c x + feedback g y.
 *
 * Each call advances the fades by len samples; settled gains are constant,
 * a fade costs two quarterSine polynomials per sample. Changes (setFrozen,
 * setMode, setFeedback, setFadeLength) are taken between calls; a change
 * during a fade turns it round from where it is. A fade length of 0 switches
 * from one sample to the next (a hard switch, which clicks).
 *
 * The two modes are the freeze and infinite gestures of ambient reverb
 * pedals (Strymon Cloudburst). Infinite mode with input still arriving
 * grows without bound in a lossless loop: put a limiter in the loop
 * (Governor) when that can happen.
 *
 * Memory: create() and createFadeTime() allocate the object only, a few words; nothing is
 * allocated while processing. Any placement.
 */
class Freeze {
public:
  /** 100 ms at 48 kHz */
  static constexpr size_t DEFAULT_FADE = 4800;

private:
  FreezeMode mode;
  bool frozen;
  float feedback;
  /** Steps of a fade: the requested length, or 1 for a switch */
  size_t fadeLength;
  size_t requestedFade;
  float invFade;
  size_t hold;
  size_t mute;

  size_t holdTarget() const {
    return frozen ? fadeLength : 0;
  }

  size_t muteTarget() const {
    return frozen && mode == FREEZE_MODE_FREEZE ? fadeLength : 0;
  }

  /** Position p of the current fade length, rounded, at a fade of steps */
  size_t rescale(size_t p, size_t steps) const {
    return (size_t)(((uint64_t)p * steps + fadeLength / 2) / fadeLength);
  }

  static FREEZE_INLINE size_t toward(size_t p, size_t target){
    return p < target ? p + 1 : p > target ? p - 1 : p;
  }

  FREEZE_INLINE float holdGainAt(size_t h) const {
    return h == 0 ? 0.0f : h >= fadeLength ? 1.0f : TimeChange<>::quarterSine(h * invFade);
  }

  FREEZE_INLINE float inputGainAt(size_t m) const {
    return m == 0 ? 1.0f : m >= fadeLength ? 0.0f : TimeChange<>::quarterSine((fadeLength - m) * invFade);
  }

  /**
   * Fill input and second with len gains; second is the hold gain, or the
   * feedback gain feedbackGain(feedback, s) when asFeedback
   */
  void run(float* input, float* second, size_t len, bool asFeedback){
    const size_t ht = holdTarget(), mt = muteTarget();
    size_t i = 0;
    for(; i < len && (hold != ht || mute != mt); ++i){
      hold = toward(hold, ht);
      mute = toward(mute, mt);
      float s = holdGainAt(hold);
      input[i] = inputGainAt(mute);
      second[i] = asFeedback ? feedbackGain(feedback, s) : s;
    }
    if(i < len){
      const float c = inputGainAt(mute);
      const float s = asFeedback ? feedbackGain(feedback, holdGainAt(hold)) : holdGainAt(hold);
      for(; i < len; ++i){
        input[i] = c;
        second[i] = s;
      }
    }
  }

public:
  Freeze(size_t fade = DEFAULT_FADE, float feedback = 0.0f)
    : mode(FREEZE_MODE_FREEZE), frozen(false), feedback(feedback),
      fadeLength(1), requestedFade(1), invFade(1), hold(0), mute(0) {
    setFadeLength(fade);
  }

  /**
   * The loop gain from base to 1.0 by the hold gain s in [0, 1]: exactly
   * base at s = 0 and exactly 1.0 at s = 1
   */
  static FREEZE_INLINE float feedbackGain(float base, float s){
    return s >= 1.0f ? 1.0f : base + (1.0f - base) * s;
  }

  void setMode(FreezeMode m){
    mode = m;
  }

  FreezeMode getMode() const {
    return mode;
  }

  /** Engage (true) or release (false) */
  void setFrozen(bool on){
    frozen = on;
  }

  bool isFrozen() const {
    return frozen;
  }

  void toggle(){
    frozen = !frozen;
  }

  /** True while either gain is still moving */
  bool isFading() const {
    return hold != holdTarget() || mute != muteTarget();
  }

  /** The loop's own feedback gain while released, for getGains() and process() */
  void setFeedback(float base){
    feedback = base;
  }

  float getFeedback() const {
    return feedback;
  }

  /**
   * The crossfade's length in samples; a fade under way keeps its position
   * as a fraction of the fade
   */
  void setFadeLength(size_t len){
    size_t steps = len ? len : 1;
    requestedFade = len;
    if(steps == fadeLength)
      return;
    hold = rescale(hold, steps);
    mute = rescale(mute, steps);
    fadeLength = steps;
    invFade = 1.0f / steps;
  }

  void setFadeTime(float seconds, float sr){
    setFadeLength(seconds > 0 ? (size_t)(seconds * sr + 0.5f) : 0);
  }

  size_t getFadeLength() const {
    return requestedFade;
  }

  /** Move both fades to where they are going, at once */
  void reset(){
    hold = holdTarget();
    mute = muteTarget();
  }

  /** The gains of the last sample given (before any, of the current state) */
  float getInputGain() const {
    return inputGainAt(mute);
  }

  float getHoldGain() const {
    return holdGainAt(hold);
  }

  float getFeedbackGain() const {
    return feedbackGain(feedback, holdGainAt(hold));
  }

  /** The next sample's input and feedback gains */
  void next(float& inputGain, float& feedbackGain){
    run(&inputGain, &feedbackGain, 1, true);
  }

  /** The next len samples' input and feedback gains (feedback base setFeedback()) */
  void getGains(float* inputGain, float* feedbackGain, size_t len){
    run(inputGain, feedbackGain, len, true);
  }

  /** The next len samples' input and hold gains, for feedbackGain(base, s) per line */
  void getHoldGains(float* inputGain, float* holdGain, size_t len){
    run(inputGain, holdGain, len, false);
  }

  /**
   * One loop's summing junction: out = c input + g feedback, for the next
   * len samples; out may be input or feedback
   */
  void process(const float* input, const float* fb, float* out, size_t len){
    const size_t ht = holdTarget(), mt = muteTarget();
    size_t i = 0;
    for(; i < len && (hold != ht || mute != mt); ++i){
      hold = toward(hold, ht);
      mute = toward(mute, mt);
      out[i] = inputGainAt(mute) * input[i] + feedbackGain(feedback, holdGainAt(hold)) * fb[i];
    }
    if(i < len){
      const float c = inputGainAt(mute);
      const float g = feedbackGain(feedback, holdGainAt(hold));
      for(; i < len; ++i)
        out[i] = c * input[i] + g * fb[i];
    }
  }

  /** A fade of fadeLength samples */
  static Freeze* create(size_t fadeLength = DEFAULT_FADE, float feedback = 0.0f){
    return new Freeze(fadeLength, feedback);
  }

  /**
   * A floating-point first argument is a sample rate or a time in seconds,
   * which would otherwise convert silently to a fade length in samples:
   * use createFadeTime()
   */
  template<typename T, typename std::enable_if<std::is_floating_point<T>::value, int>::type = 0>
  static Freeze* create(T, float = 0.0f) = delete;

  /** A fade of fadeSeconds at sample rate sr */
  static Freeze* createFadeTime(float sr, float fadeSeconds, float feedback = 0.0f){
    Freeze* obj = new Freeze(0, feedback);
    obj->setFadeTime(fadeSeconds, sr);
    return obj;
  }

  /**
   * createFadeTime(sr, fadeSeconds, feedback); with three arguments the
   * call cannot reach create(fadeLength, feedback)
   */
  static Freeze* create(float sr, float fadeSeconds, float feedback){
    return createFadeTime(sr, fadeSeconds, feedback);
  }

  static void destroy(Freeze* obj){
    delete obj;
  }
};

#endif // __Freeze_h__
