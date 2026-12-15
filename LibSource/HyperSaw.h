#ifndef __HyperSaw_h__
#define __HyperSaw_h__

#include <stdint.h>
#include "basicmaths.h"
#include "FloatArray.h"
#include "Oscillator.h"
#include "BlepOsc.h"
#include "Drift.h"

/**
 * Seven-saw supersaw on BlepOsc, with the detune and mix laws Szabo
 * measured on the Roland JP-8000 [Szabo 2010]: one centre saw at the set
 * frequency and three detuned below and three above it.
 *
 * - Detune, x in [0, 1]: voice k runs at f (1 + OFFSETS[k] D(x)). OFFSETS
 *   are Szabo's offsets at maximum detune (the outer pair about -202 and
 *   +177 cents); D(x) is his measured detune curve, read off its 17 points
 *   by linear interpolation (his 11th-order polynomial fit has coefficients
 *   near 1e5 and loses its accuracy in float32). Shallow and nearly linear
 *   to x = 0.5, steeper after, jumping from 0.39 to 1 over the last 1/16.
 * - Mix, x in [0, 1]: the centre gain falls linearly, -0.55366 x + 0.99785,
 *   and each side gain rises as a parabola, -0.73764 x^2 + 1.2841 x +
 *   0.044372; they are equal near x = 0.75. The output is LEVEL times the
 *   gain-weighted sum, LEVEL holding the largest possible sum (all seven
 *   in phase at mix 0.81) within [-1, 1].
 * - Phases (setPhaseMode, applied by trigger(), the note-on):
 *     FREE_RUNNING  trigger() does nothing; the voices start at random
 *                   phases and run on;
 *     RANDOM        each voice takes a new random phase (the JP-8000: the
 *                   phases then hold for the note, as Szabo found phase
 *                   movement within a note audible);
 *     RESET         every voice restarts at phase 0, for the same attack
 *                   each note (a flanging onset, Szabo's Fig. 19).
 *   A phase jump is not bandlimited: a step where the value changes, so
 *   trigger at a note-on, under a starting envelope. The phases come from
 *   a RandomSource seeded by setSeed(), so a render repeats exactly.
 * - Drift (setDrift): each voice's pitch takes its own Drift walk (Drift.h,
 *   seeded from the seed and the voice), read once a block; the voice's
 *   BlepOsc ramps its frequency over the block. With the amount 0 (the
 *   default) the ratios are exactly 1.
 * - Quality (setQuality): the BlepOsc kernel of every voice. FOUR_POINT
 *   (default) and TWO_POINT bandlimit each saw; NAIVE is the JP-8000's
 *   plain saws, with their aliasing.
 * - High-pass (setHighPass): a 2-pole Butterworth (TPT state-variable)
 *   high-pass on the sum, its cutoff tracking the set frequency, as Szabo
 *   found in the JP-8000 (he gives no order or Q). It removes the aliases
 *   of the naive saws that fall below the fundamental, and takes the centre
 *   fundamental down 3 dB. Off by default.
 *
 * Frequency, detune and drift reach each voice as its BlepOsc frequency,
 * ramped over the block; the gains are ramped over the block too, so
 * block-rate changes add no step. Latency is BlepOsc's (getLatency()).
 * Allocation only in create(): the voices, their drifts and a block buffer.
 */
class HyperSaw : public Oscillator {
public:
  enum PhaseMode { FREE_RUNNING, RANDOM, RESET };
  static constexpr int VOICES = 7;
  static constexpr int CENTRE = 3;
  /** Szabo's Table 1: each voice's frequency offset at maximum detune */
  static constexpr float OFFSETS[VOICES] = {
    -0.11002313f, -0.06288439f, -0.01952356f, 0.0f, 0.01991221f, 0.06216538f, 0.10745242f
  };
  /** Szabo's detune curve, measured at these 17 knob positions */
  static constexpr int CURVE_POINTS = 17;
  static constexpr float CURVE_X[CURVE_POINTS] = {
    0.0f, 0.055f, 0.118f, 0.181f, 0.244f, 0.307f, 0.370f, 0.433f, 0.496f,
    0.559f, 0.622f, 0.685f, 0.748f, 0.811f, 0.874f, 0.937f, 1.0f
  };
  static constexpr float CURVE_D[CURVE_POINTS] = {
    0.0f, 0.00967f, 0.02204f, 0.03396f, 0.04676f, 0.05913f, 0.07149f, 0.08385f, 0.09673f,
    0.12153f, 0.14713f, 0.19346f, 0.24342f, 0.29338f, 0.34335f, 0.3928f, 1.0f
  };
  /** The output scale: 1 over the largest gain sum, 4.152 at mix 0.8079 */
  static constexpr float LEVEL = 0.24f;

private:
  BlepOsc** osc;
  Drift** drift;
  float* buffer;
  size_t bufferSize;
  RandomSource rng;
  float sr;
  float freq = 0;
  float detune = 0, mix = 0;
  float spread = 0; // D(detune)
  float driftCents = 0;
  PhaseMode phaseMode = RANDOM;
  bool highPass = false;
  float gain[VOICES];   // the gains reached at the end of the last block
  float s1 = 0, s2 = 0; // high-pass state

  void randomisePhases(){
    for(int k = 0; k < VOICES; ++k)
      osc[k]->setPhase(rng.nextFloat() * float(2 * M_PI));
  }

  // the TPT state-variable high-pass, Butterworth (k = sqrt 2), at fc
  void filter(float* out, size_t n, float fc){
    const float g = tanf(float(M_PI) * min(fc / sr, 0.49f));
    const float k = 1.414213562f;
    const float a = 1.0f / (1.0f + g * (g + k));
    for(size_t i = 0; i < n; ++i){
      float hp = (out[i] - (g + k) * s1 - s2) * a;
      float v1 = g * hp;
      float bp = v1 + s1;
      s1 = bp + v1;
      float v2 = g * bp;
      s2 += 2 * v2;
      out[i] = hp;
    }
  }

  void chunk(float* out, size_t n, float* g0, const float* inc){
    for(int k = 0; k < VOICES; ++k){
      float ratio = 1.0f + OFFSETS[k] * spread;
      if(driftCents > 0){
        ratio *= drift[k]->getPitchRatio();
        drift[k]->advance(n);
      }
      osc[k]->setFrequency(freq * ratio);
      FloatArray tmp(buffer, n);
      osc[k]->generate(tmp);
      const float g = g0[k], d = inc[k];
      const int len = n;
      if(d == 0){
        if(k == 0)
          for(int i = 0; i < len; ++i)
            out[i] = g * buffer[i];
        else
          for(int i = 0; i < len; ++i)
            out[i] += g * buffer[i];
      }else{
        // the ramp's value computed at each sample, not accumulated, so the
        // loop carries no dependency
        if(k == 0)
          for(int i = 0; i < len; ++i)
            out[i] = (g + d * (i + 1)) * buffer[i];
        else
          for(int i = 0; i < len; ++i)
            out[i] += (g + d * (i + 1)) * buffer[i];
      }
      g0[k] = g + d * len;
    }
  }

public:
  HyperSaw(float sr, BlepOsc** osc, Drift** drift, float* buffer, size_t bufferSize, uint32_t seed = 0)
    : osc(osc), drift(drift), buffer(buffer), bufferSize(bufferSize), rng(seed), sr(sr) {
    for(int k = 0; k < VOICES; ++k){
      osc[k]->setWaveform(BlepOsc::SAW);
      drift[k]->setSeed(seed * VOICES + k);
    }
    for(int k = 0; k < VOICES; ++k)
      gain[k] = getVoiceGain(k) * LEVEL;
    randomisePhases();
  }

  /** The detune curve D(x), x in [0, 1] */
  static float detuneCurve(float x){
    x = clamp(x, 0.0f, 1.0f);
    int i = 1;
    while(i < CURVE_POINTS - 1 && x > CURVE_X[i])
      ++i;
    float t = (x - CURVE_X[i - 1]) / (CURVE_X[i] - CURVE_X[i - 1]);
    return CURVE_D[i - 1] + t * (CURVE_D[i] - CURVE_D[i - 1]);
  }
  /** Szabo's centre gain at mix x */
  static float centreGain(float x){
    return -0.55366f * x + 0.99785f;
  }
  /** Szabo's gain of each side voice at mix x */
  static float sideGain(float x){
    return (-0.73764f * x + 1.2841f) * x + 0.044372f;
  }

  void setSampleRate(float value){
    sr = value;
    for(int k = 0; k < VOICES; ++k){
      osc[k]->setSampleRate(value);
      drift[k]->setSampleRate(value);
    }
  }
  float getSampleRate() const {
    return sr;
  }
  /** The centre frequency in Hz; each voice is held to +-sr/2 */
  void setFrequency(float value){
    freq = value;
  }
  float getFrequency(){
    return freq;
  }
  /** Detune knob, 0 to 1, on Szabo's curve */
  void setDetune(float x){
    detune = clamp(x, 0.0f, 1.0f);
    spread = detuneCurve(detune);
  }
  float getDetune() const {
    return detune;
  }
  /** Mix knob, 0 to 1: the centre against the six side voices */
  void setMix(float x){
    mix = clamp(x, 0.0f, 1.0f);
  }
  float getMix() const {
    return mix;
  }
  /** Voice k's frequency over the centre's, without drift */
  float getVoiceRatio(int k) const {
    return 1.0f + OFFSETS[k] * spread;
  }
  /** Voice k's gain at the current mix, before LEVEL */
  float getVoiceGain(int k) const {
    return k == CENTRE ? centreGain(mix) : sideGain(mix);
  }
  BlepOsc* getVoice(int k){
    return osc[k];
  }
  void setPhaseMode(PhaseMode mode){
    phaseMode = mode;
  }
  PhaseMode getPhaseMode() const {
    return phaseMode;
  }
  void setQuality(BlepOsc::Quality q){
    for(int k = 0; k < VOICES; ++k)
      osc[k]->setQuality(q);
  }
  BlepOsc::Quality getQuality() const {
    return osc[0]->getQuality();
  }
  size_t getLatency() const {
    return osc[0]->getLatency();
  }
  /** Per-voice pitch drift bound in cents (0, the default, is off) and the
   * walks' rate in Hz (Drift::setRate) */
  void setDrift(float cents, float rate = 0.5f){
    driftCents = clamp(cents, 0.0f, Drift::MAX_CENTS);
    for(int k = 0; k < VOICES; ++k){
      drift[k]->setDetune(driftCents);
      drift[k]->setRate(rate);
    }
  }
  float getDrift() const {
    return driftCents;
  }
  void setHighPass(bool on){
    if(on && !highPass)
      s1 = s2 = 0;
    highPass = on;
  }
  bool getHighPass() const {
    return highPass;
  }
  /** Restart the phase sequence and the drifts from this seed */
  void setSeed(uint32_t seed){
    rng.setSeed(seed);
    for(int k = 0; k < VOICES; ++k)
      drift[k]->setSeed(seed * VOICES + k);
  }
  /** A note-on: sets the phases as the phase mode says */
  void trigger(){
    if(phaseMode == RANDOM)
      randomisePhases();
    else if(phaseMode == RESET)
      reset();
  }
  /** Every voice to the phase (radians), not bandlimited */
  void setPhase(float p){
    for(int k = 0; k < VOICES; ++k)
      osc[k]->setPhase(p);
  }
  /** The centre voice's phase */
  float getPhase(){
    return osc[CENTRE]->getPhase();
  }
  /** Every voice to phase 0, and the high-pass cleared */
  void reset(){
    for(int k = 0; k < VOICES; ++k)
      osc[k]->reset();
    s1 = s2 = 0;
  }

  /** One sample, the frequency scaled by (1 + fm); parameters apply at once */
  float generate(float fm){
    float out = 0;
    for(int k = 0; k < VOICES; ++k){
      float ratio = getVoiceRatio(k);
      if(driftCents > 0){
        ratio *= drift[k]->getPitchRatio();
        drift[k]->advance(1);
      }
      osc[k]->setFrequency(freq * ratio);
      gain[k] = getVoiceGain(k) * LEVEL;
      out += gain[k] * osc[k]->generate(fm);
    }
    if(highPass)
      filter(&out, 1, freq * (1 + fm));
    return out;
  }
  float generate(){
    return generate(0.0f);
  }
  void generate(FloatArray output){
    float* out = output.getData();
    size_t n = output.getSize();
    if(n == 0)
      return;
    float inc[VOICES];
    for(int k = 0; k < VOICES; ++k)
      inc[k] = (getVoiceGain(k) * LEVEL - gain[k]) / n;
    for(size_t i = 0; i < n; i += bufferSize)
      chunk(out + i, min(bufferSize, n - i), gain, inc);
    for(int k = 0; k < VOICES; ++k)
      gain[k] = getVoiceGain(k) * LEVEL;
    if(highPass)
      filter(out, n, freq);
  }

  static HyperSaw* create(float sr, size_t blockSize, uint32_t seed = 0){
    BlepOsc** osc = new BlepOsc*[VOICES];
    Drift** drift = new Drift*[VOICES];
    for(int k = 0; k < VOICES; ++k){
      osc[k] = BlepOsc::create(sr);
      drift[k] = Drift::create(sr);
    }
    float* buffer = new float[blockSize];
    return new HyperSaw(sr, osc, drift, buffer, blockSize, seed);
  }
  static void destroy(HyperSaw* obj){
    for(int k = 0; k < VOICES; ++k){
      BlepOsc::destroy(obj->osc[k]);
      Drift::destroy(obj->drift[k]);
    }
    delete[] obj->osc;
    delete[] obj->drift;
    delete[] obj->buffer;
    delete obj;
  }
};

#endif /* __HyperSaw_h__ */
