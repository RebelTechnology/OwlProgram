#ifndef __AntialiasedWavetableOscillator_h__
#define __AntialiasedWavetableOscillator_h__

#include <string.h>
#include "Oscillator.h"

/**
 * The band-limited tables AntialiasedWavetableOscillator plays: a
 * single-cycle wavetable kept as one table per octave (a mipmap), each
 * holding only the harmonics that play below half the sample rate in its
 * octave. One set can be shared by any number of oscillators: build it once
 * and pass it to each voice.
 *
 * The wavetable (any length from 2 samples) is analysed by FFT (by DFT if
 * its length is not a power of two); its DC and Nyquist bins are dropped.
 * With S the length rounded up to a power of two, level j keeps harmonics 1
 * to K_j = (S / 2) >> j, so there are log2(S / 2) + 1 levels: 9 for a
 * 512-sample table. Level j holds L_j = 16 K_j samples, at least 256 and at
 * most the maximum table length (4096 by default), and is synthesised by
 * inverse FFT with each harmonic k divided by sinc^2(k / L_j), the response
 * of the linear interpolation that reads it, so the harmonics play at their
 * source amplitude. Sixteen samples per highest harmonic keep the
 * interpolation's images 60 dB or more under the signal; where the maximum
 * table length caps L_j (the lowest levels of tables longer than 512
 * samples, played below about 50 Hz) the margin is smaller. A 256-sample
 * wavetable takes 19 kB of tables, a 2048-sample one 67 kB; a smaller
 * maximum table length saves memory at the lowest levels' expense.
 *
 * The tables are a copy, and not the wavetable itself:
 * - a wavetable rewritten in place is not heard until rebuild() (or
 *   setWavetable()) builds the tables again, for every oscillator playing
 *   them;
 * - dropping DC removes any offset the wavetable has, so a unipolar table
 *   plays bipolar;
 * - band limiting adds the Gibbs overshoot, about 9% on a saw.
 * For a table that changes every block, or a unipolar table played as an
 * LFO, InterpolatingWavetableOscillator reads the wavetable itself.
 *
 * Building allocates when the wavetable's length, rounded up to a power of
 * two, differs from the last one's, and needs, while it runs, FFT scratch
 * space of 12 bytes per sample of the longest level plus 4 per source
 * sample. It takes one FFT of the source and one inverse FFT per level (on
 * a desktop host, about 0.1 ms for 256 samples, 0.4 ms for 2048; a
 * wavetable whose length is not a power of two takes a direct DFT, much
 * longer), so build tables in the patch constructor, not in processAudio().
 */
class AntialiasedWavetable {
public:
  static constexpr size_t MAX_LEVELS = 16;
  static constexpr size_t DEFAULT_MAX_TABLE = 4096;
private:
  friend class AntialiasedWavetableOscillator;
  static constexpr size_t MIN_LENGTH = 256;
  static constexpr size_t OVERSAMPLE = 16;
  size_t maxTable;
  size_t capacity = 0;  // source samples the buffers hold, a power of two
  size_t fftLength = 0; // the longest level
  size_t levels = 0;
  size_t harmonics[MAX_LEVELS]; // K_j
  size_t length[MAX_LEVELS];    // L_j
  size_t offset[MAX_LEVELS];    // of level j in tables; each level ends with a guard sample
  float scale[MAX_LEVELS];      // L_j, as the oscillator multiplies the phase by it
  float twoK0 = 0;              // 2 K_0, as the oscillator multiplies |dt| by it
  uint32_t generation = 0;      // counts builds, so oscillators see a rebuild
  float* tables = NULL;
  float* work = NULL;     // fftLength complex, interleaved
  float* twiddle = NULL;  // fftLength / 2 complex, exp(-2 pi i k / fftLength)
  float* spectrum = NULL; // harmonics 1 to capacity / 2 - 1 of the source, complex
  FloatArray wave;

  static size_t nextPowerOfTwo(size_t n);
  void deallocate();
  /** The FFT scratch space, only while the tables are built */
  void allocateScratch();
  void deallocateScratch();
  void allocate(size_t size);
  /** In-place forward complex FFT of n (a power of two, up to fftLength) points */
  void fft(float* x, size_t n);
  /** Harmonics 1 to (n - 1) / 2 of the source into spectrum; returns (n - 1) / 2 */
  size_t analyse(const float* x, size_t n);
  void build(size_t top);

public:
  /** @param maxTable the longest table a level may take, a power of two */
  explicit AntialiasedWavetable(size_t maxTable = DEFAULT_MAX_TABLE): maxTable(maxTable) {}
  /**
   * @param wavetable one cycle, any length from 2 samples
   * @param maxTable the longest table a level may take, a power of two
   */
  AntialiasedWavetable(FloatArray wavetable, size_t maxTable = DEFAULT_MAX_TABLE): maxTable(maxTable) {
    setWavetable(wavetable);
  }
  AntialiasedWavetable(const AntialiasedWavetable&) = delete;
  AntialiasedWavetable& operator=(const AntialiasedWavetable&) = delete;
  ~AntialiasedWavetable(){
    deallocate();
  }
  /**
   * Builds the tables from one cycle of a waveform, any length from 2
   * samples, for every oscillator playing them. Reallocates the tables
   * when the wavetable's length, rounded up to a power of two, differs
   * from the last one's; the FFT scratch space is allocated for the build
   * and freed after it. The wavetable is read, not kept: rebuild() reads
   * it again.
   * @return false (and silence) if the wavetable is shorter than 2 samples
   */
  bool setWavetable(FloatArray wavetable);
  /** Builds the tables again from the wavetable's samples as they are now */
  bool rebuild(){
    return setWavetable(wave);
  }
  /** The wavetable the tables were last built from */
  FloatArray getWavetable() const {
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
  FloatArray getTable(size_t j) const {
    if(j >= levels)
      return FloatArray();
    return FloatArray(tables + offset[j], length[j]);
  }
  static AntialiasedWavetable* create(FloatArray wavetable, size_t maxTable = DEFAULT_MAX_TABLE){
    return new AntialiasedWavetable(wavetable, maxTable);
  }
  static void destroy(AntialiasedWavetable* tables){
    delete tables;
  }
};

/**
 * Band-limited wavetable oscillator: plays the mipmap of an
 * AntialiasedWavetable with linear interpolation. The oscillator either
 * plays a table set it is given, which any number of oscillators can share
 * (one set for all the voices of a polyphonic patch), or builds its own
 * from a wavetable (setWavetable(), or the constructor that takes one).
 * The tables' behaviour (a copy of the wavetable, without its DC, with the
 * band limit's overshoot) is described in AntialiasedWavetable.
 *
 * Mip selection. Level j plays alias free while K_j |dt| <= 1/2, dt the
 * phase increment in cycles a sample. The oscillator plays the brightest
 * alias-free level alone over the lower half of each octave and crossfades
 * to the next level over the upper half, so the crossfade is complete
 * before the brighter level's top harmonic reaches fs/2: the top harmonic
 * sits between fs/4 and fs/2. Past the last level (a single harmonic) the
 * output fades to silence by fs/2. With FM the level follows the modulated
 * increment, sample by sample. Over the upper half of each octave a sample
 * takes two table lookups, over the lower half one.
 */
class AntialiasedWavetableOscillator : public OscillatorTemplate<AntialiasedWavetableOscillator> {
public:
  static constexpr float begin_phase = 0;
  static constexpr float end_phase = 1;
  static constexpr size_t MAX_LEVELS = AntialiasedWavetable::MAX_LEVELS;
  static constexpr size_t DEFAULT_MAX_TABLE = AntialiasedWavetable::DEFAULT_MAX_TABLE;
private:
  size_t maxTable;
  AntialiasedWavetable* own = NULL;           // built by setWavetable()
  const AntialiasedWavetable* tables = NULL;  // played: own, or shared
  /** A mip choice: table a alone, or a crossfaded into b by fade (b NULL
   * past the last level); a NULL is silence */
  struct Mip {
    const float* a = NULL;
    const float* b = NULL;
    float scaleA = 0, scaleB = 0;
    float fade = 0;
  };
  Mip mip;                 // for mipIncrement
  float mipIncrement = -1;
  uint32_t mipGeneration = 0;

  /** The choice for a phase increment of inc cycles (inc >= 0) */
  static void choose(const AntialiasedWavetable* t, Mip& c, float inc){
    size_t levels = t->levels;
    c.a = c.b = NULL;
    c.fade = 0;
    if(levels == 0)
      return;
    // Level j is alias free up to v = 2 K_0 inc = 2^j. With v = m 2^e,
    // m in [1/2, 1), level e is the brightest alias-free one; over the
    // upper half octave, m from sqrt(1/2) to 1, it fades into level e + 1.
    // e and m are read from the float's bits, as frexpf() gives them.
    float v = t->twoK0 * inc;
    uint32_t bits;
    memcpy(&bits, &v, sizeof(bits));
    int e = int((bits >> 23) & 0xff) - 126;
    size_t level = 0;
    if(e >= 0){
      level = e;
      if(level >= levels)
        return;
      bits = (bits & 0x807fffff) | (126u << 23);
      float m;
      memcpy(&m, &bits, sizeof(m));
      c.fade = clamp((m - float(M_SQRT1_2)) * float(1 / (1 - M_SQRT1_2)), 0.0f, 1.0f);
    }
    c.a = t->tables + t->offset[level];
    c.scaleA = t->scale[level];
    if(level + 1 < levels){
      c.b = t->tables + t->offset[level + 1];
      c.scaleB = t->scale[level + 1];
    }
  }

  /** Forgets the choice if the tables were rebuilt since it was made */
  void checkGeneration(){
    if(tables->generation != mipGeneration){
      mipGeneration = tables->generation;
      mipIncrement = -1;
    }
  }

  static inline float lookup(const float* t, float scale, float p){
    float x = p * scale;
    size_t i = (size_t)x;
    float fr = x - i;
    return t[i] + fr * (t[i + 1] - t[i]);
  }

  /** Choice c at phase p, c.a not NULL */
  static inline float read(const Mip& c, float p){
    float y = lookup(c.a, c.scaleA, p);
    if(c.fade > 0){
      float d = c.b ? lookup(c.b, c.scaleB, p) : 0;
      y += c.fade * (d - y);
    }
    return y;
  }

  inline float sampleAt(float inc){
    if(tables == NULL)
      return 0;
    inc = fabsf(inc);
    checkGeneration();
    if(inc != mipIncrement){
      choose(tables, mip, inc);
      mipIncrement = inc;
    }
    return mip.a ? read(mip, phase) : 0;
  }

  /** p advanced by inc, |inc| < 1, in [0, 1) */
  static inline float step(float p, float inc){
    p += inc;
    if(p >= 1){
      p -= 1;
    }else if(p < 0){
      p += 1;
      if(p >= 1) // a tiny negative phase rounds up to 1
        p = 0;
    }
    return p;
  }

  /** p in [0, 1), for any p */
  static inline float wrap(float p){
    if(p >= 1 || p < 0){
      p -= floorf(p);
      if(p >= 1) // a tiny negative phase rounds up to 1
        p = 0;
    }
    return p;
  }

  inline void advance(float inc){
    phase = wrap(phase + inc);
  }

  void silence(float* out, size_t n, float inc);

public:
  AntialiasedWavetableOscillator(): maxTable(DEFAULT_MAX_TABLE) {}
  AntialiasedWavetableOscillator(float sr): maxTable(DEFAULT_MAX_TABLE) {
    setSampleRate(sr);
  }
  /**
   * Builds the oscillator's own tables.
   * @param sr sample rate
   * @param wavetable one cycle, any length from 2 samples
   * @param maxTable the longest table a level may take, a power of two
   */
  AntialiasedWavetableOscillator(float sr, FloatArray wavetable, size_t maxTable = DEFAULT_MAX_TABLE)
    : maxTable(maxTable) {
    setSampleRate(sr);
    setWavetable(wavetable);
  }
  /**
   * Plays a table set, which other oscillators may share; it must outlive
   * the oscillator.
   */
  AntialiasedWavetableOscillator(float sr, const AntialiasedWavetable* tables)
    : maxTable(DEFAULT_MAX_TABLE) {
    setSampleRate(sr);
    setTables(tables);
  }
  AntialiasedWavetableOscillator(const AntialiasedWavetableOscillator&) = delete;
  AntialiasedWavetableOscillator& operator=(const AntialiasedWavetableOscillator&) = delete;
  ~AntialiasedWavetableOscillator();
  /**
   * Builds the oscillator's own tables from one cycle of a waveform, any
   * length from 2 samples, and plays them (instead of a shared set). See
   * AntialiasedWavetable::setWavetable().
   * @return false (and silence) if the wavetable is shorter than 2 samples
   */
  bool setWavetable(FloatArray wavetable);
  /**
   * Plays a table set, which other oscillators may share, and frees the
   * oscillator's own. The set must outlive the oscillator; NULL is silence.
   */
  void setTables(const AntialiasedWavetable* shared);
  /** The table set played, NULL if none */
  const AntialiasedWavetable* getTables() const {
    return tables;
  }
  /** The wavetable the tables were last built from */
  FloatArray getWavetable(){
    return tables ? tables->getWavetable() : FloatArray();
  }
  size_t getLevels() const {
    return tables ? tables->getLevels() : 0;
  }
  /** K_j, the highest harmonic level j holds */
  size_t getHarmonics(size_t j) const {
    return tables ? tables->getHarmonics(j) : 0;
  }
  /** Level j, L_j samples */
  FloatArray getTable(size_t j){
    return tables ? tables->getTable(j) : FloatArray();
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
  /** A block at a fixed increment: one mip choice for the block */
  void generate(FloatArray output);
  /** A block with FM: the mip level follows the modulated increment */
  void generate(FloatArray output, FloatArray fm);
  static AntialiasedWavetableOscillator* create(float sr){
    return new AntialiasedWavetableOscillator(sr);
  }
  static AntialiasedWavetableOscillator* create(float sr, FloatArray wavetable, size_t maxTable = DEFAULT_MAX_TABLE){
    return new AntialiasedWavetableOscillator(sr, wavetable, maxTable);
  }
  static AntialiasedWavetableOscillator* create(float sr, const AntialiasedWavetable* tables){
    return new AntialiasedWavetableOscillator(sr, tables);
  }
  static void destroy(AntialiasedWavetableOscillator* osc){
    delete osc;
  }
};

#endif /* __AntialiasedWavetableOscillator_h__ */
