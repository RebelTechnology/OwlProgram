#ifndef __TimeChange_h__
#define __TimeChange_h__

#include "DelayLine.h"
#include "TapTempo.h"

/**
 * How a TimeChange moves its read head to a new delay.
 *
 * | Mode             | Change | Reads | Sounds like |
 * |------------------|--------|-------|-------------|
 * | TIMECHANGE_GLIDE | the read head ramps, at most getGlideRate() samples of delay per sample | 1 | varispeed: pitch bends while it moves (ratio 1 - rate) |
 * | TIMECHANGE_XFADE | a crossfade of getFadeLength() samples to a second head at the new delay | 2 while fading, else 1 | no pitch change; a short blend of the old and new echoes |
 * | TIMECHANGE_QUANT | XFADE to the delay snapped to a division of a TapTempo period | as XFADE | tempo-synced delay |
 */
enum TimeChangeMode {
  TIMECHANGE_GLIDE,
  TIMECHANGE_XFADE,
  TIMECHANGE_QUANT
};

/**
 * Gains of a crossfade, at fade position t in (0, 1].
 *
 * | Law                | Outgoing, incoming | Use |
 * |--------------------|--------------------|-----|
 * | XFADE_EQUAL_POWER  | cos, sin (quarter period) | uncorrelated heads (jumps longer than the signal's correlation): constant power |
 * | XFADE_EQUAL_GAIN   | cos², sin² | correlated heads (small jumps): constant amplitude, smooth ends |
 * | XFADE_LINEAR       | 1 - t, t | as equal gain, with corners at the ends |
 */
enum CrossfadeLaw {
  XFADE_EQUAL_POWER,
  XFADE_EQUAL_GAIN,
  XFADE_LINEAR
};

/**
 * Delay-time changes for a DelayLine: a read controller that holds one or two
 * read heads on a line the caller owns and writes.
 *
 * setDelay() sets the requested delay; each read() moves towards it by the
 * mode's rule. In XFADE and QUANT a change that arrives during a fade waits
 * for the fade to end, and then fades from there; only the latest waiting
 * change is kept, so a knob turned during a fade gives one more fade, not
 * one per block. A fade's length is in samples, independent of the block
 * size: it can end, and the next one start, inside a block. Switching to
 * GLIDE during a fade takes effect when the fade ends. Changes are taken at
 * block starts: setDelay() between two read() calls.
 *
 * QUANT snaps the requested delay to the nearest (in ratio) of a set of
 * divisions of the tempo's period, with a little hysteresis so a delay
 * between two divisions does not flip between them. A new requested delay
 * picks the division; a tempo change keeps it, moving the delay to the
 * division of the new period. Without a tempo, QUANT behaves as XFADE.
 *
 * A head read before the block it serves is written, such as a feedback
 * head that must be read to make the block it writes, sets a read offset of
 * the block length (setReadOffset()): every delay stays in the caller's
 * terms, the delay from the sample written to the sample read, and the heads
 * read at the delay less the offset. So QUANT snaps the requested delay
 * itself and the head lands on the division exactly.
 *
 * Every target is clamped to [min_delay, line.getMaxDelay(len)] of the read,
 * that is [offset + min_delay, offset + line.getMaxDelay(len)] of the delay.
 * A new TimeChange reads at delay 0: reset() it to the starting delay first.
 *
 * Memory: create() allocates the second head's buffer of blocksize floats;
 * longer fading reads are split into blocksize pieces. Nothing is allocated
 * while processing. A settled read costs one DelayLine read; a fade costs
 * two, and a 9th-order polynomial per sample for the equal-power and
 * equal-gain laws.
 */
template<DelayInterpolation im = DELAY_LINEAR>
class TimeChange {
public:
  static constexpr float default_glide_rate = 0.125f;
  static constexpr float default_hysteresis = 0.03f;

private:
  /** Default QUANT divisions of the beat: straight, dotted and triplet notes from 1/8 to 6 beats */
  static constexpr size_t default_divisions_count = 16;
  static constexpr float default_divisions[default_divisions_count] = {
    0.125f, 1.0f/6, 0.1875f, 0.25f, 1.0f/3, 0.375f, 0.5f, 2.0f/3,
    0.75f, 1.0f, 4.0f/3, 1.5f, 2.0f, 3.0f, 4.0f, 6.0f
  };

  TimeChangeMode mode;
  TimeChangeMode nextMode;
  CrossfadeLaw law;
  float* scratch;
  size_t blocksize;
  size_t fadeLength;
  float glideRate;

  DelayTime requested;
  DelayTime target;
  /** The settled head, and the outgoing one while fading */
  DelayTime current;
  /** The incoming head while fading */
  DelayTime next;
  DelayLineHead headCurrent;
  DelayLineHead headNext;
  bool fading;
  /** Samples of the current fade already output */
  size_t fadePosition;
  int32_t readOffset;

  TapTempo* tempo;
  const float* divisions;
  size_t divisionsCount;
  float hysteresis;
  int division;
  DelayTime snappedRequest;

  static bool same(const DelayTime& a, const DelayTime& b){
    return a.samples == b.samples && a.fraction == b.fraction;
  }

  /** The delay a head reads at for a delay d */
  DelayTime ahead(DelayTime d) const {
    d.samples -= readOffset; // d.fraction stays normalised
    return d;
  }

  DelayTime clampDelay(const DelayTime& d, float maxDelay) const {
    DelayTime r = ahead(d);
    if(r.samples < 2 && r.toFloat() < DelayLine<im>::min_delay)
      r = DelayTime(DelayLine<im>::min_delay);
    else if(r.toFloat() > maxDelay)
      r = DelayTime(maxDelay);
    else
      return d;
    r.samples += readOffset;
    return r;
  }

  /** Index of the division nearest (in log ratio) to delay/period */
  static int nearest(float ratio, const float* divs, size_t n){
    int best = 0;
    float bestDistance = fabsf(logf(ratio/divs[0]));
    for(size_t i=1; i<n; ++i){
      float distance = fabsf(logf(ratio/divs[i]));
      if(distance < bestDistance){
        best = (int)i;
        bestDistance = distance;
      }
    }
    return best;
  }

  void updateTarget(){
    if(mode != TIMECHANGE_QUANT || tempo == NULL || tempo->getPeriodInSamples() == 0){
      target = requested;
      division = -1;
      return;
    }
    float period = (float)tempo->getPeriodInSamples();
    if(division < 0 || !same(requested, snappedRequest)){
      // a new request picks the division; a new tempo keeps it
      float ratio = max(requested.toFloat(), 1.0f) / period;
      int best = nearest(ratio, divisions, divisionsCount);
      if(division >= 0 && division < (int)divisionsCount && best != division){
        float toBest = fabsf(logf(ratio/divisions[best]));
        float toCurrent = fabsf(logf(ratio/divisions[division]));
        if(toBest + hysteresis >= toCurrent)
          best = division;
      }
      division = best;
      snappedRequest = requested;
    }
    target = DelayTime(floorf(divisions[division]*period + 0.5f));
  }

  /**
   * out[i] = the gain-mixed heads for samples [offset, offset+n) of the last
   * len written; n <= blocksize
   */
  void fade(const DelayLine<im>& line, float* out, size_t offset, size_t n, size_t len){
    // a read of n samples at delay d + (len - offset - n) gives samples [offset, offset+n)
    int32_t shift = (int32_t)(len - offset - n) - readOffset;
    line.read(out, n, DelayTime(current.samples + shift, current.fraction), headCurrent);
    line.read(scratch, n, DelayTime(next.samples + shift, next.fraction), headNext);
    const float inc = 1.0f/fadeLength;
    const float t0 = (fadePosition + 1)*inc;
    // gains from t per sample, not a recurrence, and an int index, so the loops vectorise
    float* __restrict a = out;
    const float* __restrict b = scratch;
    const int count = (int)n;
    if(law == XFADE_LINEAR){
      for(int i=0; i<count; ++i){
        float t = t0 + i*inc;
        a[i] += t*(b[i] - a[i]);
      }
    }else if(law == XFADE_EQUAL_POWER){
      for(int i=0; i<count; ++i){
        float t = t0 + i*inc;
        a[i] = quarterSine(1 - t)*a[i] + quarterSine(t)*b[i];
      }
    }else{
      for(int i=0; i<count; ++i){
        float s = quarterSine(t0 + i*inc);
        s *= s;
        a[i] += s*(b[i] - a[i]);
      }
    }
    fadePosition += n;
  }

public:
  /**
   * sin(pi/2 x) for x in [0, 1]: an odd polynomial to x^9, least-squares
   * fitted with p(1) = 1; error below 2e-7, sin^2 + cos^2 within 5e-7 of 1
   */
  static DELAYLINE_INLINE float quarterSine(float x){
    const float a1 = 1.57079625f, a3 = -0.645963311f, a5 = 0.0796882510f,
      a7 = -0.00467187958f, a9 = 0.000150646927f;
    float x2 = x*x;
    return x*(a1 + x2*(a3 + x2*(a5 + x2*(a7 + x2*a9))));
  }

private:

  void startFade(){
    next = target;
    headNext.reset();
    fadePosition = 0;
    fading = true;
  }

  void endFade(){
    current = next;
    DelayLineHead h = headCurrent;
    headCurrent = headNext;
    headNext = h;
    fading = false;
    mode = nextMode;
  }

  void readCrossfade(const DelayLine<im>& line, float* out, size_t len){
    size_t offset = 0;
    while(offset < len){
      if(!fading){
        if(mode == TIMECHANGE_GLIDE || same(target, current)){
          // the rest of the block, [offset, len), at the settled delay
          line.read(out + offset, len - offset, ahead(current), headCurrent);
          return;
        }
        startFade();
      }
      size_t n = min(min(len - offset, fadeLength - fadePosition), blocksize);
      fade(line, out + offset, offset, n, len);
      offset += n;
      if(fadePosition >= fadeLength)
        endFade();
    }
  }

  void readGlide(const DelayLine<im>& line, float* out, size_t len){
    float distance = target.difference(current);
    float limit = glideRate*len;
    float step = distance > limit ? limit : distance < -limit ? -limit : distance;
    DelayTime end = step == distance ? target : DelayTime(current.samples, current.fraction + step);
    line.read(out, len, ahead(current), ahead(end), headCurrent);
    current = end;
  }

public:
  TimeChange(float* scratch, size_t blocksize, TimeChangeMode mode, size_t fadeLength):
    mode(mode), nextMode(mode), law(XFADE_EQUAL_POWER), scratch(scratch), blocksize(blocksize),
    fadeLength(max(fadeLength, (size_t)1)), glideRate(default_glide_rate),
    fading(false), fadePosition(0), readOffset(0), tempo(NULL), divisions(default_divisions),
    divisionsCount(default_divisions_count), hysteresis(default_hysteresis),
    division(-1) {}

  TimeChangeMode getMode() const {
    return nextMode;
  }

  /** Change the mode; leaving XFADE or QUANT for GLIDE waits for a fade to end */
  void setMode(TimeChangeMode m){
    nextMode = m;
    if(!fading || m != TIMECHANGE_GLIDE)
      mode = m;
    division = -1;
  }

  CrossfadeLaw getFadeLaw() const {
    return law;
  }

  void setFadeLaw(CrossfadeLaw value){
    law = value;
  }

  size_t getFadeLength() const {
    return fadeLength;
  }

  /**
   * Crossfade length in samples, at least 1; a fade in progress keeps its
   * gain and goes on at the new length's rate
   */
  void setFadeLength(size_t samples){
    size_t steps = max(samples, (size_t)1);
    if(fading)
      fadePosition = (size_t)(((uint64_t)fadePosition*steps + fadeLength/2)/fadeLength);
    fadeLength = steps;
  }

  float getGlideRate() const {
    return glideRate;
  }

  /** Largest change of delay per sample in GLIDE; below 1 keeps the read head moving forward */
  void setGlideRate(float samplesPerSample){
    glideRate = max(samplesPerSample, 0.0f);
  }

  /** The QUANT tempo, or NULL; TimeChange reads its period at each block */
  void setTempo(TapTempo* value){
    tempo = value;
    division = -1;
  }

  /** QUANT divisions as multiples of the tempo period, not copied; n > 0 */
  void setDivisions(const float* ratios, size_t n){
    divisions = ratios;
    divisionsCount = n;
    division = -1;
  }

  /** How much nearer (natural log of the ratio) a division must be to replace the current one */
  void setHysteresis(float value){
    hysteresis = value;
  }

  int32_t getReadOffset() const {
    return readOffset;
  }

  /**
   * How many samples before the block's write the heads are read: the block
   * length for a head read before line.write(), 0 (the default) for a read
   * after it. A change moves the heads at once by the change: set it before
   * reset(), or keep it constant.
   */
  void setReadOffset(int32_t samples){
    readOffset = samples;
  }

  /** The requested delay, reached as the mode allows */
  void setDelay(DelayTime delay){
    requested = delay;
  }

  DelayTime getRequestedDelay() const {
    return requested;
  }

  /** The delay the mode moves towards: the requested one, snapped in QUANT */
  DelayTime getTargetDelay(){
    updateTarget();
    return target;
  }

  /** The settled read head: the outgoing one while fading */
  DelayTime getDelay() const {
    return current;
  }

  bool isFading() const {
    return fading;
  }

  /** Go to delay at once, ending any fade (for a reset or a preset load, not for play) */
  void reset(DelayTime delay){
    requested = target = current = next = delay;
    fading = false;
    fadePosition = 0;
    mode = nextMode;
    division = -1;
    headCurrent.reset();
    headNext.reset();
  }

  /**
   * out[i] = the i-th of the last len samples written to line, at the moving
   * delay; with a read offset of len, the i-th of the next len samples to be
   * written
   */
  void read(const DelayLine<im>& line, float* out, size_t len){
    updateTarget();
    target = clampDelay(target, line.getMaxDelay(len));
    if(mode == TIMECHANGE_GLIDE)
      readGlide(line, out, len);
    else
      readCrossfade(line, out, len);
  }

  /** line.write(in, len), then read(line, out, len), for a read offset of 0; in and out may be the same */
  void process(DelayLine<im>& line, const float* in, float* out, size_t len){
    line.write(in, len);
    read(line, out, len);
  }

  /** The QUANT target for a delay and a period, without hysteresis */
  static float quantise(float delay, float period, const float* ratios = default_divisions,
                        size_t n = default_divisions_count){
    return ratios[nearest(max(delay, 1.0f)/period, ratios, n)]*period;
  }

  static TimeChange<im>* create(size_t blocksize, TimeChangeMode mode = TIMECHANGE_XFADE,
                                size_t fadeLength = 2400){
    return new TimeChange<im>(new float[blocksize], blocksize, mode, fadeLength);
  }

  static void destroy(TimeChange<im>* obj){
    delete[] obj->scratch;
    delete obj;
  }
};

#endif // __TimeChange_h__
