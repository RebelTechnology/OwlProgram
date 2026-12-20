#ifndef __Mixer_h__
#define __Mixer_h__

#include <stddef.h>
#include "basicmaths.h"
#include "message.h"
#include "AudioBuffer.h"

// the per-frame transforms must inline at -Os (native Release) as at -O3
#define MIXER_INLINE inline __attribute__((always_inline))

/**
 * Gathers the first N channels of input and output as the float* const*
 * block forms take them, once per block rather than a virtual getSamples()
 * per channel per call, and returns the frames to process: the shorter of
 * the two buffers. A buffer of fewer than N channels asserts and returns 0
 * frames, so nothing is processed; channels past N are left untouched.
 * input and output may be the same buffer.
 */
template<size_t N>
inline size_t gatherChannels(AudioBuffer& input, AudioBuffer& output, float** in, float** out){
  ASSERT(input.getChannels() >= (int)N && output.getChannels() >= (int)N, "Too few channels");
  if(input.getChannels() < (int)N || output.getChannels() < (int)N)
    return 0;
  for(size_t i = 0; i < N; ++i){
    in[i] = input.getSamples(i).getData();
    out[i] = output.getSamples(i).getData();
  }
  int a = input.getSize();
  int b = output.getSize();
  int len = min(a, b);
  return len > 0 ? (size_t)len : 0;
}

/**
 * The orthogonal N x N matrix of a Mixer.
 *
 * | Type               | Matrix                                   | Cost per frame (N = 8)     |
 * |--------------------|------------------------------------------|----------------------------|
 * | MIXER_IDENTITY     | I                                        | a copy                     |
 * | MIXER_HADAMARD     | Sylvester Hadamard / sqrt(N), symmetric   | N log2 N adds, N mul (24, 8) |
 * | MIXER_HOUSEHOLDER  | I - (2/N) 1 1^T, symmetric               | 2N adds, 1 mul             |
 * | MIXER_CIRCULANT    | circulant, every DFT bin of unit modulus | N^2 MAC (64)               |
 * | MIXER_DENSE        | any matrix loaded with setDenseMatrix()  | N^2 MAC (64)               |
 *
 * Hadamard spreads every input over every output with equal weight; the
 * Householder reflection keeps 1 - 2/N of each input on its own output, so
 * it mixes less as N grows (at N = 4 it is the Hadamard-like +-1/2 matrix).
 * A circulant matrix commutes with channel rotation: its DFT phases set the
 * mixing. A dense matrix is any N x N matrix, such as one trained for a
 * flat modal excitation (Dal Santo et al. 2023); it is orthogonal only if
 * the one loaded is.
 */
enum MixerType {
  MIXER_IDENTITY,
  MIXER_HADAMARD,
  MIXER_HOUSEHOLDER,
  MIXER_CIRCULANT,
  MIXER_DENSE
};

// The butterflies of one fast Walsh-Hadamard stage of span H, then the next
// stage: a stage per template instance, so that every loop has constant
// bounds and unrolls (a run-time span leaves loops that GCC does not unroll).
template<size_t N, size_t H>
struct MixerHadamardStage {
  static MIXER_INLINE void run(float* x){
    for(size_t i = 0; i < N; i += 2 * H){
      for(size_t j = i; j < i + H; ++j){
        float a = x[j];
        float b = x[j + H];
        x[j] = a + b;
        x[j + H] = a - b;
      }
    }
    MixerHadamardStage<N, 2 * H>::run(x);
  }
};
template<size_t N>
struct MixerHadamardStage<N, N> {
  static MIXER_INLINE void run(float*){}
};

/**
 * Multiplies frames of N channels by an orthogonal matrix, the feedback or
 * diffusion matrix of an FDN or a diffuser. N is a power of two up to 16.
 * Orthogonal means lossless: every frame keeps its energy to float precision.
 *
 * process(in, out) maps one frame (in and out may be the same array);
 * process(inputs, outputs, len) maps len frames held in N channel buffers,
 * for loops whose delays are at least a block long; process(input, output)
 * maps the first N channels of a patch's AudioBuffers (gatherChannels()),
 * through the channel-buffer form. The static hadamard()
 * and householder() transforms need no instance.
 *
 * Memory: 2N floats (the circulant row) and a pointer to the dense matrix,
 * which the Mixer reads but does not own or copy; TVMatrix adds 8 floats
 * per channel pair. All are read every sample, so keep them in fast memory
 * (members of the patch, or created before any long delay line; a dense
 * matrix copied to RAM rather than read from a const table in flash).
 * Host ns per sample for each type and N: Tools/bench/MixerBench.cpp.
 */
template<size_t N>
class Mixer {
  static_assert(N >= 1 && N <= 16 && (N & (N - 1)) == 0, "Mixer: N must be a power of two up to 16");
private:
  MixerType type;
  // the circulant's first row, twice: row i of the matrix is circ[N - i .. 2N - i)
  float circ[2 * N];
  const float* dense = NULL;
public:
  Mixer(MixerType type = MIXER_HADAMARD): type(type) {
    setCirculantPhases(NULL);
  }
  void setType(MixerType value){
    type = value;
  }
  MixerType getType() const {
    return type;
  }
  /**
   * Set the circulant's DFT phases (radians) for bins 1 .. N/2 - 1; bin 0 is
   * +1, bin N/2 is -1 and the upper bins are the conjugates, so the matrix is
   * real and orthogonal whatever the phases. NULL gives the default phases,
   * found by numerical search to minimise the largest entry (0.5, 0.427 and
   * 0.284 at N = 4, 8 and 16, against 1/sqrt(N) for an ideal spread): every
   * input reaches every output. Allocates nothing, but calls cosf N^2/2
   * times: call it at setup, not per block.
   */
  void setCirculantPhases(const float* phases){
    for(size_t n = 0; n < N; ++n){
      float c = 1.0f;
      if(N > 1)
        c += (n & 1) ? 1.0f : -1.0f;
      for(size_t k = 1; k < N / 2; ++k){
        float ph = phases ? phases[k - 1] : defaultPhase(k);
        c += 2.0f * cosf(ph + 2.0f * (float)M_PI * (float)((k * n) % N) / N);
      }
      circ[n] = circ[n + N] = c / N;
    }
  }
  /** The circulant's first row, N values */
  const float* getCirculantRow() const {
    return circ;
  }
  /**
   * Use the N x N row-major matrix `matrix` (y_i = sum_j matrix[i N + j] x_j),
   * and set the type to MIXER_DENSE. The Mixer keeps the pointer, not a
   * copy: the matrix must outlive it, or the next setDenseMatrix(). NULL,
   * the default, maps as the identity.
   */
  void setDenseMatrix(const float* matrix){
    dense = matrix;
    type = MIXER_DENSE;
  }
  const float* getDenseMatrix() const {
    return dense;
  }

  /** In-place fast Walsh-Hadamard transform, scaled by 1/sqrt(N) to be orthogonal */
  static MIXER_INLINE void hadamard(float* x){
    MixerHadamardStage<N, 1>::run(x);
    const float scale = hadamardScale();
    if(N > 1)
      for(size_t i = 0; i < N; ++i)
        x[i] *= scale;
  }
  /** In-place Householder reflection I - (2/N) 1 1^T */
  static MIXER_INLINE void householder(float* x){
    float sum = 0;
    for(size_t i = 0; i < N; ++i)
      sum += x[i];
    sum *= 2.0f / N;
    for(size_t i = 0; i < N; ++i)
      x[i] -= sum;
  }
  /** y = C x for the circulant; y must not alias x */
  MIXER_INLINE void circulant(const float* x, float* y) const {
    for(size_t i = 0; i < N; ++i){
      const float* row = circ + N - i;
#ifdef ARM_CORTEX
      if(N >= 8){
        arm_dot_prod_f32((float*)row, (float*)x, N, y + i);
        continue;
      }
#endif /* ARM_CORTEX */
      float acc = 0;
      for(size_t j = 0; j < N; ++j)
        acc += row[j] * x[j];
      y[i] = acc;
    }
  }

  /** y = M x for the dense matrix M (not NULL); y must not alias x */
  MIXER_INLINE void denseProduct(const float* x, float* y) const {
    for(size_t i = 0; i < N; ++i){
      const float* row = dense + i * N;
#ifdef ARM_CORTEX
      if(N >= 8){
        arm_dot_prod_f32((float*)row, (float*)x, N, y + i);
        continue;
      }
#endif /* ARM_CORTEX */
      float acc = 0;
      for(size_t j = 0; j < N; ++j)
        acc += row[j] * x[j];
      y[i] = acc;
    }
  }

  /** Map one frame of N samples; in and out may be the same array */
  MIXER_INLINE void process(const float* in, float* out) const {
    switch(type){
    case MIXER_DENSE:
      if(dense){
        float x[N];
        for(size_t i = 0; i < N; ++i)
          x[i] = in[i];
        denseProduct(x, out);
        break;
      }
      // no matrix maps as the identity
      [[fallthrough]];
    case MIXER_IDENTITY:
      if(out != in)
        for(size_t i = 0; i < N; ++i)
          out[i] = in[i];
      break;
    case MIXER_HADAMARD:
      if(out != in)
        for(size_t i = 0; i < N; ++i)
          out[i] = in[i];
      hadamard(out);
      break;
    case MIXER_HOUSEHOLDER:
      if(out != in)
        for(size_t i = 0; i < N; ++i)
          out[i] = in[i];
      householder(out);
      break;
    case MIXER_CIRCULANT: {
      float x[N];
      for(size_t i = 0; i < N; ++i)
        x[i] = in[i];
      circulant(x, out);
      break;
    }
    }
  }
  /**
   * Map len frames: inputs[i] and outputs[i] are channel i's buffers.
   * An output buffer may be its own input buffer.
   */
  void process(float* const* inputs, float* const* outputs, size_t len) const {
    float x[N];
    switch(type){
    case MIXER_DENSE:
      if(dense){
        float y[N];
        for(size_t n = 0; n < len; ++n){
          for(size_t i = 0; i < N; ++i)
            x[i] = inputs[i][n];
          denseProduct(x, y);
          for(size_t i = 0; i < N; ++i)
            outputs[i][n] = y[i];
        }
        break;
      }
      // no matrix maps as the identity
      [[fallthrough]];
    case MIXER_IDENTITY:
      for(size_t i = 0; i < N; ++i)
        if(outputs[i] != inputs[i])
          for(size_t n = 0; n < len; ++n)
            outputs[i][n] = inputs[i][n];
      break;
    case MIXER_HADAMARD:
      for(size_t n = 0; n < len; ++n){
        for(size_t i = 0; i < N; ++i)
          x[i] = inputs[i][n];
        hadamard(x);
        for(size_t i = 0; i < N; ++i)
          outputs[i][n] = x[i];
      }
      break;
    case MIXER_HOUSEHOLDER:
      for(size_t n = 0; n < len; ++n){
        for(size_t i = 0; i < N; ++i)
          x[i] = inputs[i][n];
        householder(x);
        for(size_t i = 0; i < N; ++i)
          outputs[i][n] = x[i];
      }
      break;
    case MIXER_CIRCULANT: {
      float y[N];
      for(size_t n = 0; n < len; ++n){
        for(size_t i = 0; i < N; ++i)
          x[i] = inputs[i][n];
        circulant(x, y);
        for(size_t i = 0; i < N; ++i)
          outputs[i][n] = y[i];
      }
      break;
    }
    }
  }
  /** Map the first N channels of input into output (gatherChannels()); output may be input */
  void process(AudioBuffer& input, AudioBuffer& output) const {
    float* in[N];
    float* out[N];
    size_t len = gatherChannels<N>(input, output, in, out);
    if(len)
      process(in, out, len);
  }

  static constexpr float hadamardScale(){
    return N == 1 ? 1.0f : N == 2 ? 0.70710678118654752f : N == 4 ? 0.5f
      : N == 8 ? 0.35355339059327376f : 0.25f;
  }
  static Mixer<N>* create(MixerType type = MIXER_HADAMARD){
    return new Mixer<N>(type);
  }
  static void destroy(Mixer<N>* obj){
    delete obj;
  }
private:
  static float defaultPhase(size_t k){
    static const float P8[] = {3.14159265f, 0.78539816f, 1.57079633f};
    static const float P16[] = {-3.010809f, 1.560838f, -2.848205f, 3.063165f, 2.733940f, -0.076829f, 0.921871f};
    return N == 8 ? P8[k - 1] : N == 16 ? P16[k - 1] : 0.0f;
  }
};

/**
 * A time-varying orthogonal matrix (Schlecht and Habets 2015): it gives an FDN
 * "spin", broadening its modes without modulating any delay, and stays
 * lossless at every sample, so any loop gain below 1 keeps the loop stable.
 *
 *   A(n) = A0 H D(n) H
 *
 * A0 is a Mixer of any type (Hadamard by default), H the orthogonal Hadamard
 * matrix and D(n) N/2 plane rotations of channel pairs (2k, 2k + 1) by angles
 * theta_k(n): the real form of the paper's A0 U Lambda^Phi(n) U^H, with the
 * eigenbasis U = H. With depth 0, A(n) = A0. With A0 = Hadamard the two
 * Hadamards cancel and A(n) = D(n) H.
 *
 * Each theta_k is a triangle wave between -depth and +depth at rate f_k,
 * starting at 0 and rising. The rates are spread evenly over
 * rate (1 - spread) .. rate (1 + spread) across the pairs, so the pairs
 * drift apart ("asynchronous" modulation, which avoids beating; the paper
 * uses a spread of 0.5).
 *
 * The angles are updated every UPDATE samples: theta moves linearly within an
 * update, its cosine and sine rotated per sample by a fixed step and set
 * exactly from cosf/sinf at the start of the next. Rate and depth changes
 * take effect at the next update and are ramped over it. A triangle's peak
 * falls inside an update, where the linear path cuts it by at most
 * 2 depth rate UPDATE / fs.
 *
 * The matrix modulates the amplitude of every feedback path: a sine gains
 * sidebands at the rates on every pass. Modulate only above about 400 Hz, at
 * 0.1 to 4 Hz: split the loop with a crossover and pass the low band through
 * a static Mixer.
 */
template<size_t N>
class TVMatrix {
  static_assert(N >= 2 && N <= 16 && (N & (N - 1)) == 0, "TVMatrix: N must be a power of two from 2 to 16");
public:
  static constexpr size_t PAIRS = N / 2;
  static constexpr int UPDATE = 32;
private:
  Mixer<N> base;
  float sr;
  float rate, spread, depth;
  float phase[PAIRS];   // triangle phase in [0, 1) at the end of the current update
  float incr[PAIRS];    // phase increment per sample
  float theta[PAIRS];   // angle at the start of the current update
  float dtheta[PAIRS];  // angle step per sample in the current update
  float c[PAIRS], s[PAIRS];   // cos, sin of the current angle
  float cd[PAIRS], sd[PAIRS]; // cos, sin of dtheta
  int count;

  static float triangle(float p){
    return p < 0.25f ? 4.0f * p : p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f;
  }
  void updateRates(){
    for(size_t k = 0; k < PAIRS; ++k){
      float f = rate;
      if(PAIRS > 1)
        f *= 1.0f + spread * (2.0f * k / (PAIRS - 1) - 1.0f);
      incr[k] = max(f, 0.0f) / sr;
    }
  }
  // start an update: the angles UPDATE samples from now, and the per-sample steps there
  void update(){
    for(size_t k = 0; k < PAIRS; ++k){
      float p = phase[k] + incr[k] * UPDATE;
      p -= floorf(p);
      phase[k] = p;
      float target = depth * triangle(p);
      float th = theta[k] + dtheta[k] * UPDATE; // where the last update ended
      theta[k] = th;
      c[k] = cosf(th);
      s[k] = sinf(th);
      float step = (target - th) * (1.0f / UPDATE);
      dtheta[k] = step;
      cd[k] = cosf(step);
      sd[k] = sinf(step);
    }
    count = UPDATE;
  }
  MIXER_INLINE void advance(){
    for(size_t k = 0; k < PAIRS; ++k){
      float ck = c[k] * cd[k] - s[k] * sd[k];
      s[k] = s[k] * cd[k] + c[k] * sd[k];
      c[k] = ck;
    }
    if(--count == 0)
      update();
  }
public:
  TVMatrix(float sr = 48000, MixerType type = MIXER_HADAMARD)
    : base(type), sr(sr), rate(0), spread(0.5f), depth(0) {
    reset();
  }
  /** Restart the triangles at angle 0, where A(n) = A0 */
  void reset(){
    for(size_t k = 0; k < PAIRS; ++k){
      phase[k] = 0;
      theta[k] = 0;
      dtheta[k] = 0;
    }
    updateRates();
    update();
  }
  void setSampleRate(float value){
    sr = value;
    updateRates();
  }
  float getSampleRate() const {
    return sr;
  }
  /** The central rotation rate in Hz, the triangles' frequency */
  void setRate(float hz){
    rate = hz;
    updateRates();
  }
  float getRate() const {
    return rate;
  }
  /** Rates spread over rate (1 +- spread), 0 (synchronous) to 1 */
  void setSpread(float value){
    spread = min(max(value, 0.0f), 1.0f);
    updateRates();
  }
  float getSpread() const {
    return spread;
  }
  /** Peak rotation angle in radians, 0 to pi */
  void setDepth(float radians){
    depth = min(max(radians, 0.0f), (float)M_PI);
  }
  float getDepth() const {
    return depth;
  }
  /** The triangle rate of pair k in Hz */
  float getPairRate(size_t k) const {
    return incr[k] * sr;
  }
  /** The current rotation angle of pair k in radians */
  float getAngle(size_t k) const {
    return atan2f(s[k], c[k]);
  }
  void setType(MixerType type){
    base.setType(type);
  }
  MixerType getType() const {
    return base.getType();
  }
  Mixer<N>& getBase(){
    return base;
  }

  /** y = A(n) x at the current sample, without advancing; out may be in */
  MIXER_INLINE void apply(const float* in, float* out) const {
    float x[N];
    for(size_t i = 0; i < N; ++i)
      x[i] = in[i];
    Mixer<N>::hadamard(x);
    for(size_t k = 0; k < PAIRS; ++k){
      float a = x[2 * k];
      float b = x[2 * k + 1];
      x[2 * k] = c[k] * a - s[k] * b;
      x[2 * k + 1] = s[k] * a + c[k] * b;
    }
    if(base.getType() == MIXER_HADAMARD){
      for(size_t i = 0; i < N; ++i)
        out[i] = x[i];
      return;
    }
    // A0 H D H x: x holds D H x
    Mixer<N>::hadamard(x);
    base.process(x, out);
  }
  /** Map one frame and advance A(n) by one sample; out may be in */
  MIXER_INLINE void process(const float* in, float* out){
    apply(in, out);
    advance();
  }
  /** Map len frames held in N channel buffers, A(n) advancing per frame */
  void process(float* const* inputs, float* const* outputs, size_t len){
    float x[N];
    for(size_t n = 0; n < len; ++n){
      for(size_t i = 0; i < N; ++i)
        x[i] = inputs[i][n];
      apply(x, x);
      for(size_t i = 0; i < N; ++i)
        outputs[i][n] = x[i];
      advance();
    }
  }
  /**
   * Map the first N channels of input into output (gatherChannels()),
   * A(n) advancing per frame; output may be input
   */
  void process(AudioBuffer& input, AudioBuffer& output){
    float* in[N];
    float* out[N];
    size_t len = gatherChannels<N>(input, output, in, out);
    if(len)
      process(in, out, len);
  }
  /** Advance A(n) by len samples without mapping anything */
  void skip(size_t len){
    while(len--)
      advance();
  }

  static TVMatrix<N>* create(float sr, MixerType type = MIXER_HADAMARD){
    return new TVMatrix<N>(sr, type);
  }
  static void destroy(TVMatrix<N>* obj){
    delete obj;
  }
};

#endif /* __Mixer_h__ */
