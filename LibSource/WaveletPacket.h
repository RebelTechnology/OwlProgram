#ifndef __WaveletPacket_h__
#define __WaveletPacket_h__

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "basicmaths.h"
#include "FloatArray.h"
#include "SignalProcessor.h"

/**
 * A wavelet packet transform: the db4 wavelet (Daubechies' eight-tap
 * orthonormal filter with four vanishing moments) split again on every
 * band, low and high, to a depth D, giving 2^D bands of equal width
 * fs / 2^(D+1); per-band statistics, gains, a band map (scrambling) and
 * noise resynthesis at the bands' measured levels; then the inverse
 * transform. A stochastic background resynthesised from the statistics of
 * wavelet subbands is TAPESTREA's idea (Misra, Wang and Cook 2007).
 *
 * Each two-band split runs as lifting steps (Daubechies and Sweldens 1998):
 * the input in even and odd samples, then five steps that each add to one
 * stream a one- or two-tap filter of the other, and a scale per band. The
 * steps are the Euclidean factorisation of db4's polyphase matrix (owl-fx
 * eval/checks/blk_waveletpacket/lifting_design.py), made causal by
 * delaying a stream where a step looks ahead; they compute exactly the
 * filter bank a[n] = sum_k h[k] x[2n + k], d[n] = sum_k g[k] x[2n + k],
 * g[k] = (-1)^k h[7 - k], three pairs late. The inverse runs the steps
 * backwards with their signs changed, so the transform reconstructs to
 * float rounding whatever the coefficients: the split and merge of one
 * level take 6 samples at their rate, and the transform's latency is
 * getLatency() = F + 6 (2^D - 1) samples, F the frame below. Splitting is
 * streaming, not periodic, so a frame has no edges: a change to the
 * coefficients is spread smoothly over the synthesis wavelets' length.
 *
 * Band order: bands are numbered by frequency, 0 the lowest. A high band's
 * downsampling mirrors its spectrum, so the tree's natural (Paley) order
 * differs; band b is the tree's node b ^ (b >> 1) (Gray code).
 *
 * Frames: the transform runs a frame of F samples at a time, F a multiple
 * of 2^D (default the larger of 2^D and DEFAULT_FRAME), F / 2^D
 * coefficients a band; process() buffers the frame, so it takes any block
 * length and its output does not depend on it. analyse() and synthesise()
 * run a frame each for custom work on the coefficients.
 *
 * Per frame, between analysis and synthesis, output band b takes the
 * coefficients c of band s = getSource(b) (b by default; scramble() draws
 * a permutation), moves them towards noise at band s's RMS by the noise
 * amount n, c + n (rms_s u - c) with u uniform of unit variance, and
 * multiplies by band b's gain. Energy: each band's mean square, smoothed
 * by a one-pole with setEnergyTime()'s time constant (default 0.1 s), on
 * the analysed coefficients; getEnergy() gives a band's share of the
 * input's mean square (the bands' shares sum to it: the transform is
 * orthonormal), so white noise of variance v gives v / 2^D a band and a
 * sine's power lands mostly in the band holding its frequency. db4's
 * eight taps leak into the neighbours, the more the deeper the tree and
 * the further the band from 0 and fs / 2: at depth 5 a sine at a band's
 * centre puts 99% of its energy in band 0, 55% in the middle bands.
 * freezeEnergy(true) holds the statistics: with noise 1, the texture of
 * the frozen levels.
 *
 * Cost per input sample: a split takes 10 multiplies and 8 adds a pair,
 * so 5 and 4 a sample a level, and the merge the same: 10 D multiplies,
 * plus the per-band work per coefficient and per node a loop setup per
 * frame (2^D - 1 nodes a frame each way: a larger frame spreads it). On
 * the host
 * (Tools/bench/WaveletPacketBench.cpp, block 32), 13 to 19 TSC cycles per
 * sample a level: depth 5, 77 per sample on the default frame, 64 on a
 * 256-sample frame; depth 8, 128 and 116 on 1024. Memory: 8 floats a
 * node, 5 F floats of frames, 2 floats and 2 shorts a band. Single
 * channel; nothing is allocated outside create().
 */
class WaveletPacket : public SignalProcessor {
public:
  static constexpr size_t MAX_DEPTH = 10;
  static constexpr size_t DEFAULT_FRAME = 64;
  /** The latency of one level's split and merge, in samples at its rate */
  static constexpr size_t LEVEL_DELAY = 6;

  /**
   * A transform of depth 1 to MAX_DEPTH (clamped) at sample rate sr, on
   * frames of frame samples (rounded up to a multiple of 2^depth; 0: the
   * larger of 2^depth and DEFAULT_FRAME).
   */
  static WaveletPacket* create(float sr, size_t depth, size_t frame = 0){
    return new WaveletPacket(sr, depth, frame);
  }
  static void destroy(WaveletPacket* wp){
    delete wp;
  }

  size_t getDepth() const {
    return depth;
  }
  size_t getBands() const {
    return bands;
  }
  size_t getFrameSize() const {
    return frame;
  }
  /** Coefficients a band per frame */
  size_t getBandSize() const {
    return frame >> depth;
  }
  /** In samples: from an input sample to the same sample in the output */
  size_t getLatency() const {
    return frame + LEVEL_DELAY * (bands - 1);
  }
  /** The frequency range of band b in Hz: [b, b + 1) fs / 2^(D+1) */
  float getBandLow(size_t band) const {
    return band * sr / (2 * bands);
  }
  float getBandHigh(size_t band) const {
    return (band + 1) * sr / (2 * bands);
  }
  /** The band holding frequency f Hz */
  size_t getBand(float f) const {
    float b = f * 2 * bands / sr;
    return b <= 0 ? 0 : min((size_t)b, bands - 1);
  }

  /** Clear the filter states, frames and statistics; settings are kept */
  void reset(){
    memset(nodeState, 0, 2 * nodeCount() * NODE_STATE * sizeof(float));
    memset(inFrame, 0, frame * sizeof(float));
    memset(outFrame, 0, frame * sizeof(float));
    for(size_t b = 0; b < bands; ++b)
      energy[b] = 0;
    position = 0;
  }

  void setGain(size_t band, float gain){
    if(band < bands)
      gains[band] = gain;
  }
  float getGain(size_t band) const {
    return band < bands ? gains[band] : 0;
  }
  void setGains(float gain){
    for(size_t b = 0; b < bands; ++b)
      gains[b] = gain;
  }

  /** Output band takes source band's coefficients (any map, repeats too) */
  void setSource(size_t band, size_t source){
    if(band < bands && source < bands)
      sources[band] = (uint16_t)source;
  }
  size_t getSource(size_t band) const {
    return band < bands ? sources[band] : 0;
  }
  /** Every band its own source */
  void unscramble(){
    for(size_t b = 0; b < bands; ++b)
      sources[b] = (uint16_t)b;
  }
  /**
   * A random permutation of the sources (Fisher-Yates on a 32-bit
   * xorshift from seed): every band used once. With a spread under the
   * band count, band b's source is drawn from what slots b to b + spread
   * hold when b's turn comes, so most bands stay near where they were.
   */
  void scramble(uint32_t seed, size_t spread = 0){
    unscramble();
    uint32_t s = seed ? seed : 0x9e3779b9u;
    size_t reach = spread == 0 || spread >= bands ? bands : spread + 1;
    for(size_t b = 0; b + 1 < bands; ++b){
      size_t span = min(reach, bands - b);
      s = xorshift(s);
      size_t j = b + (size_t)(s % span);
      uint16_t t = sources[b];
      sources[b] = sources[j];
      sources[j] = t;
    }
  }

  /** 0: the analysed coefficients; 1: noise at each band's RMS */
  void setNoise(float amount){
    noise = clamp(amount, 0.0f, 1.0f);
  }
  float getNoise() const {
    return noise;
  }
  void setSeed(uint32_t seed){
    rng = seed ? seed : 0x9e3779b9u;
  }

  /** The statistics' time constant in seconds (> 0) */
  void setEnergyTime(float seconds){
    energyTime = max(seconds, 1e-6f);
    float rate = sr / bands;
    energyCoefficient = 1 - expf(-1 / (energyTime * rate));
  }
  float getEnergyTime() const {
    return energyTime;
  }
  /** Hold the statistics as they are (true) or keep measuring (false) */
  void freezeEnergy(bool frozen){
    frozenEnergy = frozen;
  }
  bool isEnergyFrozen() const {
    return frozenEnergy;
  }
  /** Band b's smoothed share of the input's mean square */
  float getEnergy(size_t band) const {
    return band < bands ? energy[band] / bands : 0;
  }
  /** Set band b's statistic, as a share of the mean square */
  void setEnergy(size_t band, float value){
    if(band < bands)
      energy[band] = max(value, 0.0f) * bands;
  }

  /**
   * One frame of getFrameSize() samples into coefficients: band b's
   * getBandSize() coefficients at coefficients[b * getBandSize()]. Keeps
   * the analysis state; coefficients may be input.
   */
  void analyse(const float* input, float* coefficients){
    const float* src = input;
    float* dst = levelA;
    size_t len = frame;
    float* state = nodeState;
    for(size_t level = 0; level < depth; ++level){
      size_t nodes = (size_t)1 << level;
      size_t half = len >> 1;
      for(size_t j = 0; j < nodes; ++j){
        split(src + j * len, dst + 2 * j * half, dst + (2 * j + 1) * half, half, state);
        state += NODE_STATE;
      }
      src = dst;
      dst = dst == levelA ? levelB : levelA;
      len = half;
    }
    // src holds the last level in natural order
    for(size_t b = 0; b < bands; ++b)
      memcpy(coefficients + b * len, src + paley[b] * len, len * sizeof(float));
  }

  /**
   * Coefficients (as analyse() gives them) into one frame of output
   * samples. Keeps the synthesis state; output may be coefficients.
   */
  void synthesise(const float* coefficients, float* output){
    size_t len = frame >> depth;
    float* src = levelA;
    for(size_t b = 0; b < bands; ++b)
      memcpy(src + paley[b] * len, coefficients + b * len, len * sizeof(float));
    float* state = nodeState + 2 * nodeCount() * NODE_STATE;
    for(size_t level = depth; level-- > 0;){
      size_t nodes = (size_t)1 << level;
      float* dst = level == 0 ? output : src == levelA ? levelB : levelA;
      state -= nodes * NODE_STATE;
      for(size_t j = 0; j < nodes; ++j)
        merge(src + 2 * j * len, src + (2 * j + 1) * len, dst + 2 * j * len, len,
              state + j * NODE_STATE);
      src = dst;
      len <<= 1;
    }
  }

  /** The statistics, band map, noise and gains on one frame of coefficients, in place */
  void modify(float* coefficients){
    size_t len = frame >> depth;
    if(!frozenEnergy){
      for(size_t b = 0; b < bands; ++b){
        float e = energy[b];
        const float* c = coefficients + b * len;
        for(size_t m = 0; m < len; ++m)
          e += energyCoefficient * (c[m] * c[m] - e);
        energy[b] = e;
      }
    }
    if(noise == 0 && isIdentity()){
      for(size_t b = 0; b < bands; ++b){
        float g = gains[b];
        if(g != 1){
          float* c = coefficients + b * len;
          for(size_t m = 0; m < len; ++m)
            c[m] *= g;
        }
      }
      return;
    }
    float* out = levelA;
    for(size_t b = 0; b < bands; ++b){
      size_t s = sources[b];
      const float* c = coefficients + s * len;
      float* o = out + b * len;
      float g = gains[b];
      if(noise == 0){
        for(size_t m = 0; m < len; ++m)
          o[m] = g * c[m];
      }else{
        // uniform on [-1, 1) has variance 1/3
        float level = sqrtf(3 * energy[s]) * (1.0f / 2147483648.0f);
        for(size_t m = 0; m < len; ++m){
          rng = xorshift(rng);
          float u = level * (float)(int32_t)rng;
          o[m] = g * (c[m] + noise * (u - c[m]));
        }
      }
    }
    memcpy(coefficients, out, frame * sizeof(float));
  }

  /** Any block length; in place too */
  void process(const float* input, float* output, size_t len){
    while(len){
      size_t n = min(len, frame - position);
      memcpy(inFrame + position, input, n * sizeof(float));
      memcpy(output, outFrame + position, n * sizeof(float));
      position += n;
      input += n;
      output += n;
      len -= n;
      if(position == frame){
        analyse(inFrame, coefficientFrame);
        modify(coefficientFrame);
        synthesise(coefficientFrame, outFrame);
        position = 0;
      }
    }
  }
  void process(FloatArray input, FloatArray output) override {
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }
  float process(float input) override {
    float y;
    process(&input, &y, 1);
    return y;
  }

  ~WaveletPacket(){
    delete[] nodeState;
    delete[] inFrame;
    delete[] outFrame;
    delete[] coefficientFrame;
    delete[] levelA;
    delete[] levelB;
    delete[] energy;
    delete[] gains;
    delete[] sources;
    delete[] paley;
  }

private:
  // The causal lifting program (lifting_design.py), on even e and odd o:
  //   o += P1 e;  e += U1A o + U1B o[-1];  o = o[-1] + P2A e + P2B e[-1];
  //   e = e[-2] + U2A o + U2B o[-1];  o += P3 e;  a = SCALE_A e, d = SCALE_D o
  static constexpr float P1 = 0.322275888f;
  static constexpr float U1A = -0.291953126f;
  static constexpr float U1B = 1.11712361f;
  static constexpr float P2A = -0.540028283f;
  static constexpr float P2B = -0.113551497f;
  static constexpr float U2A = -0.0984234945f;
  static constexpr float U2B = 0.554794697f;
  static constexpr float P3 = 0.0214536266f;
  static constexpr float SCALE_A = 0.682921812f;
  static constexpr float SCALE_D = -1.46429647f;
  static constexpr size_t NODE_STATE = 4;

  float sr;
  size_t depth, bands, frame;
  float* nodeState;   // analysis nodes, then synthesis nodes, level by level
  float* inFrame;
  float* outFrame;
  float* coefficientFrame;
  float* levelA;
  float* levelB;
  float* energy;      // mean square of each band's coefficients
  float* gains;
  uint16_t* sources;
  uint16_t* paley;    // the tree node of each band
  size_t position = 0;
  float noise = 0;
  uint32_t rng = 0x9e3779b9u;
  float energyTime = 0.1f;
  float energyCoefficient = 0;
  bool frozenEnergy = false;

  WaveletPacket(float sr, size_t d, size_t f) : sr(sr) {
    depth = clamp(d, (size_t)1, MAX_DEPTH);
    bands = (size_t)1 << depth;
    if(f == 0)
      f = max(bands, DEFAULT_FRAME);
    frame = (f + bands - 1) & ~(bands - 1);
    nodeState = new float[2 * nodeCount() * NODE_STATE];
    inFrame = new float[frame];
    outFrame = new float[frame];
    coefficientFrame = new float[frame];
    levelA = new float[frame];
    levelB = new float[frame];
    energy = new float[bands];
    gains = new float[bands];
    sources = new uint16_t[bands];
    paley = new uint16_t[bands];
    for(size_t b = 0; b < bands; ++b){
      gains[b] = 1;
      paley[b] = (uint16_t)(b ^ (b >> 1));
    }
    unscramble();
    setEnergyTime(energyTime);
    reset();
  }
  WaveletPacket(const WaveletPacket&) = delete;
  WaveletPacket& operator=(const WaveletPacket&) = delete;

  size_t nodeCount() const {
    return bands - 1;
  }

  bool isIdentity() const {
    for(size_t b = 0; b < bands; ++b)
      if(sources[b] != b)
        return false;
    return true;
  }

  static uint32_t xorshift(uint32_t x){
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
  }

  // x[0, 2 len) into the low band a and high band d, len each
  static void split(const float* x, float* a, float* d, size_t len, float* state){
    float o1p = state[0], e1p = state[1], e1pp = state[2], o2p = state[3];
    for(size_t n = 0; n < len; ++n){
      float e = x[2 * n], o = x[2 * n + 1];
      float o1 = o + P1 * e;
      float e1 = e + U1A * o1 + U1B * o1p;
      float o2 = o1p + P2A * e1 + P2B * e1p;
      float e2 = e1pp + U2A * o2 + U2B * o2p;
      float o3 = o2 + P3 * e2;
      a[n] = SCALE_A * e2;
      d[n] = SCALE_D * o3;
      o1p = o1;
      e1pp = e1p;
      e1p = e1;
      o2p = o2;
    }
    state[0] = o1p;
    state[1] = e1p;
    state[2] = e1pp;
    state[3] = o2p;
  }

  // the inverse: a and d, len each, into x[0, 2 len), three pairs late
  static void merge(const float* a, const float* d, float* x, size_t len, float* state){
    float o2p = state[0], o2pp = state[1], e1p = state[2], o1p = state[3];
    for(size_t n = 0; n < len; ++n){
      float e2 = a[n] * (1 / SCALE_A);
      float o3 = d[n] * (1 / SCALE_D);
      float o2 = o3 - P3 * e2;
      float e1 = e2 - U2A * o2 - U2B * o2p;     // e1 two pairs late
      float o1 = o2pp - P2A * e1 - P2B * e1p;   // o1 three pairs late
      float e = e1p - U1A * o1 - U1B * o1p;     // e three pairs late
      float o = o1 - P1 * e;
      x[2 * n] = e;
      x[2 * n + 1] = o;
      o2pp = o2p;
      o2p = o2;
      e1p = e1;
      o1p = o1;
    }
    state[0] = o2p;
    state[1] = o2pp;
    state[2] = e1p;
    state[3] = o1p;
  }
};

#endif // __WaveletPacket_h__
