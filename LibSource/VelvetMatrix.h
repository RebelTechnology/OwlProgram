#ifndef __VelvetMatrix_h__
#define __VelvetMatrix_h__

#include <stdint.h>
#include <string.h>
#include "basicmaths.h"
#include "Mixer.h"
#include "RandomLFO.h"

/**
 * A velvet feedback matrix (Schlecht & Habets 2020, "Scattering in feedback
 * delay networks"): a paraunitary FIR matrix of M channels, the cascade of K
 * stages
 *
 *   V(z) = H D_K(z) ... H D_1(z),   D_k(z) = diag(z^-d_k[0], ..., z^-d_k[M-1])
 *
 * each stage delaying every channel by a few samples, then mixing them with
 * the orthonormal Hadamard H. Delays and orthogonal matrices are
 * paraunitary, and so is any product of them: placed after an FDN's
 * orthogonal matrix U, the feedback matrix V(z) U keeps a lossless loop
 * lossless, the energy held in the stage delays as well as in the lines.
 *
 * The stage delays (Schlecht's VFM) put each entry's M^K pulses, all of
 * magnitude M^(-K/2) times U's, one in each cell of a grid of spacing
 * s = 1 / density samples: stage k (1-based) delays channel c by
 * s M^(k-1) p_k(c) plus a jitter in [0, s / K), p_k a seeded permutation of
 * 0 .. M-1, so a path through channels c_1 .. c_K has the delay
 * s sum_k M^(k-1) p_k(c_k), a mixed-radix count over the M^K cells, and the
 * jitters spread the pulses within their cells as velvet noise. An echo
 * passing the matrix comes out as a velvet burst of M^K pulses over
 * getSpread() samples, so the echo density grows by M^K per pass where a
 * scalar matrix gives M: the mixing time shortens accordingly (Schlecht:
 * about ten times at M = 4, K = 2 against a scalar 16-line FDN).
 *
 * The matrix adds getMeanDelay() samples to every loop on average (the
 * mean over the paths; the sum of each stage's mean delay): an FDN designs
 * its attenuation filters for its delays plus that, a lumped design, whose
 * T60 error grows with the spread (Schlecht: under 2% at K = 1 and 8% at
 * K = 2 for 480 samples of spread on 1000-5000 sample lines).
 *
 * Processing is in place on M channel buffers of len <= CHUNK frames, and
 * any delay works whatever len (each stage writes the chunk, then reads it
 * back). Each stage costs M log2 M adds, M multiplies and a write and a
 * read per channel with a non-zero delay, per frame: the writes and reads
 * as block copies (two at most each, where the chunk wraps the ring), the
 * Hadamard's butterflies across the channel buffers, two stages a pass.
 * Memory: per stage and
 * channel, the next power of two above its delay plus CHUNK floats, one
 * allocation (create(); nothing is allocated after it). Host cycles per
 * sample: Tools/bench/FDNBench.cpp, the velvet rows.
 */
template<size_t M>
class VelvetMatrix {
  static_assert(M >= 2 && M <= 16 && (M & (M - 1)) == 0, "VelvetMatrix: M must be a power of two from 2 to 16");
public:
  static constexpr size_t MAX_STAGES = 3;
  static constexpr size_t CHUNK = 32;
  /**
   * Pulses per sample. In a hall FDN (T60 3 s to 0.5 s) at K = 2 it keeps the T60
   * error and the colour at N = 4 and 8 below those of Schlecht's example
   * 1 / 30, whose spread is 3.75 times as long, and mixes N = 8 sooner
   */
  static constexpr float DEFAULT_DENSITY = 1.0f / 8;

private:
  size_t stages = 0;
  float density = DEFAULT_DENSITY;
  uint32_t seed = 0;
  int delays[MAX_STAGES][M];
  float* rings[MAX_STAGES][M];
  size_t masks[MAX_STAGES][M];
  size_t write = 0;
  float meanDelay = 0;
  int spread = 0;
  float* memory = NULL;

  // len samples between a and the ring r from index at, in at most two runs: to the end, then from 0
  static inline void ringCopy(float* r, size_t mask, size_t at, float* a, size_t len, bool toRing){
    const size_t first = min(len, mask + 1 - at);
    if(toRing){
      memcpy(r + at, a, first * sizeof(float));
      memcpy(r, a + first, (len - first) * sizeof(float));
    }else{
      memcpy(a, r + at, first * sizeof(float));
      memcpy(a + first, r, (len - first) * sizeof(float));
    }
  }

  // The Hadamard's butterfly stages of span H .. M / 2 over the channel
  // buffers, across the chunk: two stages a pass (spans H and 2H, four
  // buffers at a time) while two remain, since every pass loads and stores
  // each buffer once, the last stage scaling. The same operations per frame,
  // in the same order, as Mixer<M>::hadamard()
  template<size_t H>
  static inline __attribute__((always_inline)) void butterflies(float* const* x, size_t len){
    const float scale = Mixer<M>::hadamardScale();
    if constexpr(4 * H <= M){
      constexpr bool last = 4 * H == M;
      for(size_t i = 0; i < M; i += 4 * H)
        for(size_t j = i; j < i + H; ++j){
          float* __restrict p0 = x[j];
          float* __restrict p1 = x[j + H];
          float* __restrict p2 = x[j + 2 * H];
          float* __restrict p3 = x[j + 3 * H];
          for(size_t n = 0; n < len; ++n){
            const float a = p0[n] + p1[n];
            const float b = p0[n] - p1[n];
            const float c = p2[n] + p3[n];
            const float d = p2[n] - p3[n];
            if(last){
              p0[n] = (a + c) * scale;
              p1[n] = (b + d) * scale;
              p2[n] = (a - c) * scale;
              p3[n] = (b - d) * scale;
            }else{
              p0[n] = a + c;
              p1[n] = b + d;
              p2[n] = a - c;
              p3[n] = b - d;
            }
          }
        }
      if constexpr(!last)
        butterflies<4 * H>(x, len);
    }else{
      for(size_t i = 0; i < M; i += 2 * H)
        for(size_t j = i; j < i + H; ++j){
          float* __restrict p = x[j];
          float* __restrict q = x[j + H];
          for(size_t n = 0; n < len; ++n){
            const float a = p[n];
            const float b = q[n];
            p[n] = (a + b) * scale;
            q[n] = (a - b) * scale;
          }
        }
    }
  }

  static size_t ringSize(int delay){
    size_t n = 1;
    while(n < (size_t)delay + CHUNK)
      n <<= 1;
    return n;
  }

  VelvetMatrix(size_t count, float d, uint32_t s): stages(count), density(d), seed(s) {
    const float cell = 1.0f / density;
    RandomSource rng(seed);
    float scale = cell;
    meanDelay = 0;
    spread = 0;
    for(size_t k = 0; k < stages; ++k){
      int p[M];
      for(size_t c = 0; c < M; ++c)
        p[c] = (int)c;
      for(size_t c = M - 1; c > 0; --c){
        const size_t j = rng.next() % (c + 1);
        const int t = p[c];
        p[c] = p[j];
        p[j] = t;
      }
      int top = 0;
      float sum = 0;
      for(size_t c = 0; c < M; ++c){
        const float jitter = rng.nextFloat() * cell / (float)stages;
        delays[k][c] = (int)(scale * (float)p[c] + jitter);
        top = max(top, delays[k][c]);
        sum += (float)delays[k][c];
      }
      meanDelay += sum / (float)M;
      spread += top;
      scale *= (float)M;
    }
  }

public:
  size_t getStages() const {
    return stages;
  }
  /** Pulses per sample of each entry's sequence */
  float getDensity() const {
    return density;
  }
  uint32_t getSeed() const {
    return seed;
  }
  /** Stage k's (0-based) delay of channel c, in samples */
  int getDelay(size_t k, size_t c) const {
    return delays[k][c];
  }
  /** The mean delay over the matrix's paths, in samples */
  float getMeanDelay() const {
    return meanDelay;
  }
  /** The longest path's delay, in samples: the span of every entry's pulses */
  int getSpread() const {
    return spread;
  }

  /** Silence the stage delays */
  void clear(){
    for(size_t k = 0; k < stages; ++k)
      for(size_t c = 0; c < M; ++c)
        if(delays[k][c] > 0)
          memset(rings[k][c], 0, (masks[k][c] + 1) * sizeof(float));
  }

  /** Map len <= CHUNK frames in place: x[c] is channel c's buffer */
  void process(float* const* x, size_t len){
    for(size_t k = 0; k < stages; ++k){
      for(size_t c = 0; c < M; ++c){
        const int d = delays[k][c];
        if(d == 0)
          continue;
        float* r = rings[k][c];
        const size_t mask = masks[k][c];
        // the ring holds d + CHUNK samples or more, so the chunk written
        // never overwrites the d before it, which the read takes first
        ringCopy(r, mask, write & mask, x[c], len, true);
        ringCopy(r, mask, (write - (size_t)d) & mask, x[c], len, false);
      }
      butterflies<1>(x, len);
    }
    write += len;
  }

  /** The energy held in the stage delays: the samples still to be read (for tests) */
  double getStoredEnergy() const {
    double e = 0;
    for(size_t k = 0; k < stages; ++k)
      for(size_t c = 0; c < M; ++c)
        for(int j = 1; j <= delays[k][c]; ++j){
          const double v = rings[k][c][(write - (size_t)j) & masks[k][c]];
          e += v * v;
        }
    return e;
  }

  /**
   * K stages (1 .. MAX_STAGES), density pulses per sample (in (0, 1]; each
   * entry spans about M^K / density samples), the permutations and jitters
   * drawn from seed
   */
  static VelvetMatrix<M>* create(size_t stages, float density = DEFAULT_DENSITY, uint32_t seed = 0){
    stages = max((size_t)1, min(stages, MAX_STAGES));
    density = max(1e-3f, min(density, 1.0f));
    VelvetMatrix<M>* obj = new VelvetMatrix<M>(stages, density, seed);
    size_t total = 0;
    for(size_t k = 0; k < stages; ++k)
      for(size_t c = 0; c < M; ++c)
        if(obj->delays[k][c] > 0)
          total += ringSize(obj->delays[k][c]);
    obj->memory = total ? new float[total] : NULL;
    float* p = obj->memory;
    for(size_t k = 0; k < stages; ++k)
      for(size_t c = 0; c < M; ++c){
        const size_t n = obj->delays[k][c] > 0 ? ringSize(obj->delays[k][c]) : 0;
        obj->rings[k][c] = p;
        obj->masks[k][c] = n ? n - 1 : 0;
        p += n;
      }
    obj->clear();
    return obj;
  }
  static void destroy(VelvetMatrix<M>* obj){
    delete[] obj->memory;
    delete obj;
  }
};

#endif // __VelvetMatrix_h__
