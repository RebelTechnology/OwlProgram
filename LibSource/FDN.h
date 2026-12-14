#ifndef __FDN_h__
#define __FDN_h__

#include <string.h>
#include "basicmaths.h"
#include "SignalProcessor.h"
#include "DelayLine.h"
#include "Mixer.h"
#include "T60Filter.h"

/**
 * A feedback delay network of N lines (Jot & Chaigne 1991): line i delays
 * by m_i samples, its output passes its attenuation filter, an orthogonal
 * N x N matrix mixes the filtered outputs, and the input, scaled by the
 * input gains b, is added before they go back into the lines:
 *
 *   y_i(n) = h_i * s_i(n - m_i),   s(n) = A y(n) + b x(n),   out(n) = T * (c^T y(n))
 *
 * Attenuation is the T60Filter design of every line, set from octave band
 * T60 targets: line i gets the gain -60 m_i / (fs T60(f)) dB per pass, so
 * every mode decays in T60(f) whatever line it lives in (OnePoleT60Filter,
 * ShelfT60Filter or TwoStageT60Filter; the default is the two-stage, the
 * one accurate at every band).
 *
 * The tone corrector T (Jot 1992) undoes the colour the attenuation gives:
 * the energy the loop returns at f is the sum of its per-pass energies,
 * E(f) = mean over lines of g_i^2 / (1 - g_i^2) with g_i line i's gain at f,
 * which Jot approximates as proportional to T60(f). T has
 * |T(f)|^2 = E(1 kHz) / E(f) at the octave band centres, built from the
 * same filter design as the lines (a T60Filter with gains of
 * -10 log10(E(f) / Emin) dB, and a scalar make-up), so the energy of every
 * octave matches that of the 1 kHz octave. For the corrector, T60s are
 * clamped to MIN_T60 .. CORRECTOR_MAX_T60. setToneCorrection(false) leaves
 * it out (and saves two filters' cost).
 *
 * Lossless mode bypasses the attenuation filters and the tone corrector:
 * with an orthogonal matrix the energy stored in the lines then holds to
 * float rounding (an infinite reverb). The matrix is a Mixer (Hadamard by
 * default) or, with setTimeVarying(true), the TVMatrix around it.
 *
 * Default delays, in samples at 48 kHz, are primes (so pairwise co-prime)
 * spread log-uniformly, with a geometric standard deviation of 1.35-1.39 and
 * no two different sets of up to 4 lines (2 lines at N = 16) with the same
 * total delay (Schlecht & Habets 2017):
 *
 * | N  | Delays (samples)                                                       | Mean   |
 * |----|------------------------------------------------------------------------|--------|
 * | 4  | 1231 1627 2243 2909                                                    | 41.7 ms |
 * | 8  | 1031 1097 1307 1483 1733 1933 2081 2591                                | 34.5 ms |
 * | 16 | 727 761 797 829 971 997 1061 1187 1231 1307 1429 1511 1583 1801 1987 2027 | 26.3 ms |
 *
 * Default gains are +-1/sqrt(N) sign patterns with flat Hadamard spectra, so
 * the Hadamard matrix spreads the input over every line on the first pass;
 * the two output patterns are orthogonal (decorrelated left and right).
 *
 * Changes: setT60() redesigns every line filter and the corrector (for the
 * two-stage, about 400 log10f and three 10 x 10 solves each: on a parameter
 * change, not every block); the coefficients then ramp over the filters'
 * ramp length (setRampLength, default 1024 samples), and so does the
 * corrector's make-up gain. setDelays() changes the line lengths at once:
 * the read jumps and clicks, so change delays while silent or under a
 * crossfade, not as a live control.
 *
 * Processing runs in chunks of at most CHUNK samples and no longer than the
 * shortest delay, so a delay of one sample works (at one sample per chunk).
 * Nothing is allocated outside create().
 *
 * Memory: line i takes the next power of two above m_i floats (the default
 * delays: 48, 80 and 104 kB at N = 4, 8, 16, which land in SDRAM); the
 * two-stage filters 2.2 kB each (N + 2 of them) and the scratch N * CHUNK
 * floats. create() allocates the FDN object (matrix, gains) first, then the
 * filters and scratch, then the lines, so the hot state takes the fast
 * heap segments. Host cycles per sample for each N:
 * Tools/bench/FDNBench.cpp.
 */
template<size_t N, class Attenuation = TwoStageT60Filter>
class FDN : public SignalProcessor {
  static_assert(N == 4 || N == 8 || N == 16, "FDN: N must be 4, 8 or 16");
public:
  static constexpr size_t BANDS = T60Filter::BANDS;
  static constexpr size_t CHUNK = 32;
  /** The corrector's reference band, 1 kHz, whose level it keeps */
  static constexpr size_t REFERENCE_BAND = 5;
  /** The T60 range the corrector designs for: a frozen band would need infinite correction */
  static constexpr float CORRECTOR_MAX_T60 = 60.0f;
  static constexpr float MIN_T60 = 1e-3f;

  static const int* getDefaultDelays(){
    static const int d4[] = {1231, 1627, 2243, 2909};
    static const int d8[] = {1031, 1097, 1307, 1483, 1733, 1933, 2081, 2591};
    static const int d16[] = {727, 761, 797, 829, 971, 997, 1061, 1187,
                              1231, 1307, 1429, 1511, 1583, 1801, 1987, 2027};
    return N == 4 ? d4 : N == 8 ? d8 : d16;
  }

private:
  float sr;
  DelayLine<DELAY_INTEGER>* lines[N];
  Attenuation* filters[N];
  Attenuation* corrector[2];
  int delays[N];
  int minDelay;
  float t60s[BANDS];
  float b[N], cl[N], cr[N];
  Mixer<N> mixer;
  TVMatrix<N> tv;
  bool timeVarying = false;
  bool lossless = false;
  bool correcting = true;
  float* scratch;
  float* bufs[N];
  // corrector make-up gain, ramped linearly over `gainLeft` samples
  float gain, gainTarget, gainStep;
  size_t gainLeft = 0;
  size_t ramp = T60Filter::DEFAULT_RAMP;

  static Attenuation* makeFilter(TwoStageT60Filter*, float sr, float delay, const float* bands){
    return TwoStageT60Filter::create(sr, delay, bands);
  }
  template<class F>
  static Attenuation* makeFilter(F*, float sr, float delay, const float* bands){
    return F::create(sr, delay, bands[0], bands[BANDS - 1]);
  }
  static void design(TwoStageT60Filter* f, const float* bands, float delay){
    f->setT60(bands, delay);
  }
  template<class F>
  static void design(F* f, const float* bands, float delay){
    f->setDelay(delay);
    f->setT60(bands);
  }

  /**
   * Energy of one octave band of the response, relative across bands: line
   * i returns g_i^2 + g_i^4 + ... = g_i^2 / (1 - g_i^2) of an echo's energy,
   * g_i its per-pass gain there, averaged over the lines. For small losses
   * this is proportional to T60 (Jot); at short T60s, the first pass's loss
   * counts as well.
   */
  float bandEnergy(float t60) const {
    float t = t60 > MIN_T60 ? min(t60, CORRECTOR_MAX_T60) : MIN_T60;
    float e = 0;
    for(size_t i = 0; i < N; ++i){
      float g2 = exp10f(T60Filter::gainDb(t, (float)delays[i], sr) / 10.0f);
      e += g2 / max(1.0f - g2, 1e-9f);
    }
    return e;
  }

  /**
   * The corrector's octave T60s for a T60Filter over a delay of sr samples
   * (gain -60 / t60 dB), giving -10 log10(E(f) / Emin) dB; returns the
   * make-up amplitude sqrt(E(1 kHz) / Emin).
   */
  float correctorDesign(float* t) const {
    float e[BANDS];
    float bottom = 0;
    for(size_t k = 0; k < BANDS; ++k){
      e[k] = bandEnergy(t60s[k]);
      bottom = k == 0 ? e[k] : min(bottom, e[k]);
    }
    for(size_t k = 0; k < BANDS; ++k){
      float db = 10.0f * log10f(e[k] / bottom);
      t[k] = db > 0 ? 60.0f / db : INFINITY;
    }
    return sqrtf(e[REFERENCE_BAND] / bottom);
  }

  void redesign(bool snap){
    for(size_t i = 0; i < N; ++i)
      design(filters[i], t60s, (float)delays[i]);
    float t[BANDS];
    gainTarget = correctorDesign(t);
    for(size_t c = 0; c < 2; ++c)
      design(corrector[c], t, sr);
    if(snap || ramp == 0){
      gain = gainTarget;
      gainLeft = 0;
    }else{
      gainStep = (gainTarget - gain) / ramp;
      gainLeft = ramp;
    }
  }

  /** Scale by the make-up gain, ramping it; right may be NULL */
  void applyGain(float* left, float* right, size_t len){
    size_t n = 0;
    for(; n < len && gainLeft > 0; ++n, --gainLeft){
      gain += gainStep;
      left[n] *= gain;
      if(right)
        right[n] *= gain;
    }
    if(gainLeft == 0)
      gain = gainTarget;
    for(size_t i = n; i < len; ++i)
      left[i] *= gain;
    if(right)
      for(size_t i = n; i < len; ++i)
        right[i] *= gain;
  }

  void updateMinDelay(){
    minDelay = delays[0];
    for(size_t i = 1; i < N; ++i)
      minDelay = min(minDelay, delays[i]);
  }

  /** One chunk of len <= min(CHUNK, minDelay) samples; right may be NULL */
  void processChunk(const float* in, float* left, float* right, size_t len){
    for(size_t i = 0; i < N; ++i){
      // read before write: the sample m_i back from the one this chunk's write starts at
      lines[i]->read(bufs[i], len, DelayTime((int32_t)(delays[i] - (int)len), 0.0f));
      if(!lossless)
        filters[i]->process(bufs[i], bufs[i], len);
    }
    for(size_t n = 0; n < len; ++n){
      float l = 0, r = 0;
      for(size_t i = 0; i < N; ++i){
        l += cl[i] * bufs[i][n];
        r += cr[i] * bufs[i][n];
      }
      left[n] = l;
      if(right)
        right[n] = r;
    }
    if(timeVarying)
      tv.process(bufs, bufs, len);
    else
      mixer.process(bufs, bufs, len);
    for(size_t i = 0; i < N; ++i){
      float* s = bufs[i];
      const float bi = b[i];
      for(size_t n = 0; n < len; ++n)
        s[n] += bi * in[n];
      lines[i]->write(s, len);
    }
  }

  void run(const float* in, float* left, float* right, size_t len, bool stereo){
    size_t chunk = min(CHUNK, (size_t)minDelay);
    // the output is written after the input is read: in may be left or right
    float x[CHUNK];
    for(size_t n = 0; n < len; n += chunk){
      size_t k = min(chunk, len - n);
      memcpy(x, in + n, k * sizeof(float));
      processChunk(x, left + n, stereo ? right + n : NULL, k);
    }
    if(!lossless && correcting){
      corrector[0]->process(left, left, len);
      if(stereo)
        corrector[1]->process(right, right, len);
      applyGain(left, stereo ? right : NULL, len);
    }
  }

  FDN(float sr, const float* bands): sr(sr), tv(sr) {
    memcpy(t60s, bands, sizeof(t60s));
    memcpy(delays, getDefaultDelays(), sizeof(delays));
    updateMinDelay();
    const float g = 1.0f / sqrtf((float)N);
    const char* pb = N == 4 ? "+-++" : N == 8 ? "+++++-+-" : "++++++--+-+--++-";
    const char* pl = N == 4 ? "+++-" : N == 8 ? "++++++--" : "++++++--+-+-+--+";
    const char* pr = N == 4 ? "++-+" : N == 8 ? "++++--++" : "++++++---+-+-++-";
    for(size_t i = 0; i < N; ++i){
      b[i] = pb[i] == '+' ? g : -g;
      cl[i] = pl[i] == '+' ? g : -g;
      cr[i] = pr[i] == '+' ? g : -g;
    }
    gain = gainTarget = 1;
    gainStep = 0;
  }

public:
  float getSampleRate() const {
    return sr;
  }

  /** Octave band T60s in seconds, BANDS values, 31.25 Hz first; INFINITY freezes a band */
  void setT60(const float* bands){
    memcpy(t60s, bands, sizeof(t60s));
    redesign(false);
  }
  /** The same T60 at every band */
  void setT60(float seconds){
    for(size_t k = 0; k < BANDS; ++k)
      t60s[k] = seconds;
    redesign(false);
  }
  const float* getT60() const {
    return t60s;
  }

  /**
   * Line lengths in samples, N values, each clamped to 1 .. getMaxDelay();
   * redesigns the line filters for the new lengths. The reads jump.
   */
  void setDelays(const int* samples){
    for(size_t i = 0; i < N; ++i)
      delays[i] = max(1, min(samples[i], (int)getMaxDelay(i)));
    updateMinDelay();
    redesign(false);
  }
  int getDelay(size_t i) const {
    return delays[i];
  }
  /** The longest delay line i can hold */
  size_t getMaxDelay(size_t i) const {
    return lines[i]->getSize() - 1;
  }

  /** Input gains b, N values */
  void setInputGains(const float* gains){
    memcpy(b, gains, sizeof(b));
  }
  const float* getInputGains() const {
    return b;
  }
  /** Output gains c of the left (mono) and right outputs, N values each */
  void setOutputGains(const float* left, const float* right){
    memcpy(cl, left, sizeof(cl));
    if(right)
      memcpy(cr, right, sizeof(cr));
  }
  const float* getOutputGains(size_t channel) const {
    return channel ? cr : cl;
  }

  /** The static matrix, and the base of the time-varying one */
  void setMatrix(MixerType type){
    mixer.setType(type);
    tv.setType(type);
  }
  MixerType getMatrix() const {
    return mixer.getType();
  }
  /** Mix through getTVMatrix() (rate and depth set there) instead of the static Mixer */
  void setTimeVarying(bool value){
    timeVarying = value;
  }
  bool isTimeVarying() const {
    return timeVarying;
  }
  TVMatrix<N>& getTVMatrix(){
    return tv;
  }

  /** Bypass the attenuation filters and the tone corrector */
  void setLossless(bool value){
    lossless = value;
  }
  bool isLossless() const {
    return lossless;
  }

  /** Switch the tone corrector (on by default) */
  void setToneCorrection(bool value){
    correcting = value;
  }
  bool isToneCorrection() const {
    return correcting;
  }

  /** Ramp length of later coefficient changes, in samples */
  void setRampLength(size_t samples){
    ramp = samples;
    for(size_t i = 0; i < N; ++i)
      filters[i]->setRampLength(samples);
    corrector[0]->setRampLength(samples);
    corrector[1]->setRampLength(samples);
  }

  Attenuation* getFilter(size_t i){
    return filters[i];
  }
  Attenuation* getCorrector(size_t channel){
    return corrector[channel];
  }
  /** The corrector's make-up gain (target) */
  float getCorrectorGain() const {
    return gainTarget;
  }
  DelayLine<DELAY_INTEGER>* getDelayLine(size_t i){
    return lines[i];
  }

  /** Clear the lines and every filter state, keeping the design */
  void reset(){
    for(size_t i = 0; i < N; ++i){
      lines[i]->clear();
      filters[i]->reset();
    }
    corrector[0]->reset();
    corrector[1]->reset();
    tv.reset();
  }

  using SignalProcessor::process;
  float process(float input) override {
    float output;
    process(&input, &output, 1);
    return output;
  }
  void process(FloatArray input, FloatArray output) override {
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }
  /** Mono in, the left output out; out may be in */
  void process(const float* in, float* out, size_t len){
    run(in, out, NULL, len, false);
  }
  /** Mono in, both outputs; in may be left or right */
  void process(const float* in, float* left, float* right, size_t len){
    run(in, left, right, len, true);
  }

  /**
   * An FDN with lines long enough for maxDelay samples (0: the default
   * delays), designed for the octave T60s `bands` (NULL: 2 s everywhere)
   */
  static FDN<N, Attenuation>* create(float sr, const float* bands = NULL, size_t maxDelay = 0){
    float t[BANDS], c[BANDS];
    for(size_t k = 0; k < BANDS; ++k){
      t[k] = bands ? bands[k] : 2.0f;
      c[k] = INFINITY;
    }
    // what every sample touches first, the long lines last
    FDN<N, Attenuation>* obj = new FDN<N, Attenuation>(sr, t);
    for(size_t i = 0; i < N; ++i)
      obj->filters[i] = makeFilter((Attenuation*)NULL, sr, (float)obj->delays[i], t);
    for(size_t ch = 0; ch < 2; ++ch)
      obj->corrector[ch] = makeFilter((Attenuation*)NULL, sr, sr, c);
    obj->scratch = new float[N * CHUNK];
    for(size_t i = 0; i < N; ++i){
      obj->bufs[i] = obj->scratch + i * CHUNK;
      obj->lines[i] = DelayLine<DELAY_INTEGER>::create(max((size_t)obj->delays[i], maxDelay) + 1);
    }
    obj->redesign(true);
    return obj;
  }
  static void destroy(FDN<N, Attenuation>* obj){
    for(size_t i = 0; i < N; ++i){
      DelayLine<DELAY_INTEGER>::destroy(obj->lines[i]);
      Attenuation::destroy(obj->filters[i]);
    }
    Attenuation::destroy(obj->corrector[0]);
    Attenuation::destroy(obj->corrector[1]);
    delete[] obj->scratch;
    delete obj;
  }
};

#endif // __FDN_h__
