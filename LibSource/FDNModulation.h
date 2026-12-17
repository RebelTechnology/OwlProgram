#ifndef __FDNModulation_h__
#define __FDNModulation_h__

#include <stdint.h>
#include "basicmaths.h"
#include "DelayLine.h"
#include "DspHelpers.h"
#include "RandomLFO.h"
#include "T60Filter.h"

// Code that FDN types share, out of line so that one copy serves them all
// (OWL2's PATCHRAM holds several), and not cloned per call site either
#ifndef FDN_SHARED
#if defined(__clang__)
#define FDN_SHARED __attribute__((noinline)) inline
#else
#define FDN_SHARED __attribute__((noinline, noclone)) inline
#endif
#endif

/** The weights of a read at fraction f: Hermite or, if lagrange, Lagrange-3 (as DelayLine's) */
static inline __attribute__((always_inline)) void fdnInterpolationWeights(float f, bool lagrange, float* w){
  if(lagrange)
    lagrange3Weights(f, w);
  else
    hermiteWeights(f, w);
}

/**
 * One line, data[mask + 1] with the next write at w: out[n] is the sample
 * at delay centre + o[n] (integer and fraction) from chunk sample n, whose
 * input is written at w + n, through Hermite or, if lagrange, Lagrange-3
 * weights
 */
FDN_SHARED void fdnFractionalRead(const float* data, size_t mask, size_t w, float* out,
                                                        int centre, const float* o, size_t len, bool lagrange){
  for(size_t n = 0; n < len; ++n){
    const float fl = floorf(o[n]);
    const float f = o[n] - fl;
    float k[4];
    fdnInterpolationWeights(f, lagrange, k);
    // the sample at delay base
    const size_t b = w + n - (size_t)(centre + (int)fl);
    out[n] = k[0] * data[(b + 1) & mask] + k[1] * data[b & mask]
      + k[2] * data[(b - 1) & mask] + k[3] * data[(b - 2) & mask];
  }
}

/**
 * One line's chunk of len <= 32 samples, control samples past the control
 * point whose offset was from, the next one's to, period samples apart:
 * the read at delay into out and, if fadeOut, the one at target into it
 */
FDN_SHARED void fdnModulatedRead(DelayLine<NO_INTERPOLATION>* line, float* out, float* fadeOut,
                                                       int delay, int target, float from, float to, size_t control,
                                                       size_t period, size_t len, bool lagrange){
  float o[32];
  const float slope = (to - from) / (float)period;
  for(size_t n = 0; n < len; ++n)
    o[n] = from + slope * (float)(control + n);
  const float* data = line->getData();
  const size_t mask = line->getSize() - 1, w = line->getWriteIndex();
  fdnFractionalRead(data, mask, w, out, delay, o, len, lagrange);
  if(fadeOut)
    fdnFractionalRead(data, mask, w, fadeOut, target, o, len, lagrange);
}

/**
 * The spans of n lines' offsets (the depth, or the offset already reached,
 * as far as the line holds: lo - 2 below and the line's size above the
 * delays lo .. hi, old and new) and their offsets clamped to them; returns
 * the chunk limit, bound less each span and the newer tap, at least 1
 */
FDN_SHARED int fdnModulationSpans(size_t n, DelayLine<NO_INTERPOLATION>* const* lines,
                                                        const int* delays, const int* target, float depth,
                                                        float* span, float* from, float* to, int bound){
  int limit = bound;
  for(size_t i = 0; i < n; ++i){
    const int lo = min(delays[i], target[i]), hi = max(delays[i], target[i]);
    const float room = (float)max(0, min(lo - 2, (int)lines[i]->getSize() - 3 - hi));
    const float reach = max(depth, max(fabsf(from[i]), fabsf(to[i])));
    span[i] = min(reach, room);
    from[i] = max(-span[i], min(span[i], from[i]));
    to[i] = max(-span[i], min(span[i], to[i]));
    limit = min(limit, lo - (int)ceilf(span[i]) - 1);
  }
  return max(limit, 1);
}

/**
 * The next control point of n lines: each offset moves towards depth
 * times its LFO, within its span, by at most step; true if depth is 0 and
 * every offset is 0 and was at the last point
 */
FDN_SHARED bool fdnModulationStep(size_t n, RandomLFO* wander, const float* span,
                                                        float* from, float* to, float depth, float step){
  bool still = depth == 0;
  for(size_t i = 0; i < n; ++i){
    const float aim = max(-span[i], min(span[i], depth * wander[i].generate()));
    from[i] = to[i];
    to[i] += max(-step, min(step, aim - to[i]));
    still = still && from[i] == 0 && to[i] == 0;
  }
  return still;
}

/**
 * Where, as a fraction of each octave band centre, fdnInterpolationLoss
 * takes the loss the line filters make up. The loss climbs steeply through
 * the top octaves (Hermite: 0.44 dB at 11 kHz, 1.5 at 16, 5.1 at 22), and
 * the filters' make-up follows the band centres smoothly, so made up at
 * the centres it overshoots in the lower half of each octave, whose slower
 * decay the octave's T60 follows: for T60s from 3 s at 31.25 Hz to 0.5 s at
 * 16 kHz the 16 kHz octave then decays 11-15% long. At 0.9 times the centre
 * the 8 and 16 kHz octaves land within 2.1% (calibrated at 0.3 ms, 2.5 Hz).
 */
constexpr float FDN_LOSS_FREQUENCY = 0.9f;

/**
 * The modulated reads' mean loss in dB per pass (positive) for each octave
 * band, at FDN_LOSS_FREQUENCY times its centre, into
 * loss[T60Filter::BANDS]: -20 log10 |H_f| averaged over the fractions f
 * that offsets spread evenly over [-depth, depth] samples pass through
 * (every fraction alike from a sample's depth up; near 0 and 1 only below
 * that). Above 0.45 sr, the loss at 0.45 sr.
 */
FDN_SHARED void fdnInterpolationLoss(float sr, float depth, bool lagrange, float* loss){
  constexpr size_t B = T60Filter::BANDS;
  constexpr size_t K = 32;
  float c1[B], s1[B], c2[B], s2[B];
  for(size_t k = 0; k < B; ++k){
    const float w = 2 * (float)M_PI * min(T60Filter::getBandFrequency(k) * FDN_LOSS_FREQUENCY, 0.45f * sr) / sr;
    c1[k] = cosf(w);
    s1[k] = sinf(w);
    c2[k] = cosf(2 * w);
    s2[k] = sinf(2 * w);
    loss[k] = 0;
  }
  float total = 0;
  for(size_t j = 0; j < K; ++j){
    const float f = ((float)j + 0.5f) * (1.0f / K);
    // how many whole-sample shifts of f lie in [-d, d]: 2 for every f at d = 1
    const float d = min(depth, 1.0f);
    const float count = max(0.0f, floorf(d - f) - ceilf(-d - f) + 1);
    if(count == 0)
      continue;
    total += count;
    float w[4];
    fdnInterpolationWeights(f, lagrange, w);
    for(size_t k = 0; k < B; ++k){
      // H = w0 z + w1 + w2 / z + w3 / z^2 at z = e^jw
      const float re = (w[0] + w[2]) * c1[k] + w[1] + w[3] * c2[k];
      const float im = (w[0] - w[2]) * s1[k] - w[3] * s2[k];
      loss[k] -= count * 10 * log10f(max(re * re + im * im, 1e-12f));
    }
  }
  if(total > 0)
    for(size_t k = 0; k < B; ++k)
      loss[k] /= total;
}

/**
 * The state of ModulatedFDN's reads; nothing for FDN's.
 *
 * Modulated reads (ModulatedFDN<N, A, G>, that is FDN<N, A, G, true>;
 * setModulation(depth, rate), off at depth 0, the default): line i is read at m_i + o_i(n) with a fractional offset o_i that follows
 * depth times a RandomLFO of its own (smoothed random knots at rate Hz,
 * in [-1, 1]; each line seeded apart, setModulationSeed()), through a rate
 * limit of r samples per sample (setModulationRateLimit, or
 * setModulationMaxCents; 100 cents by default, as ModulatedDelay), so
 * every echo's pitch moves by at most |1200 log2(1 - r)| cents. Unlike a
 * crossfaded move, the read passes every sample at gain one, so the
 * modulation takes no energy from the loop; only the interpolation's
 * lowpass does (Hermite, the default, or Lagrange-3: both passive, |H| <=
 * 1). Over the fractions the offsets pass through, Hermite loses a mean
 * 0.008 dB per pass at 4 kHz, 0.12 dB at 8 kHz and 1.5 dB at 16 kHz
 * (Lagrange-3 0.010, 0.14, 1.9), against the 2-5 dB per pass of a 0.5-1 s
 * T60: left alone, the 16 kHz octave's T60 would fall 13-21% short. So the
 * line filters make up that mean loss (setModulationCompensation, on by
 * default): each band's per-pass gain is the T60's plus the loss just
 * below its centre (FDN_LOSS_FREQUENCY), at most 0 dB (a band the loss
 * would need gain for, a frozen one say, keeps 0 dB and decays by the
 * loss alone). The loss is the mean of -20 log10 |H| over the fractions of
 * offsets spread evenly over [-depth, depth] (fdnInterpolationLoss); for
 * T60s from 3 s at 31.25 Hz to 0.5 s at 16 kHz the 8 and 16 kHz octaves'
 * T60s then come within 2.1% of their targets. That holds for the
 * two-stage filters only, which set each band's gain: a one-pole, shelf
 * or three-band filter sets only DC, Nyquist (and the three-band's mid),
 * and its slope above 1 kHz is too gentle for the loss's rise through the
 * top octaves. Such filters make up the 8 kHz octave's loss alone
 * (MAKEUP_BAND), raising the Nyquist gain until the gain at 8 kHz is the
 * T60's plus the loss: for the T60s above, at 0.3 ms and 2.5 Hz, the 4
 * and 8 kHz octaves land within 2% of the unmodulated FDN's (three-band
 * at N = 8 and 16, one-pole and shelf at N = 16; 0.7-5.8% short with the
 * loss left alone), and the 16 kHz octave stays 14-23% short, near the
 * loss left alone (made up at Nyquist instead, 16 kHz lands but 4 and 8
 * kHz decay 12-47% long). Making it up costs nothing per sample (a
 * redesign takes up to five designs of an end-band line filter); a change
 * of depth or interpolation redesigns the filters, as setT60() does, only if it moves the loss by more than LOSS_TOLERANCE,
 * and once the reads are integer again the filters return to the T60s'
 * design. The loop stays passive (filter gains at most 0 dB, |H| <= 1 at
 * every fraction); a fraction's loss differs from the mean (at 16 kHz, 0
 * to 3.3 dB), which the passes average out. The attenuation filters are
 * designed for the centre delays m_i: the offsets, a fraction of a
 * millisecond, move a line's T60 by depth / m_i at most. Control points
 * fall every CONTROL samples of the stream, whatever the block size; the
 * offset ramps linearly between them, so the pitch is constant within a
 * control period. The offsets are clamped to what the line holds (at most
 * m_i - 2 below the centre, and the line's size above), and a chunk is
 * then at most m_i - ceil(depth) - 1 samples, as the read needs. A delay
 * fade reads both delays with the same offset. Depth 0 glides the offsets
 * back to 0 at the rate limit, then the integer reads take over: at depth
 * 0 a ModulatedFDN renders as the FDN, to the bit. It costs, per line and
 * sample, a 4-tap read and the offset ramp in place of the block copy, and
 * a RandomLFO step per CONTROL samples. FDN itself (Modulated false) holds
 * none of it, neither code nor state: OWL2's PATCHRAM fits several FDN
 * types, and every one would grow by about 1.4 kB.
 */
template<size_t N, bool on>
struct FDNModulation {
  RandomLFO wander[N];
  // each line's offset at the last control point and the next
  float offsetFrom[N], offsetTo[N];
  /** How far each line's offset may go: the depth, or what the line holds */
  float span[N];
  float depth = 0;
  float maxStep = 0;
  uint32_t seed = 0;
  /** Samples since the last control point */
  size_t control = 32;
  bool active = false;
  InterpolationMethod interpolation = HERMITE_INTERPOLATION;
  /** Whether the line filters make up the interpolation's loss */
  bool compensate = true;
  /** The loss per pass the line filters make up, dB per band: 0 while the reads are integer */
  float loss[T60Filter::BANDS] = {};
  /**
   * fdnInterpolationLoss() at the depth, capped at 1 sample (on which
   * alone it depends; -1 for none yet) and interpolation it was last
   * taken at: a depth that moves above 1 sample computes no loss
   */
  float lossDepth = -1;
  InterpolationMethod lossInterpolation = HERMITE_INTERPOLATION;
  float lossAt[T60Filter::BANDS];
};
template<size_t N>
struct FDNModulation<N, false> {};

#endif // __FDNModulation_h__
