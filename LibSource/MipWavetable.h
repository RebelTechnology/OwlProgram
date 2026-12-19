#ifndef __MipWavetable_h__
#define __MipWavetable_h__

#include <string.h>
#include "basicmaths.h"
#include "FloatArray.h"
#include "Oscillator.h"

/**
 * Mip-mapped wavetable oscillator: a bank of single-cycle frames, each kept
 * as one band-limited table per octave, scanned with interpolation between
 * frames and crossfaded between mip levels.
 *
 * Tables. A source frame of S samples (a power of two, up to the source
 * length given to create()) is analysed by FFT; its DC and Nyquist bins are
 * dropped. Level j keeps harmonics 1 to K_j = (S_max / 2) >> j, so there are
 * log2(S_max / 2) + 1 levels: 11 for 2048-sample sources, 8 for WaveEdit's
 * 256 (the KB's per-octave mips, owl-fx-kb 11 §4). Level j's table holds
 * L_j = 16 K_j samples, at least 256 and at most the table length given to
 * create(), and is synthesised by inverse FFT with each harmonic k divided by
 * sinc^2(k / L_j), the response of the linear interpolation that reads it,
 * so the harmonics play at their source amplitude. Sixteen samples per
 * highest harmonic keep the interpolation's images (at L_j +- k) 60 dB or
 * more under the signal; at the lowest levels, where the table length caps
 * L_j, the ratio drops (to 2 at level 0 of a 2048-sample source in a
 * 2048-sample table, 4 with the default 4096), for notes below about 50 Hz.
 * A frame of 2048-sample sources with 4096-sample tables takes 67 kB, of
 * 256-sample sources 19 kB: large banks land in SDRAM.
 *
 * Mip selection. Level j plays alias free while K_j |dt| <= 1/2, dt the
 * phase increment in cycles a sample. For u = log2(2 K_0 |dt|) the
 * oscillator plays level floor(u) + 1, the brightest alias-free one, alone
 * over the first half of each octave and crossfades to the next level over
 * the second half (MIP_FADE), so the crossfade is complete before the
 * brighter level's top harmonic reaches fs/2. The top harmonic thus sits
 * between fs/4 and fs/2 (12 to 24 kHz at 48 kHz), never above. Past the
 * last level (a single harmonic, above about 17 kHz at 48 kHz) the output
 * fades to silence by fs/2. The level is chosen once per CHUNK samples from
 * the chunk's largest |dt|, so FM picks the level of its peak, and ramps
 * linearly from the previous chunk's.
 *
 * Scanning. The position, 0 to 1 over the frames in use, selects a point
 * between two adjacent frames, whose tables are mixed linearly (the morph is
 * done on the tables, before the mip crossfade). Frequency and position
 * ramp linearly over each block from their previous values, so block-rate
 * changes add no steps.
 *
 * Loading. setFrame() builds one frame from a single cycle; load() splits a
 * buffer of consecutive cycles; loadWav() reads a RIFF WAVE file in memory
 * (8, 16, 24 or 32-bit PCM or 32-bit float, any channel count) as
 * consecutive frames of frameLength samples: WaveEdit files and the Witch
 * WaveBank's wavetable resources are 64 frames of 256 samples, 16-bit. A
 * frame takes one FFT of the source and one inverse FFT a level to build
 * (on the host, 80 us for a 256-sample frame, 320 us for 2048: see
 * Tools/bench/MipWavetableBench.cpp): build banks in the patch
 * constructor, or a few frames a block. Tables keep the source's level (the band limit adds the
 * Gibbs overshoot, about 9% on a saw).
 *
 * Building in steps. beginFrame() takes a source and buildStep() then builds
 * it a part a call, to the same tables as setFrame() (to float rounding),
 * so a frame built while the bank plays costs a bounded slice of each
 * block: first the source's FFT, then the levels from the shortest, each
 * as phases of at most `points` samples (level j's table as M = L_j / P
 * interleaved phases t[M m + r], each a P-point inverse FFT), two phases a
 * call in one P-point complex FFT. A level of one phase is written in
 * place; a longer one is staged and copied whole after its last phase, so
 * the oscillator never reads a half-built level; until then it reads the
 * level's earlier contents. getBuildSteps() gives a frame's calls: for a
 * 256-sample source and 2048-sample tables, 11 at 256 points, 20 at 128,
 * 39 at 64. setFrame(), load() and loadWav() cancel a build in progress.
 *
 * The phase is a 32-bit accumulator, so the period is exact to 2^-32 of a
 * cycle. FM is linear and through-zero, as BlepOsc's: the frequency of each
 * sample is scaled by (1 + fm), held to +-fs/2. No allocation outside
 * create().
 */
class MipWavetable : public Oscillator {
public:
  static constexpr size_t MAX_LEVELS = 12;
  /** Samples rendered per mip decision */
  static constexpr size_t CHUNK = 32;
  /** Octaves over which one level crossfades into the next */
  static constexpr float MIP_FADE = 0.5f;

private:
  static constexpr size_t MIN_LENGTH = 256;
  static constexpr size_t OVERSAMPLE = 16;
  static constexpr float MAX_INC = 0.49999f;

  float mul;
  size_t maxFrames;
  size_t sourceLength; // S_max
  size_t fftLength;    // the longest table
  size_t levels;
  size_t harmonics[MAX_LEVELS]; // K_j
  size_t length[MAX_LEVELS];    // L_j
  uint32_t bits[MAX_LEVELS];    // log2(L_j)
  size_t offset[MAX_LEVELS];    // of level j in a frame, which ends each level with a guard sample
  size_t stride;                // floats a frame
  float* tables;
  float* work;    // 2 fftLength floats: the source, then a level's complex bins; in steps the staging table and a phase's bins after it
  float* twiddle; // fftLength / 2 complex, exp(-2 pi i k / fftLength)
  float* spectrum; // harmonics 1 to S_max / 2 - 1 of the source, complex
  float* gains;    // level j's harmonic k at gains[gainOffset[j] + k - 1]: 2 / sinc^2(k / L_j)
  size_t gainOffset[MAX_LEVELS];
  size_t frames = 1;

  // the build in steps (beginFrame()): frame, source length, phase length
  // cap, the next unit (level, phase), and whether the source's FFT is due
  size_t buildIndex = 0, buildLength = 0, buildPoints = 0;
  size_t buildLevel = 0, buildPhase = 0;
  bool analysing = false, building = false;

  float ninc = 0, rinc = 0;   // cycles a sample: target and ramp state
  float npos = 0, rpos = 0;   // 0 to 1
  float rmip = -1;            // mip coordinate of the last chunk, < 0 to snap
  uint32_t phase = 0;

  static uint32_t log2i(size_t n){
    uint32_t b = 0;
    while(((size_t)1 << b) < n)
      ++b;
    return b;
  }
  static bool isPowerOfTwo(size_t n){
    return n && !(n & (n - 1));
  }

  /** In-place forward complex FFT of n (a power of two, up to fftLength) points */
  void fft(float* x, size_t n){
    for(size_t i = 1, j = 0; i < n; ++i){
      size_t bit = n >> 1;
      for(; j & bit; bit >>= 1)
        j ^= bit;
      j ^= bit;
      if(i < j){
        float t = x[2 * i]; x[2 * i] = x[2 * j]; x[2 * j] = t;
        t = x[2 * i + 1]; x[2 * i + 1] = x[2 * j + 1]; x[2 * j + 1] = t;
      }
    }
    for(size_t len = 2; len <= n; len <<= 1){
      size_t half = len >> 1, step = fftLength / len;
      for(size_t i = 0; i < n; i += len){
        for(size_t k = 0; k < half; ++k){
          float wr = twiddle[2 * k * step], wi = twiddle[2 * k * step + 1];
          float* a = x + 2 * (i + k);
          float* b = x + 2 * (i + k + half);
          float tr = b[0] * wr - b[1] * wi;
          float ti = b[0] * wi + b[1] * wr;
          b[0] = a[0] - tr;
          b[1] = a[1] - ti;
          a[0] += tr;
          a[1] += ti;
        }
      }
    }
  }

  /**
   * The source's harmonics into spectrum, from its n samples at the start of
   * work: a real FFT, as an n / 2-point complex FFT of the even and odd
   * samples, untangled
   */
  void analyse(size_t n){
    const size_t h = n / 2;
    fft(work, h);
    const float scale = 0.5f / n;
    const size_t step = fftLength / n;
    for(size_t k = 1; k < h; ++k){
      const float ar = work[2 * k], ai = work[2 * k + 1];
      const float br = work[2 * (h - k)], bi = -work[2 * (h - k) + 1];
      // even (a + b) / 2 plus W^k times odd (a - b) / 2i
      const float er = ar + br, ei = ai + bi;
      const float or_ = ai - bi, oi = br - ar;
      const float wr = twiddle[2 * k * step], wi = twiddle[2 * k * step + 1];
      spectrum[2 * k] = (er + wr * or_ - wi * oi) * scale;
      spectrum[2 * k + 1] = (ei + wr * oi + wi * or_) * scale;
    }
  }

  /** Builds frame index from the n source samples at the start of work */
  void build(size_t index, size_t n){
    building = false;
    analyse(n);
    size_t top = n / 2 - 1;
    float* frame = tables + index * stride;
    for(size_t j = 0; j < levels; ++j){
      size_t len = length[j];
      size_t kmax = min(harmonics[j], top);
      const float* g = gains + gainOffset[j];
      memset(work, 0, 2 * len * sizeof(float));
      // table[i] = 2 Re sum_k Y_k e^{+2 pi i k i / L}: Y_k goes in bin L - k
      for(size_t k = 1; k <= kmax; ++k){
        work[2 * (len - k)] = spectrum[2 * k] * g[k - 1];
        work[2 * (len - k) + 1] = spectrum[2 * k + 1] * g[k - 1];
      }
      fft(work, len);
      float* t = frame + offset[j];
      for(size_t i = 0; i < len; ++i)
        t[i] = work[2 * i];
      t[len] = t[0];
    }
  }

  /** Level j's phase length in a build of `points` */
  size_t phaseLength(size_t j, size_t points) const {
    return min(length[j], points);
  }
  /** The unit after (j, r) in build order, false past the last */
  bool nextUnit(size_t& j, size_t& r, size_t points) const {
    if(++r < length[j] / phaseLength(j, points))
      return true;
    r = 0;
    if(j == 0)
      return false;
    --j;
    return true;
  }

  /**
   * Adds phase r of level j, as a P-point spectrum, into z (P complex), times
   * 1 (imag false) or i: with M = L / P, t[M m + r] = sum_k 2 Re(c_k e^(2 pi
   * i k r / L) e^(2 pi i k m / P)), so harmonic k's coefficient goes to bin
   * k mod P and its conjugate to bin -k mod P (a real phase), each placed at
   * the negated bin for the forward FFT.
   */
  void addPhase(float* z, size_t j, size_t r, size_t p, bool imag) const {
    const size_t len = length[j];
    const size_t kmax = min(harmonics[j], buildLength / 2 - 1);
    const float* g = gains + gainOffset[j];
    // e^(2 pi i k r / L) from the twiddles: index k r fftLength / L of fftLength
    const size_t mask = fftLength - 1, half = fftLength / 2;
    const size_t dstep = r * (fftLength / len);
    size_t d = 0;
    for(size_t k = 1; k <= kmax; ++k){
      d = (d + dstep) & mask;
      float wr, wi;
      if(d < half){
        wr = twiddle[2 * d];
        wi = -twiddle[2 * d + 1];
      }else{
        wr = -twiddle[2 * (d - half)];
        wi = twiddle[2 * (d - half) + 1];
      }
      const float h = 0.5f * g[k - 1];
      const float sr = spectrum[2 * k], si = spectrum[2 * k + 1];
      float cr = h * (sr * wr - si * wi);
      float ci = h * (sr * wi + si * wr);
      if(imag){
        float t = cr;
        cr = -ci;
        ci = t;
      }
      // c at bin -k, conj(c) (times 1 or i) at bin k
      size_t bn = (p - (k & (p - 1))) & (p - 1);
      size_t bp = k & (p - 1);
      z[2 * bn] += cr;
      z[2 * bn + 1] += ci;
      if(imag){
        z[2 * bp] -= cr;
        z[2 * bp + 1] += ci;
      }else{
        z[2 * bp] += cr;
        z[2 * bp + 1] -= ci;
      }
    }
  }

  /** Writes a built phase (stride 2 in x) into its table, or the staging table */
  void storePhase(const float* x, size_t j, size_t r, size_t p){
    const size_t len = length[j];
    const size_t m = len / p;
    float* t = tables + buildIndex * stride + offset[j];
    if(m == 1){
      for(size_t i = 0; i < p; ++i)
        t[i] = x[2 * i];
      t[len] = t[0];
      return;
    }
    float* s = work; // staging: work's first fftLength floats
    for(size_t i = 0; i < p; ++i)
      s[i * m + r] = x[2 * i];
    if(r + 1 == m){
      memcpy(t, s, len * sizeof(float));
      t[len] = t[0];
    }
  }

  /** The mip coordinate for a peak increment: level floor(m) mixed with
   * level floor(m) + 1 by m - floor(m); levels means silence */
  float mipFor(float peak) const {
    if(peak <= 0)
      return 0;
    float u = log2f(2.0f * harmonics[0] * peak);
    float fl = floorf(u);
    float x = (u - fl - (1 - MIP_FADE)) * (1 / MIP_FADE);
    float m = fl + 1 + clamp(x, 0.0f, 1.0f);
    return clamp(m, 0.0f, (float)levels);
  }

  inline float read(size_t j, const float* frame0, size_t next, float ff, uint32_t ph) const {
    const float* t0 = frame0 + offset[j];
    const float* t1 = t0 + next;
    uint32_t i = ph >> (32 - bits[j]);
    float fr = (float)(uint32_t)(ph << bits[j]) * 2.3283064365386963e-10f;
    float a0 = t0[i] + fr * (t0[i + 1] - t0[i]);
    float a1 = t1[i] + fr * (t1[i + 1] - t1[i]);
    return a0 + ff * (a1 - a0);
  }

  template<bool FM>
  void block(float* out, const float* fm, size_t n){
    if(n == 0)
      return;
    float dinc = (ninc - rinc) / n;
    float dpos = (npos - rpos) / n;
    float span = (float)(frames - 1);
    size_t next = frames > 1 ? stride : 0;
    int32_t di[CHUNK];
    for(size_t done = 0; done < n; done += CHUNK){
      size_t c = min(CHUNK, n - done);
      float peak = 0;
      for(size_t k = 0; k < c; ++k){
        float f = rinc + dinc * (done + k + 1);
        if(FM)
          f *= 1 + fm[done + k];
        f = clamp(f, -MAX_INC, MAX_INC);
        peak = max(peak, fabsf(f));
        di[k] = (int32_t)(f * 4294967296.0f);
      }
      float target = mipFor(peak);
      if(rmip < 0)
        rmip = target;
      float dm = (target - rmip) / c;
      for(size_t k = 0; k < c; ++k){
        float m = rmip + dm * (k + 1);
        size_t j = (size_t)m;
        float y = 0;
        if(j < levels){
          float w = m - j;
          float x = (rpos + dpos * (done + k + 1)) * span;
          size_t fi = (size_t)x;
          if(fi + 1 >= frames)
            fi = frames > 1 ? frames - 2 : 0;
          float ff = frames > 1 ? x - fi : 0;
          const float* f0 = tables + fi * stride;
          y = read(j, f0, next, ff, phase);
          if(w > 0){
            float b = j + 1 < levels ? read(j + 1, f0, next, ff, phase) : 0;
            y += w * (b - y);
          }
        }
        out[done + k] = y;
        phase += (uint32_t)di[k];
      }
      rmip = target;
    }
    rinc = ninc;
    rpos = npos;
  }

  /** Little-endian reads from a byte buffer */
  static uint32_t rd16(const uint8_t* p){
    return p[0] | (p[1] << 8);
  }
  static uint32_t rd32(const uint8_t* p){
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
  }

public:
  /**
   * @param sr sample rate
   * @param maxFrames the bank's capacity
   * @param maxSource the longest source frame, a power of two, 4 or more
   * @param maxTable the longest table, a power of two, maxSource or more
   */
  MipWavetable(float sr, size_t maxFrames, size_t maxSource, size_t maxTable)
    : mul(1.0f / sr), maxFrames(max(maxFrames, (size_t)1)) {
    sourceLength = max((size_t)4, (size_t)1 << log2i(maxSource));
    fftLength = max(sourceLength, (size_t)1 << log2i(maxTable));
    levels = min((size_t)log2i(sourceLength / 2) + 1, MAX_LEVELS);
    size_t minLength = min(MIN_LENGTH, fftLength);
    stride = 0;
    for(size_t j = 0; j < levels; ++j){
      harmonics[j] = (sourceLength / 2) >> j;
      length[j] = clamp(OVERSAMPLE * harmonics[j], minLength, fftLength);
      bits[j] = log2i(length[j]);
      offset[j] = stride;
      stride += length[j] + 1;
    }
    tables = new float[this->maxFrames * stride];
    work = new float[2 * fftLength];
    twiddle = new float[fftLength];
    spectrum = new float[sourceLength];
    gains = new float[sourceLength];
    for(size_t j = 0, n = 0; j < levels; ++j){
      gainOffset[j] = n;
      for(size_t k = 1; k <= harmonics[j] && n < sourceLength; ++k, ++n){
        float s = float(M_PI) * k / length[j];
        float g = s / sinf(s);
        gains[n] = 2 * g * g;
      }
    }
    for(size_t k = 0; k < fftLength / 2; ++k){
      float a = -2 * float(M_PI) * k / fftLength;
      twiddle[2 * k] = cosf(a);
      twiddle[2 * k + 1] = sinf(a);
    }
    // a sine until something is loaded
    for(size_t i = 0; i < 4; ++i)
      work[i] = i == 1 ? 1 : i == 3 ? -1 : 0;
    for(size_t f = 0; f < this->maxFrames; ++f)
      build(f, 4);
    frames = 1;
  }
  ~MipWavetable(){
    delete[] tables;
    delete[] work;
    delete[] twiddle;
    delete[] spectrum;
    delete[] gains;
  }

  void setSampleRate(float sr){
    float f = getFrequency();
    mul = 1.0f / sr;
    setFrequency(f);
  }
  float getSampleRate(){
    return 1.0f / mul;
  }
  /** Frequency in Hz, negative to run backwards; held to +-sr/2 */
  void setFrequency(float freq){
    ninc = clamp(freq * mul, -MAX_INC, MAX_INC);
  }
  float getFrequency(){
    return ninc / mul;
  }
  /** Scan position, 0 (the first frame) to 1 (the last frame in use) */
  void setPosition(float p){
    npos = clamp(p, 0.0f, 1.0f);
  }
  float getPosition() const {
    return npos;
  }
  /** Jumps the phase (radians), with no correction */
  void setPhase(float p){
    p *= float(1 / (2 * M_PI));
    p -= floorf(p);
    phase = (uint32_t)(int64_t)(p * 4294967296.0f);
  }
  float getPhase(){
    return phase * float(2 * M_PI / 4294967296.0);
  }
  /** Phase to 0; frequency, position and mip level jump to their targets */
  void reset(){
    phase = 0;
    rinc = ninc;
    rpos = npos;
    rmip = -1;
  }

  /** Copies n source samples into frame index and builds its tables. n must
   * be a power of two from 4 to the source length; returns false otherwise */
  bool setFrame(size_t index, const float* samples, size_t n){
    if(index >= maxFrames || n < 4 || n > sourceLength || !isPowerOfTwo(n))
      return false;
    for(size_t i = 0; i < n; ++i)
      work[i] = samples[i];
    build(index, n);
    return true;
  }
  bool setFrame(size_t index, FloatArray samples){
    return setFrame(index, samples.getData(), samples.getSize());
  }
  /**
   * Starts building frame index from n source samples (a power of two from
   * 4 to the source length), a step a buildStep() call, each phase at most
   * `points` samples (a power of two, 2 or more, held to half the longest
   * table). Copies the source; returns false, starting nothing, on a bad
   * argument. A build already in progress is dropped where it stands.
   */
  bool beginFrame(size_t index, const float* samples, size_t n, size_t points = 256){
    if(index >= maxFrames || n < 4 || n > sourceLength || !isPowerOfTwo(n) || points < 2)
      return false;
    for(size_t i = 0; i < n; ++i)
      work[i] = samples[i];
    buildIndex = index;
    buildLength = n;
    buildPoints = min((size_t)1 << (log2i(points + 1) - 1), fftLength / 2);
    buildLevel = levels - 1;
    buildPhase = 0;
    analysing = true;
    building = true;
    return true;
  }
  bool beginFrame(size_t index, FloatArray samples, size_t points = 256){
    return beginFrame(index, samples.getData(), samples.getSize(), points);
  }
  /**
   * One step of the frame begun by beginFrame(): the source's FFT, or one
   * or two phases of a level. Returns true while steps remain, false once
   * the frame is built (and when nothing is being built).
   */
  bool buildStep(){
    if(!building)
      return false;
    if(analysing){
      analyse(buildLength);
      analysing = false;
      return true;
    }
    const size_t points = buildPoints;
    size_t j = buildLevel, r = buildPhase;
    const size_t p = phaseLength(j, points);
    // the scratch spectrum past the staging table
    float* z = work + fftLength;
    memset(z, 0, 2 * p * sizeof(float));
    addPhase(z, j, r, p, false);
    size_t j2 = j, r2 = r;
    bool more = nextUnit(j2, r2, points);
    bool pair = more && phaseLength(j2, points) == p;
    if(pair)
      addPhase(z, j2, r2, p, true);
    fft(z, p);
    storePhase(z, j, r, p);
    if(pair){
      storePhase(z + 1, j2, r2, p);
      more = nextUnit(j2, r2, points);
    }
    buildLevel = j2;
    buildPhase = r2;
    building = more;
    return more;
  }
  /** True between beginFrame() and the step that completes the frame */
  bool isBuilding() const {
    return building;
  }
  /** The buildStep() calls a frame takes at `points` (as beginFrame()) */
  size_t getBuildSteps(size_t points = 256) const {
    points = min((size_t)1 << (log2i(points + 1) - 1), fftLength / 2);
    size_t steps = 1, j = levels - 1, r = 0;
    for(bool more = true; more; ++steps){
      size_t p = phaseLength(j, points);
      more = nextUnit(j, r, points);
      if(more && phaseLength(j, points) == p)
        more = nextUnit(j, r, points);
    }
    return steps;
  }

  /** Builds frames 0, 1, ... from consecutive cycles of frameLength samples
   * and plays them; returns the number of frames, 0 if none fit */
  size_t load(FloatArray samples, size_t frameLength){
    if(frameLength == 0)
      return 0;
    size_t n = min(samples.getSize() / frameLength, maxFrames);
    for(size_t f = 0; f < n; ++f)
      if(!setFrame(f, samples.getData() + f * frameLength, frameLength))
        return 0;
    if(n)
      setFrameCount(n);
    return n;
  }
  /**
   * Builds frames 0, 1, ... from a RIFF WAVE file in memory, channel
   * `channel`, as consecutive frames of frameLength samples (WaveEdit and
   * WaveBank: 256), and plays them. Returns the number of frames, 0 if the
   * file can't be read (the bank is then unchanged).
   */
  size_t loadWav(const void* data, size_t bytes, size_t frameLength = 256, size_t channel = 0){
    const uint8_t* p = (const uint8_t*)data;
    if(!p || bytes < 12 || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WAVE", 4))
      return 0;
    if(frameLength < 4 || frameLength > sourceLength || !isPowerOfTwo(frameLength))
      return 0;
    uint32_t format = 0, channels = 0, bps = 0;
    const uint8_t* body = NULL;
    size_t size = 0;
    for(size_t pos = 12; pos + 8 <= bytes; ){
      size_t len = rd32(p + pos + 4);
      size_t avail = bytes - pos - 8;
      if(!memcmp(p + pos, "fmt ", 4)){
        if(len < 16 || len > avail)
          return 0;
        format = rd16(p + pos + 8);
        channels = rd16(p + pos + 10);
        bps = rd16(p + pos + 22);
        if(format == 0xFFFE && len >= 26)
          format = rd16(p + pos + 32); // WAVE_FORMAT_EXTENSIBLE: the subformat's tag
      }else if(!memcmp(p + pos, "data", 4)){
        body = p + pos + 8;
        size = min(len, avail);
        break;
      }
      if(len > avail)
        break;
      pos += 8 + len + (len & 1);
    }
    bool pcm = format == 1 && (bps == 8 || bps == 16 || bps == 24 || bps == 32);
    bool flt = format == 3 && bps == 32;
    if(!body || !channels || (!pcm && !flt))
      return 0;
    size_t width = bps / 8;
    size_t samples = size / (width * channels);
    size_t n = min(samples / frameLength, maxFrames);
    size_t ch = channel % channels;
    for(size_t f = 0; f < n; ++f){
      for(size_t i = 0; i < frameLength; ++i){
        const uint8_t* s = body + ((f * frameLength + i) * channels + ch) * width;
        float v;
        if(flt){
          uint32_t u = rd32(s);
          memcpy(&v, &u, 4);
        }else if(bps == 8){
          v = ((int)s[0] - 128) * (1.0f / 128);
        }else if(bps == 16){
          v = (int16_t)rd16(s) * (1.0f / 32768);
        }else if(bps == 24){
          v = (int32_t)((s[0] << 8) | (s[1] << 16) | ((uint32_t)s[2] << 24)) * (1.0f / 2147483648.0f);
        }else{
          v = (int32_t)rd32(s) * (1.0f / 2147483648.0f);
        }
        work[i] = v;
      }
      build(f, frameLength);
    }
    if(n)
      setFrameCount(n);
    return n;
  }
  /** Frames the position scans, 1 to the capacity */
  void setFrameCount(size_t n){
    frames = clamp(n, (size_t)1, maxFrames);
  }
  size_t getFrameCount() const {
    return frames;
  }
  size_t getMaxFrames() const {
    return maxFrames;
  }
  size_t getSourceLength() const {
    return sourceLength;
  }
  size_t getLevels() const {
    return levels;
  }
  /** K_j, the highest harmonic level j may hold */
  size_t getHarmonics(size_t level) const {
    return harmonics[min(level, levels - 1)];
  }
  /** Level j of a frame, L_j samples */
  FloatArray getTable(size_t frame, size_t level){
    level = min(level, levels - 1);
    return FloatArray(tables + min(frame, maxFrames - 1) * stride + offset[level], length[level]);
  }
  /** The mip coordinate for a frequency in Hz: level floor(m) mixed with
   * floor(m) + 1 by m - floor(m); getLevels() is silence */
  float getMip(float freq) const {
    return mipFor(fabsf(clamp(freq * mul, -MAX_INC, MAX_INC)));
  }

  float generate(){
    return generate(0.0f);
  }
  /** One sample, the frequency scaled by (1 + fm). Parameters apply at
   * once, without a ramp. */
  float generate(float fm){
    rinc = ninc;
    rpos = npos;
    float out;
    block<true>(&out, &fm, 1);
    return out;
  }
  void generate(FloatArray output){
    block<false>(output.getData(), NULL, output.getSize());
  }
  /** A block with linear through-zero FM: the frequency of each sample is
   * scaled by (1 + fm[i]). In place (output == fm) is allowed. */
  void generate(FloatArray output, FloatArray fm){
    block<true>(output.getData(), fm.getData(), output.getSize());
  }

  /**
   * @param sr sample rate
   * @param maxFrames bank capacity
   * @param maxSource longest source frame (a power of two); 256 for WaveEdit banks
   * @param maxTable longest table (a power of two)
   */
  static MipWavetable* create(float sr, size_t maxFrames = 64, size_t maxSource = 2048, size_t maxTable = 4096){
    return new MipWavetable(sr, maxFrames, maxSource, maxTable);
  }
  /** A bank of consecutive cycles of frameLength samples, built at once */
  static MipWavetable* create(FloatArray cycles, size_t frameLength, float sr, size_t maxTable = 4096){
    size_t n = frameLength ? max(cycles.getSize() / frameLength, (size_t)1) : 1;
    MipWavetable* osc = new MipWavetable(sr, n, frameLength, maxTable);
    osc->load(cycles, frameLength);
    return osc;
  }
  static void destroy(MipWavetable* osc){
    delete osc;
  }
};

#endif /* __MipWavetable_h__ */
