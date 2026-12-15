#ifndef __BlepOsc_h__
#define __BlepOsc_h__

#include "basicmaths.h"
#include "FloatArray.h"
#include "Oscillator.h"

/**
 * Bandlimited saw, pulse (with PWM) and triangle oscillator, with hard,
 * windowed soft and reversing sync and through-zero linear FM.
 *
 * The naive waveform is computed from a phase in [0, 1) that may run either
 * way. Each discontinuity is found at its sub-sample time, and the residual
 * of a bandlimited step (PolyBLEP, for the saw and pulse edges and the sync
 * resets) or ramp (PolyBLAMP, for the triangle's corners and the slope
 * changes of reversing sync) is added to the samples around it [Valimaki,
 * Pekonen and Nam 2012]:
 *
 *  - TWO_POINT: the integrated linear (triangle) kernel, over the sample
 *    before and after the event; one sample of latency. The stmlib
 *    oscillator PolyBlepOscillator wraps uses the same residual.
 *  - FOUR_POINT: a piecewise-cubic kernel over two samples either side; two
 *    samples of latency. The output is the ideal waveform filtered by the
 *    kernel, so its alias suppression comes with a top-octave rolloff:
 *    -4.0 dB at fs/4, -7.4 dB at fs/3. The kernel (KERNEL4 below) is a
 *    minimax fit, over a C1 symmetric cubic family, of the A-weighted
 *    alias-to-signal ratio of a saw from 1 to 5 kHz at 48 kHz, holding
 *    the loss at fs/4 to 4 dB: -52.3 dB at 2 kHz where the cubic B-spline
 *    (the 4-point PolyBLEP of Valimaki et al.) gives -48.5 dB, for 0.35 dB
 *    more loss at fs/4.
 *  - NAIVE: no correction, no latency; for comparisons.
 *
 * Frequency, pulse width and the sync frequency are ramped linearly over
 * each block from their previous values, so a block-rate parameter change
 * adds no step. The frequency, including FM, is limited to +-fs/2; it may be
 * negative, and the phase then runs backwards (through-zero FM).
 *
 * Sync takes the phase of an internal master oscillator at the sync
 * frequency. At each master reset:
 *  - SYNC_HARD: the phase restarts (at 0, or at 1 running backwards);
 *  - SYNC_SOFT: it restarts only if it is within the sync window of the end
 *    of its cycle (the window is a fraction of a cycle, 1 being hard sync);
 *  - SYNC_REVERSE: the phase reverses direction.
 * The reset is placed at the master's sub-sample wrap time, with the step
 * and slope change it makes bandlimited like any other edge.
 *
 * The naive waveforms span [-1, 1] (the corrections overshoot a little at
 * the edges): saw rising, pulse +1 for the first pw of the cycle and -1
 * after (its mean is 2 pw - 1), triangle -1 at phase 0 and +1 at 0.5.
 * Allocation free; create() and destroy() for symmetry with the library.
 */
class BlepOsc : public Oscillator {
public:
  enum Waveform { SAW, PULSE, TRIANGLE };
  enum Quality { NAIVE, TWO_POINT, FOUR_POINT };
  enum SyncMode { SYNC_OFF, SYNC_HARD, SYNC_SOFT, SYNC_REVERSE };

private:
  // samples rendered per pass of the specialised loop
  static constexpr size_t CHUNK = 32;
  float mul;
  Waveform waveform = SAW;
  Quality quality = FOUR_POINT;
  SyncMode syncMode = SYNC_OFF;
  float syncWindow = 0.25f;
  // targets, set per block
  float nfreq = 0, pw = 0.5f, mfreq = 0;
  // ramp states, the values at the end of the last sample
  float rfreq = 0, rpw = 0.5f, rmfreq = 0;
  float phase = 0;
  float mphase = 0;
  float dir = 1;
  bool high = false; // pulse in its second part (phase >= pw)
  float cpw = 0.5f;  // pulse width of the current sample
  // acc[2] is the sample being made, acc[0] and acc[1] the two before it,
  // acc[3] the one after
  float acc[4] = {0, 0, 0, 0};

  static float clampFrequency(float f){
    return clamp(f, -0.5f, 0.5f);
  }

  template<Waveform W>
  float value() const {
    if constexpr(W == SAW)
      return 2 * phase - 1;
    else if constexpr(W == PULSE)
      return high ? -1.0f : 1.0f;
    else
      return phase < 0.5f ? 4 * phase - 1 : 3 - 4 * phase;
  }

  // d(value)/d(phase)
  template<Waveform W>
  float slope() const {
    if constexpr(W == SAW)
      return 2;
    else if constexpr(W == PULSE)
      return 0;
    else
      return phase < 0.5f ? 4.0f : -4.0f;
  }

  /** A step of h and a slope change of c (per sample), d samples before the
   * current sample, 0 <= d <= 1. Tap k gets h R(d - W/2 + k) + c Q(...),
   * R the kernel's integral less the unit step and Q the integral of R, for
   * the kernel of width W:
   *   TWO_POINT: 1 - |t|, |t| <= 1
   *   KERNEL4:   (131 - 144 t^2 + 54 |t|^3) / 213,     |t| <= 1
   *              (2 - |t|)^2 (85 - 44 |t|) / 213,  1 <= |t| <= 2 */
  template<Quality Q>
  void correct(float d, float h, float c){
    if constexpr(Q == FOUR_POINT){
      // the residuals of KERNEL4, h scaled by 1/213 and c by 1/4260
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
    }else if constexpr(Q == TWO_POINT){
      float e = 1 - d;
      acc[1] += h * (0.5f * d * d) + c * (d * d * d * (1.0f / 6));
      acc[2] -= h * (0.5f * e * e) - c * (e * e * e * (1.0f / 6));
    }
  }

  enum Event { WRAP, EDGE, CORNER };

  // The next event running forwards or backwards: its phase and kind
  template<Waveform W>
  float nextEvent(bool forward, Event& kind) const {
    if constexpr(W == PULSE){
      if(high == !forward){
        kind = EDGE;
        return cpw;
      }
    }else if constexpr(W == TRIANGLE){
      if(forward ? phase < 0.5f : phase > 0.5f){
        kind = CORNER;
        return 0.5f;
      }
    }
    kind = WRAP;
    return forward ? 1.0f : 0.0f;
  }

  // The event at phase e, d samples ago, running at sdt per sample
  template<Waveform W, Quality Q>
  void event(float e, Event kind, float d, float sdt){
    float h = 0, c = 0;
    if(kind == CORNER){
      c = -8 * fabsf(sdt);
    }else if(kind == EDGE){
      high = !high;
      h = high ? -2.0f : 2.0f;
    }else{
      bool forward = sdt > 0;
      if constexpr(W == SAW)
        h = forward ? -2.0f : 2.0f;
      else if constexpr(W == PULSE){
        h = forward ? 2.0f : -2.0f;
        high = !forward;
      }else
        c = 8 * fabsf(sdt);
      e = forward ? 0.0f : 1.0f;
    }
    phase = e;
    correct<Q>(d, h, c);
  }

  // Runs the phase from fraction a to b of the current sample interval
  template<Waveform W, Quality Q>
  void advance(float a, float b, float sdt){
    if(sdt == 0)
      return;
    bool forward = sdt > 0;
    for(int guard = 0; guard < 8; ++guard){
      float rem = b - a;
      float p1 = phase + sdt * rem;
      Event kind;
      float e = nextEvent<W>(forward, kind);
      if(forward ? p1 < e : p1 > e){
        phase = p1;
        return;
      }
      float n = clamp((e - phase) / sdt, 0.0f, rem);
      a += n;
      event<W, Q>(e, kind, 1 - a, sdt);
    }
    phase = clamp(phase, 0.0f, 1.0f);
  }

  template<Waveform W, Quality Q>
  void syncEvent(float d, float sdt){
    if(syncMode == SYNC_REVERSE){
      correct<Q>(d, 0, -2 * slope<W>() * sdt);
      dir = -dir;
      return;
    }
    bool forward = sdt >= 0;
    if(syncMode == SYNC_SOFT && (forward ? phase < 1 - syncWindow : phase > syncWindow))
      return;
    float vb = value<W>();
    float sb = slope<W>();
    phase = forward ? 0.0f : 1.0f;
    if constexpr(W == PULSE)
      high = phase >= cpw;
    // the slope just after the restart: at 1 the triangle falls
    float sa = W == TRIANGLE && !forward ? -4.0f : slope<W>();
    correct<Q>(d, value<W>() - vb, (sa - sb) * sdt);
  }

  /** n samples, at the phase increments dt[i] (before the direction), with
   * the pulse width and sync frequency ramped from their last values by pi
   * and mi a sample */
  template<Waveform W, Quality Q>
  void render(float* out, const float* dt, size_t n, float pi, float mi){
    const bool synced = syncMode != SYNC_OFF;
    for(size_t i = 0; i < n; ++i){
      rpw += pi;
      rmfreq += mi;
      cpw = rpw;
      float sdt = dir * dt[i];
      float a = 0;
      float mdt = rmfreq;
      if(synced && mdt > 0){
        mphase += mdt;
        if(mphase >= 1){
          mphase -= 1;
          float ra = clamp(1 - mphase / mdt, 0.0f, 1.0f);
          advance<W, Q>(0, ra, sdt);
          a = ra;
          syncEvent<W, Q>(1 - ra, sdt);
          sdt = dir * dt[i];
        }
      }
      advance<W, Q>(a, 1, sdt);
      acc[2] += value<W>();
      out[i] = Q == FOUR_POINT ? acc[0] : Q == TWO_POINT ? acc[1] : acc[2];
      acc[0] = acc[1];
      acc[1] = acc[2];
      acc[2] = acc[3];
      acc[3] = 0;
    }
  }

  template<Waveform W>
  void render(float* out, const float* dt, size_t n, float pi, float mi){
    switch(quality){
    case FOUR_POINT:
      render<W, FOUR_POINT>(out, dt, n, pi, mi);
      break;
    case TWO_POINT:
      render<W, TWO_POINT>(out, dt, n, pi, mi);
      break;
    default:
      render<W, NAIVE>(out, dt, n, pi, mi);
      break;
    }
  }

  void render(float* out, const float* dt, size_t n, float pi, float mi){
    switch(waveform){
    case SAW:
      render<SAW>(out, dt, n, pi, mi);
      break;
    case PULSE:
      render<PULSE>(out, dt, n, pi, mi);
      break;
    default:
      render<TRIANGLE>(out, dt, n, pi, mi);
      break;
    }
  }

  /** A block, the phase increment of sample i being increment(i, f) with f
   * the frequency ramp's value there */
  template<class Increment>
  void block(float* out, size_t n, Increment increment){
    float fi = (nfreq - rfreq) / n, pi = (pw - rpw) / n, mi = (mfreq - rmfreq) / n;
    float dt[CHUNK];
    for(size_t i = 0; i < n; i += CHUNK){
      size_t len = min(CHUNK, n - i);
      for(size_t j = 0; j < len; ++j){
        rfreq += fi;
        dt[j] = increment(i + j, rfreq);
      }
      render(out + i, dt, len, pi, mi);
    }
    rfreq = nfreq;
    rpw = pw;
    rmfreq = mfreq;
  }

public:
  BlepOsc(float sr = 48000): mul(1.0f / sr) {}
  BlepOsc(float freq, float sr): mul(1.0f / sr) {
    setFrequency(freq);
    rfreq = nfreq;
  }
  void setSampleRate(float sr){
    float f = getFrequency(), m = getSyncFrequency();
    mul = 1.0f / sr;
    setFrequency(f);
    setSyncFrequency(m);
  }
  float getSampleRate(){
    return 1.0f / mul;
  }
  /** Frequency in Hz, negative to run backwards; held to +-sr/2 */
  void setFrequency(float freq){
    nfreq = clampFrequency(freq * mul);
  }
  float getFrequency(){
    return nfreq / mul;
  }
  void setWaveform(Waveform w){
    if(w != waveform){
      waveform = w;
      high = phase >= cpw;
    }
  }
  Waveform getWaveform() const {
    return waveform;
  }
  /** Changing the quality mid-note changes the latency: expect a glitch */
  void setQuality(Quality q){
    quality = q;
  }
  Quality getQuality() const {
    return quality;
  }
  /** Samples of latency of the quality */
  size_t getLatency() const {
    return quality == FOUR_POINT ? 2 : quality == TWO_POINT ? 1 : 0;
  }
  /** Pulse width, 0 to 1 */
  void setPulseWidth(float value){
    pw = clamp(value, 0.0f, 1.0f);
  }
  float getPulseWidth(){
    return pw;
  }
  void setSyncMode(SyncMode mode){
    syncMode = mode;
    if(mode != SYNC_REVERSE)
      dir = 1;
  }
  SyncMode getSyncMode() const {
    return syncMode;
  }
  /** Master (sync source) frequency in Hz, 0 to sr/2 */
  void setSyncFrequency(float freq){
    mfreq = clamp(freq * mul, 0.0f, 0.5f);
  }
  float getSyncFrequency(){
    return mfreq / mul;
  }
  /** SYNC_SOFT's window, the fraction of a cycle before its end in which a
   * master reset restarts the phase */
  void setSyncWindow(float w){
    syncWindow = clamp(w, 0.0f, 1.0f);
  }
  float getSyncWindow() const {
    return syncWindow;
  }
  /** Jumps the phase (radians), with no correction: a step if it changes
   * the value */
  void setPhase(float p){
    p *= float(1 / (2 * M_PI));
    p -= floorf(p);
    phase = p < 1.0f ? p : 0.0f;
    high = phase >= cpw;
  }
  float getPhase(){
    return phase * float(2 * M_PI);
  }
  /** The master's phase, in [0, 1) */
  float getSyncPhase() const {
    return mphase;
  }
  /** Phase and master phase to 0, running forwards */
  void reset(){
    setPhase(0);
    mphase = 0;
    dir = 1;
  }

  float generate(){
    return generate(0.0f);
  }
  /** One sample, the frequency scaled by (1 + fm); fm < -1 runs backwards.
   * Parameters apply at once, without a ramp. */
  float generate(float fm){
    rfreq = nfreq;
    rpw = pw;
    rmfreq = mfreq;
    float dt = clampFrequency(nfreq * (1 + fm));
    float out;
    render(&out, &dt, 1, 0, 0);
    return out;
  }
  void generate(FloatArray output){
    block(output, output.getSize(), [](size_t, float f){ return f; });
  }
  /** A block with linear through-zero FM: the frequency of each sample is
   * scaled by (1 + fm[i]). In place (output == fm) is allowed. */
  void generate(FloatArray output, FloatArray fm){
    const float* mod = fm;
    block(output, output.getSize(), [mod](size_t i, float f){
      return clampFrequency(f * (1 + mod[i]));
    });
  }
  /** A block with the frequency of each sample in Hz (negative runs
   * backwards); freq is left unchanged, and the set frequency is not used.
   * In place is allowed. */
  void getSamples(FloatArray output, FloatArray freq){
    const float* f = freq;
    const float m = mul;
    block(output, output.getSize(), [f, m](size_t i, float){
      return clampFrequency(f[i] * m);
    });
  }

  static BlepOsc* create(float sr){
    return new BlepOsc(sr);
  }
  static BlepOsc* create(float freq, float sr){
    return new BlepOsc(freq, sr);
  }
  static void destroy(BlepOsc* osc){
    delete osc;
  }
};

#endif /* __BlepOsc_h__ */
