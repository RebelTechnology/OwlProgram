#ifndef __PitchShifter_h__
#define __PitchShifter_h__

#include "DelayLine.h"
#include "TimeChange.h"

/**
 * A delay-line pitch shifter with crossfading read heads (the Tempophon
 * principle): each head sweeps a delay at a constant rate, which shifts its
 * pitch by `ratio = 1 - dDelay/dt`, and jumps back across the grain while
 * its gain is zero; a window over each head's sweep crossfades it with the
 * next. The heads read the same line, `getGrainSize()` samples of delay
 * apart.
 *
 * Head layouts (create()'s `heads`):
 *
 * | heads | Windows | Crossfade |
 * |-------|---------|-----------|
 * | 2     | trapezoids: each head fades in over the first `crossfade` of a grain, plays alone, fades out over the next `crossfade`, then is silent | setCrossfade() in (0, 1]: the fraction of each grain spent crossfading; 1 gives full-length (sine or Hann) windows |
 * | 3, 4  | full-length Hann windows, every head always sounding | fixed |
 *
 * The fade law (TimeChange.h's CrossfadeLaw) is the window's shape: equal
 * power (two heads: sin and cos; more: Hann scaled for constant power) keeps
 * the level of uncorrelated material, which is what two heads a grain apart
 * read from most music; equal gain (two heads sin², more Hann) and linear
 * (two heads only; more heads use Hann, as shifted triangles don't sum to a
 * constant for three) keep the amplitude of correlated material. The gains
 * of all the heads always sum (in amplitude or power) to exactly 1.
 *
 * The trade-off. While two heads overlap they sum the input at two delays a
 * grain G apart: a comb, its notches `ratio fs / G` Hz apart at the output,
 * and every input moment heard again G/ratio samples later. On a sine it is
 * amplitude modulation at the crossfade rate `|1 - ratio| fs / G`, as deep
 * as cancellation when the heads are near antiphase. The grain sets the
 * rate, the spacing and the latency (about G); the layout and the law set
 * the depth. A short grain moves the modulation up into a buzz, with widely
 * spaced notches; a long one beats slowly but smears transients over G. A
 * shorter crossfade (two heads) overlaps the heads for less of the time, so
 * there is less comb, at the price of faster fades. Three or four heads
 * always overlap: more comb, like a chorus, but no deep cancellations with
 * four.
 *
 * On a steady tone the heads are in phase only when the grain is a whole
 * number of periods: otherwise each handoff slips the output's phase by the
 * fraction of a period, wrapped to +-1/2, always the same way, so the tone
 * comes out sharp or flat by up to half the handoff rate,
 * `|1 - ratio| fs / (2 G)` Hz (10 Hz for an octave up with 50 ms grains:
 * 17 cents on a 1 kHz output, 7 on 2.5 kHz). Longer grains slip less. Dense
 * material (a reverb tail) has no single period and no consistent slip.
 *
 * Pitch-synchronous jumps (setSyncRange(), off by default) remove the slip
 * and the cancellation on tonal input, as SOLA places its segments: each
 * head jumps to up to the range past its nominal delay, to the lag (refined
 * to a fraction of a sample) where the input best correlates with what the
 * head before it reads. A tone whose period fits in the range then reaches
 * every head in phase whatever the grain: no slip, and the AM is the law's
 * own on correlated material (equal power 3 dB, equal gain 0) at any input
 * frequency, so equal gain suits tonal input. The range should cover the
 * longest period to align (480 samples: 100 Hz). The heads' spacing then
 * moves by up to the range from one sweep to the next, which smears the
 * comb over those lags, and the latency grows by half the range.
 *
 * Figures from the owl-fx rows (eval/cases/blk_pitchshifter.mk), an octave
 * up, linear reads; comb: the average comb's peaks over its mean level, on
 * white noise; AM: envelope peak over trough of a sine with the heads in
 * phase, in quadrature and in antiphase:
 *
 * | Grain  | Crossfade rate | Slip bound at 2468 Hz | Slip of 1234 Hz in | Comb   |
 * |--------|----------------|-----------------------|--------------------|--------|
 * | 10 ms  | 100 Hz         | 34.5 cents            | 24.0 cents         | 5.1 dB |
 * | 20 ms  | 50 Hz          | 17.4 cents            | 11.2 cents         | 5.1 dB |
 * | 50 ms  | 20 Hz          | 7.0 cents             | 4.2 cents          | 5.1 dB |
 * | 100 ms | 10 Hz          | 3.5 cents             | 2.8 cents          | 5.1 dB |
 *
 * | Layout (50 ms grain)          | Comb   | AM in phase | quadrature | antiphase |
 * |-------------------------------|--------|-------------|------------|-----------|
 * | 2 heads, crossfade 1, power   | 5.1 dB | 2.9 dB      | 0 dB       | 39 dB     |
 * | 2 heads, crossfade 0.5        | 4.2 dB | 3.0 dB      | 0 dB       | 33 dB     |
 * | 2 heads, crossfade 0.25       | 3.6 dB | 3.0 dB      | 0 dB       | 27 dB     |
 * | 2 heads, crossfade 1, gain    | 4.3 dB | 0 dB        | 3.0 dB     | 36 dB     |
 * | 3 heads                       | 6.0 dB | 0 dB        | 0.5 dB     | 35 dB     |
 * | 4 heads                       | 7.2 dB | 0 dB        | 0 dB       | 9.4 dB    |
 *
 * With setSyncRange(480), any grain from 10 to 100 ms and shifts of +12,
 * +7 and -12: the slip of 1234 and 997 Hz inputs is under 0.004 cents, and
 * the comb (at the nominal lag) 0.1 to 0.4 dB:
 *
 * | Layout (50 ms grain, sync 480) | AM in phase | quadrature | antiphase |
 * |--------------------------------|-------------|------------|-----------|
 * | 2 heads, crossfade 1, power    | 2.9 dB      | 2.9 dB     | 2.9 dB    |
 * | 2 heads, crossfade 1, gain     | 0 dB        | 0 dB       | 0 dB      |
 * | 4 heads                        | 0 dB        | 0 dB       | 0 dB      |
 *
 * The shift is in semitones, within +-max_shift. setQuantise(true) rounds
 * it to whole semitones with a little hysteresis, so a knob near the middle
 * of two semitones doesn't flip between them. A new shift or ratio takes
 * effect at the next block, as a change of the heads' rate: pitch steps, the
 * output doesn't. setGrainSize() takes effect at once for the window
 * positions and at each head's next jump for its delay, so no head jumps
 * while it sounds; while a grain grows during an up-shift, a head can reach
 * the line's minimum delay before its fade ends and hold there (at the
 * input's pitch) until it does. Up-shifts read faster than the input and
 * alias whatever lies above fs/(2 ratio): lowpass the input first where that
 * matters. With a ratio of 1 the heads stand still: a two-head shifter with
 * crossfade 1, or a three or four-head one, stays a static comb.
 *
 * Memory: create() allocates the line, `heads*maxGrain + 2*blocksize + 4 +
 * 2*maxSync` floats rounded up to a power of two (two heads, maxGrain 4800,
 * block 32, maxSync 0 or 480: 16384 floats, 64 KB, SDRAM on the OWL), and a
 * blocksize scratch buffer. Nothing is allocated while processing. Per
 * sample each sounding head costs one ramped DelayLine read and, in its
 * fades, a 9th-order polynomial (or none for the linear law). A synchronous
 * jump adds a search of about 2*64² + 4*range²/64 multiply-adds (24k for
 * 480; 6 us on the host bench, Tools/bench/PitchShifterBench.cpp), all in
 * the block where the head jumps.
 *
 * The method is DelayLine's interpolation; Thiran reads, which ring when the
 * delay moves, are not allowed.
 */
template<DelayInterpolation im = DELAY_LINEAR>
class PitchShifter {
public:
  static constexpr size_t max_heads = 4;
  static constexpr float max_shift = 24.0f;
  static constexpr int32_t default_grain = 2400;
  static constexpr float default_hysteresis = 0.1f;
  /** Shortest grain, in samples */
  static constexpr int32_t min_grain = 16;
  static_assert(im != DELAY_THIRAN, "PitchShifter's heads move: use a non-recursive DelayInterpolation");

private:
  /** Where every head's delay starts its sweep (the lowest delay it reads) */
  static constexpr int32_t base = DelayLine<im>::min_delay > 0 ? 1 : 0;

  enum RegionKind : uint8_t { REGION_SILENT, REGION_FADE_IN, REGION_FLAT, REGION_FADE_OUT };
  struct Region {
    float start, end;
    RegionKind kind;
  };

  DelayLine<im>* line;
  float* scratch;
  size_t blocksize;
  size_t heads;
  int32_t maxGrain;
  int32_t grain;
  float crossfade;
  CrossfadeLaw law;
  float requestedShift;
  float shift;
  float ratio;
  bool quantised;
  float hysteresis;
  /** Head 0's place in its sweep, in samples in [0, range()); head k is k grains ahead */
  DelayTime position;
  DelayTime delays[max_heads];
  /** The window over a head's phase, as regions in increasing phase that tile [0, 1) */
  Region regions[4];
  size_t regionCount;
  /** Fades: gain = scale * shape(u), u in [0, 1] across the fade */
  float scale;
  int32_t maxSync;
  /** The pitch-synchronous search span, in samples (0: off) */
  int32_t sync;

  int32_t range() const {
    return (int32_t)heads*grain;
  }

  void configure(){
    if(heads == 2){
      float h = 0.5f*crossfade;
      regions[0] = {0.0f, h, REGION_FADE_IN};
      regions[1] = {h, 0.5f, REGION_FLAT};
      regions[2] = {0.5f, 0.5f + h, REGION_FADE_OUT};
      regions[3] = {0.5f + h, 1.0f, REGION_SILENT};
      regionCount = 4;
      scale = 1.0f;
    }else{
      regions[0] = {0.0f, 0.5f, REGION_FADE_IN};
      regions[1] = {0.5f, 1.0f, REGION_FADE_OUT};
      regionCount = 2;
      // N >= 3 shifted sin² windows sum to N/2, sin⁴ to 3N/8
      scale = law == XFADE_EQUAL_POWER ? sqrtf(8.0f/(3*heads)) : 2.0f/heads;
    }
  }

  void updateRatio(){
    ratio = powf(2.0f, shift*(1.0f/12));
  }

  /** The last region (in increasing phase) that starts at or before q */
  size_t regionAt(float q) const {
    size_t r = 0;
    for(size_t i=1; i<regionCount; ++i)
      if(regions[i].start <= q)
        r = i;
    return r;
  }

  /** shape(u) for u in [0, 1]: the fade law; three or four heads square the sine (Hann) */
  DELAYLINE_INLINE float shape(float u) const {
    if(heads == 2 && law == XFADE_LINEAR)
      return u;
    float s = TimeChange<im>::quarterSine(u);
    return heads == 2 && law == XFADE_EQUAL_POWER ? s : s*s;
  }

  /**
   * out[i] += gain(p + i*inc) * x[i] for i in [0, n), the phase staying in
   * [0, 1] (no jump inside)
   */
  void mix(float* __restrict out, const float* __restrict x, size_t n, float p, float inc) const {
    size_t i = 0;
    while(i < n){
      float q = p + i*inc;
      const Region& r = regions[regionAt(q)];
      size_t m = n - i;
      if(inc > 0){
        float k = ceilf((r.end - q)/inc);
        if(k < m)
          m = k < 1 ? 1 : (size_t)k;
      }else if(inc < 0){
        float k = floorf((q - r.start)/(-inc)) + 1;
        if(k < m)
          m = (size_t)k;
      }
      if(r.kind == REGION_FLAT){
        for(size_t j=0; j<m; ++j)
          out[i+j] += x[i+j];
      }else if(r.kind != REGION_SILENT){
        float width = r.end - r.start;
        float du = inc/width;
        float u0 = (q - r.start)/width;
        if(r.kind == REGION_FADE_OUT){
          u0 = 1 - u0;
          du = -du;
        }
        const int count = (int)m;
        float* o = out + i;
        const float* y = x + i;
        for(int j=0; j<count; ++j){
          float u = clamp(u0 + j*du, 0.0f, 1.0f);
          o[j] += scale*shape(u)*y[j];
        }
      }
      i += m;
    }
  }

  /**
   * sum x[c - j] x[c - lag - j] and sum x[c - lag - j]² over j in [0, span)
   * by stride: r = the first over the square root of the second (0 in silence)
   */
  float correlation(size_t c, int32_t lag, int32_t span, int32_t stride) const {
    const float* x = line->getData();
    const size_t mask = line->getSize() - 1;
    float xy = 0, yy = 0;
    for(int32_t j=0; j<span; j+=stride){
      float a = x[(c - j) & mask];
      float b = x[(c - lag - j) & mask];
      xy += a*b;
      yy += b*b;
    }
    return yy > 1e-12f ? xy/sqrtf(yy) : 0.0f;
  }

  /**
   * Head k's delay for the sweep it starts at sample o of the block, nominally
   * nom: the delay in [nom, nom + sync] whose lag from the head that started
   * its sweep before it best correlates the last sync samples those two
   * delays read, so that a periodic input reaches both in phase. A coarse
   * search (every step-th lag and sample) finds the peak, a full-resolution
   * one around it refines it, and a parabola through the peak and its
   * neighbours gives its fraction. Without a positive peak (silence, or the
   * reference head jumped this block), the middle of the span.
   */
  DelayTime align(size_t k, DelayTime nom, size_t o, size_t len, DelayTime start,
                  const DelayTime* startDelays, float velocity) const {
    const DelayTime middle(nom.samples + sync/2, nom.fraction);
    const int32_t R = range();
    const size_t ref = velocity < 0 ? (k + heads - 1) % heads : (k + 1) % heads;
    int32_t ps = start.samples + (int32_t)ref*grain;
    if(ps >= R)
      ps -= R;
    float p = (ps + start.fraction) + o*velocity;
    if(p < 0 || p >= R)
      return middle;
    const DelayTime dr(startDelays[ref].samples, startDelays[ref].fraction + o*velocity);
    // lags D with dr + D in [nom, nom + sync]
    const float from = nom.difference(dr);
    const int32_t lo = (int32_t)ceilf(from);
    const int32_t hi = (int32_t)floorf(from + sync);
    // the newest sample the reference reads, one before its next one
    const size_t c = line->getWriteIndex() - len + o - 1 - dr.samples;
    const int32_t step = max((int32_t)1, sync/64);
    int32_t best = lo;
    float peak = -1;
    for(int32_t lag=lo; lag<=hi; lag+=step){
      float r = correlation(c, lag, sync, step);
      if(r > peak){
        peak = r;
        best = lag;
      }
    }
    const int32_t a = max(lo, best - step + 1), b = min(hi, best + step - 1);
    peak = -1;
    for(int32_t lag=a; lag<=b; ++lag){
      float r = correlation(c, lag, sync, 1);
      if(r > peak){
        peak = r;
        best = lag;
      }
    }
    if(!(peak > 0))
      return middle;
    float fraction = 0;
    if(best > lo && best < hi){
      float r0 = correlation(c, best - 1, sync, 1);
      float r2 = correlation(c, best + 1, sync, 1);
      float curve = r0 - 2*peak + r2;
      if(curve < 0)
        fraction = clamp(0.5f*(r0 - r2)/curve, -0.5f, 0.5f);
    }
    float offset = clamp((best + fraction) - from, 0.0f, (float)sync);
    return DelayTime(nom.samples, nom.fraction + offset);
  }

  /** Heads' reads and gains for the last len (<= blocksize) samples written */
  void readHeads(float* out, size_t len){
    memset(out, 0, len*sizeof(float));
    const float velocity = 1 - ratio;
    const int32_t R = range();
    const float inc = velocity/R;
    const float silentFrom = heads == 2 ? 0.5f + 0.5f*crossfade : 2.0f;
    const DelayTime start = position;
    DelayTime startDelays[max_heads];
    if(sync > 0)
      for(size_t k=0; k<heads; ++k)
        startDelays[k] = delays[k];
    for(size_t k=0; k<heads; ++k){
      DelayTime pos(start.samples + (int32_t)k*grain, start.fraction);
      if(pos.samples >= R)
        pos.samples -= R;
      DelayTime d = delays[k];
      size_t o = 0;
      while(o < len){
        // n: the samples before the head leaves [0, R)
        size_t n = len - o;
        if(velocity > 0){
          float m = ceilf(((R - pos.samples) - pos.fraction)/velocity);
          if(m < n)
            n = m < 1 ? 1 : (size_t)m;
        }else if(velocity < 0){
          float m = floorf(pos.toFloat()/(-velocity)) + 1;
          if(m < n)
            n = (size_t)m;
        }
        float p = pos.toFloat()/R;
        float pEnd = p + n*inc;
        DelayTime dEnd(d.samples, d.fraction + n*velocity);
        if(min(p, pEnd) < silentFrom){
          // a read of n samples at delay d + (len - o - n) gives samples [o, o+n)
          int32_t shift = (int32_t)(len - o - n);
          line->read(scratch, n, DelayTime(d.samples + shift, d.fraction),
                     DelayTime(dEnd.samples + shift, dEnd.fraction));
          mix(out + o, scratch, n, clamp(p, 0.0f, 1.0f), inc);
        }
        o += n;
        pos.fraction += n*velocity;
        pos.normalise();
        d = dEnd;
        if(pos.samples < 0 || pos.samples >= R){
          // the head's gain is zero here: it starts its next sweep
          pos.samples += pos.samples < 0 ? R : -R;
          d = DelayTime(pos.samples + base, pos.fraction);
          if(sync > 0)
            d = align(k, d, o, len, start, startDelays, velocity);
        }
      }
      if(k == 0)
        position = pos;
      delays[k] = d;
    }
  }

public:
  PitchShifter(DelayLine<im>* line, float* scratch, size_t blocksize, size_t heads, int32_t maxGrain,
               int32_t maxSync = 0):
    line(line), scratch(scratch), blocksize(blocksize), heads(clamp(heads, (size_t)2, max_heads)),
    maxGrain(max(maxGrain, min_grain)), grain(min(default_grain, max(maxGrain, min_grain))),
    crossfade(1.0f), law(XFADE_EQUAL_POWER), requestedShift(0), shift(0), ratio(1),
    quantised(false), hysteresis(default_hysteresis), maxSync(max(maxSync, (int32_t)0)), sync(0) {
    configure();
    reset();
  }

  size_t getHeads() const {
    return heads;
  }

  int32_t getMaxGrainSize() const {
    return maxGrain;
  }

  int32_t getGrainSize() const {
    return grain;
  }

  /**
   * The delay between adjacent heads, in whole samples within [min_grain,
   * getMaxGrainSize()]; the heads keep their places in their sweeps
   */
  void setGrainSize(float samples){
    int32_t g = (int32_t)clamp(samples + 0.5f, (float)min_grain, (float)maxGrain);
    if(g != grain){
      float p = position.toFloat()/range();
      grain = g;
      position = DelayTime(min(p*range(), range() - 1e-3f));
    }
  }

  float getCrossfade() const {
    return crossfade;
  }

  /** Two heads: the fraction of each grain spent crossfading, in [0.01, 1]; ignored for more heads */
  void setCrossfade(float fraction){
    crossfade = clamp(fraction, 0.01f, 1.0f);
    configure();
  }

  CrossfadeLaw getFadeLaw() const {
    return law;
  }

  void setFadeLaw(CrossfadeLaw value){
    law = value;
    configure();
  }

  /** The shift in semitones, as requested */
  float getRequestedShift() const {
    return requestedShift;
  }

  /** The shift in semitones the heads move at: the requested one, quantised if set */
  float getShift() const {
    return shift;
  }

  float getRatio() const {
    return ratio;
  }

  /** Shift by semitones, within +-max_shift */
  void setShift(float semitones){
    requestedShift = clamp(semitones, -max_shift, max_shift);
    float s = requestedShift;
    if(quantised){
      float nearest = roundf(s);
      // keep the current whole semitone until the request is hysteresis past the midpoint
      if(shift == roundf(shift) && fabsf(s - shift) <= 0.5f + hysteresis)
        nearest = shift;
      s = nearest;
    }
    shift = s;
    updateRatio();
  }

  /** Shift by a frequency ratio, within 2^(+-max_shift/12) */
  void setRatio(float value){
    setShift(12*log2f(max(value, 1e-6f)));
  }

  bool isQuantised() const {
    return quantised;
  }

  /** Round the shift to whole semitones */
  void setQuantise(bool value){
    quantised = value;
    shift = value ? roundf(requestedShift) : requestedShift;
    updateRatio();
  }

  /** How far (semitones) past the midpoint between two semitones a quantised request must go to change */
  void setHysteresis(float semitones){
    hysteresis = max(semitones, 0.0f);
  }

  int32_t getMaxSyncRange() const {
    return maxSync;
  }

  int32_t getSyncRange() const {
    return sync;
  }

  /**
   * Pitch-synchronous jumps: each head starts its sweep up to `samples`
   * (within [0, getMaxSyncRange()]) past its nominal delay, where it best
   * correlates with the head before it, so that a tone with a period up to
   * `samples` neither slips nor cancels at the handoffs. 0: off, the heads
   * jumping by exactly one sweep. Takes effect at each head's next jump.
   */
  void setSyncRange(float samples){
    sync = (int32_t)clamp(samples + 0.5f, 0.0f, (float)maxSync);
  }

  /** The heads' mean delay, in samples: the shifter's latency for a sustained sound */
  float getLatency() const {
    return base + 0.5f*range() + 0.5f*sync;
  }

  /** The heads back to the start of their sweeps (a click if sounding; for a reset or preset load) */
  void reset(){
    position = DelayTime();
    for(size_t k=0; k<heads; ++k)
      delays[k] = DelayTime(base + (int32_t)k*grain, 0.0f);
  }

  /** reset() and clear the line */
  void clear(){
    line->clear();
    reset();
  }

  /** out = in pitch-shifted; in and out may be the same */
  void process(const float* in, float* out, size_t len){
    while(len){
      size_t n = min(len, blocksize);
      line->write(in, n);
      readHeads(out, n);
      in += n;
      out += n;
      len -= n;
    }
  }

  /**
   * A shifter of `heads` (2 to max_heads) heads, for grains up to maxGrain
   * samples and pitch-synchronous search spans up to maxSync samples,
   * processing at most blocksize samples at a time (longer calls are split)
   */
  static PitchShifter<im>* create(int32_t maxGrain, size_t blocksize, size_t heads = 2,
                                  int32_t maxSync = 0){
    heads = clamp(heads, (size_t)2, max_heads);
    maxGrain = max(maxGrain, min_grain);
    maxSync = max(maxSync, (int32_t)0);
    // a head sweeps up to sync past its nominal delay; the search reads sync further back
    DelayLine<im>* line = DelayLine<im>::create(heads*maxGrain + 2*blocksize + 4 + 2*maxSync);
    return new PitchShifter<im>(line, new float[blocksize], blocksize, heads, maxGrain, maxSync);
  }

  static void destroy(PitchShifter<im>* obj){
    DelayLine<im>::destroy(obj->line);
    delete[] obj->scratch;
    delete obj;
  }
};

#endif // __PitchShifter_h__
