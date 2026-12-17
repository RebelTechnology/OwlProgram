#ifndef __FDNToneCorrector_h__
#define __FDNToneCorrector_h__

#include <stddef.h>
#include "basicmaths.h"
#include "T60Filter.h"

/**
 * An FDN's tone corrector T (Jot 1992), which undoes the colour the
 * attenuation gives: the energy the loop returns at f is the sum of its
 * per-pass energies, E(f) = mean over lines of g_i^2 / (1 - g_i^2) with g_i
 * line i's gain at f, which Jot approximates as proportional to T60(f).
 * T has |T(f)|^2 = E(1 kHz) / E(f) at the octave band centres, built from
 * the same filter design as the lines (a T60Filter with gains of
 * -10 log10(E(f) / Emin) dB, and a scalar make-up), so the energy of every
 * octave matches that of the 1 kHz octave. For the corrector, T60s are
 * clamped to MIN_T60 .. MAX_T60.
 *
 * This is the design and the make-up gain; the FDN holds the filters, one
 * per output, and sums the lines' energies.
 */
class FDNToneCorrector {
public:
  static constexpr size_t BANDS = T60Filter::BANDS;
  /** The T60 range the corrector designs for: a frozen band would need infinite correction */
  static constexpr float MAX_T60 = 60.0f;
  static constexpr float MIN_T60 = 1e-3f;

  /**
   * One line's energy in a band, relative across bands: a line returns
   * g^2 + g^4 + ... = g^2 / (1 - g^2) of an echo's energy, g its per-pass
   * gain over delay samples at the band's T60. For small losses this is
   * proportional to T60 (Jot); at short T60s, the first pass's loss counts
   * as well.
   */
  static float lineEnergy(float t60, float delay, float sr){
    const float t = t60 > MIN_T60 ? min(t60, MAX_T60) : MIN_T60;
    float g2 = exp10f(T60Filter::gainDb(t, delay, sr) / 10.0f);
    return g2 / max(1.0f - g2, 1e-9f);
  }

  /**
   * From each band's energy e, BANDS values: the corrector's octave T60s
   * for a T60Filter over a delay of sr samples (gain -60 / t60 dB), giving
   * -10 log10(E(f) / Emin) dB, into t; returns the make-up amplitude
   * sqrt(E(reference band) / Emin).
   */
  static float design(const float* e, size_t reference, float* t){
    float bottom = 0;
    for(size_t k = 0; k < BANDS; ++k)
      bottom = k == 0 ? e[k] : min(bottom, e[k]);
    for(size_t k = 0; k < BANDS; ++k){
      float db = 10.0f * log10f(e[k] / bottom);
      t[k] = db > 0 ? 60.0f / db : INFINITY;
    }
    return sqrtf(e[reference] / bottom);
  }

  /** Move the make-up gain to target, ramped linearly over ramp samples; at once if snap or ramp is 0 */
  void setGain(float target, size_t ramp, bool snap){
    gainTarget = target;
    if(snap || ramp == 0){
      gain = gainTarget;
      gainLeft = 0;
    }else{
      gainStep = (gainTarget - gain) / ramp;
      gainLeft = ramp;
    }
  }
  /** The make-up gain's target */
  float getGain() const {
    return gainTarget;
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

private:
  float gain = 1, gainTarget = 1, gainStep = 0;
  size_t gainLeft = 0;
};

#endif // __FDNToneCorrector_h__
