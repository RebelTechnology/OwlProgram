#ifndef __Diffuser_h__
#define __Diffuser_h__

#include <stdint.h>
#include "DelayLine.h"
#include "Mixer.h"
#include "RandomLFO.h"

// the per-frame mixing must inline at -Os (native Release) as at -O3
#define DIFFUSER_INLINE inline __attribute__((always_inline))

/**
 * One step of Luff's multichannel diffuser (Signalsmith Audio 2021, "Let's
 * write a reverb"): N channels, each delayed by its own integer delay, then
 * shuffled, polarity-flipped and mixed by the orthogonal Hadamard matrix.
 *
 *   y = H S P D(z) x      D: delays, P: permutation, S: signs, H: Hadamard
 *
 * Every factor is lossless, so a stage keeps energy: the energy of the N
 * outputs' impulse responses equals the input's, to float rounding. A stage
 * of length L draws channel i's delay from [L i / N, L (i + 1) / N), so the
 * delays spread evenly over the length; each stage multiplies the number of
 * echoes by up to N.
 *
 * The delays, permutation and signs come from a seed: the same seed gives
 * the same stage. setLength() rescales the delays drawn at create(), at
 * once (it clicks on a running signal: change it at setup or while muted).
 *
 * Memory: N DelayLines of length + CHUNK + 1 samples, each rounded up to a
 * power of two; nothing is allocated while processing.
 */
template<size_t N>
class DiffuserStage {
  static_assert(N >= 2 && N <= 16 && (N & (N - 1)) == 0, "DiffuserStage: N must be a power of two from 2 to 16");
public:
  /** Block process() works on chunks of at most CHUNK frames */
  static constexpr size_t CHUNK = 32;
private:
  DelayLine<DELAY_INTEGER>* lines[N];
  float place[N];   // channel i's delay sits at (i + place[i]) / N of the length
  int32_t delays[N];
  uint8_t perm[N];  // output channel i takes the delayed channel perm[i]
  float sign[N];
  float length;
  float maxLength;

  DiffuserStage(float maxLength, uint32_t seed): length(0), maxLength(maxLength) {
    RandomSource rng(seed);
    for(size_t i = 0; i < N; ++i){
      lines[i] = DelayLine<DELAY_INTEGER>::create((size_t)ceilf(maxLength) + CHUNK + 1);
      place[i] = rng.nextFloat();
      perm[i] = (uint8_t)i;
    }
    // Fisher-Yates
    for(size_t i = N - 1; i > 0; --i){
      size_t j = rng.next() % (i + 1);
      uint8_t t = perm[i];
      perm[i] = perm[j];
      perm[j] = t;
    }
    for(size_t i = 0; i < N; ++i)
      sign[i] = (rng.next() & 0x100) ? -1.0f : 1.0f;
    setLength(maxLength);
  }

public:
  /** Rescale the delays to a stage of length samples, up to the length given to create() */
  void setLength(float samples){
    length = min(max(samples, 0.0f), maxLength);
    for(size_t i = 0; i < N; ++i)
      delays[i] = (int32_t)(length * (i + place[i]) / N);
  }
  float getLength() const {
    return length;
  }
  float getMaxLength() const {
    return maxLength;
  }
  /** Channel i's delay in samples, before the shuffle */
  int32_t getDelay(size_t i) const {
    return delays[i];
  }
  /** The input channel whose delayed signal output channel i mixes from, before the Hadamard */
  size_t getPermutation(size_t i) const {
    return perm[i];
  }
  float getSign(size_t i) const {
    return sign[i];
  }

  void clear(){
    for(size_t i = 0; i < N; ++i)
      lines[i]->clear();
  }

  /** One frame of N samples, in place */
  DIFFUSER_INLINE void process(float* frame){
    float d[N];
    for(size_t i = 0; i < N; ++i){
      lines[i]->write(frame[i]);
      d[i] = lines[i]->read(DelayTime(delays[i], 0.0f));
    }
    for(size_t i = 0; i < N; ++i)
      frame[i] = sign[i] * d[perm[i]];
    Mixer<N>::hadamard(frame);
  }

  /** len frames held in N channel buffers, in place */
  void process(float* const* ch, size_t len){
    for(size_t start = 0; start < len; start += CHUNK){
      size_t n = min(len - start, CHUNK);
      for(size_t i = 0; i < N; ++i)
        lines[i]->process(ch[i] + start, ch[i] + start, n, DelayTime(delays[i], 0.0f));
      float x[N];
      for(size_t k = start; k < start + n; ++k){
        for(size_t i = 0; i < N; ++i)
          x[i] = sign[i] * ch[perm[i]][k];
        Mixer<N>::hadamard(x);
        for(size_t i = 0; i < N; ++i)
          ch[i][k] = x[i];
      }
    }
  }
  /** The first N channels of buffer, in place (gatherChannels()) */
  void process(AudioBuffer& buffer){
    float* ch[N];
    size_t len = gatherChannels<N>(buffer, buffer, ch, ch);
    if(len)
      process(ch, len);
  }

  static DiffuserStage<N>* create(float maxLength, uint32_t seed){
    return new DiffuserStage<N>(maxLength, seed);
  }
  static void destroy(DiffuserStage<N>* obj){
    for(size_t i = 0; i < N; ++i)
      DelayLine<DELAY_INTEGER>::destroy(obj->lines[i]);
    delete obj;
  }
};

/**
 * Luff's cascaded diffuser: up to MAX_STAGES DiffuserStages in series, of
 * lengths L, L r, L r^2, ... (Luff's reference: N = 8, four stages of 20, 40,
 * 80 and 160 ms). The cascade is lossless, as each stage is, and echo
 * density grows by up to N per stage: after k stages an impulse on one
 * channel has up to N^k echoes over the N outputs, all within the sum of
 * the stage lengths. Diffusion only, no decay: put it before a feedback
 * loop (an FDN's input) or use it as an early-reflection smear.
 *
 * setStages() runs fewer stages than were created, without reallocating
 * (the skipped stages keep stale state: clear() before using them again).
 * setLength() rescales every stage within its created length.
 *
 * Memory: each stage's lines (DiffuserStage); create short diffusers before
 * long delay lines so their lines land in fast memory. N = 8 with Luff's
 * lengths at 48 kHz takes 8 x (1024 + 2048 + 4096 + 8192) floats, 480 kB:
 * SDRAM on OWL2 and OWL3.
 * Host ns and cycles per sample: Tools/bench/DiffuserBench.cpp.
 */
template<size_t N>
class Diffuser {
public:
  static constexpr size_t MAX_STAGES = 8;
private:
  DiffuserStage<N>* stages[MAX_STAGES];
  size_t count;
  size_t active;
  float ratio;

  Diffuser(size_t count, float firstLength, float ratio, uint32_t seed): count(count), active(count), ratio(ratio) {
    float len = firstLength;
    for(size_t s = 0; s < count; ++s){
      stages[s] = DiffuserStage<N>::create(len, seed + 0x9e3779b9u * (uint32_t)s);
      len *= ratio;
    }
  }

public:
  /** Stages created */
  size_t getMaxStages() const {
    return count;
  }
  /** Stages processed, up to getMaxStages() */
  void setStages(size_t value){
    active = min(value, count);
  }
  size_t getStages() const {
    return active;
  }
  DiffuserStage<N>* getStage(size_t s){
    return stages[s];
  }
  /** Set the first stage's length; stage s gets firstLength ratio^s, each within its created length */
  void setLength(float firstLength){
    float len = firstLength;
    for(size_t s = 0; s < count; ++s){
      stages[s]->setLength(len);
      len *= ratio;
    }
  }
  /** The longest an impulse is spread over: the sum of the active stages' longest delays */
  int32_t getSpread() const {
    int32_t total = 0;
    for(size_t s = 0; s < active; ++s){
      int32_t longest = 0;
      for(size_t i = 0; i < N; ++i)
        longest = max(longest, stages[s]->getDelay(i));
      total += longest;
    }
    return total;
  }
  void clear(){
    for(size_t s = 0; s < count; ++s)
      stages[s]->clear();
  }

  /** One frame of N samples; out may be in */
  DIFFUSER_INLINE void process(const float* in, float* out){
    if(out != in)
      for(size_t i = 0; i < N; ++i)
        out[i] = in[i];
    for(size_t s = 0; s < active; ++s)
      stages[s]->process(out);
  }

  /** len frames: inputs[i] and outputs[i] are channel i's buffers; an output may be its input */
  void process(float* const* inputs, float* const* outputs, size_t len){
    for(size_t i = 0; i < N; ++i)
      if(outputs[i] != inputs[i])
        for(size_t n = 0; n < len; ++n)
          outputs[i][n] = inputs[i][n];
    for(size_t s = 0; s < active; ++s)
      stages[s]->process(outputs, len);
  }
  /** The first N channels of input into output (gatherChannels()); output may be input */
  void process(AudioBuffer& input, AudioBuffer& output){
    float* in[N];
    float* out[N];
    size_t len = gatherChannels<N>(input, output, in, out);
    if(len)
      process(in, out, len);
  }

  /**
   * stages stages (up to MAX_STAGES), the first firstLength samples long,
   * each next one ratio times longer; seed picks the delays, shuffles and
   * signs.
   */
  static Diffuser<N>* create(size_t stages, float firstLength, float ratio = 2.0f, uint32_t seed = 1){
    return new Diffuser<N>(min(stages, MAX_STAGES), firstLength, ratio, seed);
  }
  static void destroy(Diffuser<N>* obj){
    for(size_t s = 0; s < obj->count; ++s)
      DiffuserStage<N>::destroy(obj->stages[s]);
    delete obj;
  }
};

/**
 * An allpass feedback delay network: the multichannel Schroeder allpass,
 * Allpass.h's single-delay form with the loop L(z) = A D(z), A an orthogonal
 * Mixer and D(z) N delays of m_i samples:
 *
 *   u = A D(z) v      v = x + g u      y = u - g v
 *   H(z) = (L(z) - g I) (I - g L(z))^-1
 *
 * L is paraunitary (lossless), so H is too, for any |g| < 1, any delays and
 * any orthogonal A (Schlecht 2021, "Allpass feedback delay networks"; the
 * uniallpass case with a scalar feedforward gain). Paraunitary means the
 * N outputs together keep the input's energy at every frequency: the
 * impulse response from each input has unit energy summed over the
 * outputs, and the responses from different inputs are orthogonal at
 * every lag. Each output on its own is not allpass.
 *
 * Unlike the feedforward Diffuser, the echoes keep coming: density grows
 * without bound while the response decays by g per pass round the loop.
 * create() picks prime delays (so they are coprime, after Schlecht and
 * Habets 2017), spread geometrically between the shortest and longest.
 *
 * Block processing reads a chunk of delayed samples before writing, so
 * chunks are at most the shortest delay and at most CHUNK frames; a
 * shortest delay of CHUNK or more runs whole chunks.
 *
 * Memory: N DelayLines of the longest delay + 2, rounded up to a power of
 * two, and the Mixer's 2N floats; chunk buffers are on the stack
 * (N x CHUNK floats).
 */
template<size_t N>
class AllpassFDN {
  static_assert(N >= 2 && N <= 16 && (N & (N - 1)) == 0, "AllpassFDN: N must be a power of two from 2 to 16");
public:
  static constexpr size_t CHUNK = 32;
private:
  DelayLine<DELAY_INTEGER>* lines[N];
  int32_t delays[N];
  int32_t shortest;
  int32_t maxDelay;
  Mixer<N> mixer;
  float gain;

  AllpassFDN(int32_t maxDelay, MixerType type, float gain): maxDelay(maxDelay), mixer(type), gain(gain) {
    for(size_t i = 0; i < N; ++i){
      lines[i] = DelayLine<DELAY_INTEGER>::create((size_t)maxDelay + 2);
      delays[i] = maxDelay;
    }
    shortest = maxDelay;
  }

  static bool isPrime(int32_t n){
    if(n < 2)
      return false;
    for(int32_t d = 2; d * d <= n; ++d)
      if(n % d == 0)
        return false;
    return true;
  }

public:
  /** Set the delays (samples, each clamped to 1 .. the longest given to create()) */
  void setDelays(const int32_t* samples){
    shortest = maxDelay;
    for(size_t i = 0; i < N; ++i){
      delays[i] = min(max(samples[i], (int32_t)1), maxDelay);
      shortest = min(shortest, delays[i]);
    }
  }
  /**
   * Prime delays spread geometrically from shortestDelay to longestDelay
   * (within 1 .. the longest given to create()), each the next prime not
   * already taken: setup only (trial division).
   */
  void setDelays(float shortestDelay, float longestDelay){
    int32_t d[N];
    float lo = max(shortestDelay, 2.0f);
    float hi = max(longestDelay, lo);
    for(size_t i = 0; i < N; ++i){
      float t = (float)i / (N - 1);
      int32_t p = (int32_t)(lo * powf(hi / lo, t));
      while(!isPrime(p) || (i > 0 && p <= d[i - 1]))
        p++;
      d[i] = p;
    }
    setDelays(d);
  }
  int32_t getDelay(size_t i) const {
    return delays[i];
  }
  /** |g| < 1; g = 0 is the delays and matrix alone (lossless, no feedback) */
  void setGain(float g){
    gain = g;
  }
  float getGain() const {
    return gain;
  }
  void setType(MixerType type){
    mixer.setType(type);
  }
  Mixer<N>& getMixer(){
    return mixer;
  }
  void clear(){
    for(size_t i = 0; i < N; ++i)
      lines[i]->clear();
  }

  /** One frame of N samples; out may be in */
  DIFFUSER_INLINE void process(const float* in, float* out){
    float u[N];
    for(size_t i = 0; i < N; ++i)
      u[i] = lines[i]->read(DelayTime(delays[i] - 1, 0.0f));
    mixer.process(u, u);
    const float g = gain;
    for(size_t i = 0; i < N; ++i){
      float v = in[i] + g * u[i];
      lines[i]->write(v);
      out[i] = u[i] - g * v;
    }
  }

  /** len frames: inputs[i] and outputs[i] are channel i's buffers; an output may be its input */
  void process(float* const* inputs, float* const* outputs, size_t len){
    float u[N][CHUNK];
    float* up[N];
    for(size_t i = 0; i < N; ++i)
      up[i] = u[i];
    const size_t step = min((size_t)shortest, CHUNK);
    const float g = gain;
    for(size_t start = 0; start < len; start += step){
      size_t n = min(len - start, step);
      for(size_t i = 0; i < N; ++i)
        lines[i]->read(u[i], n, DelayTime(delays[i] - (int32_t)n, 0.0f));
      mixer.process(up, up, n);
      for(size_t i = 0; i < N; ++i){
        const float* x = inputs[i] + start;
        float* y = outputs[i] + start;
        float* ui = u[i];
        for(size_t k = 0; k < n; ++k){
          float v = x[k] + g * ui[k];
          y[k] = ui[k] - g * v;
          ui[k] = v;
        }
        lines[i]->write(ui, n);
      }
    }
  }
  /** The first N channels of input into output (gatherChannels()); output may be input */
  void process(AudioBuffer& input, AudioBuffer& output){
    float* in[N];
    float* out[N];
    size_t len = gatherChannels<N>(input, output, in, out);
    if(len)
      process(in, out, len);
  }

  /**
   * Delays up to longestDelay samples, set by setDelays(shortestDelay,
   * longestDelay); feedforward gain g; feedback matrix of the given type.
   */
  static AllpassFDN<N>* create(float shortestDelay, float longestDelay, float g = 0.6f,
                               MixerType type = MIXER_HADAMARD){
    int32_t longest = (int32_t)ceilf(max(longestDelay, (float)(2 * N)));
    // room for setDelays() to step past the longest to a prime
    AllpassFDN<N>* obj = new AllpassFDN<N>(longest + longest / 4 + 64, type, g);
    obj->setDelays(shortestDelay, longestDelay);
    return obj;
  }
  static void destroy(AllpassFDN<N>* obj){
    for(size_t i = 0; i < N; ++i)
      DelayLine<DELAY_INTEGER>::destroy(obj->lines[i]);
    delete obj;
  }
};

#endif // __Diffuser_h__
