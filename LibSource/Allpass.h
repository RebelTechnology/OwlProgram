#ifndef __Allpass_h__
#define __Allpass_h__

#include "DelayLine.h"
#include "FloatArray.h"

/**
 * Schroeder allpass, single-delay (canonical) form:
 *
 *   v[n] = x[n] + g u[n]      u[n] = L(v)[n], the loop element
 *   y[n] = u[n] - g v[n]      H(z) = (L(z) - g) / (1 - g L(z))
 *
 * With L(z) = z^-M this is the classic allpass; H is allpass for |g| < 1
 * whenever L is (Gardner's nesting replaces z^-M with z^-M A(z)). Use a
 * negative g for the sign-flipped variants of Dattorro's tank.
 *
 * The loop element is a DelayLine read at delay M, so H is exactly allpass
 * with NO_INTERPOLATION and THIRAN_INTERPOLATION reads (both allpass themselves). The
 * linear, Hermite and Lagrange-3 reads attenuate the loop at high frequencies
 * at fractional delays and so ripple the magnitude; use them for modulated
 * delays, where Thiran rings.
 *
 * Block processing: a chunk of n samples reads its delayed samples in one
 * block before writing, which needs M >= n + min_delay. Blocks are split into
 * chunks of at most CHUNK samples and at most M - min_delay, so any block
 * length works with any delay down to getMinDelay(); short delays fall back
 * towards sample by sample. Processing allocates nothing: chunks are on the
 * stack.
 *
 * The delay line is available through getDelayLine() for output taps (as in
 * Dattorro's tank): it holds v, the newest sample at delay 0.
 */
template<InterpolationMethod im>
class AllpassCore {
public:
  static constexpr size_t CHUNK = 32;

protected:
  DelayLine<im>* line;
  DelayTime delay;
  float gain;

  AllpassCore(DelayLine<im>* line, DelayTime delay, float gain): line(line), gain(gain) {
    setDelay(delay);
  }

  DelayTime clampDelay(DelayTime d) const {
    if(d.toFloat() < getMinDelay())
      return DelayTime(getMinDelay());
    if(d.toFloat() > getMaxDelay())
      return DelayTime((int32_t)getMaxDelay(), 0.0f);
    return d;
  }

  /**
   * Process len samples with the delay ramping linearly from the current
   * delay to end; loop(u, n) applies whatever follows the delay in the loop
   * to the n delayed samples in u, in place.
   */
  template<typename Loop>
  void run(const float* in, float* out, size_t len, DelayTime end, Loop loop){
    end = clampDelay(end);
    float step = len ? end.difference(delay) / len : 0;
    float u[CHUNK];
    while(len){
      // the shortest delay of the next CHUNK samples bounds the chunk
      size_t n = min(len, CHUNK);
      float lowest = delay.toFloat() + (step < 0 ? step * n : 0);
      float room = lowest - DelayLine<im>::min_delay;
      if(room < n)
        n = room >= 1 ? (size_t)room : 1;
      DelayTime begin(delay.samples - (int32_t)n, delay.fraction);
      if(step == 0){
        line->read(u, n, begin);
      }else{
        DelayTime next(delay.samples - (int32_t)n, delay.fraction + step * n);
        line->read(u, n, begin, next);
        delay.fraction += step * n;
        delay.normalise();
      }
      loop(u, n);
      const float g = gain;
      for(size_t i = 0; i < n; ++i){
        float v = in[i] + g * u[i];
        out[i] = u[i] - g * v;
        u[i] = v;
      }
      line->write(u, n);
      in += n;
      out += n;
      len -= n;
    }
    delay = end;
  }

  /** One sample; loop(u) applies what follows the delay in the loop */
  template<typename Loop>
  float run(float x, Loop loop){
    float u = loop(line->read(DelayTime(delay.samples - 1, delay.fraction)));
    float v = x + gain * u;
    line->write(v);
    return u - gain * v;
  }

public:
  void setGain(float g){
    gain = g;
  }

  float getGain() const {
    return gain;
  }

  /** Set the delay at once; a change jumps (ramp it with ModAllpass) */
  void setDelay(DelayTime d){
    delay = clampDelay(d);
  }

  DelayTime getDelay() const {
    return delay;
  }

  /** The shortest delay: one sample plus the read's min_delay */
  static constexpr float getMinDelay(){
    return 1.0f + DelayLine<im>::min_delay;
  }

  float getMaxDelay() const {
    return line->getMaxDelay(1) + 1;
  }

  DelayLine<im>* getDelayLine(){
    return line;
  }

  void clear(){
    line->clear();
  }

protected:
  /** A line holding delays up to maxDelay */
  static DelayLine<im>* createLine(float maxDelay){
    return DelayLine<im>::create((size_t)ceilf(maxDelay) + 3);
  }
};

/**
 * A fixed-delay Schroeder allpass of delay M samples and gain g.
 *
 * Memory: one DelayLine of maxDelay + 3 samples, rounded up to a power of
 * two; create short allpasses first, so they land in fast memory.
 */
template<InterpolationMethod im = NO_INTERPOLATION>
class Allpass : public AllpassCore<im> {
  typedef AllpassCore<im> Core;
public:
  Allpass(DelayLine<im>* line, DelayTime delay, float gain): Core(line, delay, gain) {}

  /** out may be in */
  void process(const float* in, float* out, size_t len){
    Core::run(in, out, len, Core::delay, [](float*, size_t) __attribute__((always_inline)) {});
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  float process(float x){
    return Core::run(x, [](float u) __attribute__((always_inline)) { return u; });
  }

  /** A line for delays up to maxDelay, set to delay */
  static Allpass<im>* create(float maxDelay, DelayTime delay, float gain){
    return new Allpass<im>(Core::createLine(maxDelay), delay, gain);
  }

  static Allpass<im>* create(DelayTime delay, float gain){
    return create(delay.toFloat(), delay, gain);
  }

  static void destroy(Allpass<im>* obj){
    DelayLine<im>::destroy(obj->line);
    delete obj;
  }
};

/**
 * Gardner's nested allpass: an allpass whose loop is the delay followed by
 * an inner allpass, L(z) = z^-M A(z), so the whole stays allpass. Inner is
 * any type with process(const float*, float*, size_t) and process(float)
 * that work in place: Allpass, another NestedAllpass, or a ModAllpass.
 *
 * The nested allpass does not own the inner one: create and destroy it
 * separately (inner first, for fast memory, if it is shorter).
 */
template<typename Inner, InterpolationMethod im = NO_INTERPOLATION>
class NestedAllpass : public AllpassCore<im> {
  typedef AllpassCore<im> Core;
  Inner* inner;
public:
  NestedAllpass(DelayLine<im>* line, DelayTime delay, float gain, Inner* inner):
    Core(line, delay, gain), inner(inner) {}

  Inner* getInner(){
    return inner;
  }

  void process(const float* in, float* out, size_t len){
    Inner* a = inner;
    Core::run(in, out, len, Core::delay,
              [a](float* u, size_t n) __attribute__((always_inline)) { a->process(u, u, n); });
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  float process(float x){
    Inner* a = inner;
    return Core::run(x, [a](float u) __attribute__((always_inline)) { return a->process(u); });
  }

  /** Clears this delay and the inner allpass */
  void clear(){
    Core::clear();
    inner->clear();
  }

  static NestedAllpass<Inner, im>* create(float maxDelay, DelayTime delay, float gain, Inner* inner){
    return new NestedAllpass<Inner, im>(Core::createLine(maxDelay), delay, gain, inner);
  }

  static NestedAllpass<Inner, im>* create(DelayTime delay, float gain, Inner* inner){
    return create(delay.toFloat(), delay, gain, inner);
  }

  static void destroy(NestedAllpass<Inner, im>* obj){
    DelayLine<im>::destroy(obj->line);
    delete obj;
  }
};

/**
 * A modulated allpass (the Dattorro tank's): delay = centre + depth * m, m in
 * [-1, 1] given once per block. The delay ramps linearly over each block
 * from where the last block ended, so there are no steps; centre and depth
 * changes ramp the same way. The delay stays within
 * [max(getMinDelay(), centre - depth), min(getMaxDelay(), centre + depth)].
 *
 * The modulation is either the built-in sine (process(in, out, len), rate
 * set by setRate(), evaluated at block rate) or a value the caller gives
 * (process(in, out, len, m)), such as a RandomLFO run at the block rate
 * (RandomLFO(sampleRate / blockSize)). The output stays bounded for any
 * modulation when |g| times the sum of the read's |weights| is below one:
 * any |g| < 1 with integer and linear reads, |g| < 0.8 with Hermite and
 * Lagrange-3 (their weights sum to at most 1.25 in magnitude). Thiran reads
 * are recursive, outside this bound, and ring when the delay moves fast.
 *
 * Memory: one DelayLine of centre + depth + 3 samples (the maxDelay given to
 * create(), if longer), rounded up to a power of two.
 */
template<InterpolationMethod im = LINEAR_INTERPOLATION>
class ModAllpass : public AllpassCore<im> {
  typedef AllpassCore<im> Core;
  float sr;
  float centre;
  float depth;
  float rate;
  // the sine is a phasor (re, im), rotated by rate * len per block
  float re, imag;
  float rotc, rots;
  size_t rotlen;

  void rotate(size_t len){
    if(len != rotlen){
      float w = 2 * (float)M_PI * rate * len / sr;
      rotc = cosf(w);
      rots = sinf(w);
      rotlen = len;
    }
    float r = re * rotc - imag * rots;
    imag = imag * rotc + re * rots;
    // renormalise (first order): rounding would grow or shrink the phasor
    float k = 1.5f - 0.5f * (r * r + imag * imag);
    re = r * k;
    imag *= k;
  }

public:
  ModAllpass(DelayLine<im>* line, float sr, float centre, float depth, float gain):
    Core(line, DelayTime(centre), gain), sr(sr), centre(centre), depth(depth),
    rate(0), re(1), imag(0), rotc(1), rots(0), rotlen(0) {}

  void setCentre(float samples){
    centre = samples;
  }

  float getCentre() const {
    return centre;
  }

  void setDepth(float samples){
    depth = samples;
  }

  float getDepth() const {
    return depth;
  }

  /** Rate of the built-in sine, Hz */
  void setRate(float hz){
    rate = hz;
    rotlen = 0;
  }

  float getRate() const {
    return rate;
  }

  /** Phase of the built-in sine, radians: m = sin(phase) */
  void setPhase(float phase){
    re = cosf(phase);
    imag = sinf(phase);
  }

  void setSampleRate(float value){
    sr = value;
    rotlen = 0;
  }

  /** The delay at the end of len samples for modulation m */
  DelayTime target(float m) const {
    return DelayTime(centre + depth * m);
  }

  /** Process len samples, the delay ramping to centre + depth * m */
  void process(const float* in, float* out, size_t len, float m){
    Core::run(in, out, len, target(m), [](float*, size_t) __attribute__((always_inline)) {});
  }

  /** Process len samples modulated by the built-in sine */
  void process(const float* in, float* out, size_t len){
    rotate(len);
    process(in, out, len, imag);
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  /** One sample at the current delay (as an inner allpass, say) */
  float process(float x){
    return Core::run(x, [](float u) __attribute__((always_inline)) { return u; });
  }

  static ModAllpass<im>* create(float sr, float centre, float depth, float gain, float maxDelay = 0){
    float longest = max(maxDelay, centre + fabsf(depth));
    return new ModAllpass<im>(Core::createLine(longest), sr, centre, depth, gain);
  }

  static void destroy(ModAllpass<im>* obj){
    DelayLine<im>::destroy(obj->line);
    delete obj;
  }
};

#endif // __Allpass_h__
