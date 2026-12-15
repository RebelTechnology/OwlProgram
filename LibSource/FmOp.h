#ifndef __FmOp_h__
#define __FmOp_h__

#include <stdint.h>
#include <string.h>
#include "basicmaths.h"
#include "FloatArray.h"

/**
 * Six-operator FM in the manner of the Yamaha DX7: a sine-table operator
 * (FmOp), the DX7 envelope and level curves (FmEnvelope, FmPitchEnvelope),
 * the 32 algorithms with averaged feedback (FmAlgo), a voice with
 * pitch-dependent index limiting (FmVoice) and a DX7 voice sysex parser
 * (FmSysex, FmPatch).
 *
 * The envelope, level, velocity and keyboard-scaling laws and their tables
 * are those of msfa (Raph Levien's Music Synthesizer for Android,
 * Apache-2.0; the tables Copyright 2012 Google Inc., under the Apache
 * License 2.0), fitted there to DX7 hardware, here in float. Levels are in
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
  float fb[2];
  int alg = 0;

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
  /** Clears the feedback state */
  void reset(){
    fb[0] = fb[1] = 0;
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
          fb[0] = fb[1] = 0;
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
      if(k + 1 == r.fbTo && (f0 > 0 || f1 > 0))
        ops[k].renderFeedback(t, buf[k], mod, a0[k], a1[k], g0[k], g1[k], f0, f1, fb, n);
      else{
        ops[k].render(t, buf[k], mod, a0[k], a1[k], g0[k], g1[k], n);
        if(k + 1 == r.fbTo){
          fb[0] = n > 1 ? buf[k][n - 2] : fb[1];
          fb[1] = buf[k][n - 1];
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
 * as on the DX7 (msfa's laws), through FmAlgo. The LFO is not modelled:
 * setPitchBend() takes pitch modulation from outside.
 *
 * Envelopes and the index limit are evaluated once a block of at most
 * getBlockSize() samples, gains and indices ramped across it.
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
 * The output is the sum of the carriers, each at most 1.
 */
class FmVoice {
public:
  static constexpr int OPS = FmAlgo::OPS;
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
  float fbScale = 0;
  float fbNow = 0;
  float bend = 0;
  float limit;
  float outGain = 1;
  int note = 60;

  FmVoice(float sr, size_t bs, FmSineTable* shared): sr(sr), blockSize(bs){
    ownTable = shared == NULL;
    table = ownTable ? FmSineTable::create() : shared;
    algo = FmAlgo::create(bs);
    limit = sr / 2;
    for(int k = 0; k < OPS; ++k){
      env[k].setSampleRate(sr);
      baseHz[k] = 0;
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
    fbNow = fbScale;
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
    float shift = exp2f(penv.process(n) + bend * (1.0f / 12));
    float hz[OPS], g1[OPS], a1[OPS];
    for(int k = 0; k < OPS; ++k){
      hz[k] = baseHz[k] * shift;
      ops[k].setFrequency(hz[k], sr);
      float l = env[k].process(n);
      g1[k] = l > FmEnvelope::FLOOR ? FmEnvelope::levelToGain(l) : 0;
    }
    const FmAlgo::Routing& r = FmAlgo::routing(patch.algorithm);
    float fb1 = fbScale;
    float reach[OPS];
    for(int k = OPS - 1; k >= 0; --k){
      float e = 0, ie = 0;
      for(int j = k + 1; j < OPS; ++j)
        if(((r.mod[k] >> j) & 1) && g1[j] >= FmAlgo::GAIN_THRESHOLD){
          e += reach[j];
          ie += 2 * (float)M_PI * FmAlgo::MOD_CYCLES * g1[j] * reach[j];
        }
      float ife = 0;
      if(k + 1 == r.fbTo && fbScale > 0)
        ife = 2 * (float)M_PI * fbScale * g1[r.fbFrom - 1] * hz[k];
      float s = 1;
      if(ife > 0)
        e += hz[k];
      if(limit > 0 && hz[k] + e + ie + ife > limit)
        s = ie + ife > 0 ? max(0.0f, min(1.0f, (limit - hz[k] - e) / (ie + ife))) : 1;
      a1[k] = FmAlgo::MOD_CYCLES * s;
      if(k + 1 == r.fbTo)
        fb1 = fbScale * s;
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
