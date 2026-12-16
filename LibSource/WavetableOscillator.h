#ifndef __WavetableOscillator_h__
#define __WavetableOscillator_h__

#include "Oscillator.h"
#include "InterpolatingCircularBuffer.h"

/**
 * Plays a wavetable without interpolation or band limiting: harmonics of the
 * table above half the sample rate alias. AntialiasedWavetableOscillator
 * band-limits the table.
 */
class WavetableOscillator : public OscillatorTemplate<WavetableOscillator> {
private:
  FloatArray wave;
public:
  static constexpr float begin_phase = 0;
  static constexpr float end_phase = 1;
  WavetableOscillator(){}
  WavetableOscillator(float sr){
    setSampleRate(sr);
  }
  WavetableOscillator(float sr, const FloatArray wavetable): wave(wavetable) {
    setSampleRate(sr);
  }
  FloatArray getWavetable(){
    return wave;
  }    
  float getSample(){
    size_t size = wave.getSize();
    size_t index = phase*size;
    if(index >= size) // guard against phase >= 1 or negative phase wrapping size_t
      index = size-1;
    return wave[index];
  }
};


/**
 * Band-limited wavetable oscillator: a single-cycle wavetable kept as one
 * table per octave (a mipmap), each holding only the harmonics that play
 * below half the sample rate in its octave, read with linear interpolation.
 *
 * Tables. The wavetable (any length from 2 samples) is analysed by FFT (by
 * DFT if its length is not a power of two); its DC and Nyquist bins are
 * dropped. With S the length rounded up to a power of two, level j keeps
 * harmonics 1 to K_j = (S / 2) >> j, so there are log2(S / 2) + 1 levels: 9
 * for a 512-sample table. Level j holds L_j = 16 K_j samples, at least 256
 * and at most the maximum table length (4096 by default), and is synthesised
 * by inverse FFT with each harmonic k divided by sinc^2(k / L_j), the
 * response of the linear interpolation that reads it, so the harmonics play
 * at their source amplitude. Sixteen samples per highest harmonic keep the
 * interpolation's images 60 dB or more under the signal; where the maximum
 * table length caps L_j (the lowest levels of tables longer than 512
 * samples, played below about 50 Hz) the margin is smaller. A 256-sample
 * wavetable takes 19 kB of tables, a 2048-sample one 67 kB. setWavetable()
 * also needs, while it runs, FFT scratch space of 12 bytes per sample of the
 * longest level plus 4 per source sample. Each oscillator holds its own
 * tables; for polyphony, consider the memory each voice takes.
 *
 * Mip selection. Level j plays alias free while K_j |dt| <= 1/2, dt the
 * phase increment in cycles a sample. The oscillator plays the brightest
 * alias-free level alone over the lower half of each octave and crossfades
 * to the next level over the upper half, so the crossfade is complete
 * before the brighter level's top harmonic reaches fs/2: the top harmonic
 * sits between fs/4 and fs/2. Past the last level (a single harmonic) the
 * output fades to silence by fs/2. With FM the level follows the modulated
 * increment, sample by sample.
 *
 * Dropping DC removes any offset the wavetable has; band limiting adds the
 * Gibbs overshoot (about 9% on a saw).
 *
 * The tables are a copy: after changing the wavetable's samples, call
 * setWavetable() again to rebuild them. setWavetable() allocates when the
 * wavetable's length, rounded up to a power of two, differs from the last
 * one's; it takes one FFT of the source and one inverse FFT per level
 * (on a desktop host, about 0.1 ms for 256 samples, 0.4 ms for 2048), so
 * build tables in the patch constructor, not in processAudio().
 */
class AntialiasedWavetableOscillator : public OscillatorTemplate<AntialiasedWavetableOscillator> {
public:
  static constexpr float begin_phase = 0;
  static constexpr float end_phase = 1;
  static constexpr size_t MAX_LEVELS = 16;
  static constexpr size_t DEFAULT_MAX_TABLE = 4096;
private:
  static constexpr size_t MIN_LENGTH = 256;
  static constexpr size_t OVERSAMPLE = 16;
  size_t maxTable;
  size_t capacity = 0;  // source samples the buffers hold, a power of two
  size_t fftLength = 0; // the longest level
  size_t levels = 0;
  size_t harmonics[MAX_LEVELS]; // K_j
  size_t length[MAX_LEVELS];    // L_j
  size_t offset[MAX_LEVELS];    // of level j in tables; each level ends with a guard sample
  float* tables = NULL;
  float* work = NULL;     // fftLength complex, interleaved
  float* twiddle = NULL;  // fftLength / 2 complex, exp(-2 pi i k / fftLength)
  float* spectrum = NULL; // harmonics 1 to capacity / 2 - 1 of the source, complex
  FloatArray wave;
  float mipIncrement = -1; // the |increment| that level and fade were chosen for
  size_t level = 0;        // levels for silence
  float fade = 0;          // crossfade from level to level + 1

  static size_t nextPowerOfTwo(size_t n){
    size_t p = 1;
    while(p < n)
      p <<= 1;
    return p;
  }

  void deallocate(){
    delete[] tables;
    tables = NULL;
    capacity = fftLength = levels = 0;
  }

  /** The FFT scratch space, only while setWavetable() builds the tables */
  void allocateScratch(){
    work = new float[2 * fftLength];
    twiddle = new float[fftLength];
    spectrum = new float[capacity];
    for(size_t k = 0; k < fftLength / 2; ++k){
      float a = -2 * float(M_PI) * k / fftLength;
      twiddle[2 * k] = cosf(a);
      twiddle[2 * k + 1] = sinf(a);
    }
  }

  void deallocateScratch(){
    delete[] work;
    delete[] twiddle;
    delete[] spectrum;
    work = twiddle = spectrum = NULL;
  }

  void allocate(size_t size){
    deallocate();
    capacity = nextPowerOfTwo(size < 4 ? 4 : size);
    size_t k0 = capacity / 2;
    size_t top = nextPowerOfTwo(maxTable < capacity ? capacity : maxTable);
    fftLength = OVERSAMPLE * k0;
    if(fftLength < MIN_LENGTH)
      fftLength = MIN_LENGTH;
    if(fftLength > top)
      fftLength = top;
    size_t total = 0;
    for(levels = 0; levels < MAX_LEVELS && (k0 >> levels); ++levels){
      size_t j = levels;
      harmonics[j] = k0 >> j;
      size_t len = OVERSAMPLE * harmonics[j];
      if(len < MIN_LENGTH)
        len = MIN_LENGTH;
      if(len > fftLength) // maxTable below MIN_LENGTH
        len = fftLength;
      length[j] = len;
      offset[j] = total;
      total += length[j] + 1;
    }
    tables = new float[total];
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

  /** Harmonics 1 to (n - 1) / 2 of the source into spectrum; returns (n - 1) / 2 */
  size_t analyse(const float* x, size_t n){
    size_t top = (n - 1) / 2;
    float scale = 1.0f / n;
    if((n & (n - 1)) == 0 && n <= fftLength){
      for(size_t i = 0; i < n; ++i){
        work[2 * i] = x[i];
        work[2 * i + 1] = 0;
      }
      fft(work, n);
      for(size_t k = 1; k <= top; ++k){
        spectrum[2 * k] = work[2 * k] * scale;
        spectrum[2 * k + 1] = work[2 * k + 1] * scale;
      }
    }else{
      // direct DFT, the rotation recomputed exactly every 64 samples
      for(size_t k = 1; k <= top; ++k){
        float w = -2 * float(M_PI) * k / n;
        float wr = cosf(w), wi = sinf(w);
        float zr = 1, zi = 0, sr = 0, si = 0;
        for(size_t i = 0; i < n; ++i){
          if((i & 63) == 0){
            float a = -2 * float(M_PI) * ((k * i) % n) / n;
            zr = cosf(a);
            zi = sinf(a);
          }
          sr += x[i] * zr;
          si += x[i] * zi;
          float t = zr * wr - zi * wi;
          zi = zr * wi + zi * wr;
          zr = t;
        }
        spectrum[2 * k] = sr * scale;
        spectrum[2 * k + 1] = si * scale;
      }
    }
    return top;
  }

  void build(size_t top){
    for(size_t j = 0; j < levels; ++j){
      size_t len = length[j];
      size_t kmax = harmonics[j] < top ? harmonics[j] : top;
      for(size_t i = 0; i < 2 * len; ++i)
        work[i] = 0;
      // table[i] = 2 Re sum_k Y_k e^{+2 pi i k i / L}: Y_k goes in bin L - k
      for(size_t k = 1; k <= kmax; ++k){
        float s = float(M_PI) * k / len;
        float g = s / sinf(s);
        g *= 2 * g;
        work[2 * (len - k)] = spectrum[2 * k] * g;
        work[2 * (len - k) + 1] = spectrum[2 * k + 1] * g;
      }
      fft(work, len);
      float* t = tables + offset[j];
      for(size_t i = 0; i < len; ++i)
        t[i] = work[2 * i];
      t[len] = t[0];
    }
    mipIncrement = -1;
  }

  /** Chooses level and fade for a phase increment of inc cycles (inc >= 0) */
  void selectMip(float inc){
    mipIncrement = inc;
    // Level j is alias free up to v = 2 K_0 inc = 2^j. With v = m 2^e,
    // m in [1/2, 1), level e is the brightest alias-free one; over the
    // upper half octave, m from sqrt(1/2) to 1, it fades into level e + 1.
    int e;
    float m = frexpf(2 * harmonics[0] * inc, &e);
    if(e < 0){
      level = 0;
      fade = 0;
    }else{
      level = e;
      fade = clamp((m - float(M_SQRT1_2)) * float(1 / (1 - M_SQRT1_2)), 0.0f, 1.0f);
    }
  }

  inline float lookup(size_t j, float p) const {
    const float* t = tables + offset[j];
    float x = p * length[j];
    size_t i = (size_t)x;
    float fr = x - i;
    return t[i] + fr * (t[i + 1] - t[i]);
  }

  inline float sampleAt(float inc){
    if(levels == 0)
      return 0;
    inc = fabsf(inc);
    if(inc != mipIncrement)
      selectMip(inc);
    if(level >= levels)
      return 0;
    float y = lookup(level, phase);
    if(fade > 0){
      float b = level + 1 < levels ? lookup(level + 1, phase) : 0;
      y += fade * (b - y);
    }
    return y;
  }

  inline void advance(float inc){
    phase += inc;
    if(phase >= 1 || phase < 0){
      phase -= floorf(phase);
      if(phase >= 1) // a tiny negative phase rounds up to 1
        phase = 0;
    }
  }

public:
  AntialiasedWavetableOscillator(): maxTable(DEFAULT_MAX_TABLE) {}
  AntialiasedWavetableOscillator(float sr): maxTable(DEFAULT_MAX_TABLE) {
    setSampleRate(sr);
  }
  /**
   * @param sr sample rate
   * @param wavetable one cycle, any length from 2 samples
   * @param maxTable the longest table a level may take, a power of two
   */
  AntialiasedWavetableOscillator(float sr, FloatArray wavetable, size_t maxTable = DEFAULT_MAX_TABLE)
    : maxTable(maxTable) {
    setSampleRate(sr);
    setWavetable(wavetable);
  }
  AntialiasedWavetableOscillator(const AntialiasedWavetableOscillator&) = delete;
  AntialiasedWavetableOscillator& operator=(const AntialiasedWavetableOscillator&) = delete;
  ~AntialiasedWavetableOscillator(){
    deallocate();
  }
  /**
   * Builds the tables from one cycle of a waveform, any length from 2
   * samples. Reallocates the tables when the wavetable's length, rounded
   * up to a power of two, differs from the last one's; the FFT scratch
   * space is allocated for the build and freed after it.
   * @return false (and silence) if the wavetable is shorter than 2 samples
   */
  bool setWavetable(FloatArray wavetable){
    size_t n = wavetable.getSize();
    if(n < 2 || wavetable.getData() == NULL){
      deallocate();
      wave = FloatArray();
      return false;
    }
    if(nextPowerOfTwo(n < 4 ? 4 : n) != capacity)
      allocate(n);
    wave = wavetable;
    allocateScratch();
    build(analyse(wavetable.getData(), n));
    deallocateScratch();
    return true;
  }
  /** The wavetable the tables were last built from */
  FloatArray getWavetable(){
    return wave;
  }
  size_t getLevels() const {
    return levels;
  }
  /** K_j, the highest harmonic level j holds */
  size_t getHarmonics(size_t j) const {
    return j < levels ? harmonics[j] : 0;
  }
  /** Level j, L_j samples */
  FloatArray getTable(size_t j){
    if(j >= levels)
      return FloatArray();
    return FloatArray(tables + offset[j], length[j]);
  }
  void setPhase(float ph){
    phase = ph * float(1 / (2 * M_PI));
    phase -= floorf(phase);
    if(phase >= 1)
      phase = 0;
  }
  float getSample(){
    return sampleAt(incr);
  }
  float generate(){
    float sample = sampleAt(incr);
    advance(incr);
    return sample;
  }
  /** One sample, the phase increment offset by fm cycles a sample as in
   * OscillatorTemplate; the mip level follows the modulated increment */
  float generate(float fm){
    float inc = incr + fm;
    float sample = sampleAt(inc);
    advance(inc);
    return sample;
  }
  void generate(FloatArray output){
    float* out = output.getData();
    for(size_t i = 0; i < output.getSize(); ++i)
      out[i] = generate();
  }
  void generate(FloatArray output, FloatArray fm){
    float* out = output.getData();
    const float* mod = fm.getData();
    for(size_t i = 0; i < output.getSize(); ++i)
      out[i] = generate(mod[i]);
  }
  static AntialiasedWavetableOscillator* create(float sr){
    return new AntialiasedWavetableOscillator(sr);
  }
  static AntialiasedWavetableOscillator* create(float sr, FloatArray wavetable, size_t maxTable = DEFAULT_MAX_TABLE){
    return new AntialiasedWavetableOscillator(sr, wavetable, maxTable);
  }
  static void destroy(AntialiasedWavetableOscillator* osc){
    delete osc;
  }
};

/**
 * Plays a wavetable with interpolation but no band limiting: harmonics of
 * the table above half the sample rate alias.
 */
template<InterpolationMethod im = LINEAR_INTERPOLATION>
class InterpolatingWavetableOscillator : public OscillatorTemplate<InterpolatingWavetableOscillator<im>> {
private:
  InterpolatingCircularFloatBuffer<im> wave = NULL;
public:
  static constexpr float begin_phase = 0;
  static constexpr float end_phase = 1;
  InterpolatingWavetableOscillator(){}
  InterpolatingWavetableOscillator(float sr){
    OscillatorTemplate<InterpolatingWavetableOscillator<im>>::setSampleRate(sr);
  }
  InterpolatingWavetableOscillator(float sr, FloatArray data)
    : wave(data.getData(), data.getSize()) {
    OscillatorTemplate<InterpolatingWavetableOscillator<im>>::setSampleRate(sr);
  }
  FloatArray getWavetable(){
    return FloatArray(wave.getData(), wave.getSize());
  }
  void setWavetable(FloatArray wavetable){
    wave.setData(wavetable.getData(), wavetable.getSize());
  }
  float getSample(){
    float index = OscillatorTemplate<InterpolatingWavetableOscillator<im>>::phase * wave.getSize();
    return wave.readAt(index);
  }
  static InterpolatingWavetableOscillator<im>* create(float sr, size_t length){
    return new InterpolatingWavetableOscillator<im>(sr, FloatArray::create(length));
  }
  static void destroy(InterpolatingWavetableOscillator<im>* obj){
    FloatArray::destroy(obj->getWavetable());
    delete obj;
  }
};

#endif /* __WavetableOscillator_h__ */
