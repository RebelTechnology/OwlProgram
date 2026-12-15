#ifndef __RateChanger_h__
#define __RateChanger_h__

#include <stdint.h>
#include <string.h>
#include "basicmaths.h"

/** The rates setRatio() snaps to (setScale()) */
enum RateScale {
  RATE_FREE,      ///< any ratio in [minRatio, 1]
  RATE_OCTAVES,   ///< 1, 1/2, 1/4, ...
  RATE_FIFTHS,    ///< octaves and fifths below: 1, 2/3, 1/2, 1/3, 1/4, ...
  RATE_SEMITONES, ///< 2^(-n/12)
  RATE_ERAS       ///< at 48 kHz: 48 (1), 32 (2/3), 29.76 (a 224-style rate) and 24 kHz (1/2)
};

/**
 * A variable internal process rate for a tank (NightSky's variable process
 * rate, an Era control's lower sample rates, Derez): down() resamples a
 * block from the patch rate fs to the internal rate `ratio*fs`, the patch
 * runs its tank on those samples, and up() resamples them back to fs. A
 * tank run at a lower rate sounds `1/ratio` times larger, its delays and
 * decay stretched and its pitch lowered by `log2(ratio)` octaves for what
 * it holds when the ratio changes, and band-limited to below `ratio*fs/2`.
 *
 *     size_t m = rc->down(in, internal, len); // m internal samples, m <= len
 *     tank.process(internal, internal, m);
 *     rc->up(internal, m, out, len);         // every block, the same len
 *
 * The number of internal samples varies from block to block (the internal
 * clock advances by the ratio every fs sample and ticks each time it passes
 * a whole sample): at most len, about `ratio*len`. A tank must take any
 * count from 0 to len; up() must follow each down() with the same len.
 *
 * A tank with several outputs (a stereo tank fed one mono input) takes one
 * RateChanger created with that many channels: one down() sets the block's
 * clock, then each channel's up() reads it, once per channel per down(),
 * with its own internal history:
 *
 *     size_t m = rc->down(in, internal, len);
 *     tank.process(internal, left, right, m);
 *     rc->up(left, m, outL, len, 0);
 *     rc->up(right, m, outR, len, 1);
 *
 * getPhase() gives the clock's fraction after the last down(): the
 * block's newest internal sample was produced getPhase() internal samples
 * (getPhase()/ratio fs samples) before the block's end, so the count of
 * internal samples so far plus getPhase() is the internal time, which
 * advances by `ratio*len` each block.
 *
 * Both directions are windowed-sinc interpolators on one Kaiser-windowed
 * prototype, `taps` internal samples long, read from a 128-per-sample table
 * with linear interpolation. Its stopband starts at the internal Nyquist
 * frequency, so nothing above ratio*fs/2 aliases into the tank (down) and no
 * image of the internal band reaches the output (up) above the stopband
 * attenuation; the passband ends `transition = (stopband - 7.95)/(14.36
 * taps)` of the internal rate below it. Defaults (32 taps, 80 dB): passband
 * edge 0.343 of the internal rate, at 48 kHz:
 *
 * | Ratio          | Internal rate | Passband edge | Aliasing/imaging from |
 * |----------------|---------------|---------------|-----------------------|
 * | 1              | 48 kHz        | 16.5 kHz      | 24 kHz                |
 * | 2/3            | 32 kHz        | 11.0 kHz      | 16 kHz                |
 * | 29761/48000    | 29.76 kHz     | 10.2 kHz      | 14.9 kHz              |
 * | 1/2            | 24 kHz        | 8.2 kHz       | 12 kHz                |
 *
 * The owl-fx rows (eval/cases/blk_ratechanger.mk) measure the round trip
 * through an identity tank at ratios 1 to 1/4: passband ripple at most
 * 0.004 dB, everything but the signal (aliasing, imaging) at most -88.7 dB
 * re it, tones above the internal Nyquist frequency back at -87 dB or less,
 * the phase delay within 1e-4 samples of getLatency(). A 16-tap prototype
 * (an OWL2's) costs about half as much, with twice the transition band
 * (passband edge 0.186 of the internal rate) and -80.6 dB spur at ratio
 * 1/2. A lower stopband narrows the transition.
 *
 * Latency, input to output through an identity tank:
 * `taps/(2 minRatio) + taps/(2 ratio)` fs samples (getLatency()): the first
 * term is fixed, so that a change of ratio never makes the tank's input jump.
 *
 * setRatio() asks for a ratio, snapped to the scale (with a little
 * hysteresis, so a knob near the middle of two steps doesn't flip between
 * them); the ratio moves to it at each down(), at once or, with setGlide(),
 * exponentially in log ratio (a constant pitch glide). Within a block the
 * ratio is constant. A ratio change is continuous at the output: what the
 * tank holds plays faster or slower, a pitch glide or step, and no click.
 *
 * Memory: create() allocates the prototype table (`64 taps + 2` floats),
 * an input history of `ceil((taps + 1)/minRatio) + 2 + blocksize` floats,
 * an internal history of `taps + blocksize` floats per channel and the
 * block's clock (`2 blocksize` words); 32 taps, minimum ratio 1/4, block 32
 * and one channel: 9.2 KB, each further channel 256 bytes. Nothing is
 * allocated while processing. Per fs sample down() costs about
 * `taps + ratio` interpolated table reads and multiply-adds and up() `taps`
 * per channel, whatever the ratio.
 */
class RateChanger {
public:
  static constexpr size_t default_taps = 32;
  static constexpr float default_stopband = 80.0f;
  static constexpr float default_min_ratio = 0.25f;
  static constexpr float default_hysteresis = 0.1f;
  /** Table points per internal sample */
  static constexpr int oversample = 128;
  /** The 224-style internal rate RATE_ERAS uses, in Hz, at fs = 48 kHz */
  static constexpr float era_rate = 29761.0f;

private:
  float* table;   // h(k/oversample), k in [0, taps*oversample/2 + 1]
  float* history; // fs input: H past samples then the block
  float* internalHistory; // per channel: taps past internal samples then the block's
  float* clock;   // the internal clock's fraction after each fs sample of the block
  int32_t* ticks; // internal samples produced up to and including each fs sample
  size_t blocksize;
  size_t taps;
  size_t channels;
  size_t past;    // H
  float minRatio;
  float stopband;
  float passband;
  float downDelay;
  float ratio;
  float target;
  float requested;
  float glide;
  float hysteresis;
  RateScale scale;
  float phase;
  size_t pending;

  RateChanger(size_t blocksize, float minRatio, size_t taps, float stopband, size_t channels)
    : blocksize(blocksize), taps(taps), channels(channels), minRatio(minRatio), stopband(stopband),
      ratio(1), target(1), requested(1), glide(0), hysteresis(default_hysteresis),
      scale(RATE_FREE), phase(0), pending(0) {
    past = (size_t)ceilf((taps + 1)/minRatio) + 2;
    downDelay = taps/(2*minRatio);
    table = new float[taps*oversample/2 + 2];
    history = new float[past + blocksize];
    internalHistory = new float[channels*(taps + blocksize)];
    clock = new float[blocksize];
    ticks = new int32_t[blocksize];
    design();
    reset();
  }

  ~RateChanger(){
    delete[] table;
    delete[] history;
    delete[] internalHistory;
    delete[] clock;
    delete[] ticks;
  }

  static float besselI0(float x){
    float sum = 1, term = 1, q = 0.25f*x*x;
    for(int k=1; k<50 && term > 1e-9f*sum; ++k){
      term *= q/((float)k*k);
      sum += term;
    }
    return sum;
  }

  /** The prototype: a Kaiser-windowed sinc with its stopband from 0.5 cycles per internal sample, unit area */
  void design(){
    float a = max(stopband, 21.0f);
    float beta = a > 50 ? 0.1102f*(a - 8.7f) : 0.5842f*powf(a - 21, 0.4f) + 0.07886f*(a - 21);
    float transition = (a - 7.95f)/(14.36f*taps);
    passband = max(0.5f - transition, 0.0f);
    float fc = 0.5f - 0.5f*transition;
    float half = 0.5f*taps;
    size_t n = taps*oversample/2;
    float norm = 1/besselI0(beta);
    float area = 0;
    for(size_t k=0; k<=n; ++k){
      float x = (float)k/oversample;
      float u = x/half;
      float w = besselI0(beta*sqrtf(max(1 - u*u, 0.0f)))*norm;
      float s = k == 0 ? 2*fc : sinf(2*(float)M_PI*fc*x)/((float)M_PI*x);
      table[k] = s*w;
      area += (k == 0 ? 1 : 2)*table[k];
    }
    table[n] = 0;
    table[n + 1] = 0;
    area /= oversample;
    for(size_t k=0; k<n; ++k)
      table[k] /= area;
  }

  /** h(x), |x| < taps/2 */
  float kernel(float x) const {
    float i = fabsf(x)*oversample;
    int32_t k = (int32_t)i;
    float f = i - k;
    return table[k] + f*(table[k + 1] - table[k]);
  }

  static size_t scaleSize(RateScale s){
    switch(s){
    case RATE_OCTAVES: return 8;
    case RATE_FIFTHS: return 16;
    case RATE_SEMITONES: return 96;
    case RATE_ERAS: return 4;
    default: return 0;
    }
  }

  /** The scale's i-th ratio, decreasing from 1 */
  static float scaleRatio(RateScale s, size_t i){
    switch(s){
    case RATE_OCTAVES: return 1.0f/(1 << i);
    case RATE_FIFTHS: return (i & 1 ? 2.0f/3 : 1.0f)/(1 << (i >> 1));
    case RATE_SEMITONES: return exp2f(-(float)i/12);
    case RATE_ERAS: {
      static const float eras[4] = {1.0f, 2.0f/3, era_rate/48000, 0.5f};
      return eras[i];
    }
    default: return 1;
    }
  }

  float snap(float r) const {
    size_t n = scaleSize(scale);
    if(n == 0)
      return r;
    float l = log2f(r);
    float best = 1, bestDistance = 1e9f;
    bool targetOnScale = false;
    for(size_t i=0; i<n; ++i){
      float c = scaleRatio(scale, i);
      if(c < minRatio*0.9999f)
        break;
      if(c == target)
        targetOnScale = true;
      float d = fabsf(log2f(c) - l);
      if(d < bestDistance){
        bestDistance = d;
        best = c;
      }
    }
    if(best != target && targetOnScale){
      // keep the current step until the request is clearly nearer the new one;
      // a target off the scale (a free ratio, another scale's step) snaps at once
      float lt = log2f(target), lb = log2f(best);
      if(fabsf(l - lt) < bestDistance + hysteresis*fabsf(lt - lb))
        return target;
    }
    return best;
  }

public:
  /**
   * @param blocksize the longest block down() and up() will be given
   * @param minRatio the lowest ratio, in (0, 1]: it sets the input history and the fixed part of the latency
   * @param taps the prototype's length in internal samples (even, at least 4)
   * @param stopband the prototype's stopband attenuation in dB
   * @param channels the up() channels that follow each down(), at least 1
   */
  static RateChanger* create(size_t blocksize, float minRatio = default_min_ratio,
                             size_t taps = default_taps, float stopband = default_stopband,
                             size_t channels = 1){
    minRatio = clamp(minRatio, 1.0f/64, 1.0f);
    taps = max(taps & ~(size_t)1, (size_t)4);
    return new RateChanger(blocksize, minRatio, taps, stopband, max(channels, (size_t)1));
  }

  static void destroy(RateChanger* rc){
    delete rc;
  }

  /** Clear the histories and move the ratio to its target at once */
  void reset(){
    memset(history, 0, (past + blocksize)*sizeof(float));
    memset(internalHistory, 0, channels*(taps + blocksize)*sizeof(float));
    ratio = target;
    phase = 0;
    pending = 0;
  }

  /** Ask for a ratio of internal rate to fs, clamped to [minRatio, 1] and snapped to the scale */
  void setRatio(float r){
    requested = clamp(r, minRatio, 1.0f);
    target = snap(requested);
  }

  /** The ratio the next block runs at, once any glide has reached it */
  float getTargetRatio() const {
    return target;
  }

  /** The ratio the last down() ran at */
  float getRatio() const {
    return ratio;
  }

  float getMinRatio() const {
    return minRatio;
  }

  /**
   * The internal clock's fraction after the last down(), in [0, 1) internal
   * samples: how long before the block's end its newest internal sample fell
   */
  float getPhase() const {
    return phase;
  }

  size_t getChannels() const {
    return channels;
  }

  void setScale(RateScale s){
    scale = s;
    target = snap(requested);
  }

  RateScale getScale() const {
    return scale;
  }

  /** Hysteresis of the snap, a fraction of the gap between two steps */
  void setHysteresis(float h){
    hysteresis = clamp(h, 0.0f, 1.0f);
  }

  /** Time constant of the ratio's glide, in fs samples; 0 (default) steps at the next block */
  void setGlide(float samples){
    glide = max(samples, 0.0f);
  }

  float getGlide() const {
    return glide;
  }

  size_t getTaps() const {
    return taps;
  }

  /** The passband edge, in cycles per internal sample (multiply by ratio*fs for Hz) */
  float getPassband() const {
    return passband;
  }

  /** Input to output through an identity tank, in fs samples, at the current ratio */
  float getLatency() const {
    return downDelay + 0.5f*taps/ratio;
  }

  /** The most internal samples down() can produce for a block of len */
  size_t getMaxInternalSize(size_t len) const {
    return len;
  }

  /**
   * Resample len (<= blocksize) fs samples to the internal rate
   * @return the number of internal samples written to internal, at most len
   */
  size_t down(const float* in, float* internal, size_t len){
    if(glide > 0 && ratio != target){
      float a = expf(-(float)len/glide);
      float r = ratio*powf(target/ratio, 1 - a);
      ratio = fabsf(r - target) < 1e-6f*target ? target : r;
    }else{
      ratio = target;
    }
    memcpy(history + past, in, len*sizeof(float));
    const float r = ratio;
    const float invr = 1/r;
    const float reach = 0.5f*taps*invr; // the kernel's half-width in fs samples
    const float scaleIndex = r*oversample;
    float c = phase;
    size_t count = 0;
    for(size_t i=0; i<len; ++i){
      c += r;
      if(c >= 1){
        c -= 1;
        // the tick fell c/r fs samples before sample i; centre the kernel downDelay before it
        float pos = (float)(past + i) - c*invr - downDelay;
        int32_t first = (int32_t)(pos - reach) + 1;
        int32_t last = (int32_t)(pos + reach);
        float x = (pos - first)*scaleIndex; // table index of the first tap, decreasing by scaleIndex
        float sum = 0;
        const float* h = history + first;
        for(int32_t n=first; n<=last; ++n, ++h){
          float idx = fabsf(x);
          int32_t k = (int32_t)idx;
          float f = idx - k;
          sum += (*h)*(table[k] + f*(table[k + 1] - table[k]));
          x -= scaleIndex;
        }
        internal[count++] = sum*r;
      }
      clock[i] = c;
      ticks[i] = (int32_t)count;
    }
    phase = c;
    pending = len;
    memmove(history, history + len, past*sizeof(float));
    return count;
  }

  /**
   * Resample one channel's internal samples of the last down() (count of
   * them, processed in place or copied) back to len fs samples, the len that
   * down() took; each channel once per down()
   */
  void up(const float* internal, size_t count, float* out, size_t len, size_t channel = 0){
    len = min(len, pending);
    float* hist = internalHistory + min(channel, channels - 1)*(taps + blocksize);
    memcpy(hist + taps, internal, count*sizeof(float));
    const int32_t half = (int32_t)taps/2;
    for(size_t i=0; i<len; ++i){
      // read at internal time (taps + ticks - 1 + clock) - taps/2: the newest tap is the newest sample
      const float* u = hist + ticks[i];
      float x = (clock[i] + (half - 1))*oversample; // first tap's table index, decreasing by oversample
      float sum = 0;
      for(int32_t j=0; j<(int32_t)taps; ++j){
        float idx = fabsf(x);
        int32_t k = (int32_t)idx;
        float f = idx - k;
        sum += u[j]*(table[k] + f*(table[k + 1] - table[k]));
        x -= oversample;
      }
      out[i] = sum;
    }
    memmove(hist, hist + count, taps*sizeof(float));
  }

  /** The nearest ratio of a scale to r, without hysteresis, within [minRatio, 1] */
  static float quantise(float r, RateScale s, float minRatio = default_min_ratio){
    size_t n = scaleSize(s);
    r = clamp(r, minRatio, 1.0f);
    if(n == 0)
      return r;
    float l = log2f(r), best = 1, bestDistance = 1e9f;
    for(size_t i=0; i<n; ++i){
      float c = scaleRatio(s, i);
      if(c < minRatio*0.9999f)
        break;
      float d = fabsf(log2f(c) - l);
      if(d < bestDistance){
        bestDistance = d;
        best = c;
      }
    }
    return best;
  }
};

#endif // __RateChanger_h__
