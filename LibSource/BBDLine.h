#ifndef __BBDLine_h__
#define __BBDLine_h__

#include "basicmaths.h"
#include "SignalProcessor.h"

/**
 * A bucket-brigade delay line (BBD), after Holters and Parker's combined
 * model of the device and its input and output filters (DAFx-18).
 *
 * A BBD of N stages driven by a clock f_clk takes one sample of its input
 * per clock period and holds each output sample for one period: a FIFO of
 * N/2 values at the clock rate, with a delay of N / (2 f_clk). Moving the
 * clock bends the pitch as an analog BBD does, with no crossfade. The
 * audio-rate input reaches the FIFO through the anti-alias filter H_in,
 * and the held FIFO output reaches the audio rate through the
 * reconstruction filter H_out; those analog filters are the resampling
 * kernels. Each is a sum of one-pole sections r/(s - p): H_in's output at
 * a clock instant (k + d) Ts is sum Ts r pbar^d x[k], with pbar = e^(p Ts)
 * and x the section's audio-rate state; each step D of the held output at
 * (k - 1 + d) Ts adds (r/p) pbar^(1-d) D to H_out's state, and the output
 * is H0 times the held value plus the sum of those states, H0 = -sum r/p.
 * Conjugate pole pairs are taken as one complex section and twice its real
 * part.
 *
 * The paper evaluates pbar^d by a table or polynomial for every clock
 * event. Here the events of each kind are one clock period P (in samples)
 * apart, so d advances by frac(P) or frac(P) - 1, and pbar^d is updated by
 * one complex multiply per event from two factors set with the clock; it
 * is recomputed exactly whenever the clock changes and every RESYNC_EVENTS
 * events, so float rounding does not accumulate. Every clock trajectory is
 * stable: all sections decay.
 *
 * Both filters are the same Butterworth low-pass of the given order (1 to
 * MAX_ORDER), unity at DC. Its cutoff tracks the clock, ratio * f_clk
 * (default f_clk / 3, as in BBD pedals with tracking filters, which keep
 * short delays bright and long ones dark), up to maxCutoff; ratio 0 fixes
 * the cutoff at maxCutoff. The model's own aliasing (the audio samples are
 * an impulse train to H_in, and H_out's images fold at the audio rate)
 * stays small only while the filters attenuate well at the audio Nyquist,
 * hence the default maxCutoff of fs/4; orders 1 and 2 pass too much of it
 * (a DC gain off by up to 4% and 0.4% at 20 ms, against 2e-4 from order 3).
 *
 * What the paper leaves out, as options (all off by default):
 * - a 2:1 compander in the NE570 arrangement, so that noise added in the
 *   BBD falls with the signal, and the gain breathes. The compressor's
 *   detector senses its own output, v = u REF / e(v), and the expander's
 *   the line's output, y' = y e(y) / REF (e: a one-pole rectified average,
 *   the compander time constant). Both detectors then follow the same
 *   compressed signal, one transit apart, and both gains are taken from
 *   the previous sample's envelope, so the expander's gain is the inverse
 *   of the compressor's at write time, onsets included, and the round trip
 *   is linear: a burst's echo has the steady-state gain, and in a feedback
 *   loop a burst decays as the loop gain says. Detecting the input instead
 *   gains at every onset (the compressor's envelope still low, the
 *   expander's lagging), which in a loop sustains a pulse train. The
 *   line's loss counts twice: a loss g in the line comes out as g^2. The
 *   compressor's gain is at most 1 / COMPANDER_FLOOR; below that, in
 *   silence, the expander pushes the line's noise down;
 * - bucket noise, white, of the given RMS, added to every output sample of
 *   the FIFO, then shaped by H_out;
 * - charge leakage, a loss of e^(-delay / tau) through the line, darker in
 *   level at long delays.
 * Nonlinearity and clock feedthrough are not modelled (Governor, TapeStage).
 *
 * Use: setDelay() or setClock() once per block (smoothed by the caller for
 * tape-like ballistics, or stepped), then process(). A step of the clock is
 * a pitch step for one transit, not a click.
 *
 * Cost: the clock events, two per period, dominate: 2 f_clk / fs events a
 * sample, each 6 mul per complex section and 2 per real one (14 at order
 * 5), plus 19 mul a sample of audio-rate updates. With 4096 stages (a
 * Memory Man-like line) that is 0.28 events a sample at 300 ms and 4.3 at
 * 20 ms. A clock change costs 7 complex exponentials per complex section
 * and 7 expf for the real one. On the host (Tools/bench/BBDLineBench.cpp,
 * order 5) 8 ns a sample at 300 ms and 32 ns at 20 ms, 17 and 41 ns with
 * a clock change every block; order 3, 6 and 25 ns.
 * Memory: the FIFO, maxStages / 2 floats, allocated in create() (any
 * segment: it is touched twice per clock period); nothing is allocated
 * while processing.
 */
class BBDLine : public SignalProcessor {
public:
  static constexpr int MAX_ORDER = 7;
  static constexpr int DEFAULT_ORDER = 5;
  static constexpr size_t DEFAULT_STAGES = 4096;
  static constexpr float MIN_CLOCK = 1000.0f;
  static constexpr float MAX_CLOCK = 200000.0f;
  static constexpr float DEFAULT_CUTOFF_RATIO = 1.0f / 3.0f;
  /** of the sample rate */
  static constexpr float DEFAULT_MAX_CUTOFF = 0.25f;
  /** cutoffs above this fraction of the sample rate are clamped */
  static constexpr float CUTOFF_LIMIT = 0.45f;
  static constexpr float COMPANDER_REF = 0.5f;
  /** the compressor's largest gain is 1 / COMPANDER_FLOOR, 40 dB */
  static constexpr float COMPANDER_FLOOR = 0.01f;
  static constexpr float DEFAULT_COMPANDER_TIME = 0.01f;
  static constexpr int RESYNC_EVENTS = 1024;

private:
  static constexpr int MAX_PAIRS = MAX_ORDER / 2;
  struct Cplx {
    float re;
    float im;
  };
  static Cplx cmul(Cplx a, Cplx b){
    return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re};
  }
  static Cplx cdiv(Cplx a, Cplx b){
    float n = b.re * b.re + b.im * b.im;
    return {(a.re * b.re + a.im * b.im) / n, (a.im * b.re - a.re * b.im) / n};
  }
  static Cplx cexp(Cplx a, float t){
    float m = expf(a.re * t);
    return {m * cosf(a.im * t), m * sinf(a.im * t)};
  }

  float sr;
  float* fifo;
  size_t maxSize;
  size_t size;
  size_t w = 0;
  int pairs = 0;
  bool hasReal = false;
  // the prototype, cutoff 1 rad/s: pairs (upper half-plane poles) and real pole
  Cplx pn[MAX_PAIRS];
  Cplx rn[MAX_PAIRS];
  float pnReal = -1.0f;
  float rnReal = 0.0f;
  float h0 = 1.0f;
  float coutRe[MAX_PAIRS], coutIm[MAX_PAIRS], coutR = 0;
  // with the clock: p Ts; pbar; [wrap] the input events' step of pbar^d,
  // pbar^F and pbar^(F-1), and the output events' step of pbar^(1-d),
  // pbar^-F and pbar^(1-F); 2 Ts r
  float ptsRe[MAX_PAIRS], ptsIm[MAX_PAIRS], ptsR = 0;
  float zpRe[MAX_PAIRS], zpIm[MAX_PAIRS], zpR = 0;
  float zinRe[2][MAX_PAIRS], zinIm[2][MAX_PAIRS], zinR[2] = {1, 1};
  float zoutRe[2][MAX_PAIRS], zoutIm[2][MAX_PAIRS], zoutR[2] = {1, 1};
  float cinRe[MAX_PAIRS], cinIm[MAX_PAIRS], cinR = 0;
  // state: the sections, and the gains of the next input event, Ts r pbar^d,
  // and output event, (r/p) pbar^(1-d) (twice that for a pair)
  float xinRe[MAX_PAIRS], xinIm[MAX_PAIRS], xinR = 0;
  float xoutRe[MAX_PAIRS], xoutIm[MAX_PAIRS], xoutR = 0;
  float ginRe[MAX_PAIRS], ginIm[MAX_PAIRS], ginR = 0;
  float goutRe[MAX_PAIRS], goutIm[MAX_PAIRS], goutR = 0;
  float held = 0;
  float clock = 0;
  float period = 0;
  float half = 0;
  float frac = 0;
  float next = 0;
  int parity = 0;
  int events = 0;
  float ratio = DEFAULT_CUTOFF_RATIO;
  float maxCutoff;
  float cutoff = 0;
  // options
  bool compander = false;
  float compCoeff = 0;
  // the compressor's envelope, of its output, and the expander's, of the
  // line's output
  float envComp = COMPANDER_REF * COMPANDER_FLOOR;
  float envExp = 0;
  float noiseAmp = 0;
  uint32_t seed = 0x9e3779b9u;
  float leakTau = 0;
  float leak = 1;

  void design(int order){
    pairs = order / 2;
    hasReal = order & 1;
    // Butterworth poles e^(i pi (2k + K + 1) / 2K), k = 0..K-1; the upper
    // half of the pairs is k < pairs, the real pole -1 sits at k = pairs
    Cplx all[MAX_ORDER];
    for(int k = 0; k < order; ++k){
      float th = (float)M_PI * (2 * k + order + 1) / (2.0f * order);
      all[k] = {cosf(th), sinf(th)};
    }
    if(hasReal)
      all[pairs] = {-1.0f, 0.0f};
    // residues of 1 / prod(s - p_j): 1 / prod_{j != k} (p_k - p_j)
    h0 = 0;
    for(int k = 0; k < pairs + (hasReal ? 1 : 0); ++k){
      Cplx prod = {1.0f, 0.0f};
      for(int j = 0; j < order; ++j)
        if(j != k)
          prod = cmul(prod, {all[k].re - all[j].re, all[k].im - all[j].im});
      Cplx r = cdiv({1.0f, 0.0f}, prod);
      Cplx rp = cdiv(r, all[k]);
      if(k < pairs){
        pn[k] = all[k];
        rn[k] = r;
        coutRe[k] = 2 * rp.re;
        coutIm[k] = 2 * rp.im;
        h0 -= 2 * rp.re;
      }else{
        pnReal = all[k].re;
        rnReal = r.re;
        coutR = rp.re;
        h0 -= rp.re;
      }
    }
  }

  void updateCoefficients(){
    period = sr / clock;
    half = 0.5f * period;
    frac = period - floorf(period);
    float wc = 2.0f * (float)M_PI * cutoff / sr; // rad per sample
    for(int m = 0; m < pairs; ++m){
      Cplx pts = {wc * pn[m].re, wc * pn[m].im};
      ptsRe[m] = pts.re;
      ptsIm[m] = pts.im;
      Cplx z[5] = {cexp(pts, 1.0f), cexp(pts, frac), cexp(pts, frac - 1.0f), cexp(pts, -frac),
                   cexp(pts, 1.0f - frac)};
      zpRe[m] = z[0].re;
      zpIm[m] = z[0].im;
      for(int k = 0; k < 2; ++k){
        zinRe[k][m] = z[1 + k].re;
        zinIm[k][m] = z[1 + k].im;
        zoutRe[k][m] = z[3 + k].re;
        zoutIm[k][m] = z[3 + k].im;
      }
      // 2 Ts r = 2 Ts (wc sr) rn
      cinRe[m] = 2 * wc * rn[m].re;
      cinIm[m] = 2 * wc * rn[m].im;
    }
    if(hasReal){
      ptsR = wc * pnReal;
      zpR = expf(ptsR);
      zinR[0] = expf(ptsR * frac);
      zinR[1] = expf(ptsR * (frac - 1.0f));
      zoutR[0] = expf(-ptsR * frac);
      zoutR[1] = expf(ptsR * (1.0f - frac));
      cinR = wc * rnReal;
    }
    leak = leakTau > 0 ? expf(-getDelay() / leakTau) : 1.0f;
    resync();
  }

  // the gains of the pending input and output events, from their times
  void resync(){
    float tIn = parity == 0 ? next : next + half;
    float tOut = parity == 1 ? next : next + half;
    float dIn = tIn - floorf(tIn);
    float dOut = tOut - floorf(tOut);
    for(int m = 0; m < pairs; ++m){
      Cplx pts = {ptsRe[m], ptsIm[m]};
      Cplx g = cmul({cinRe[m], cinIm[m]}, cexp(pts, dIn));
      ginRe[m] = g.re;
      ginIm[m] = g.im;
      g = cmul({coutRe[m], coutIm[m]}, cexp(pts, 1.0f - dOut));
      goutRe[m] = g.re;
      goutIm[m] = g.im;
    }
    if(hasReal){
      ginR = cinR * expf(ptsR * dIn);
      goutR = coutR * expf(ptsR * (1.0f - dOut));
    }
    events = 0;
  }

  void resetCompander(){
    envComp = COMPANDER_REF * COMPANDER_FLOOR;
    envExp = 0;
  }

  float noise(){
    seed = seed * 1664525u + 1013904223u;
    // uniform in [-1, 1), RMS 1 / sqrt(3)
    return noiseAmp * ((int32_t)seed * (1.0f / 2147483648.0f));
  }

public:
  BBDLine(float* buffer, size_t maxStages, float sampleRate, int order)
    : sr(sampleRate), fifo(buffer), maxSize(maxStages / 2), size(maxStages / 2),
      maxCutoff(DEFAULT_MAX_CUTOFF * sampleRate) {
    design(order < 1 ? 1 : order > MAX_ORDER ? MAX_ORDER : order);
    setCompanderTime(DEFAULT_COMPANDER_TIME);
    clock = sr;
    setDelay(0.1f);
    reset();
  }

  /**
   * maxStages: the longest line (even, 2 or more); order: the filters'
   * order, 1 to MAX_ORDER. The line starts with maxStages and a 100 ms
   * delay (the clock clamped to MIN_CLOCK..MAX_CLOCK).
   */
  static BBDLine* create(float sampleRate, size_t maxStages = DEFAULT_STAGES,
                         int order = DEFAULT_ORDER){
    if(maxStages < 2)
      maxStages = 2;
    float* buffer = new float[maxStages / 2];
    return new BBDLine(buffer, maxStages, sampleRate, order);
  }

  static void destroy(BBDLine* line){
    if(line){
      delete[] line->fifo;
      delete line;
    }
  }

  void reset(){
    for(size_t i = 0; i < maxSize; ++i)
      fifo[i] = 0;
    w = 0;
    for(int m = 0; m < pairs; ++m)
      xinRe[m] = xinIm[m] = xoutRe[m] = xoutIm[m] = 0;
    xinR = xoutR = 0;
    held = 0;
    next = 0;
    parity = 0;
    resetCompander();
    resync();
  }

  /**
   * The number of stages, even, 2 to maxStages. Changing it moves the read
   * point: do it while silent or behind a crossfade.
   */
  void setStages(size_t stages){
    size_t s = stages / 2;
    s = s < 1 ? 1 : s > maxSize ? maxSize : s;
    if(s != size){
      size = s;
      if(w >= size)
        w = 0;
      updateCoefficients();
    }
  }

  size_t getStages() const {
    return 2 * size;
  }

  /** The clock in Hz, clamped to MIN_CLOCK..MAX_CLOCK. */
  void setClock(float hz){
    hz = hz < MIN_CLOCK ? MIN_CLOCK : hz > MAX_CLOCK ? MAX_CLOCK : hz;
    if(hz == clock)
      return;
    clock = hz;
    float fc = ratio > 0 ? ratio * clock : maxCutoff;
    fc = fc > maxCutoff ? maxCutoff : fc;
    cutoff = fc > CUTOFF_LIMIT * sr ? CUTOFF_LIMIT * sr : fc;
    updateCoefficients();
  }

  float getClock() const {
    return clock;
  }

  /** The delay in seconds, N / (2 f_clk), through the clock. */
  void setDelay(float seconds){
    setClock(size / (seconds > 0 ? seconds : 1e-6f));
  }

  /** N / (2 f_clk), in seconds: the FIFO's delay, without the filters' */
  float getDelay() const {
    return size / clock;
  }

  /** The filters' current cutoff (-3 dB each), Hz. */
  float getCutoff() const {
    return cutoff;
  }

  /**
   * The filters' cutoff, ratio * f_clk up to maxCutoff Hz; ratio 0: fixed
   * at maxCutoff. Takes effect at once.
   */
  void setTracking(float cutoffRatio, float maxCutoffHz){
    ratio = cutoffRatio > 0 ? cutoffRatio : 0;
    maxCutoff = maxCutoffHz;
    float hz = clock;
    clock = 0;
    setClock(hz);
  }

  void setCompander(bool on){
    if(on && !compander)
      resetCompander();
    compander = on;
  }

  /** The compander's detector time constant, seconds. */
  void setCompanderTime(float seconds){
    compCoeff = expf(-1.0f / (seconds * sr));
  }

  /** Bucket noise, RMS (0 off). */
  void setNoise(float rms){
    noiseAmp = rms * 1.7320508f;
  }

  /** Charge leakage time constant, seconds (0 off). */
  void setLeak(float tau){
    leakTau = tau > 0 ? tau : 0;
    leak = leakTau > 0 ? expf(-getDelay() / leakTau) : 1.0f;
  }

  using SignalProcessor::process;

  float process(float u){
    if(compander){
      const float lo = COMPANDER_REF * COMPANDER_FLOOR;
      u *= COMPANDER_REF / (envComp > lo ? envComp : lo);
      envComp = compCoeff * envComp + (1 - compCoeff) * fabsf(u);
    }
    // clock events in [k - 1, k)
    while(next < 1.0f){
      int k = next + frac >= 1.0f;
      if(parity == 0){
        float v = 0;
        for(int m = 0; m < pairs; ++m){
          float gr = ginRe[m], gi = ginIm[m], zr = zinRe[k][m], zi = zinIm[k][m];
          v += gr * xinRe[m] - gi * xinIm[m];
          ginRe[m] = gr * zr - gi * zi;
          ginIm[m] = gr * zi + gi * zr;
        }
        if(hasReal){
          v += ginR * xinR;
          ginR *= zinR[k];
        }
        fifo[w] = v;
        if(++w >= size)
          w = 0;
      }else{
        float v = fifo[w] * leak;
        if(noiseAmp > 0)
          v += noise();
        float delta = v - held;
        held = v;
        for(int m = 0; m < pairs; ++m){
          float gr = goutRe[m], gi = goutIm[m], zr = zoutRe[k][m], zi = zoutIm[k][m];
          xoutRe[m] += gr * delta;
          xoutIm[m] += gi * delta;
          goutRe[m] = gr * zr - gi * zi;
          goutIm[m] = gr * zi + gi * zr;
        }
        if(hasReal){
          xoutR += goutR * delta;
          goutR *= zoutR[k];
        }
      }
      parity ^= 1;
      next += half;
      ++events;
    }
    next -= 1.0f;
    float y = h0 * held;
    for(int m = 0; m < pairs; ++m){
      float xr = xinRe[m], xi = xinIm[m], zr = zpRe[m], zi = zpIm[m];
      xinRe[m] = zr * xr - zi * xi + u;
      xinIm[m] = zr * xi + zi * xr;
      xr = xoutRe[m];
      xi = xoutIm[m];
      y += xr;
      xoutRe[m] = zr * xr - zi * xi;
      xoutIm[m] = zr * xi + zi * xr;
    }
    if(hasReal){
      xinR = zpR * xinR + u;
      y += xoutR;
      xoutR *= zpR;
    }
    if(events >= RESYNC_EVENTS)
      resync();
    if(compander){
      const float e = envExp;
      envExp = compCoeff * envExp + (1 - compCoeff) * fabsf(y);
      y *= e * (1.0f / COMPANDER_REF);
    }
    return y;
  }

  void process(FloatArray input, FloatArray output){
    size_t len = min(input.getSize(), output.getSize());
    float* in = input.getData();
    float* out = output.getData();
    for(size_t i = 0; i < len; ++i)
      out[i] = process(in[i]);
  }
};

#endif // __BBDLine_h__
