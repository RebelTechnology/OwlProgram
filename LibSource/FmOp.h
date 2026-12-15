#ifndef __FmOp_h__
#define __FmOp_h__

#include <stdint.h>
#include <string.h>
#include "basicmaths.h"
#include "FloatArray.h"

/**
 * Six-operator FM in the manner of the Yamaha DX7: a sine-table operator
 * (FmOp), the DX7 envelope and level curves (FmEnvelope, FmPitchEnvelope),
 * the 32 algorithms with averaged feedback, optionally oversampled
 * through a halfband decimator (FmAlgo, FmHalfband), the DX7 LFO (FmLfo),
 * a voice with pitch-dependent index limiting (FmVoice) and a DX7 voice
 * sysex parser (FmSysex, FmPatch).
 *
 * The envelope, level, velocity, keyboard-scaling and LFO laws and their
 * tables are those of msfa (Raph Levien's Music Synthesizer for Android,
 * Apache-2.0; the tables Copyright 2012 and 2013 Google Inc., under the
 * Apache License 2.0), fitted there to DX7 hardware, here in float. Levels are in
 * msfa's units, 256 to the octave (0.0235 dB): output level 99 with the
 * envelope at 99 is FmEnvelope::FULL, gain 1, and each output level step
 * is an eighth of an octave (0.753 dB).
 *
 * Operators are numbered as on the DX7, 1 to 6; arrays indexed by operator
 * hold operator 1 at 0. A modulator's output y (|y| <= its gain, 1 at full
 * level) moves its carrier's phase by MOD_CYCLES y cycles, so an operator
 * at full level modulates with an index of 4 pi, as on the DX7.
 */

/** A shared sine table: 1024 points and a guard point, read with linear
 * interpolation (error within 4.7e-6 of full scale). */
class FmSineTable {
public:
  static constexpr int BITS = 10;
  static constexpr int SIZE = 1 << BITS;
private:
  float* table;
  FmSineTable(float* t): table(t){}
public:
  /** p: the phase in cycles, Q24 (the low 24 bits; 1 << 24 is a cycle) */
  float lookup(uint32_t p) const {
    uint32_t i = (p >> (24 - BITS)) & (SIZE - 1);
    float f = (float)(p & ((1 << (24 - BITS)) - 1)) * (1.0f / (1 << (24 - BITS)));
    float a = table[i];
    return a + f * (table[i + 1] - a);
  }
  static FmSineTable* create(){
    float* t = new float[SIZE + 1];
    for(int i = 0; i <= SIZE; ++i)
      t[i] = sinf(2 * (float)M_PI * (float)i / SIZE);
    t[0] = t[SIZE] = 0;
    t[SIZE / 2] = 0;
    t[SIZE / 4] = 1;
    t[3 * SIZE / 4] = -1;
    return new FmSineTable(t);
  }
  static void destroy(FmSineTable* obj){
    if(obj)
      delete[] obj->table;
    delete obj;
  }
};

/**
 * A 2:1 halfband FIR decimator, 31 taps (8 coefficient pairs and the
 * centre): passband to 0.4 of the output's Nyquist within 0.02 dB,
 * stopband from 0.6 of it, 57 dB down. Designed by Parks-McClellan
 * (remez, bands 0-0.2 and 0.3-0.5 of the input rate).
 */
class FmHalfband {
public:
  static constexpr int PAIRS = 8;
  static constexpr int TAPS = 4 * PAIRS - 1;
  /** Group delay in output samples */
  static constexpr float DELAY = (TAPS - 1) / 4.0f;
private:
  float hist[2 * TAPS];
  int pos = 0;
  void push(float v){
    hist[pos] = v;
    hist[pos + TAPS] = v;
    if(++pos == TAPS)
      pos = 0;
  }
public:
  FmHalfband(){
    reset();
  }
  void reset(){
    memset(hist, 0, sizeof(hist));
    pos = 0;
  }
  /** Two input samples, a then b; one output */
  float process(float a, float b){
    static const float c[PAIRS] = {0.315678757f, -0.0984163785f, 0.0515217948f, -0.0297784522f,
                                   0.0172049323f, -0.00942193859f, 0.0046465782f, -0.00210427764f};
    push(a);
    push(b);
    // oldest to newest; the centre tap at TAPS / 2
    const float* x = hist + pos;
    constexpr int M = TAPS / 2;
    float y = 0.5f * x[M];
    for(int j = 0; j < PAIRS; ++j)
      y += c[j] * (x[M - 1 - 2 * j] + x[M + 1 + 2 * j]);
    return y;
  }
};

/**
 * One operator: a phase accumulator read through the sine table, phase
 * modulated by an input, its gain ramped linearly across a block.
 */
class FmOp {
public:
  uint32_t phase = 0;
  uint32_t inc = 0;

  void reset(){
    phase = 0;
  }
  void setFrequency(float hz, float sr){
    float x = hz / sr;
    x -= floorf(x);
    // x * 2^32, without overflow when x rounds to 1
    inc = (uint32_t)(x * 2147483648.0f) << 1;
  }
  float getFrequency(float sr) const {
    return (float)inc * (1.0f / 4294967296.0f) * sr;
  }
  /** Phase modulation in cycles to Q24 */
  static int32_t cycles(float c){
    return (int32_t)(c * 16777216.0f);
  }
  /** One sample: g sin(2 pi (phase + pm)), pm in cycles; then advance */
  float tick(const FmSineTable* t, float pm, float g){
    float y = g * t->lookup((phase >> 8) + cycles(pm));
    phase += inc;
    return y;
  }
  /**
   * n samples of g sin(2 pi (phase + m mod[i])), with g ramped from g0
   * (excluded) to g1 and m from m0 to m1; mod may be NULL.
   */
  void render(const FmSineTable* t, float* out, const float* mod, float m0, float m1,
              float g0, float g1, size_t n){
    float dg = (g1 - g0) / n;
    float g = g0;
    uint32_t p = phase;
    if(mod){
      float dm = (m1 - m0) / n;
      float m = m0;
      for(size_t i = 0; i < n; ++i){
        g += dg;
        m += dm;
        out[i] = g * t->lookup((p >> 8) + cycles(m * mod[i]));
        p += inc;
      }
    }else{
      for(size_t i = 0; i < n; ++i){
        g += dg;
        out[i] = g * t->lookup(p >> 8);
        p += inc;
      }
    }
    phase = p;
  }
  /**
   * As render(), with self feedback: the phase also moves by fb times the
   * mean of the last two outputs (fb ramped from f0 to f1), state[0] and
   * state[1] the outputs two and one samples back. The mean is a lowpass
   * zero at Nyquist, which keeps high feedback from hunting.
   */
  void renderFeedback(const FmSineTable* t, float* out, const float* mod, float m0, float m1,
                      float g0, float g1, float f0, float f1, float* state, size_t n){
    float dg = (g1 - g0) / n;
    float df = (f1 - f0) / n * 0.5f;
    float dm = (m1 - m0) / n;
    float g = g0, f = f0 * 0.5f, m = m0;
    float y0 = state[0], y1 = state[1];
    uint32_t p = phase;
    for(size_t i = 0; i < n; ++i){
      g += dg;
      f += df;
      m += dm;
      float pm = f * (y0 + y1);
      if(mod)
        pm += m * mod[i];
      y0 = y1;
      y1 = g * t->lookup((p >> 8) + cycles(pm));
      out[i] = y1;
      p += inc;
    }
    state[0] = y0;
    state[1] = y1;
    phase = p;
  }
  /**
   * renderFeedback() at twice the sample rate, through the halfband
   * decimator hb: the loop runs at 2x on the mean of the last four
   * half-sample outputs, state[0] (oldest) to state[3], the same two
   * sample periods msfa's two-output mean spans, and the output is
   * band-limited to below half the sample rate (delayed by
   * FmHalfband::DELAY samples). The modulation input is held across each
   * pair of half-samples. The four-output mean's zeros at a half and a
   * quarter of the 2x rate damp the loop where a two-output mean at 2x
   * would let it turn noisy (feedback 6 at 2 kHz: 15 dB more alias).
   */
  void renderFeedback2x(const FmSineTable* t, float* out, const float* mod, float m0, float m1,
                        float g0, float g1, float f0, float f1, float* state, FmHalfband& hb,
                        size_t n){
    float dg = (g1 - g0) / n;
    float df = (f1 - f0) / n * 0.25f;
    float dm = (m1 - m0) / n;
    float g = g0, f = f0 * 0.25f, m = m0;
    float y0 = state[0], y1 = state[1], y2 = state[2], y3 = state[3];
    uint32_t p = phase;
    uint32_t half = inc >> 1;
    for(size_t i = 0; i < n; ++i){
      g += dg;
      f += df;
      m += dm;
      float pmIn = mod ? m * mod[i] : 0;
      float a = g * t->lookup((p >> 8) + cycles(pmIn + f * (y0 + y1 + y2 + y3)));
      float b = g * t->lookup(((p + half) >> 8) + cycles(pmIn + f * (y1 + y2 + y3 + a)));
      y0 = y2;
      y1 = y3;
      y2 = a;
      y3 = b;
      out[i] = hb.process(a, b);
      p += inc;
    }
    state[0] = y0;
    state[1] = y1;
    state[2] = y2;
    state[3] = y3;
    phase = p;
  }
};

/**
 * The 32 DX7 algorithms and the voice's operator network. Operators are
 * computed from 6 down to 1: every modulator has a higher number than its
 * carrier. Feedback is on one operator from itself, or in algorithms 4
 * and 6 from the bottom of its stack (operator 4 into 6, 5 into 6), a loop
 * computed a sample at a time.
 */
class FmAlgo {
public:
  static constexpr int OPS = 6;
  static constexpr int ALGORITHMS = 32;
  /** Phase cycles per unit of modulator output */
  static constexpr float MOD_CYCLES = 2;
  /** Below this gain at both ends of a block an operator is silent (-89.5 dB, msfa's threshold) */
  static constexpr float GAIN_THRESHOLD = 3.338e-5f;
  struct Routing {
    /** mod[k]: the operators modulating operator k + 1, bit j for operator j + 1 */
    uint8_t mod[OPS];
    /** the carriers, bit j for operator j + 1 */
    uint8_t carriers;
    /** the operator taking feedback, and the operator it comes from */
    uint8_t fbTo, fbFrom;
  };
  /** Algorithm alg, 0 to 31 (the DX7's 1 to 32) */
  static const Routing& routing(int alg){
    static const Routing table[ALGORITHMS] = {
      {{0x02, 0x00, 0x08, 0x10, 0x20, 0x00}, 0x05, 6, 6}, // 1
      {{0x02, 0x00, 0x08, 0x10, 0x20, 0x00}, 0x05, 2, 2}, // 2
      {{0x02, 0x04, 0x00, 0x10, 0x20, 0x00}, 0x09, 6, 6}, // 3
      {{0x02, 0x04, 0x00, 0x10, 0x20, 0x00}, 0x09, 6, 4}, // 4
      {{0x02, 0x00, 0x08, 0x00, 0x20, 0x00}, 0x15, 6, 6}, // 5
      {{0x02, 0x00, 0x08, 0x00, 0x20, 0x00}, 0x15, 6, 5}, // 6
      {{0x02, 0x00, 0x18, 0x00, 0x20, 0x00}, 0x05, 6, 6}, // 7
      {{0x02, 0x00, 0x18, 0x00, 0x20, 0x00}, 0x05, 4, 4}, // 8
      {{0x02, 0x00, 0x18, 0x00, 0x20, 0x00}, 0x05, 2, 2}, // 9
      {{0x02, 0x04, 0x00, 0x30, 0x00, 0x00}, 0x09, 3, 3}, // 10
      {{0x02, 0x04, 0x00, 0x30, 0x00, 0x00}, 0x09, 6, 6}, // 11
      {{0x02, 0x00, 0x38, 0x00, 0x00, 0x00}, 0x05, 2, 2}, // 12
      {{0x02, 0x00, 0x38, 0x00, 0x00, 0x00}, 0x05, 6, 6}, // 13
      {{0x02, 0x00, 0x08, 0x30, 0x00, 0x00}, 0x05, 6, 6}, // 14
      {{0x02, 0x00, 0x08, 0x30, 0x00, 0x00}, 0x05, 2, 2}, // 15
      {{0x16, 0x00, 0x08, 0x00, 0x20, 0x00}, 0x01, 6, 6}, // 16
      {{0x16, 0x00, 0x08, 0x00, 0x20, 0x00}, 0x01, 2, 2}, // 17
      {{0x0e, 0x00, 0x00, 0x10, 0x20, 0x00}, 0x01, 3, 3}, // 18
      {{0x02, 0x04, 0x00, 0x20, 0x20, 0x00}, 0x19, 6, 6}, // 19
      {{0x04, 0x04, 0x00, 0x30, 0x00, 0x00}, 0x0b, 3, 3}, // 20
      {{0x04, 0x04, 0x00, 0x20, 0x20, 0x00}, 0x1b, 3, 3}, // 21
      {{0x02, 0x00, 0x20, 0x20, 0x20, 0x00}, 0x1d, 6, 6}, // 22
      {{0x00, 0x04, 0x00, 0x20, 0x20, 0x00}, 0x1b, 6, 6}, // 23
      {{0x00, 0x00, 0x20, 0x20, 0x20, 0x00}, 0x1f, 6, 6}, // 24
      {{0x00, 0x00, 0x00, 0x20, 0x20, 0x00}, 0x1f, 6, 6}, // 25
      {{0x00, 0x04, 0x00, 0x30, 0x00, 0x00}, 0x0b, 6, 6}, // 26
      {{0x00, 0x04, 0x00, 0x30, 0x00, 0x00}, 0x0b, 3, 3}, // 27
      {{0x02, 0x00, 0x08, 0x10, 0x00, 0x00}, 0x25, 5, 5}, // 28
      {{0x00, 0x00, 0x08, 0x00, 0x20, 0x00}, 0x17, 6, 6}, // 29
      {{0x00, 0x00, 0x08, 0x10, 0x00, 0x00}, 0x27, 5, 5}, // 30
      {{0x00, 0x00, 0x00, 0x00, 0x20, 0x00}, 0x1f, 6, 6}, // 31
      {{0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, 0x3f, 6, 6}, // 32
    };
    return table[alg & (ALGORITHMS - 1)];
  }
  static int carrierCount(int alg){
    int c = 0;
    for(int k = 0; k < OPS; ++k)
      c += (routing(alg).carriers >> k) & 1;
    return c;
  }

private:
  float* buf[OPS];
  float* sum;
  size_t blockSize;
  // the feedback operator's last outputs: two at the sample rate, or
  // four half-samples oversampled
  float fb[4];
  FmHalfband hb;
  int alg = 0;
  bool oversample = false;

  FmAlgo(size_t bs): blockSize(bs){
    for(int k = 0; k < OPS; ++k)
      buf[k] = new float[bs];
    sum = new float[bs];
    reset();
  }
  ~FmAlgo(){
    for(int k = 0; k < OPS; ++k)
      delete[] buf[k];
    delete[] sum;
  }

public:
  static FmAlgo* create(size_t blockSize){
    return new FmAlgo(blockSize);
  }
  static void destroy(FmAlgo* obj){
    delete obj;
  }
  size_t getBlockSize() const {
    return blockSize;
  }
  void setAlgorithm(int a){
    alg = a & (ALGORITHMS - 1);
  }
  int getAlgorithm() const {
    return alg;
  }
  /**
   * With on, a self-feedback operator runs at twice the sample rate
   * (FmOp::renderFeedback2x()); the feedback loops of algorithms 4 and 6
   * stay at the sample rate.
   */
  void setFeedbackOversampling(bool on){
    if(on != oversample)
      reset();
    oversample = on;
  }
  bool getFeedbackOversampling() const {
    return oversample;
  }
  /** Clears the feedback state */
  void reset(){
    fb[0] = fb[1] = fb[2] = fb[3] = 0;
    hb.reset();
  }
  /** The last block's output of operator k + 1 (zeros if it was silent) */
  const float* getOperatorOutput(int k) const {
    return buf[k];
  }

  /**
   * n <= getBlockSize() samples of the network into out. For operator
   * k + 1: gain g0[k] (the previous block's end) to g1[k], ramped; its
   * modulation input (the sum of its modulators' outputs) scaled by a0[k]
   * to a1[k] phase cycles a unit; the feedback operator's mean of two
   * outputs by f0 to f1 cycles a unit.
   */
  void process(FmOp* ops, const FmSineTable* t, const float* g0, const float* g1,
               const float* a0, const float* a1, float f0, float f1, float* out, size_t n){
    const Routing& r = routing(alg);
    if(r.fbFrom != r.fbTo){
      processSampleMajor(ops, t, g0, g1, a0, a1, f0, f1, out, n);
      return;
    }
    uint8_t live = 0;
    for(int k = OPS - 1; k >= 0; --k){
      if(g0[k] < GAIN_THRESHOLD && g1[k] < GAIN_THRESHOLD){
        memset(buf[k], 0, n * sizeof(float));
        ops[k].phase += ops[k].inc * (uint32_t)n;
        if(k + 1 == r.fbTo)
          reset();
        continue;
      }
      live |= 1 << k;
      const float* mod = NULL;
      uint8_t m = r.mod[k] & live;
      if(m){
        int first = 1;
        for(int j = k + 1; j < OPS; ++j){
          if(m & (1 << j)){
            if(first)
              memcpy(sum, buf[j], n * sizeof(float));
            else
              for(size_t i = 0; i < n; ++i)
                sum[i] += buf[j][i];
            first = 0;
          }
        }
        mod = sum;
      }
      if(k + 1 == r.fbTo && (f0 > 0 || f1 > 0)){
        if(oversample)
          ops[k].renderFeedback2x(t, buf[k], mod, a0[k], a1[k], g0[k], g1[k], f0, f1, fb, hb, n);
        else
          ops[k].renderFeedback(t, buf[k], mod, a0[k], a1[k], g0[k], g1[k], f0, f1, fb, n);
      }else{
        ops[k].render(t, buf[k], mod, a0[k], a1[k], g0[k], g1[k], n);
        if(k + 1 == r.fbTo){
          float prev = n > 1 ? buf[k][n - 2] : fb[oversample ? 3 : 1];
          if(oversample){
            // the 2x loop's four half-samples, each output held for two
            fb[0] = fb[1] = prev;
            fb[2] = fb[3] = buf[k][n - 1];
            hb.reset();
          }else{
            fb[0] = prev;
            fb[1] = buf[k][n - 1];
          }
        }
      }
    }
    memset(out, 0, n * sizeof(float));
    for(int k = 0; k < OPS; ++k)
      if((r.carriers & live) & (1 << k))
        for(size_t i = 0; i < n; ++i)
          out[i] += buf[k][i];
  }

  /**
   * process(), a sample at a time: the path for the feedback loops of
   * algorithms 4 and 6, and a reference for the others.
   */
  void processSampleMajor(FmOp* ops, const FmSineTable* t, const float* g0, const float* g1,
                          const float* a0, const float* a1, float f0, float f1, float* out, size_t n){
    const Routing& r = routing(alg);
    float g[OPS], dg[OPS], a[OPS], da[OPS];
    uint8_t live = 0;
    for(int k = 0; k < OPS; ++k){
      g[k] = g0[k];
      dg[k] = (g1[k] - g0[k]) / n;
      a[k] = a0[k];
      da[k] = (a1[k] - a0[k]) / n;
      if(g0[k] >= GAIN_THRESHOLD || g1[k] >= GAIN_THRESHOLD)
        live |= 1 << k;
    }
    if(!(live & (1 << (r.fbFrom - 1))))
      fb[0] = fb[1] = 0;
    float f = f0 * 0.5f, df = (f1 - f0) / n * 0.5f;
    for(size_t i = 0; i < n; ++i){
      float y[OPS];
      f += df;
      for(int k = OPS - 1; k >= 0; --k){
        g[k] += dg[k];
        a[k] += da[k];
        if(!(live & (1 << k))){
          ops[k].phase += ops[k].inc;
          y[k] = 0;
          continue;
        }
        uint8_t m = r.mod[k] & live;
        float pm = 0;
        if(m){
          float s = 0;
          for(int j = k + 1; j < OPS; ++j)
            if(m & (1 << j))
              s += y[j];
          pm = a[k] * s;
        }
        if(k + 1 == r.fbTo)
          pm += f * (fb[0] + fb[1]);
        y[k] = ops[k].tick(t, pm, g[k]);
      }
      fb[0] = fb[1];
      fb[1] = y[r.fbFrom - 1];
      float s = 0;
      for(int k = 0; k < OPS; ++k){
        buf[k][i] = y[k];
        if((r.carriers & live) & (1 << k))
          s += y[k];
      }
      out[i] = s;
    }
  }
};

/**
 * The DX7 operator envelope, after msfa: four rates and levels, the first
 * three stages run on key-on and hold at level 3, the fourth on key-off.
 * The level is logarithmic (FmEnvelope units, 256 to the octave). A
 * falling stage moves at a constant rate in units, doubling every four
 * steps of qrate = rate 41 / 64 + rate scaling (at most 63); a rising one
 * jumps to 1716 units, then closes on 17 octaves at that rate times the
 * whole octaves left, so the attack slows as it nears the top. The rates
 * are msfa's, a step per 64 samples at 44.1 kHz, scaled here to the
 * sample rate and the block length.
 */
class FmEnvelope {
public:
  /** Units at output level 99, envelope level 99: gain 1 */
  static constexpr float FULL = 3840;
  /** The lowest level */
  static constexpr float FLOOR = 16;
  static constexpr float UNITS_PER_OCTAVE = 256;
private:
  float level = 0;
  float target = 0;
  float inc = 0;
  float timeScale = 44100.0f / (64 * 48000.0f);
  int ix = 4;
  int outLevel = 0;
  int rateScaling = 0;
  bool rising = false;
  bool down = false;
  uint8_t rates[4] = {99, 99, 99, 99};
  uint8_t levels[4] = {99, 99, 99, 0};

  void advance(int i){
    ix = i;
    if(ix < 4){
      target = targetLevel(levels[ix], outLevel);
      rising = target > level;
      inc = rateIncrement(rates[ix], rateScaling);
    }
  }

public:
  /** The DX7 output level (0 to 99) on its 0-127 scale: a step per level from 20 */
  static int scaleOutputLevel(int l){
    static const uint8_t low[20] = {0, 5, 9, 13, 17, 20, 23, 25, 27, 29,
                                    31, 33, 35, 37, 39, 41, 42, 43, 45, 46};
    l = l < 0 ? 0 : l > 99 ? 99 : l;
    return l >= 20 ? 28 + l : low[l];
  }
  /** The target in units of envelope level l (0-99) at operator level outLevel (32 a scaled step) */
  static float targetLevel(int l, int outLevel){
    int t = ((scaleOutputLevel(l) >> 1) << 6) + outLevel - 4256;
    return t < FLOOR ? FLOOR : (float)t;
  }
  /** Units per 64 samples at 44.1 kHz of rate r (0-99) with rate scaling rs */
  static float rateIncrement(int r, int rs){
    int q = ((r * 41) >> 6) + rs;
    q = q > 63 ? 63 : q < 0 ? 0 : q;
    return (float)(4 + (q & 3)) * (float)(1 << (q >> 2)) * (1.0f / 256);
  }
  static float levelToGain(float l){
    return exp2f((l - FULL) * (1.0f / UNITS_PER_OCTAVE));
  }

  void setSampleRate(float sr){
    timeScale = 44100.0f / (64 * sr);
  }
  /** The stage rates and levels (0-99), the operator level (msfa's outlevel, 32 a step) and rate scaling */
  void setup(const uint8_t r[4], const uint8_t l[4], int out, int rs){
    for(int i = 0; i < 4; ++i){
      rates[i] = r[i];
      levels[i] = l[i];
    }
    outLevel = out;
    rateScaling = rs;
    if(ix < 4)
      advance(ix);
  }
  /** Silent and idle */
  void reset(){
    level = 0;
    ix = 4;
    down = false;
  }
  /** Starts the attack from the present level */
  void keyOn(){
    down = true;
    advance(0);
  }
  void keyOff(){
    if(down){
      down = false;
      advance(3);
    }
  }
  /** Runs n samples; returns the level at their end */
  float process(size_t n){
    if(ix < 3 || (ix < 4 && !down)){
      float s = (float)n * timeScale;
      if(rising){
        if(level < 1716)
          level = 1716;
        level += floorf(17 - level * (1.0f / UNITS_PER_OCTAVE)) * inc * s;
        if(level >= target){
          level = target;
          advance(ix + 1);
        }
      }else{
        level -= inc * s;
        if(level <= target){
          level = target;
          advance(ix + 1);
        }
      }
    }
    return level;
  }
  float getLevel() const {
    return level;
  }
  /** 0-2 attack and decays, 3 sustain or release, 4 done */
  int getStage() const {
    return ix;
  }
  bool isKeyDown() const {
    return down;
  }
};

/**
 * The DX7 pitch envelope, after msfa: four rates and levels, linear in
 * octaves; level 50 is no shift, 0 and 99 are -4 and +3.97 octaves. It
 * starts at level 4 on every key-on.
 */
class FmPitchEnvelope {
  float level = 0;
  float target = 0;
  float inc = 0;
  float perSample = 1 / (21.3f * 48000);
  int ix = 4;
  bool rising = false;
  bool down = false;
  uint8_t rates[4] = {99, 99, 99, 99};
  uint8_t levels[4] = {50, 50, 50, 50};

  void advance(int i){
    ix = i;
    if(ix < 4){
      target = octaves(levels[ix]);
      rising = target > level;
      inc = rateOctaves(rates[ix]);
    }
  }

public:
  /** Level l (0-99) in octaves */
  static float octaves(int l){
    static const int8_t table[100] = {
      -128, -116, -104, -95, -85, -76, -68, -61, -56, -52, -49, -46, -43,
      -41, -39, -37, -35, -33, -32, -31, -30, -29, -28, -27, -26, -25, -24,
      -23, -22, -21, -20, -19, -18, -17, -16, -15, -14, -13, -12, -11, -10,
      -9, -8, -7, -6, -5, -4, -3, -2, -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
      11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27,
      28, 29, 30, 31, 32, 33, 34, 35, 38, 40, 43, 46, 49, 53, 58, 65, 73,
      82, 92, 103, 115, 127};
    l = l < 0 ? 0 : l > 99 ? 99 : l;
    return table[l] * (1.0f / 32);
  }
  /** Rate r (0-99) in octaves a second */
  static float rateOctaves(int r){
    static const uint8_t table[100] = {
      1, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12,
      12, 13, 13, 14, 14, 15, 16, 16, 17, 18, 18, 19, 20, 21, 22, 23, 24,
      25, 26, 27, 28, 30, 31, 33, 34, 36, 37, 38, 39, 41, 42, 44, 46, 47,
      49, 51, 53, 54, 56, 58, 60, 62, 64, 66, 68, 70, 72, 74, 76, 79, 82,
      85, 88, 91, 94, 98, 102, 106, 110, 115, 120, 125, 130, 135, 141, 147,
      153, 159, 165, 171, 178, 185, 193, 202, 211, 232, 243, 254, 255};
    r = r < 0 ? 0 : r > 99 ? 99 : r;
    return table[r] * (1.0f / 21.3f);
  }
  void setSampleRate(float sr){
    perSample = 1 / sr;
  }
  void setup(const uint8_t r[4], const uint8_t l[4]){
    for(int i = 0; i < 4; ++i){
      rates[i] = r[i];
      levels[i] = l[i];
    }
  }
  void keyOn(){
    level = octaves(levels[3]);
    down = true;
    advance(0);
  }
  void keyOff(){
    if(down){
      down = false;
      advance(3);
    }
  }
  /** Runs n samples; returns the shift in octaves at their end */
  float process(size_t n){
    if(ix < 3 || (ix < 4 && !down)){
      float step = inc * perSample * n;
      if(rising){
        level += step;
        if(level >= target){
          level = target;
          advance(ix + 1);
        }
      }else{
        level -= step;
        if(level <= target){
          level = target;
          advance(ix + 1);
        }
      }
    }
    return level;
  }
  float getLevel() const {
    return level;
  }
};

/** One DX7 operator's parameters, in the DX7's own ranges */
struct FmOperatorParams {
  uint8_t rate[4];      // 0-99
  uint8_t level[4];     // 0-99
  uint8_t breakPoint;   // 0-99, 39 = C3 (MIDI 60)
  uint8_t leftDepth;    // 0-99
  uint8_t rightDepth;   // 0-99
  uint8_t leftCurve;    // 0 -LIN, 1 -EXP, 2 +EXP, 3 +LIN
  uint8_t rightCurve;   // as leftCurve
  uint8_t rateScaling;  // 0-7
  uint8_t ampModSens;   // 0-3
  uint8_t velocitySens; // 0-7
  uint8_t outputLevel;  // 0-99
  uint8_t fixed;        // 0 ratio, 1 fixed
  uint8_t coarse;       // 0-31
  uint8_t fine;         // 0-99
  uint8_t detune;       // 0-14, 7 = none
};

/** A DX7 voice. op[0] is operator 1 (the sysex order is 6 to 1). */
struct FmPatch {
  FmOperatorParams op[6];
  uint8_t pitchRate[4];  // 0-99
  uint8_t pitchLevel[4]; // 0-99, 50 = no shift
  uint8_t algorithm;     // 0-31 (the DX7's 1-32)
  uint8_t feedback;      // 0-7
  uint8_t oscSync;       // 0-1: phases reset on key-on
  uint8_t lfoSpeed;      // 0-99
  uint8_t lfoDelay;      // 0-99
  uint8_t lfoPitchDepth; // 0-99
  uint8_t lfoAmpDepth;   // 0-99
  uint8_t lfoSync;       // 0-1
  uint8_t lfoWave;       // 0-5: triangle, saw down, saw up, square, sine, S/H
  uint8_t pitchModSens;  // 0-7
  uint8_t transpose;     // 0-48, 24 = C3
  char name[11];

  /** The DX7's INIT VOICE: algorithm 1, operator 1 alone at 99 */
  void init(){
    memset(this, 0, sizeof(*this));
    for(int k = 0; k < 6; ++k){
      FmOperatorParams& o = op[k];
      for(int i = 0; i < 4; ++i){
        o.rate[i] = 99;
        o.level[i] = i < 3 ? 99 : 0;
      }
      o.breakPoint = 39;
      o.outputLevel = k == 0 ? 99 : 0;
      o.coarse = 1;
      o.detune = 7;
    }
    for(int i = 0; i < 4; ++i){
      pitchRate[i] = 99;
      pitchLevel[i] = 50;
    }
    oscSync = 1;
    lfoSpeed = 35;
    lfoSync = 1;
    transpose = 24;
    memcpy(name, "INIT VOICE", 11);
  }
};

/**
 * The DX7 LFO, after msfa (lfo.cc, dx7note.cc): speed, delay, six waves
 * and key sync, its value x (0 to 1) and delay gain d (0 to 1) taken once
 * a block. Speed s (0-99) runs at 25190424 q / 2^32 Hz, q = (165 s) >> 6
 * (1 at speed 0) times 11, or 11 + (q - 160) / 16 from q 160: 1.61 Hz at
 * speed 10, 5.81 at 35, 23.9 at 99. Delay is silent for half a span,
 * then ramps over the other half (msfa's two rates); 0 is none. Pitch
 * modulation is pmd d pms (x - 1/2) / 2^15 octaves, pmd = (PMD 165) >> 6
 * and pms from PMS 0-7 by msfa's table, up to 1190 cents at PMD 99 and
 * PMS 7 (triangle peak to centre). Amplitude modulation, which msfa
 * leaves out, attenuates each operator by amd d (1 - x) times its AMS
 * depth, amd = (AMD 165) >> 6 over 255, so the trough is at the LFO's
 * low point and key sync starts at no attenuation: AMS 0-3 reach 0, 12,
 * 24 and 48 dB at AMD 99. The DX7 documentation gives AMS no figures;
 * those depths (a halving per AMS step below 3, 3 near silence) are an
 * assumption, pending a hardware measurement.
 */
class FmLfo {
public:
  enum Wave { TRIANGLE, SAW_DOWN, SAW_UP, SQUARE, SINE, SAMPLE_HOLD };
  /** The AMS 3 depth at AMD 99, in FmEnvelope units (8 octaves, 48 dB) */
  static constexpr float AM_FULL = 2048;
private:
  float perSample = 0;   // phase, fractions of 2^32, a sample
  float delayRate[2] = {0, 0};
  float delayPos = 1;
  uint32_t phase = 0;
  uint8_t wave = TRIANGLE;
  uint8_t rnd = 0;
  bool sync = true;
  float value = 0.5f;
  float delayGain = 1;
  float sr;

public:
  FmLfo(float sr = 48000): sr(sr){
    setup(35, 0, TRIANGLE, true);
  }
  void setSampleRate(float s){
    sr = s;
  }
  /** Speed s (0-99) in Hz */
  static float rateHz(int s){
    s = s < 0 ? 0 : s > 99 ? 99 : s;
    int q = s == 0 ? 1 : (165 * s) >> 6;
    q *= q < 160 ? 11 : 11 + ((q - 160) >> 4);
    return (float)q * (25190424.0f / 4294967296.0f);
  }
  /** Delay d (0-99): the silent half's and the ramp's rates, in spans a second */
  static void delayRates(int d, float rates[2]){
    int a = 99 - (d < 0 ? 0 : d > 99 ? 99 : d);
    if(a == 99){
      rates[0] = rates[1] = 0;
      return;
    }
    a = (16 + (a & 15)) << (1 + (a >> 4));
    int a2 = a & 0xff80;
    a2 = a2 < 0x80 ? 0x80 : a2;
    rates[0] = (float)a * (25190424.0f / 4294967296.0f);
    rates[1] = (float)a2 * (25190424.0f / 4294967296.0f);
  }
  /** The time from key-on to the end of the delay ramp, in seconds */
  static float delaySeconds(int d){
    float r[2];
    delayRates(d, r);
    return r[0] > 0 ? 0.5f / r[0] + 0.5f / r[1] : 0;
  }
  /** PMS 0-7 as msfa's sensitivity, 0-255 */
  static int pitchSens(int pms){
    static const uint8_t table[8] = {0, 10, 20, 33, 55, 92, 153, 255};
    return table[pms & 7];
  }
  /** The peak pitch offset in octaves (x 0 or 1, delay done) of PMD 0-99 and PMS 0-7 */
  static float pitchDepth(int pmd, int pms){
    pmd = pmd < 0 ? 0 : pmd > 99 ? 99 : pmd;
    return (float)((pmd * 165) >> 6) * (float)pitchSens(pms) * (0.5f / 32768);
  }
  /** The peak attenuation in FmEnvelope units of AMD 0-99 on an operator at AMS 0-3 */
  static float ampDepth(int amd, int ams){
    static const float scale[4] = {0, 0.25f, 0.5f, 1};
    amd = amd < 0 ? 0 : amd > 99 ? 99 : amd;
    return (float)((amd * 165) >> 6) * (1.0f / 255) * AM_FULL * scale[ams & 3];
  }

  void setup(int speed, int delay, int w, bool keySync){
    perSample = rateHz(speed) / sr;
    delayRates(delay, delayRate);
    wave = (uint8_t)(w < 0 ? 0 : w > 5 ? 5 : w);
    sync = keySync;
  }
  /** Restarts the delay and, with key sync, the wave at its top */
  void keyOn(){
    if(sync)
      phase = (1u << 31) - 1;
    delayPos = delayRate[0] > 0 ? 0 : 1;
  }
  /** Runs n samples, then takes the value and the delay gain */
  void process(size_t n){
    uint32_t step = (uint32_t)(perSample * (float)n * 4294967296.0f);
    phase += step;
    float u = (float)phase * (1.0f / 4294967296.0f);
    uint32_t q = phase ^ (1u << 31);
    switch(wave){
    case TRIANGLE:
      value = phase < (1u << 31) ? 2 * u : 2 - 2 * u;
      break;
    case SAW_DOWN:
      value = 1 - (float)q * (1.0f / 4294967296.0f);
      break;
    case SAW_UP:
      value = (float)q * (1.0f / 4294967296.0f);
      break;
    case SQUARE:
      value = phase < (1u << 31) ? 1 : 0;
      break;
    case SINE:
      value = 0.5f + 0.5f * sinf(2 * (float)M_PI * u);
      break;
    default:
      if(phase < step)
        rnd = (uint8_t)(rnd * 179 + 17);
      value = (float)((rnd ^ 0x80) + 1) * (1.0f / 256);
      break;
    }
    if(delayPos < 1){
      float t = (float)n / sr;
      delayPos += (delayPos < 0.5f ? delayRate[0] : delayRate[1]) * t;
      delayGain = delayPos < 0.5f ? 0 : delayPos < 1 ? 2 * delayPos - 1 : 1;
    }else{
      delayGain = 1;
    }
  }
  /** The wave, 0 to 1, at the last block's end */
  float getValue() const {
    return value;
  }
  /** The delay's gain, 0 to 1 */
  float getDelayGain() const {
    return delayGain;
  }
  /** The pitch offset in octaves of a patch's PMD and PMS */
  float pitchOctaves(float depth) const {
    return depth * delayGain * (2 * value - 1);
  }
  /** The attenuation in FmEnvelope units of a peak depth from ampDepth() */
  float attenuation(float depth) const {
    return depth * delayGain * (1 - value);
  }
};

/**
 * DX7 voice sysex: a single voice (VCED, 163 bytes: F0 43 0n 00 01 1B,
 * 155 data bytes, checksum, F7) or a 32-voice bulk dump (VMEM, 4104 bytes:
 * F0 43 0n 09 20 00, 32 packed voices of 128 bytes, checksum, F7). Values
 * past a parameter's range are clamped to it; a name byte outside 32-126
 * becomes a space.
 */
class FmSysex {
public:
  static constexpr size_t VOICE_SIZE = 163;
  static constexpr size_t BANK_SIZE = 4104;
  static constexpr size_t VCED_SIZE = 155;
  static constexpr size_t PACKED_SIZE = 128;

  /** The checksum of n data bytes: their sum and it are 0 modulo 128 */
  static uint8_t checksum(const uint8_t* data, size_t n){
    unsigned s = 0;
    for(size_t i = 0; i < n; ++i)
      s += data[i];
    return (uint8_t)((128 - (s & 127)) & 127);
  }

  /** A 155-byte VCED block into p */
  static void readVced(const uint8_t* v, FmPatch& p){
    p.init();
    for(int s = 0; s < 6; ++s){
      const uint8_t* d = v + 21 * s;
      FmOperatorParams& o = p.op[5 - s];
      for(int i = 0; i < 4; ++i){
        o.rate[i] = clamp(d[i], 99);
        o.level[i] = clamp(d[4 + i], 99);
      }
      o.breakPoint = clamp(d[8], 99);
      o.leftDepth = clamp(d[9], 99);
      o.rightDepth = clamp(d[10], 99);
      o.leftCurve = clamp(d[11], 3);
      o.rightCurve = clamp(d[12], 3);
      o.rateScaling = clamp(d[13], 7);
      o.ampModSens = clamp(d[14], 3);
      o.velocitySens = clamp(d[15], 7);
      o.outputLevel = clamp(d[16], 99);
      o.fixed = clamp(d[17], 1);
      o.coarse = clamp(d[18], 31);
      o.fine = clamp(d[19], 99);
      o.detune = clamp(d[20], 14);
    }
    for(int i = 0; i < 4; ++i){
      p.pitchRate[i] = clamp(v[126 + i], 99);
      p.pitchLevel[i] = clamp(v[130 + i], 99);
    }
    p.algorithm = clamp(v[134], 31);
    p.feedback = clamp(v[135], 7);
    p.oscSync = clamp(v[136], 1);
    p.lfoSpeed = clamp(v[137], 99);
    p.lfoDelay = clamp(v[138], 99);
    p.lfoPitchDepth = clamp(v[139], 99);
    p.lfoAmpDepth = clamp(v[140], 99);
    p.lfoSync = clamp(v[141], 1);
    p.lfoWave = clamp(v[142], 5);
    p.pitchModSens = clamp(v[143], 7);
    p.transpose = clamp(v[144], 48);
    readName(v + 145, p);
  }

  /** A 128-byte packed (VMEM) voice into p */
  static void unpack(const uint8_t* b, FmPatch& p){
    uint8_t v[VCED_SIZE];
    for(int s = 0; s < 6; ++s){
      const uint8_t* d = b + 17 * s;
      uint8_t* o = v + 21 * s;
      memcpy(o, d, 11);
      o[11] = d[11] & 3;
      o[12] = (d[11] >> 2) & 3;
      o[13] = d[12] & 7;
      o[20] = (d[12] >> 3) & 15;
      o[14] = d[13] & 3;
      o[15] = (d[13] >> 2) & 7;
      o[16] = d[14];
      o[17] = d[15] & 1;
      o[18] = (d[15] >> 1) & 31;
      o[19] = d[16];
    }
    memcpy(v + 126, b + 102, 9);
    v[135] = b[111] & 7;
    v[136] = (b[111] >> 3) & 1;
    memcpy(v + 137, b + 112, 4);
    v[141] = b[116] & 1;
    v[142] = (b[116] >> 1) & 7;
    v[143] = (b[116] >> 4) & 7;
    memcpy(v + 144, b + 117, 11);
    readVced(v, p);
  }

  /**
   * Parses a single-voice or 32-voice message into patches (room for max).
   * Returns the voices read (1 or 32, or max if fewer), or 0 for anything
   * else: a wrong header or length, a bad checksum, or a missing F7.
   */
  static int parse(const uint8_t* msg, size_t len, FmPatch* patches, int max){
    if(len < 6 || msg[0] != 0xf0 || msg[1] != 0x43 || (msg[2] & 0xf0) != 0 || max < 1)
      return 0;
    if(msg[3] == 0x00 && msg[4] == 0x01 && msg[5] == 0x1b){
      if(len != VOICE_SIZE || msg[VOICE_SIZE - 1] != 0xf7 ||
         checksum(msg + 6, VCED_SIZE) != msg[6 + VCED_SIZE])
        return 0;
      readVced(msg + 6, patches[0]);
      return 1;
    }
    if(msg[3] == 0x09 && msg[4] == 0x20 && msg[5] == 0x00){
      if(len != BANK_SIZE || msg[BANK_SIZE - 1] != 0xf7 ||
         checksum(msg + 6, 32 * PACKED_SIZE) != msg[6 + 32 * PACKED_SIZE])
        return 0;
      int n = max < 32 ? max : 32;
      for(int i = 0; i < n; ++i)
        unpack(msg + 6 + PACKED_SIZE * i, patches[i]);
      return n;
    }
    return 0;
  }

private:
  static uint8_t clamp(uint8_t x, uint8_t hi){
    return x > hi ? hi : x;
  }
  static void readName(const uint8_t* s, FmPatch& p){
    for(int i = 0; i < 10; ++i)
      p.name[i] = s[i] >= 32 && s[i] <= 126 ? (char)s[i] : ' ';
    p.name[10] = 0;
  }
};

/**
 * A six-operator voice playing an FmPatch: the operators' frequencies,
 * levels, velocity and keyboard scaling, envelopes and the pitch envelope
 * as on the DX7 (msfa's laws), and the patch's LFO (FmLfo, one per voice,
 * keyed by noteOn(): msfa has one for all voices, keyed by every note-on),
 * through FmAlgo. setPitchBend() adds pitch modulation from outside.
 *
 * Envelopes, the LFO and the index limit are evaluated once a block of at
 * most getBlockSize() samples, gains and indices ramped across it.
 *
 * Index limiting: each operator's spectrum is taken to reach, by Carson's
 * rule, e = f + sum over its modulators m of (I_m + 1) e_m (I_m = 4 pi
 * g_m, the modulator's index; e_m its own reach, f_m for a plain sine);
 * feedback counts as a modulator at the operator's own frequency with
 * index beta, 2 pi times the feedback scale times the operator's gain
 * (pi at feedback 6). Where e
 * would pass the limit (half the sample rate by default), the operator's
 * modulation and feedback are scaled down together until it does not, so
 * high notes and high ratios lose brightness rather than fold over. The
 * reach leaves out the last couple of % of the power, so some aliasing
 * remains; it does hold feedback 6, chaotic past about 5 kHz unlimited,
 * periodic at every pitch. Feedback 7 (beta 2 pi) is noise-like at every
 * pitch, as in msfa.
 *
 * Self-feedback past beta 1 (feedback 5 and up) is saw-like, its spectrum
 * not band-limited by the index limit. setFeedbackMode() picks how it is
 * treated: FEEDBACK_OVERSAMPLED (the default) runs a self-feedback
 * operator at twice the sample rate through FmHalfband
 * (FmOp::renderFeedback2x()), which keeps msfa's harmonics within 0.6 dB
 * to feedback 5 (2.3 dB at 6) and takes feedback 6's alias at 2 kHz
 * from -11.7 to -42 dB, A-weighted; feedback 6 and 7 are less noisy than
 * msfa's at low notes, 7 still noise-like. FEEDBACK_SPECTRUM_LIMIT
 * caps beta below 1, so that its harmonic at the limit stays small
 * (feedbackIndexLimit()): within owl-fx-kb 12's alias target at every
 * pitch, but feedback 5 to 7 then sound alike, smoother than the DX7's.
 * FEEDBACK_DX7 is msfa's, the index limit alone. The feedback loops of
 * algorithms 4 and 6 run at the sample rate in every mode.
 *
 * The output is the sum of the carriers, each at most 1.
 */
class FmVoice {
public:
  static constexpr int OPS = FmAlgo::OPS;
  enum FeedbackMode {
    /** msfa's: the index limit alone */
    FEEDBACK_DX7,
    /** a self-feedback operator at twice the sample rate */
    FEEDBACK_OVERSAMPLED,
    /** self-feedback's index capped by its spectrum at the limit */
    FEEDBACK_SPECTRUM_LIMIT
  };
  /**
   * FEEDBACK_SPECTRUM_LIMIT's bound on exp(-k eta) at the harmonic k at
   * the limit, in dB (feedbackIndexLimit()). The factors it leaves out put
   * the harmonic itself a further 20 dB or more down; -30 holds feedback
   * 6's alias to -53 dB, A-weighted, at the worst grid point.
   */
  static constexpr float FEEDBACK_HARMONIC_DB = -30;
private:
  float sr;
  size_t blockSize;
  FmSineTable* table;
  bool ownTable;
  FmAlgo* algo;
  FmOp ops[OPS];
  FmEnvelope env[OPS];
  FmPitchEnvelope penv;
  FmPatch patch;
  float baseHz[OPS];
  float gain[OPS];
  float alpha[OPS];
  FmLfo lfo;
  float pmDepth = 0;
  float amDepth[OPS];
  float fbScale = 0;
  float fbNow = 0;
  // set by reset(): the first block starts feedback at the patch's scale
  // then, so reset() and setPatch() may come in either order
  bool fbFromPatch = true;
  float bend = 0;
  float limit;
  float outGain = 1;
  int note = 60;
  int fbMode = FEEDBACK_OVERSAMPLED;

  FmVoice(float sr, size_t bs, FmSineTable* shared): sr(sr), blockSize(bs), lfo(sr){
    ownTable = shared == NULL;
    table = ownTable ? FmSineTable::create() : shared;
    algo = FmAlgo::create(bs);
    algo->setFeedbackOversampling(true);
    limit = sr / 2;
    for(int k = 0; k < OPS; ++k){
      env[k].setSampleRate(sr);
      baseHz[k] = 0;
      amDepth[k] = 0;
    }
    penv.setSampleRate(sr);
    patch.init();
    setPatch(patch);
    reset();
  }
  ~FmVoice(){
    FmAlgo::destroy(algo);
    if(ownTable)
      FmSineTable::destroy(table);
  }

  static int scaleCurve(int group, int depth, int curve){
    static const uint8_t expScale[33] = {
      0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 14, 16, 19, 23, 27, 33, 39, 47, 56, 66,
      80, 94, 110, 126, 142, 158, 174, 190, 206, 222, 238, 250};
    int s;
    if(curve == 0 || curve == 3)
      s = (group * depth * 329) >> 12;
    else
      s = (expScale[group > 32 ? 32 : group] * depth * 329) >> 15;
    return curve < 2 ? -s : s;
  }

public:
  static FmVoice* create(float sr, size_t blockSize, FmSineTable* shared = NULL){
    return new FmVoice(sr, blockSize, shared);
  }
  static void destroy(FmVoice* obj){
    delete obj;
  }

  /** Keyboard level scaling, in 0-127 output level steps, of key n (MIDI) */
  static int levelScaling(int n, const FmOperatorParams& o){
    int offset = n - o.breakPoint - 17;
    if(offset >= 0)
      return scaleCurve(offset / 3, o.rightDepth, o.rightCurve);
    return scaleCurve(-offset / 3, o.leftDepth, o.leftCurve);
  }
  /** Velocity scaling in envelope units (32 an output level step) */
  static int velocityScaling(int velocity, int sens){
    static const uint8_t table[64] = {
      0, 70, 86, 97, 106, 114, 121, 126, 132, 138, 142, 148, 152, 156, 160, 163,
      166, 170, 173, 174, 178, 181, 184, 186, 189, 190, 194, 196, 198, 200, 202,
      205, 206, 209, 211, 214, 216, 218, 220, 222, 224, 225, 227, 229, 230, 232,
      233, 235, 237, 238, 240, 241, 242, 243, 244, 246, 246, 248, 249, 250, 251,
      252, 253, 254};
    velocity = velocity < 0 ? 0 : velocity > 127 ? 127 : velocity;
    return ((sens * (table[velocity >> 1] - 239) + 7) >> 3) * 16;
  }
  /** Keyboard rate scaling, in qrate steps, of key n */
  static int rateScaling(int n, int sens){
    int x = n / 3 - 7;
    x = x < 0 ? 0 : x > 31 ? 31 : x;
    return (sens * x) >> 3;
  }
  /** The operator's envelope offset (msfa's outlevel) for key n at velocity v */
  static int operatorLevel(int n, int v, const FmOperatorParams& o){
    int l = FmEnvelope::scaleOutputLevel(o.outputLevel) + levelScaling(n, o);
    l = l > 127 ? 127 : l;
    l = l * 32 + velocityScaling(v, o.velocitySens);
    return l < 0 ? 0 : l;
  }
  /** The operator's frequency in Hz for key n, before the pitch envelope and bend */
  static float operatorFrequency(int n, const FmOperatorParams& o){
    if(o.fixed){
      float f = powf(10.0f, (float)(o.coarse & 3) + o.fine * 0.01f);
      if(o.detune > 7)
        f *= exp2f((o.detune - 7) * (13457.0f / 16777216.0f));
      return f;
    }
    float ratio = o.coarse ? (float)o.coarse : 0.5f;
    ratio *= 1 + o.fine * 0.01f;
    return 440.0f * exp2f((n - 69) * (1.0f / 12) + ((int)o.detune - 7) * (12606.0f / 16777216.0f)) * ratio;
  }
  /** The feedback scale of DX7 feedback level fb: phase cycles a unit of the mean output */
  static float feedbackScale(int fb){
    return fb > 0 ? exp2f((float)(fb - 7)) : 0;
  }

  size_t getBlockSize() const {
    return blockSize;
  }
  float getSampleRate() const {
    return sr;
  }
  /** Takes effect at the next noteOn(), but for the algorithm and feedback */
  void setPatch(const FmPatch& p){
    patch = p;
    algo->setAlgorithm(p.algorithm);
    fbScale = feedbackScale(p.feedback);
  }
  const FmPatch& getPatch() const {
    return patch;
  }
  /** The upper limit of every operator's spectrum, in Hz, or 0 for none */
  void setIndexLimit(float hz){
    limit = hz;
  }
  float getIndexLimit() const {
    return limit;
  }
  void setFeedbackMode(int mode){
    fbMode = mode;
    algo->setFeedbackOversampling(mode == FEEDBACK_OVERSAMPLED);
  }
  int getFeedbackMode() const {
    return fbMode;
  }
  /**
   * The largest self-feedback index beta (below 1) for harmonic k at the
   * limit: self-PM's harmonics are 2 J_k(k beta) / (k beta), and by
   * Debye's asymptotic form J_k(k beta) falls as exp(-k eta), eta =
   * atanh(u) - u, u = sqrt(1 - beta^2); beta is where that exponential
   * alone meets FEEDBACK_HARMONIC_DB (Newton's method on u). 0 for k <= 1.
   */
  static float feedbackIndexLimit(float k){
    if(k <= 1)
      return 0;
    float target = -FEEDBACK_HARMONIC_DB * (float)M_LN10 / 20 / k;
    float u = target < 1 ? min(0.95f, cbrtf(3 * target)) : 1 - 2 * expf(-2 * (target + 1));
    for(int i = 0; i < 6; ++i){
      float eta = 0.5f * logf((1 + u) / (1 - u)) - u;
      u -= (eta - target) * (1 - u * u) / (u * u);
      u = u < 1e-4f ? 1e-4f : u > 1 - 1e-7f ? 1 - 1e-7f : u;
    }
    return sqrtf((1 - u) * (1 + u));
  }
  /** The LFO's state, which noteOn() keys */
  const FmLfo& getLfo() const {
    return lfo;
  }
  /** Pitch offset in semitones (bend, LFO) for every operator */
  void setPitchBend(float semitones){
    bend = semitones;
  }
  void setOutputGain(float g){
    outGain = g;
  }
  /** Silences the voice and clears its state */
  void reset(){
    for(int k = 0; k < OPS; ++k){
      env[k].reset();
      ops[k].reset();
      gain[k] = 0;
      alpha[k] = FmAlgo::MOD_CYCLES;
    }
    fbFromPatch = true;
    algo->reset();
  }
  /** Key n (MIDI) on at velocity 0-127; retriggers from the present levels */
  void noteOn(int n, int velocity){
    note = n + (int)patch.transpose - 24;
    for(int k = 0; k < OPS; ++k){
      const FmOperatorParams& o = patch.op[k];
      env[k].setup(o.rate, o.level, operatorLevel(note, velocity, o), rateScaling(note, o.rateScaling));
      env[k].keyOn();
      baseHz[k] = operatorFrequency(note, o);
      if(patch.oscSync)
        ops[k].reset();
    }
    penv.setup(patch.pitchRate, patch.pitchLevel);
    penv.keyOn();
    lfo.setup(patch.lfoSpeed, patch.lfoDelay, patch.lfoWave, patch.lfoSync);
    lfo.keyOn();
    pmDepth = FmLfo::pitchDepth(patch.lfoPitchDepth, patch.pitchModSens);
    for(int k = 0; k < OPS; ++k)
      amDepth[k] = FmLfo::ampDepth(patch.lfoAmpDepth, patch.op[k].ampModSens);
  }
  void noteOff(){
    for(int k = 0; k < OPS; ++k)
      env[k].keyOff();
    penv.keyOff();
  }
  /** While any carrier sounds or is yet to finish its release */
  bool isActive() const {
    uint8_t c = FmAlgo::routing(patch.algorithm).carriers;
    for(int k = 0; k < OPS; ++k)
      if((c >> k) & 1)
        if(env[k].isKeyDown() || env[k].getStage() < 4 || gain[k] >= FmAlgo::GAIN_THRESHOLD)
          return true;
    return false;
  }
  const FmEnvelope& getEnvelope(int k) const {
    return env[k];
  }
  /** Operator k + 1's gain at the end of the last block */
  float getOperatorGain(int k) const {
    return gain[k];
  }
  /** Operator k + 1's modulation scale (phase cycles a unit) after the index limit */
  float getModulationScale(int k) const {
    return alpha[k];
  }
  /** The feedback scale (phase cycles a unit) after the index and spectrum limits */
  float getFeedbackScale() const {
    return fbFromPatch ? fbScale : fbNow;
  }
  float getOperatorFrequency(int k) const {
    return ops[k].getFrequency(sr);
  }
  FmAlgo* getAlgo(){
    return algo;
  }

  void generate(FloatArray output){
    float* out = output.getData();
    size_t len = output.getSize();
    while(len){
      size_t n = len < blockSize ? len : blockSize;
      block(out, n);
      out += n;
      len -= n;
    }
  }

private:
  void block(float* out, size_t n){
    lfo.process(n);
    float shift = exp2f(penv.process(n) + bend * (1.0f / 12) + lfo.pitchOctaves(pmDepth));
    float hz[OPS], g1[OPS], a1[OPS];
    for(int k = 0; k < OPS; ++k){
      hz[k] = baseHz[k] * shift;
      ops[k].setFrequency(hz[k], sr);
      float l = env[k].process(n) - lfo.attenuation(amDepth[k]);
      g1[k] = l > FmEnvelope::FLOOR ? FmEnvelope::levelToGain(l) : 0;
    }
    const FmAlgo::Routing& r = FmAlgo::routing(patch.algorithm);
    if(fbFromPatch){
      fbNow = fbScale;
      fbFromPatch = false;
    }
    float fbCap = fbScale;
    if(fbMode == FEEDBACK_SPECTRUM_LIMIT && fbScale > 0 && limit > 0 && r.fbTo == r.fbFrom){
      float beta = 2 * (float)M_PI * fbScale * g1[r.fbTo - 1];
      float bmax = feedbackIndexLimit(limit / hz[r.fbTo - 1]);
      if(beta > bmax)
        fbCap = fbScale * bmax / beta;
    }
    float fb1 = fbCap;
    float reach[OPS];
    for(int k = OPS - 1; k >= 0; --k){
      float e = 0, ie = 0;
      for(int j = k + 1; j < OPS; ++j)
        if(((r.mod[k] >> j) & 1) && g1[j] >= FmAlgo::GAIN_THRESHOLD){
          e += reach[j];
          ie += 2 * (float)M_PI * FmAlgo::MOD_CYCLES * g1[j] * reach[j];
        }
      float ife = 0;
      if(k + 1 == r.fbTo && fbCap > 0)
        ife = 2 * (float)M_PI * fbCap * g1[r.fbFrom - 1] * hz[k];
      float s = 1;
      if(ife > 0)
        e += hz[k];
      if(limit > 0 && hz[k] + e + ie + ife > limit)
        s = ie + ife > 0 ? max(0.0f, min(1.0f, (limit - hz[k] - e) / (ie + ife))) : 1;
      a1[k] = FmAlgo::MOD_CYCLES * s;
      if(k + 1 == r.fbTo)
        fb1 = fbCap * s;
      reach[k] = hz[k] + e + s * (ie + ife);
    }
    algo->process(ops, table, gain, g1, alpha, a1, fbNow, fb1, out, n);
    for(int k = 0; k < OPS; ++k){
      gain[k] = g1[k];
      alpha[k] = a1[k];
    }
    fbNow = fb1;
    if(outGain != 1)
      for(size_t i = 0; i < n; ++i)
        out[i] *= outGain;
  }
};

#endif /* __FmOp_h__ */
