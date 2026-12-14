#ifndef __DelayLine_h__
#define __DelayLine_h__

#include <stdint.h>
#include <string.h>
#include "basicmaths.h"

// the per-sample helpers must inline at -Os (native Release) as at -O3
#define DELAYLINE_INLINE inline __attribute__((always_inline))

/**
 * Read interpolation of a DelayLine.
 *
 * | Method                    | Taps | min_delay | Notes |
 * |---------------------------|------|-----------|-------|
 * | DELAY_INTEGER             | 1    | 0         | rounds to the nearest sample |
 * | DELAY_LINEAR              | 2    | 0         | lowpass: -3.9 dB at fs/4 at half-sample fractions |
 * | DELAY_HERMITE             | 4    | 1         | 4-point, 3rd order (Catmull-Rom) |
 * | DELAY_LAGRANGE3           | 4    | 1         | 3rd-order Lagrange, nodes centred on the fraction |
 * | DELAY_THIRAN              | 2    | 0.5       | 1st-order Thiran allpass: flat magnitude, keeps state per read head |
 *
 * Thiran reads are recursive: each read head needs its own DelayLineHead, and a
 * delay that jumps rings for a few samples. Use them for static or slowly
 * moving delays (allpass and FDN lines), not for fast modulation.
 */
enum DelayInterpolation {
  DELAY_INTEGER,
  DELAY_LINEAR,
  DELAY_HERMITE,
  DELAY_LAGRANGE3,
  DELAY_THIRAN
};

/**
 * A delay in samples, kept as an integer part and a fraction in [0, 1).
 * A float delay loses fractional resolution as it grows (1/4 sample at 2^21
 * samples); keep long delays as a DelayTime and change them through the
 * fraction.
 */
struct DelayTime {
  int32_t samples;
  float fraction;
  DelayTime(): samples(0), fraction(0) {}
  DelayTime(float delay){
    float n = floorf(delay);
    samples = (int32_t)n;
    fraction = delay - n;
    normalise();
  }
  DelayTime(int32_t samples, float fraction): samples(samples), fraction(fraction) {
    normalise();
  }
  float toFloat() const {
    return samples + fraction;
  }
  /** Bring fraction back into [0, 1), moving whole samples into samples */
  DELAYLINE_INLINE void normalise(){
    if(fraction >= 1.0f || fraction < 0.0f){
      float n = floorf(fraction);
      samples += (int32_t)n;
      fraction -= n;
      if(fraction >= 1.0f){ // rounding of a fraction just below an integer
        samples++;
        fraction = 0.0f;
      }
    }
  }
  /** this - other, in samples */
  float difference(const DelayTime& other) const {
    return (float)(samples - other.samples) + (fraction - other.fraction);
  }
};

/** The state of one Thiran read head; other methods keep none. */
struct DelayLineHead {
  float y1 = 0;
  void reset(){
    y1 = 0;
  }
};

/**
 * A power-of-two circular delay line with integer write index and integer +
 * fraction read offsets.
 *
 * Delays count from the newest sample: after write(x), read(0) returns x. A
 * block call (process(), or read() of a block after write() of the same
 * length) gives out[i] the input in[i] delayed by the given delay, so a
 * delay of 0 copies in to out. Delays outside [min_delay, getMaxDelay(len)]
 * are clamped to it. A ramped block read moves the delay linearly from begin,
 * at out[0], towards end, which out[len] would have: the next block starting
 * at end continues without a step. Two read heads are two reads of the same
 * line (with two DelayLineHeads for Thiran), so a caller can crossfade them.
 *
 * Memory: create() takes one buffer of size floats, the requested length
 * rounded up to a power of two, and clears it; nothing is allocated or
 * cleared while processing. `new` takes from the patch heap segments in
 * order (CCM/ITCM, PATCHRAM, AXI SRAM on OWL3, then SDRAM), so create short,
 * hot lines (allpasses, diffusers) before long ones, which land in SDRAM.
 * Block reads at a fixed delay touch memory in contiguous runs, split only at
 * the wrap, which suits SDRAM; ramped reads go sample by sample.
 */
template<DelayInterpolation im = DELAY_LINEAR>
class DelayLine {
public:
  /** Shortest delay the method reads without touching an unwritten sample */
  static constexpr float min_delay =
    im == DELAY_HERMITE || im == DELAY_LAGRANGE3 ? 1.0f : im == DELAY_THIRAN ? 0.5f : 0.0f;

private:
  /** How far past the integer delay a read reaches; integer reads round up */
  static constexpr size_t tail = im == DELAY_HERMITE || im == DELAY_LAGRANGE3 ? 2 : 1;
  /** Older and newer neighbours of the sample at the read's base delay */
  static constexpr size_t older = im == DELAY_INTEGER ? 0 : tail;
  static constexpr size_t newer = im == DELAY_HERMITE || im == DELAY_LAGRANGE3 ? 1 : 0;

  float* data;
  size_t size;
  size_t mask;
  size_t writeIndex;
  DelayLineHead head;

  /** Coefficients of one read: base is the delay of the sample p[0] in the kernel */
  struct Read {
    int32_t base;
    float w[4];
  };

  DELAYLINE_INLINE static Read prepare(DelayTime d){
    Read r;
    r.base = d.samples;
    float f = d.fraction;
    if constexpr(im == DELAY_INTEGER){
      if(f >= 0.5f)
        r.base++;
    }else if constexpr(im == DELAY_LINEAR){
      r.w[0] = f;
    }else if constexpr(im == DELAY_HERMITE){
      // Catmull-Rom weights for the samples at delays base-1, base, base+1, base+2
      float f2 = f*f, f3 = f2*f;
      r.w[0] = 0.5f*(-f3 + 2*f2 - f);
      r.w[1] = 0.5f*(3*f3 - 5*f2 + 2);
      r.w[2] = 0.5f*(-3*f3 + 4*f2 + f);
      r.w[3] = 0.5f*(f3 - f2);
    }else if constexpr(im == DELAY_LAGRANGE3){
      // nodes at -1, 0, 1, 2
      float fm1 = f - 1, fm2 = f - 2, fp1 = f + 1;
      float a = fm1*fm2, b = fp1*f;
      r.w[0] = -f*a*(1.0f/6);
      r.w[1] = fp1*a*0.5f;
      r.w[2] = -b*fm2*0.5f;
      r.w[3] = b*fm1*(1.0f/6);
    }else{
      // delay = base + D with D in [0.5, 1.5), where the allpass is accurate
      float D = f;
      if(f < 0.5f){
        r.base--;
        D += 1;
      }
      r.w[0] = (1 - D)/(1 + D);
    }
    return r;
  }

  /** One output from p[0] at delay base, p[-1] older, p[1] newer */
  template<typename Sample>
  DELAYLINE_INLINE static float kernel(Sample x, const Read& r, DelayLineHead& h){
    if constexpr(im == DELAY_INTEGER){
      return x(0);
    }else if constexpr(im == DELAY_LINEAR){
      float x0 = x(0);
      return x0 + r.w[0]*(x(-1) - x0);
    }else if constexpr(im == DELAY_HERMITE || im == DELAY_LAGRANGE3){
      return r.w[0]*x(1) + r.w[1]*x(0) + r.w[2]*x(-1) + r.w[3]*x(-2);
    }else{
      float y = r.w[0]*(x(0) - h.y1) + x(-1);
      h.y1 = y;
      return y;
    }
  }

  DELAYLINE_INLINE float sampleAt(size_t index) const {
    return data[index & mask];
  }

  DelayTime clamp(DelayTime d, size_t len) const {
    int32_t maxSamples = (int32_t)(size - tail - len);
    if(d.samples < 2 && d.toFloat() < min_delay)
      return DelayTime(min_delay);
    if(d.samples > maxSamples)
      return DelayTime(maxSamples, 0.0f);
    return d;
  }

  /** out[i] = the sample at delay r.base from the sample at index start+i, wrapping */
  void readRuns(float* out, size_t len, size_t start, const Read& r, DelayLineHead& h) const {
    size_t index = start - r.base;
    while(len){
      size_t b = index & mask;
      if(b >= older && b + newer < size){
        size_t n = min(len, size - newer - b);
        const float* p = data + b;
        if constexpr(im == DELAY_INTEGER){
          memcpy(out, p, n*sizeof(float));
          out += n;
        }else{
          for(size_t i=0; i<n; ++i, ++p)
            *out++ = kernel([p](int k) __attribute__((always_inline)) { return p[k]; }, r, h);
        }
        index += n;
        len -= n;
      }else{
        *out++ = kernel([this, b](int k) __attribute__((always_inline)) { return sampleAt(b + k); }, r, h);
        index++;
        len--;
      }
    }
  }

public:
  DelayLine(): data(NULL), size(0), mask(0), writeIndex(0) {}
  /** Uses data as the line; size must be a power of two */
  DelayLine(float* data, size_t size): data(data), size(size), mask(size-1), writeIndex(0) {}

  size_t getSize() const {
    return size;
  }

  float* getData(){
    return data;
  }

  /** Index of the slot the next write fills */
  size_t getWriteIndex() const {
    return writeIndex;
  }

  /** Longest delay a block read of len samples makes without clamping */
  float getMaxDelay(size_t len = 1) const {
    return (float)(size - tail - len);
  }

  void clear(){
    memset(data, 0, size*sizeof(float));
    writeIndex = 0;
    head.reset();
  }

  void write(float value){
    data[writeIndex] = value;
    writeIndex = (writeIndex + 1) & mask;
  }

  void write(const float* in, size_t len){
    while(len){
      size_t n = min(len, size - writeIndex);
      memcpy(data + writeIndex, in, n*sizeof(float));
      in += n;
      len -= n;
      writeIndex = (writeIndex + n) & mask;
    }
  }

  /** The newest sample delayed by delay */
  float read(DelayTime delay, DelayLineHead& h) const {
    Read r = prepare(clamp(delay, 1));
    size_t b = writeIndex - 1 - r.base;
    return kernel([this, b](int k) __attribute__((always_inline)) { return sampleAt(b + k); }, r, h);
  }

  float read(DelayTime delay){
    return read(delay, head);
  }

  /** out[i] = the i-th of the last len samples written, delayed by delay */
  void read(float* out, size_t len, DelayTime delay, DelayLineHead& h) const {
    readRuns(out, len, writeIndex - len, prepare(clamp(delay, len)), h);
  }

  void read(float* out, size_t len, DelayTime delay){
    read(out, len, delay, head);
  }

  /** As read(out, len, delay), with the delay ramping from begin towards end */
  void read(float* out, size_t len, DelayTime begin, DelayTime end, DelayLineHead& h) const {
    begin = clamp(begin, len);
    end = clamp(end, len);
    float step = end.difference(begin) / len;
    if(step == 0){
      read(out, len, begin, h);
      return;
    }
    DelayTime d = begin;
    size_t index = writeIndex - len;
    for(size_t i=0; i<len; ++i){
      Read r = prepare(d);
      size_t b = index + i - r.base;
      out[i] = kernel([this, b](int k) __attribute__((always_inline)) { return sampleAt(b + k); }, r, h);
      d.fraction += step;
      d.normalise();
    }
  }

  void read(float* out, size_t len, DelayTime begin, DelayTime end){
    read(out, len, begin, end, head);
  }

  /** write(in, len), then read(out, len, delay); in and out may be the same */
  void process(const float* in, float* out, size_t len, DelayTime delay){
    write(in, len);
    read(out, len, delay);
  }

  void process(const float* in, float* out, size_t len, DelayTime begin, DelayTime end){
    write(in, len);
    read(out, len, begin, end);
  }

  /** A line of at least len samples, rounded up to a power of two, cleared */
  static DelayLine<im>* create(size_t len){
    size_t size = 1;
    while(size < len)
      size <<= 1;
    DelayLine<im>* obj = new DelayLine<im>(new float[size], size);
    obj->clear();
    return obj;
  }

  static void destroy(DelayLine<im>* obj){
    delete[] obj->data;
    delete obj;
  }
};

#endif // __DelayLine_h__
