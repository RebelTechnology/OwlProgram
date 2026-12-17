#ifndef __RandomLFO_h__
#define __RandomLFO_h__

#include <stdint.h>
#include "basicmaths.h"
#include "SignalGenerator.h"

/**
 * A per-instance seeded pseudo-random source (xorshift32, period 2^32-1).
 * Unlike randf(), which draws from one global sequence, every instance has
 * its own state: the same seed always gives the same sequence, and instances
 * do not disturb each other whatever order they are called in.
 */
class RandomSource {
private:
  uint32_t state;
public:
  RandomSource(uint32_t seed = 0){
    setSeed(seed);
  }
  /**
   * Any seed is valid, including 0: it is hashed (a bijection, so distinct
   * seeds give distinct sequences) into a non-zero xorshift state.
   */
  void setSeed(uint32_t seed){
    uint32_t x = seed + 0x9e3779b9u;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    state = x ? x : 0x6d2b79f5u; // the one hash value xorshift cannot use
  }
  uint32_t next(){
    uint32_t x = state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
  }
  /** Uniform in [0, 1): 24 bits, exact in float, never 1.0 */
  float nextFloat(){
    return (float)(next() >> 8) * (1.0f / 16777216.0f);
  }
  /** Uniform in [-1, 1) */
  float nextBipolar(){
    return (float)((int32_t)next() >> 8) * (1.0f / 8388608.0f);
  }
};

/**
 * Smoothed random modulation ("wander"): a Catmull-Rom spline through
 * uniformly random knots placed at the given rate. The output is C1
 * continuous and stays within [-1, 1]; its spectrum lies mostly below the
 * knot rate (about -3 dB at 0.4 times the rate, a null at the rate).
 */
class RandomLFO : public SignalGenerator {
private:
  // Catmull-Rom overshoots its knots by at most 1.25 times, so knots in
  // [-0.8, 0.8] keep the output within [-1, 1].
  static constexpr float KNOT_SCALE = 0.8f;
  RandomSource rng;
  float sr;
  float freq;
  float incr;
  float phase;
  float y0, y1, y2, y3;
  float knot(){
    return KNOT_SCALE * rng.nextBipolar();
  }
  void advance(){
    y0 = y1;
    y1 = y2;
    y2 = y3;
    y3 = knot();
  }
public:
  RandomLFO(float sr = 48000, uint32_t seed = 0): rng(seed), sr(sr), freq(0), incr(0), phase(0) {
    reset();
  }
  void setSampleRate(float value){
    sr = value;
    setFrequency(freq);
  }
  float getSampleRate() const {
    return sr;
  }
  /** Knot rate in Hz, at most the sample rate */
  void setFrequency(float hz){
    freq = hz;
    incr = min(max(hz / sr, 0.0f), 1.0f);
  }
  float getFrequency() const {
    return freq;
  }
  /** Restart the sequence from this seed */
  void setSeed(uint32_t seed){
    rng.setSeed(seed);
    reset();
  }
  /** Draw fresh knots and restart the segment, continuing the sequence */
  void reset(){
    phase = 0;
    y0 = knot();
    y1 = knot();
    y2 = knot();
    y3 = knot();
  }
  float getSample() const {
    const float t = phase;
    return y1 + 0.5f * t * (y2 - y0 + t * (2.0f * y0 - 5.0f * y1 + 4.0f * y2 - y3
                                           + t * (3.0f * (y1 - y2) + y3 - y0)));
  }
  float generate(){
    float out = getSample();
    phase += incr;
    if(phase >= 1.0f){
      phase -= 1.0f;
      advance();
    }
    return out;
  }
  void generate(FloatArray output){
    float* out = output.getData();
    size_t len = output.getSize();
    for(size_t i = 0; i < len; ++i)
      out[i] = generate();
  }
  static RandomLFO* create(float sr, uint32_t seed = 0){
    return new RandomLFO(sr, seed);
  }
  static void destroy(RandomLFO* obj){
    delete obj;
  }
};

/**
 * Band-limited random noise for wow (below 4 Hz) and flutter (above 4 Hz):
 * seeded white noise through a 4th-order Butterworth highpass at `low` and a
 * 4th-order Butterworth lowpass at `high`, run at a control rate of the
 * sample rate / DECIMATION and linearly interpolated to the sample rate.
 * The output has an RMS of about 1 (Gaussian-like, so peaks reach about +-4).
 * The filters are topology-preserving SVFs, which stay accurate at
 * cutoffs far below the control rate.
 */
class BandLimitedNoise : public SignalGenerator {
public:
  static constexpr int DECIMATION = 32;
  static constexpr float WOW_LOW = 0.5f;
  static constexpr float WOW_HIGH = 4.0f;
  static constexpr float FLUTTER_LOW = 4.0f;
  static constexpr float FLUTTER_HIGH = 30.0f;
private:
  class Stage {
  public:
    float a1 = 1, a2 = 0, a3 = 0, k = 2;
    float ic1 = 0, ic2 = 0;
    void set(float g, float damping){
      k = damping;
      a1 = 1.0f / (1.0f + g * (g + k));
      a2 = g * a1;
      a3 = g * a2;
    }
    void clear(){
      ic1 = ic2 = 0;
    }
    float lowpass(float v0){
      float v3 = v0 - ic2;
      float v1 = a1 * ic1 + a2 * v3;
      float v2 = ic2 + a2 * ic1 + a3 * v3;
      ic1 = 2.0f * v1 - ic1;
      ic2 = 2.0f * v2 - ic2;
      return v2;
    }
    float highpass(float v0){
      float v3 = v0 - ic2;
      float v1 = a1 * ic1 + a2 * v3;
      float v2 = ic2 + a2 * ic1 + a3 * v3;
      ic1 = 2.0f * v1 - ic1;
      ic2 = 2.0f * v2 - ic2;
      return v0 - k * v1 - v2;
    }
  };
  // 2cos(pi/8) and 2cos(3pi/8): the damping of the two sections of a 4th-order Butterworth
  static constexpr float DAMPING_A = 1.847759065f;
  static constexpr float DAMPING_B = 0.765366865f;
  // A 4th-order Butterworth lowpass passes noise like an ideal one at
  // (pi/8)/sin(pi/8) times its cutoff
  static constexpr float ENBW_FACTOR = 1.026172153f;
  RandomSource rng;
  Stage hp[2], lp[2];
  float sr;
  float low, high;
  bool highpassed;
  float gain;
  float prev, cur, step;
  int count;
  float tick(){
    float x = gain * rng.nextBipolar();
    if(highpassed){
      x = hp[0].highpass(x);
      x = hp[1].highpass(x);
    }
    x = lp[0].lowpass(x);
    return lp[1].lowpass(x);
  }
public:
  BandLimitedNoise(float sr = 48000, uint32_t seed = 0, float low = WOW_LOW, float high = WOW_HIGH)
    : rng(seed), sr(sr), low(low), high(high), highpassed(false), gain(0), prev(0), cur(0), step(0), count(0) {
    setBand(low, high);
  }
  void setSampleRate(float value){
    sr = value;
    setBand(low, high);
  }
  float getSampleRate() const {
    return sr;
  }
  float getControlRate() const {
    return sr / DECIMATION;
  }
  /**
   * The pass band in Hz. A `low` of 0 or less leaves out the highpass.
   * `high` is limited to a quarter of the control rate. Cheap enough to
   * call per block (four tanf).
   */
  void setBand(float lowHz, float highHz){
    const float cr = getControlRate();
    high = min(max(highHz, 0.001f), 0.25f * cr);
    low = min(lowHz, 0.5f * high);
    highpassed = low > 0;
    float g = tanf(float(M_PI) * high / cr);
    lp[0].set(g, DAMPING_A);
    lp[1].set(g, DAMPING_B);
    float bandwidth = ENBW_FACTOR * high;
    if(highpassed){
      g = tanf(float(M_PI) * low / cr);
      hp[0].set(g, DAMPING_A);
      hp[1].set(g, DAMPING_B);
      bandwidth -= ENBW_FACTOR * low;
    }
    // uniform [-1, 1) noise has variance 1/3, of which this band keeps
    // 2 * bandwidth / control rate
    gain = sqrtf(1.5f * cr / bandwidth);
  }
  float getLow() const {
    return highpassed ? low : 0;
  }
  float getHigh() const {
    return high;
  }
  void setSeed(uint32_t seed){
    rng.setSeed(seed);
    reset();
  }
  /** Clear the filters, continuing the random sequence */
  void reset(){
    for(int i = 0; i < 2; ++i){
      hp[i].clear();
      lp[i].clear();
    }
    prev = cur = step = 0;
    count = 0;
  }
  float generate(){
    if(count == 0){
      prev = cur;
      cur = tick();
      step = (cur - prev) * (1.0f / DECIMATION);
      count = DECIMATION;
    }
    float out = prev + step * (DECIMATION - count);
    --count;
    return out;
  }
  void generate(FloatArray output){
    float* out = output.getData();
    size_t len = output.getSize();
    for(size_t i = 0; i < len; ++i)
      out[i] = generate();
  }
  static BandLimitedNoise* create(float sr, uint32_t seed = 0, float low = WOW_LOW, float high = WOW_HIGH){
    return new BandLimitedNoise(sr, seed, low, high);
  }
  static BandLimitedNoise* createWow(float sr, uint32_t seed = 0){
    return create(sr, seed, WOW_LOW, WOW_HIGH);
  }
  static BandLimitedNoise* createFlutter(float sr, uint32_t seed = 0){
    return create(sr, seed, FLUTTER_LOW, FLUTTER_HIGH);
  }
  static void destroy(BandLimitedNoise* obj){
    delete obj;
  }
};

#endif /* __RandomLFO_h__ */
