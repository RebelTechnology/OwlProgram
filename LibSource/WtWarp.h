#ifndef __WtWarp_h__
#define __WtWarp_h__

#include "basicmaths.h"
#include "FloatArray.h"
#include "Oscillator.h"
#include "MipWavetable.h"

/**
 * Wavetable warp oscillator: reads a MipWavetable bank's band-limited tables
 * through one of four warps, the wavetable modes of NI Massive (its
 * Intensity knob: Bend, Formant, Spectrum [NI Massive manual]) plus hard
 * sync. One amount
 * drives each mode:
 *
 *  - BEND, amount -1 to 1: the read-out speed varies smoothly over the
 *    cycle. The table is read at phi + (A / 2 pi) (sin 2 pi (phi - c) +
 *    sin 2 pi c), A = BEND_MAX amount, c the bend centre (setBendCenter()),
 *    so the speed is 1 + A cos 2 pi (phi - c): fastest at c, slowest half a
 *    cycle on, and the cycle still starts at phi = 0. The warp is smooth and
 *    periodic, so it adds no edges; each harmonic k spreads like phase
 *    modulation (Bessel sidebands, Carson bandwidth k (1 + |A|) + 1).
 *  - FORMANT, amount 0 to 1: the table is read at r phi under a raised-cosine
 *    window one cycle long, r = FORMANT_MAX^amount, so the waveform's
 *    spectral envelope moves up by r while the pitch stays: windowed sync.
 *    Instead of restarting a slave at r phi, which steps, it mixes the
 *    integer ratios either side, (1 - g) T(n phi) + g T((n + 1) phi) for r =
 *    n + x, g = x^2 (3 - 2 x), each periodic and band-limited, so the sum is
 *    too; g's zero slope at whole ratios leaves no kink in the harmonics'
 *    amplitudes for a sweep across them to spread off the harmonics. The
 *    window's depth fades in over r from 1 to 2, so amount 0 plays the
 *    plain table.
 *  - SPECTRAL, amount 0 to 1: the upper harmonics are removed by playing a
 *    darker mip level, amount (levels - 1) octaves past the alias-free one,
 *    crossfaded as the bank crossfades its levels: at 1 every table is its
 *    fundamental, a sine.
 *  - SYNC, amount 0 to 1: hard sync. A slave reads the table at r times the
 *    phase, r = SYNC_MAX^amount, and restarts at each cycle; the step and
 *    slope change at the restart are band-limited with BlepOsc's
 *    four-point PolyBLEP and PolyBLAMP residuals [Valimaki, Pekonen and Nam
 *    2012], at the restart's sub-sample time.
 *
 * Alias safety. A warp that raises harmonics plays a mip level chosen for
 * the raised bandwidth: level j, holding harmonics up to K_j, sounds up to
 * s K_j + e harmonics, s the speed-up and e the extra lines, and WtWarp asks
 * the bank (MipWavetable::getMip()) for the level of an increment dt s /
 * (1 - 2 e dt), the one at which (s K_j + e) dt <= 1/2. BEND: s = 1 + |A|,
 * e = BEND_LINES, past Carson's rule since the Bessel tails of the high
 * levels' few harmonics fall slowly (fewer for |A| under BEND_SMALL, so
 * the level moves continuously from amount 0). FORMANT: each of its two
 * reads has its own level, s = n for T(n phi) and n + 1 for T((n + 1)
 * phi), e = 1 (the window's line), ramped in from 0 over r from 1 to 1 +
 * WINDOW_EDGE; a read changes level only as r crosses an integer, where
 * its weight is 0, so sweeping r adds no step. SYNC: s = r, e = 0; the
 * restart's discontinuities in the second and higher derivatives are not
 * corrected, so its alias grows with pitch as hard sync's does
 * (TestPatches/WtWarpTestPatch.hpp has the figures).
 *
 * Top notes. Where even the bank's last level, its fundamental, would pass
 * fs/2 under the warp, the warp is limited instead: |A| or r is held to the
 * largest that keeps the level coordinate where the plain bank's would
 * start to fade (an increment of 2^-(1 + MIP_FADE)), so high notes stay
 * audible, with less warp, wherever the bank sounds, and amount 0 above
 * that. The level and the limit are chosen once per CHUNK samples from the
 * chunk's peak increment and largest amount; the level is ramped, as in
 * MipWavetable, the limit held.
 *
 * The bank is shared, not owned: any number of WtWarps (voices) may read one
 * bank, which must outlive them, and its frames may be rebuilt or reloaded
 * while they play. The bank's own frequency, position and phase are not
 * used. Frequency, scan position and amount ramp linearly over each block
 * from their previous values; the bend centre and the mode change at once.
 * The phase is a 32-bit accumulator; FM is linear and through-zero, the
 * frequency of each sample scaled by (1 + fm), held to +-fs/2. Every mode
 * has LATENCY samples of delay, the PolyBLEP's, so changing modes keeps the
 * timing. No allocation outside create().
 */
class WtWarp : public Oscillator {
public:
  enum Mode { BEND, FORMANT, SPECTRAL, SYNC };
  /** Samples rendered per mip decision */
  static constexpr size_t CHUNK = 32;
  /** Samples of delay, in every mode */
  static constexpr size_t LATENCY = 2;
  /** BEND's speed swing at amount +-1 (1 would stop the read-out) */
  static constexpr float BEND_MAX = 0.95f;
  /** Sidebands allowed past BEND's speed-up in choosing its level */
  static constexpr float BEND_LINES = 3;
  /** The swing below which BEND allows proportionally fewer sidebands */
  static constexpr float BEND_SMALL = 0.1f;
  /** FORMANT's and SYNC's ratio at amount 1 */
  static constexpr float FORMANT_MAX = 8;
  static constexpr float SYNC_MAX = 8;
  /** FORMANT's ratio above 1 over which its levels allow for the window's
   * line, from none to a whole one */
  static constexpr float WINDOW_EDGE = 0.05f;

private:
  static constexpr size_t LEVELS = MipWavetable::MAX_LEVELS;
  static constexpr uint32_t SINE_BITS = 9;
  static constexpr size_t SINE_SIZE = (size_t)1 << SINE_BITS;
  static constexpr float MAX_INC = 0.49999f;
  static constexpr float PHASE = 4294967296.0f;           // 2^32
  static constexpr float UNIT = 2.3283064365386963e-10f;  // 2^-32

  MipWavetable* bank;
  float mul;
  size_t levels;
  const float* base[LEVELS]; // level j of frame 0
  uint32_t bits[LEVELS];     // log2 of level j's length
  size_t frameStride;        // floats from one frame to the next
  float fadeInc;             // where the bank's last level starts to fade
  float twoK0;               // 2 K_0, the bank's first level's harmonics, doubled
  float logMax;              // log2(2 K_0 MAX_INC)
  float sine[SINE_SIZE + 1];
  /** log2(n), FORMANT's integer ratios 1 to FORMANT_MAX + 1 */
  static constexpr float LOG2N[10] = {0, 0, 1, 1.5849625f, 2, 2.3219281f,
                                      2.5849625f, 2.8073549f, 3, 3.1699250f};

  Mode mode = BEND;
  float ninc = 0, rinc = 0;   // cycles a sample: target and ramp state
  float npos = 0, rpos = 0;   // 0 to 1
  float namt = 0, ramt = 0;   // -1 to 1
  uint32_t centre = 0;        // BEND's centre, a phase
  float rmip = -1;            // mip coordinate of the last chunk, < 0 to snap
  // FORMANT's level for ratio 1 as log2(2 K_0 inc), of the last chunk;
  // valid only while the last block was FORMANT's
  float rlog = 0;
  bool logValid = false;
  uint32_t phase = 0;
  // acc[2] is the sample being made, acc[0] and acc[1] the two before it,
  // acc[3] the one after
  float acc[4] = {0, 0, 0, 0};

  /** sin(2 pi ph 2^-32), interpolated */
  inline float sin32(uint32_t ph) const {
    uint32_t i = ph >> (32 - SINE_BITS);
    float fr = (float)(uint32_t)(ph << SINE_BITS) * UNIT;
    return sine[i] + fr * (sine[i + 1] - sine[i]);
  }

  /** One table read: frame offset fo, the next frame next floats on, mixed
   * by ff; level j at phase ph */
  inline float read(size_t j, size_t fo, size_t next, float ff, uint32_t ph) const {
    const float* t0 = base[j] + fo;
    const float* t1 = t0 + next;
    uint32_t i = ph >> (32 - bits[j]);
    float fr = (float)(uint32_t)(ph << bits[j]) * UNIT;
    float a0 = t0[i] + fr * (t0[i + 1] - t0[i]);
    float a1 = t1[i] + fr * (t1[i + 1] - t1[i]);
    return a0 + ff * (a1 - a0);
  }
  /** d/dphase (per cycle) of the same read, the slope of the segment that
   * holds ph */
  inline float slope(size_t j, size_t fo, size_t next, float ff, uint32_t ph) const {
    const float* t0 = base[j] + fo;
    const float* t1 = t0 + next;
    uint32_t i = ph >> (32 - bits[j]);
    float s0 = t0[i + 1] - t0[i];
    float s1 = t1[i + 1] - t1[i];
    return (s0 + ff * (s1 - s0)) * (float)((uint32_t)1 << bits[j]);
  }

  /** The mip-crossfaded read: level j mixed with j + 1 by w */
  struct Tap {
    size_t j, fo, next;
    float w, ff;
  };
  inline float tone(const Tap& t, uint32_t ph) const {
    if(t.j >= levels)
      return 0;
    float y = read(t.j, t.fo, t.next, t.ff, ph);
    if(t.w > 0){
      float b = t.j + 1 < levels ? read(t.j + 1, t.fo, t.next, t.ff, ph) : 0;
      y += t.w * (b - y);
    }
    return y;
  }
  inline float toneSlope(const Tap& t, uint32_t ph) const {
    if(t.j >= levels)
      return 0;
    float y = slope(t.j, t.fo, t.next, t.ff, ph);
    if(t.w > 0){
      float b = t.j + 1 < levels ? slope(t.j + 1, t.fo, t.next, t.ff, ph) : 0;
      y += t.w * (b - y);
    }
    return y;
  }

  /** BlepOsc's FOUR_POINT residuals: a step of h and a slope change of c
   * (per sample), d samples before the sample in acc[2], 0 <= d <= 1 */
  void correct(float d, float h, float c){
    h *= 1.0f / 213;
    c *= 1.0f / 4260;
    float d2 = d * d;
    acc[0] += h * (d2 * d * (11 * d - 1)) + c * (d2 * d2 * (44 * d - 5));
    acc[1] += h * (10 + d * (41 + d * (63 + d * (6 - 13.5f * d))))
      + c * (39 + d * (200 + d * (410 + d * (420 + d * (30 - 54 * d)))));
    acc[2] += h * (-106.5f + d * (131 + d2 * (-48 + 13.5f * d)))
      + c * (1045 + d * (-2130 + d * (1310 + d2 * (-240 + 54 * d))));
    acc[3] += h * (-10 + d * (41 + d * (-63 + d * (43 - 11 * d))))
      + c * (39 + d * (-200 + d * (410 + d * (-420 + d * (215 - 44 * d)))));
  }

  static float ratio(float max, float a){
    return a > 0 ? powf(max, a) : 1.0f;
  }

  /** BEND's sidebands allowed past the speed-up at swing b: BEND_LINES,
   * fewer below BEND_SMALL, where J_2(b) is under -58 dB */
  static float bendLines(float b){
    return BEND_LINES * min(b * (1 / BEND_SMALL), 1.0f);
  }

  /** The largest warp a chunk of peak |dt| plays without fading sooner
   * than the plain bank, which starts to fade at fadeInc: BEND's |amount|,
   * FORMANT's and SYNC's ratio */
  float limitFor(float peak) const {
    if(peak <= 0)
      return mode == BEND ? 1.0f : mode == SYNC ? SYNC_MAX : FORMANT_MAX;
    float t = max(peak, fadeInc);
    if(mode == BEND){
      // the largest B = BEND_MAX |amount| with peak (1 + B) / (1 - 2 e(B)
      // peak) <= t, for e(B) = bendLines(B)
      float b = t * (1 - 2 * BEND_LINES * peak) / peak - 1;
      if(b < BEND_SMALL)
        b = min((t - peak) / (peak * (1 + 2 * BEND_LINES / BEND_SMALL * t)), BEND_SMALL);
      return b * (1 / BEND_MAX);
    }
    if(mode == FORMANT)
      return max(t * (1 - 2 * peak) / peak - 1, 1.0f);
    return max(t / peak, 1.0f);
  }

  /** FORMANT's level for ratio 1 in a chunk of peak |dt| at ratio r, as
   * log2(2 K_0 inc) for the increment the level is chosen for; ratio n
   * adds LOG2N[n] */
  float logFor(float peak, float r) const {
    float den = 1 - 2 * min((r - 1) * (1 / WINDOW_EDGE), 1.0f) * peak;
    if(den <= 0)
      return logMax;
    if(peak <= 0)
      return -64;
    return log2f(twoK0 * peak / den);
  }
  /** The mip coordinate at u = log2(2 K_0 inc): MipWavetable::getMip()'s
   * map, and levels from MAX_INC on */
  float mipOfLog(float u) const {
    if(u >= logMax)
      return (float)levels;
    float fl = floorf(u);
    float x = (u - fl - (1 - MipWavetable::MIP_FADE)) * (1 / MipWavetable::MIP_FADE);
    return clamp(fl + 1 + clamp(x, 0.0f, 1.0f), 0.0f, (float)levels);
  }

  /** The mip coordinate of a chunk of peak |dt| at warp w: BEND's
   * |amount|, SYNC's ratio, SPECTRAL's amount */
  float mipFor(float peak, float w) const {
    float s = 1, e = 0;
    if(mode == BEND){
      s = 1 + BEND_MAX * w;
      e = bendLines(BEND_MAX * w);
    }else if(mode == SYNC){
      s = w;
    }
    float den = 1 - 2 * e * peak;
    float inc = den > 0 ? peak * s / den : MAX_INC;
    if(inc >= MAX_INC)
      return (float)levels;
    float m = bank->getMip(inc / mul);
    if(mode == SPECTRAL && w > 0 && m < levels - 1)
      m = min(m + w * (levels - 1), (float)(levels - 1));
    return m;
  }

  template<Mode M, bool FM>
  void block(float* out, const float* fm, size_t n){
    if(n == 0)
      return;
    float dinc = (ninc - rinc) / n;
    float dpos = (npos - rpos) / n;
    float damt = (namt - ramt) / n;
    size_t frames = bank->getFrameCount();
    float span = (float)(frames - 1);
    Tap tap;
    tap.next = frames > 1 ? frameStride : 0;
    // FORMANT's and SYNC's ratio, rmax^a, steps geometrically along the
    // amount's ramp, unless the ramp crosses the clamp at 0
    constexpr bool RATIO = M == FORMANT || M == SYNC;
    const float rmax = M == FORMANT ? FORMANT_MAX : SYNC_MAX;
    const bool geometric = RATIO && min(ramt, namt) >= 0;
    const float q = geometric ? powf(rmax, damt) : 1;
    float r = RATIO ? ratio(rmax, ramt) : 1;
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
        di[k] = (int32_t)(f * PHASE);
      }
      float a0 = ramt + damt * (done + 1), a1 = ramt + damt * (done + c);
      float lim = limitFor(peak);
      float w;
      if(M == BEND)
        w = min(max(fabsf(a0), fabsf(a1)), lim);
      else if(RATIO)
        w = min(ratio(rmax, max(a0, a1)), lim);
      else
        w = max(a0, a1);
      float target, dm = 0;
      if constexpr(M == FORMANT){
        target = logFor(peak, w);
        if(rmip < 0 || !logValid)
          rlog = target;
      }else{
        target = mipFor(peak, w);
        if(rmip < 0)
          rmip = target;
        dm = (target - rmip) / c;
      }
      // FORMANT: the levels of ratios fn and fn + 1, each ramped over the
      // chunk from the last chunk's to this one's
      uint32_t fn = 0;
      float m0 = 0, dm0 = 0, m1 = 0, dm1 = 0;
      for(size_t k = 0; k < c; ++k){
        size_t s = done + k + 1;
        float a = ramt + damt * s;
        if(RATIO)
          r = geometric ? r * q : ratio(rmax, a);
        float rl = min(r, lim);
        if constexpr(M != FORMANT){
          float m = rmip + dm * (k + 1);
          tap.j = (size_t)m;
          tap.w = m - tap.j;
        }
        float x = (rpos + dpos * s) * span;
        size_t fi = (size_t)x;
        if(fi + 1 >= frames)
          fi = frames > 1 ? frames - 2 : 0;
        tap.ff = frames > 1 ? x - fi : 0;
        tap.fo = fi * frameStride;
        float y;
        if constexpr(M == BEND){
          float amp = BEND_MAX * clamp(a, -lim, lim) * float(PHASE / (2 * M_PI));
          float warp = amp * (sin32(phase - centre) + sin32(centre));
          y = tone(tap, phase + (uint32_t)(int32_t)warp);
        }else if constexpr(M == FORMANT){
          uint32_t i = (uint32_t)rl;
          float fr = rl - i;
          fr *= fr * (3 - 2 * fr);
          if(i != fn){
            fn = i;
            m0 = mipOfLog(rlog + LOG2N[i]);
            dm0 = (mipOfLog(target + LOG2N[i]) - m0) / c;
            m1 = mipOfLog(rlog + LOG2N[i + 1]);
            dm1 = (mipOfLog(target + LOG2N[i + 1]) - m1) / c;
          }
          float m = m0 + dm0 * (k + 1);
          tap.j = (size_t)m;
          tap.w = m - tap.j;
          y = tone(tap, phase * i);
          if(fr > 0){
            m = m1 + dm1 * (k + 1);
            tap.j = (size_t)m;
            tap.w = m - tap.j;
            y += fr * (tone(tap, phase * (i + 1)) - y);
          }
          float depth = min(rl - 1, 1.0f);
          y *= 1 - depth * 0.5f * (1 - sin32(phase + 0x40000000u));
        }else if constexpr(M == SYNC){
          uint32_t rq = (uint32_t)(rl * 65536);
          y = tone(tap, (uint32_t)(((uint64_t)phase * rq) >> 16));
        }else{
          y = tone(tap, phase);
        }
        acc[2] += y;
        out[done + k] = acc[0];
        acc[0] = acc[1];
        acc[1] = acc[2];
        acc[2] = acc[3];
        acc[3] = 0;
        uint32_t prev = phase;
        phase += (uint32_t)di[k];
        if constexpr(M == SYNC){
          bool fwd = di[k] > 0;
          if(di[k] != 0 && (fwd ? phase < prev : phase > prev)){
            // the restart, d samples before the next sample
            float inc = fabsf((float)di[k]);
            float d = clamp((fwd ? (float)phase : PHASE - (float)phase) / inc, 0.0f, 1.0f);
            uint32_t end = (uint32_t)(rl * 65536) << 16; // the slave at the end of a cycle
            float v0 = tone(tap, 0), v1 = tone(tap, end);
            float s0 = toneSlope(tap, 0), s1 = toneSlope(tap, end);
            float sdt = rl * di[k] * UNIT;
            if(fwd)
              correct(d, v0 - v1, (s0 - s1) * sdt);
            else
              correct(d, v1 - v0, (s1 - s0) * sdt);
          }
        }
      }
      if constexpr(M == FORMANT){
        // another mode taking over ramps from the ratio-1 level
        rlog = target;
        rmip = mipOfLog(target);
      }else{
        rmip = target;
      }
    }
    logValid = M == FORMANT;
    rinc = ninc;
    rpos = npos;
    ramt = namt;
  }

  template<bool FM>
  void render(float* out, const float* fm, size_t n){
    switch(mode){
    case BEND:
      block<BEND, FM>(out, fm, n);
      break;
    case FORMANT:
      block<FORMANT, FM>(out, fm, n);
      break;
    case SPECTRAL:
      block<SPECTRAL, FM>(out, fm, n);
      break;
    default:
      block<SYNC, FM>(out, fm, n);
      break;
    }
  }

public:
  /** @param bank the tables to read, shared, which must outlive this */
  WtWarp(MipWavetable* bank) : bank(bank) {
    mul = 1.0f / bank->getSampleRate();
    levels = bank->getLevels();
    fadeInc = exp2f(-1 - MipWavetable::MIP_FADE);
    twoK0 = 2.0f * bank->getHarmonics(0);
    logMax = log2f(twoK0 * MAX_INC);
    for(size_t j = 0; j < levels; ++j){
      FloatArray t = bank->getTable(0, j);
      base[j] = t.getData();
      bits[j] = 0;
      while(((size_t)1 << bits[j]) < t.getSize())
        ++bits[j];
    }
    frameStride = bank->getMaxFrames() > 1 ? bank->getTable(1, 0).getData() - base[0] : 0;
    for(size_t i = 0; i <= SINE_SIZE; ++i)
      sine[i] = sinf(2 * float(M_PI) * i / SINE_SIZE);
  }

  MipWavetable* getBank() const {
    return bank;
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
  void setMode(Mode m){
    mode = m;
  }
  Mode getMode() const {
    return mode;
  }
  /** The warp's amount: -1 to 1 for BEND, 0 to 1 for the others (a
   * negative amount is 0 there) */
  void setAmount(float a){
    namt = clamp(a, -1.0f, 1.0f);
  }
  float getAmount() const {
    return namt;
  }
  /** BEND's fastest point, a fraction of the cycle (0 to 1) */
  void setBendCenter(float c){
    c -= floorf(c);
    centre = (uint32_t)(int64_t)(c * PHASE);
  }
  float getBendCenter() const {
    return centre * UNIT;
  }
  /** FORMANT's or SYNC's ratio for an amount */
  static float getRatio(Mode m, float amount){
    return m == FORMANT ? ratio(FORMANT_MAX, amount) : m == SYNC ? ratio(SYNC_MAX, amount) : 1.0f;
  }
  /** The amount for a FORMANT or SYNC ratio, 1 to its maximum */
  static float getAmountFor(Mode m, float r){
    float mx = m == FORMANT ? FORMANT_MAX : SYNC_MAX;
    return clamp(logf(max(r, 1.0f)) / logf(mx), 0.0f, 1.0f);
  }
  /** Jumps the phase (radians), with no correction */
  void setPhase(float p){
    p *= float(1 / (2 * M_PI));
    p -= floorf(p);
    phase = (uint32_t)(int64_t)(p * PHASE);
  }
  float getPhase(){
    return phase * float(2 * M_PI / 4294967296.0);
  }
  /** Phase to 0, the delay line cleared; frequency, position, amount and
   * mip level jump to their targets */
  void reset(){
    phase = 0;
    rinc = ninc;
    rpos = npos;
    ramt = namt;
    rmip = -1;
    for(size_t i = 0; i < 4; ++i)
      acc[i] = 0;
  }

  float generate(){
    return generate(0.0f);
  }
  /** One sample, the frequency scaled by (1 + fm). Parameters apply at
   * once, without a ramp. */
  float generate(float fm){
    rinc = ninc;
    rpos = npos;
    ramt = namt;
    float out;
    render<true>(&out, &fm, 1);
    return out;
  }
  void generate(FloatArray output){
    render<false>(output.getData(), NULL, output.getSize());
  }
  /** A block with linear through-zero FM: the frequency of each sample is
   * scaled by (1 + fm[i]). In place (output == fm) is allowed. */
  void generate(FloatArray output, FloatArray fm){
    render<true>(output.getData(), fm.getData(), output.getSize());
  }

  static WtWarp* create(MipWavetable* bank){
    return new WtWarp(bank);
  }
  static void destroy(WtWarp* osc){
    delete osc;
  }
};

#endif /* __WtWarp_h__ */
