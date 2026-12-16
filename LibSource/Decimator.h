#ifndef __Decimator_h__
#define __Decimator_h__

#include <stdint.h>
#include "basicmaths.h"
#include "SignalProcessor.h"

/**
 * Sample-rate and bit-depth reduction: a sample and hold at a reduced rate,
 * any rate from MIN_RATE to the sample rate, not only divisors of it, and a
 * quantiser of any bit depth from 1 to 24, fractional depths too.
 *
 * Rate reduction, by mode:
 *
 * - HOLD: the classic decimator. A phase accumulator runs at the reduced
 *   rate; on the sample where it wraps, the input sample is held. At a rate
 *   that divides the sample rate this is the exact discrete hold, with its
 *   aliasing in full: a tone at f comes back at |f - k rate| too, by the
 *   hold's |sin(pi f N / fs) / (N sin(pi f / fs))| with N = fs / rate. At
 *   other rates the held samples are taken up to a sample late (jitter), and
 *   the steps, at times that are not samples, alias on the output.
 * - BLEP: the input is sampled at the wrap's exact time, interpolated
 *   linearly between the two samples around it, and each step of the output
 *   is a two-sample polynomial BLEP (the PolyBLEP residual t^2 / 2 on the
 *   sample before the step and -(1 - t)^2 / 2 on the one after, t the step's
 *   distance before the later sample). The steps alias far less; the
 *   reduced rate's own aliasing is kept. At a rate dividing the sample rate
 *   it is HOLD's output through (1 + z^-1) / 2, the mean of the two samples
 *   at each step, a |cos(pi f / fs)| lowpass: -3 dB at fs / 4 at the full
 *   rate.
 * - BANDLIMITED: BLEP after an eighth-order Butterworth lowpass at CUTOFF
 *   times the reduced rate (0.9 of its Nyquist frequency), four TPT state
 *   variable sections, so the input does not alias. Its magnitude is
 *   1 / sqrt(1 + (tan(pi f / fs) / tan(pi fc / fs))^16): a tone at twice
 *   the cutoff is 48 dB down. The filter runs only in this mode; switching
 *   to it starts the filter from the state it was left in.
 *
 * Every mode has a latency of one sample (LATENCY), so switching modes does
 * not jump in time. After reset() the first input sample is held.
 *
 * Bit depth: the held samples (only those: the quantiser runs at the
 * reduced rate) are clipped to +-1 and rounded to the nearest multiple of
 * step = 2^(1 - bits), half away from zero: mid-tread, so silence stays
 * silent and the map is odd (no DC). 1 bit gives -1, 0 and 1; a fractional
 * depth gives a step that is not a power of two, its top level the largest
 * multiple of step within 1. The noise of a full-scale sine is the textbook
 * 6.02 bits + 1.76 dB below it. With setDither(true) a triangular (TPDF)
 * dither of +-step is added before rounding: the error is then noise of
 * step^2 / 4, 4.77 dB above the undithered step^2 / 12, independent of the
 * signal (no harmonics, no gating of quiet signals). Its generator is a
 * per-instance LCG (setSeed()). 24 bits or more is off: the held samples
 * pass as they are, unclipped.
 *
 * Cost per sample: HOLD an add and a compare, with the quantiser (a clip,
 * a multiply and a float-int round trip) once per held sample; BLEP adds a
 * few multiplies per held sample; BANDLIMITED adds the four sections, 16
 * multiplies a sample. On the host (Tools/bench/DecimatorBench.cpp, block
 * 32, 8 bits, a rate of 7.3 kHz): HOLD 4.1 ns a sample, BLEP 4.5,
 * BANDLIMITED 13.0, against 1.1 for a naive hold inline. Single channel;
 * nothing is allocated outside create(); any memory placement.
 */
class Decimator : public SignalProcessor {
public:
  enum Mode {
    HOLD,
    BLEP,
    BANDLIMITED,
    MODE_COUNT
  };

  static constexpr int ORDER = 8;
  static constexpr int SECTIONS = ORDER / 2;
  /** The prefilter's corner, as a fraction of the reduced rate */
  static constexpr float CUTOFF = 0.45f;
  static constexpr float MIN_RATE = 40.0f;
  /** At this depth and above, no quantising */
  static constexpr float MAX_BITS = 24.0f;
  static constexpr int LATENCY = 1;

  Decimator(float sampleRate = 48000.0f) : fs(sampleRate), rate(sampleRate) {
    setRate(sampleRate);
    setBits(MAX_BITS);
    reset();
  }

  void setSampleRate(float sr){
    fs = sr;
    setRate(rate);
  }
  float getSampleRate() const {
    return fs;
  }

  /** The reduced rate, Hz, clamped to MIN_RATE..the sample rate */
  void setRate(float hz){
    rate = max(MIN_RATE, min(hz, fs));
    ratio = rate / fs;
    invRatio = fs / rate;
    float g = tanf((float)M_PI * CUTOFF * ratio);
    for(int k = 0; k < SECTIONS; ++k){
      st.section[k].g = g;
      st.section[k].rg = DAMPING[k] + g;
      st.section[k].h = 1.0f / (1.0f + DAMPING[k] * g + g * g);
    }
  }
  float getRate() const {
    return rate;
  }
  /** The reduced rate over the sample rate */
  float getRatio() const {
    return ratio;
  }

  /** Bit depth, clamped to 1..MAX_BITS; MAX_BITS is off */
  void setBits(float b){
    bits = max(1.0f, min(b, MAX_BITS));
    quantising = bits < MAX_BITS;
    levels = exp2f(bits - 1.0f);
    step = 1.0f / levels;
    top = floorf(levels);
  }
  float getBits() const {
    return bits;
  }
  /** The quantiser's step, 2^(1 - bits) */
  float getStep() const {
    return step;
  }

  void setDither(bool on){
    dither = on;
  }
  bool getDither() const {
    return dither;
  }
  void setSeed(uint32_t seed){
    st.rng = seed;
  }

  void setMode(Mode m){
    mode = m;
  }
  Mode getMode() const {
    return mode;
  }

  /** The quantiser alone, without dither */
  float quantise(float x) const {
    if(!quantising)
      return x;
    x = max(-1.0f, min(x, 1.0f));
    float q = (float)(int)(levels * x + (x < 0.0f ? -0.5f : 0.5f));
    return max(-top, min(q, top)) * step;
  }

  void reset(){
    st.phase = 1.0f - ratio;
    st.held = 0.0f;
    st.next = 0.0f;
    st.previous = 0.0f;
    for(int k = 0; k < SECTIONS; ++k)
      st.section[k].s1 = st.section[k].s2 = 0.0f;
  }

  float process(float x){
    switch(mode){
    case HOLD:
      return tick<HOLD>(x, st);
    case BLEP:
      return tick<BLEP>(x, st);
    default:
      return tick<BANDLIMITED>(x, st);
    }
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  void process(const float* input, float* output, size_t len){
    switch(mode){
    case HOLD:
      run<HOLD>(input, output, len);
      break;
    case BLEP:
      run<BLEP>(input, output, len);
      break;
    default:
      run<BANDLIMITED>(input, output, len);
      break;
    }
  }

  static Decimator* create(float sampleRate = 48000.0f){
    return new Decimator(sampleRate);
  }

  static void destroy(Decimator* obj){
    delete obj;
  }

  /** 1 / Q of each Butterworth section, 2 cos((2k + 1) pi / 16) */
  static constexpr float DAMPING[SECTIONS] = {1.9615706f, 1.6629392f, 1.1111405f, 0.39018064f};

private:
  struct Section {
    float g = 0.0f, rg = 0.0f, h = 1.0f;
    float s1 = 0.0f, s2 = 0.0f;
  };

  float fs;
  float rate;
  float ratio = 1.0f;
  float invRatio = 1.0f;
  float bits = MAX_BITS;
  float levels = 1.0f;
  float step = 1.0f;
  float top = 1.0f;
  bool quantising = false;
  bool dither = false;
  Mode mode = HOLD;
  struct State {
    float phase = 0.0f;
    float held = 0.0f;
    float next = 0.0f;
    float previous = 0.0f;
    uint32_t rng = 0x9e3779b9u;
    Section section[SECTIONS];
  };
  State st;

  static float uniform(uint32_t& rng){ // [0, 1)
    rng = rng * 1664525u + 1013904223u;
    return (float)(rng >> 8) * (1.0f / 16777216.0f);
  }

  float sample(float x, uint32_t& r) const {
    if(dither && quantising)
      x += (uniform(r) + uniform(r) - 1.0f) * step;
    return quantise(x);
  }

  static float prefilter(float x, Section* sec){
    for(int k = 0; k < SECTIONS; ++k){
      Section& s = sec[k];
      float hp = (x - s.rg * s.s1 - s.s2) * s.h;
      float v1 = s.g * hp;
      float bp = v1 + s.s1;
      s.s1 = bp + v1;
      float v2 = s.g * bp;
      x = v2 + s.s2;
      s.s2 = x + v2;
    }
    return x;
  }

  template<Mode M>
  float tick(float x, State& s) const {
    if(M == BANDLIMITED)
      x = prefilter(x, s.section);
    float y = s.next;
    s.phase += ratio;
    if(s.phase >= 1.0f){
      s.phase -= 1.0f;
      if(M == HOLD){
        s.held = sample(x, s.rng);
      }else{
        // the wrap was t samples before this one
        float t = min(s.phase * invRatio, 1.0f);
        float v = sample(x + (s.previous - x) * t, s.rng);
        float d = v - s.held;
        float u = 1.0f - t;
        y += 0.5f * t * t * d;
        s.held = v;
        s.next = v - 0.5f * u * u * d;
        s.previous = x;
        return y;
      }
    }
    s.next = s.held;
    s.previous = x;
    return y;
  }

  template<Mode M>
  void run(const float* input, float* output, size_t len){
    // on a copy, which the output can't alias, so it stays in registers
    State s = st;
    for(size_t i = 0; i < len; ++i)
      output[i] = tick<M>(input[i], s);
    st = s;
  }
};

#endif // __Decimator_h__
