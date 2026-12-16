#ifndef __PhaseVocoder_h__
#define __PhaseVocoder_h__

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include "FloatArray.h"
#include "ComplexFloatArray.h"
#include "FastFourierTransform.h"
#include "SignalProcessor.h"

/**
 * A streaming phase vocoder with identity phase locking (Laroche and Dolson
 * 1999, "Improved phase vocoder time-scale modification of audio"), peak-based
 * pitch shifting (Laroche and Dolson 1999, "New phase-vocoder techniques for
 * pitch-shifting, harmonizing and other exotic effects"), spectral freeze,
 * blur and morph.
 *
 * Analysis and synthesis use a periodic Hann window of N samples (a
 * FastFourierTransform size, 256 to 4096) and a hop of N/4 or less, so the
 * squared windows overlap-add to a constant, which the synthesis window
 * divides out. The input is delayed by exactly N samples (getLatency()):
 * a frame is analysed once its last sample is in, and its first sample is
 * the next one out.
 *
 * Each frame's magnitude spectrum is cut into regions around its peaks (a
 * bin above its two neighbours either side, within 100 dB of the frame's
 * largest), each region reaching to the lowest bin between its peak and the
 * next. A region is moved by its peak's shift and multiplied by one complex
 * rotation: the one that gives its peak's new bin the synthesis phase, the
 * last frame's there advanced by the peak's new frequency over a hop. The
 * peak's frequency is its instantaneous frequency from the phase difference
 * of the last two analysis frames.
 *
 * A peak whose bins either side fit the lobe of a sinusoid (the Hann
 * window's transform, sin(pi v) / (pi v (1 - v^2)) at v bins off its
 * frequency, centred; within -20 dB, and within 0.1 radian of one phase) is
 * modelled as one: its lobe, 16 bins either side, is taken out of the
 * spectrum and put back at the new frequency, whole, so a partial's tail
 * in its neighbours' regions moves with it, not with them. Its frequency
 * and amplitude are measured again from its own bin with the other lobes
 * taken out, which leaves no beating with its neighbours (partials 5.6
 * bins apart: none at -94 dB). What the lobes leave of a modelled region
 * moves with it through a five-tap kernel that moves by fractional bins
 * (kernel()), so the region is the analysis moved by its peak's exact shift
 * and its frames overlap-add to a steady tone: no hop-rate sidebands.
 * Regions not modelled (noise: a random peak's neighbours do not fit) move
 * by whole bins.
 *
 * - Pitch shift (setRatio, 0.25 to 4): each region moves by its peak's
 *   frequency times (ratio - 1), its peak's phase advancing at the shifted
 *   frequency (within 0.01 cent: unit test). Partials are moved, not
 *   resampled, so formants move with them. A sine keeps its level within
 *   0.001 dB, and the power off it is below -85 dB; C4's harmonics 1-16,
 *   below -80 dB (unit test).
 * - Freeze (setFrozen): the spectrum of the next frame is captured, and
 *   played every frame from then on, its peaks advancing at their captured
 *   frequencies (times the ratio), until released. The input is still
 *   analysed, so release returns to it with no stale state.
 * - Capture and morph (capture, setMorph): capture() takes a snapshot of the
 *   next frame without freezing; setMorph(m) plays magnitudes interpolated
 *   in the log domain, |X|^(1-m) |S|^m, and peak frequencies interpolated
 *   linearly, between the live input X and the snapshot S. A region's bins
 *   come from X below m = 0.5 and from S above. A modelled region takes one
 *   gain, its sinusoid's interpolated amplitude over its source's; a region
 *   not modelled, bin by bin. Freezing captures a new snapshot.
 * - Blur (setBlur): a one-pole smoother on each bin's magnitude across
 *   frames, time constant in seconds; it smears attacks and lets the
 *   spectrum ring on after the input stops. A modelled peak's smoothed level
 *   follows its own lobe's, and its region takes one gain, the smoothed
 *   level over its own: a held tone comes out as it went in (C4's
 *   harmonics at 0.5 s: -89 dB off them, unit test). A bin that falls more
 *   than 1 dB below its blurred magnitude keeps the analysis and the
 *   frequency it had before, so a stopped tone decays at its own pitch (a
 *   1 kHz sine cut off: 0.6 cents flat). Blur always takes the
 *   phase-propagation path, as a ratio other than 1 does.
 *
 * With a ratio of 1, no freeze and no morph, the synthesis phases are the
 * analysis phases (the rotation is 1), so with no blur the output is the
 * input delayed by N samples, to the FFT's rounding (unit test: -120 dB).
 * Switching out of that state moves the phases in one frame, the
 * overlap-add crossfading the change over N samples. Switching into it (a
 * ratio returning to 1, a freeze released, blur or morph off) turns the
 * synthesis phases to the analysis phases by pi/8 a frame, at most eight
 * frames, before the exact path: a phase that had drifted by pi, turned in
 * one frame, would cancel its partial for a hop.
 *
 * process() takes any block length: the work is a frame every hop
 * samples. Everything is allocated by create(); nothing is allocated in
 * process(). Memory: 22.5 N + 47 floats, N/2 + 1 ints and N/6 + 1 peak
 * records of 40 bytes (101 KB at N = 1024 on the device), plus the
 * FastFourierTransform's own.
 */
class PhaseVocoder : public SignalProcessor {
public:
  static constexpr size_t default_fft_size = 1024;
  static constexpr size_t default_hop = 256;
  static constexpr float min_ratio = 0.25f;
  static constexpr float max_ratio = 4.0f;

private:
  FastFourierTransform* fft;
  size_t size;      // N
  size_t half;      // N/2: bins 0..half
  size_t hop;
  size_t mask;
  float sr;
  float* window;
  float* synthWindow;
  float* input;     // ring of the last N inputs
  float* output;    // ring of the overlap-added frames
  size_t pos;       // next ring position to write and read
  size_t count;     // samples since the last frame
  FloatArray frame;
  ComplexFloatArray spectrum; // FastFourierTransform's own layout
  ComplexFloat* X;      // this frame's analysis, bins 0..half
  ComplexFloat* Xprev;  // the last frame's analysis
  ComplexFloat* Y;      // this frame's synthesis
  ComplexFloat* Yprev;  // the last frame's synthesis
  ComplexFloat* snap;   // the snapshot
  ComplexFloat* heard;  // per bin, the last analysis not far below the blurred magnitude
  ComplexFloat* src;    // synthesise()'s S, less its modelled sinusoids, bins -2..half+2
  ComplexFloat* res;    // the live analysis less its modelled sinusoids, bins -2..half+2
  ComplexFloat* own;    // per bin, the synthesis of the peak moved there (none: 0)
  ComplexFloat* ownPrev; // the last frame's
  ComplexFloat* clean;  // per bin, a modelled peak's own value, the other lobes taken out (none: 0)
  ComplexFloat* cleanPrev; // the last frame's
  float* mag;           // |X|
  float* blurMag;       // |X| smoothed across frames
  float* heardMag;      // |heard|
  float* heldFreq;      // per bin, the last frequency measured while heard, in bins
  float* target;        // the morphed magnitudes
  float* snapMag;       // the snapshot's magnitudes
  float* snapFreq;      // the snapshot's bin frequencies, in bins
  int* peaks;
  struct Peak {
    int p, lo, hi;       // the peak bin and its region
    bool live;           // the region takes the live analysis (else synthesise()'s S)
    float freq;          // the peak's frequency, bins: measured, held or the snapshot's
    float level;         // its live level: its own bin's, the other lobes out, if modelled
    ComplexFloat liveAmp; // the live analysis's modelled sinusoid there, amplitude at the frame's centre (none: 0)
    ComplexFloat amp;    // the source's
  };
  Peak* info;
  size_t maxPeaks;      // peaks are 3 or more bins apart: (N/2) / 3 + 1
  size_t npeaks;
  float ratio;
  float morph;
  float blur;           // per-frame retention of blurMag
  bool frozen;
  bool captureRequested;
  bool hasSnapshot;
  bool hasPrevious;
  bool tracked;         // own holds the last frame's peaks
  bool cleanSet, cleanPrevSet; // clean, cleanPrev hold any

  static constexpr float twopi = 6.28318530717958647692f;
  // a bin more than 1 dB below its blurred magnitude is fading: the frames that
  // cut a tone off measure a biased frequency (23 cents on a 1 kHz sine at
  // -60 dB, 0.6 cents at -1 dB), so it keeps the analysis it last had
  static constexpr float heard_floor = 0.89f;
  // a modelled lobe's reach either side of its peak, bins: Hann's falls to -88 dB at 20
  static constexpr size_t lobe_span = 16;
  // a peak is modelled if its bins either side are within -20 dB of the lobe its own bin predicts
  static constexpr float model_fit = 0.01f;
  // the most a region's phase turns a frame on the way back to the exact path, radians
  static constexpr float settle_step = 0.3926991f;

  static float princarg(float phase){
    return phase - twopi * floorf(phase / twopi + 0.5f);
  }

  /** The spectrum in FastFourierTransform's layout, bin k of 0..half */
  ComplexFloat getBin(size_t k){
#ifdef ARM_CORTEX
    // arm_rfft_fast_f32 packs the real Nyquist bin into bin 0's imaginary part
    if(k == 0)
      return ComplexFloat(spectrum[0].re, 0);
    if(k == half)
      return ComplexFloat(spectrum[0].im, 0);
    return spectrum[k];
#else
    // KissFFT's full complex transform: bins 0..N-1, the upper half mirrored
    if(k == 0 || k == half)
      return ComplexFloat(spectrum[k].re, 0);
    return spectrum[k];
#endif
  }

  void setBin(size_t k, ComplexFloat c){
#ifdef ARM_CORTEX
    if(k == 0)
      spectrum[0].re = c.re;
    else if(k == half)
      spectrum[0].im = c.re;
    else
      spectrum[k] = c;
#else
    if(k == 0 || k == half){
      spectrum[k] = ComplexFloat(c.re, 0);
    }else{
      spectrum[k] = c;
      spectrum[size - k] = ComplexFloat(c.re, -c.im);
    }
#endif
  }

  /** Instantaneous frequency of live bin k, in bins */
  float liveFrequency(size_t k){
    if(!hasPrevious)
      return (float)k;
    ComplexFloat a = X[k], b = Xprev[k];
    // an onset (the bin 60 dB or more below this frame's last frame): no phase advance to measure
    if(b.re * b.re + b.im * b.im <= 1e-6f * (a.re * a.re + a.im * a.im))
      return (float)k;
    // arg(a conj(b)): the phase advance over the hop
    float dphi = atan2f(a.im * b.re - a.re * b.im, a.re * b.re + a.im * b.im);
    float expected = twopi * (float)k * (float)hop / (float)size;
    return (float)k + princarg(dphi - expected) * (float)size / (twopi * (float)hop);
  }

  void findPeaks(const float* m){
    float largest = 0;
    for(size_t k = 0; k <= half; ++k)
      largest = m[k] > largest ? m[k] : largest;
    npeaks = 0;
    if(largest <= 0)
      return;
    float floor = largest * 1e-5f;
    for(size_t k = 0; k <= half; ++k){
      float v = m[k];
      if(v <= floor)
        continue;
      // strictly above the lower neighbours, at least the upper ones: one peak on a plateau
      if(k >= 1 && !(v > m[k - 1]))
        continue;
      if(k >= 2 && !(v > m[k - 2]))
        continue;
      if(k + 1 <= half && !(v >= m[k + 1]))
        continue;
      if(k + 2 <= half && !(v >= m[k + 2]))
        continue;
      peaks[npeaks++] = (int)k;
    }
  }

  /** Frequency of bin k, in bins: measured unless it is fading, else the last one measured */
  float frequency(size_t k){
    if(mag[k] >= heard_floor * blurMag[k])
      heldFreq[k] = liveFrequency(k);
    return heldFreq[k];
  }

  /**
   * kernel(v) at v = 0, 1/32, ..., 2.5 (even in v, 0 past 2.5): moving a
   * spectrum up by s = I + r bins, I an integer and |r| <= 1/2, takes
   * Y[k + I] = sum over j = -2..2 of (-1)^j e^(i pi r) kernel(j - r) X[k - j].
   * Exact for r = 0; otherwise the frame is multiplied by an approximation
   * of e^(2 pi i r n / N) that is out by a gain that varies across the
   * frame, but whose squared-Hann-weighted overlap-add at N/4 hops is
   * constant: Hann^2 (the analysis and synthesis windows) times that gain
   * has no component at 4 and -4 bins (the hop rate), and its 0 bin is
   * Hann^2's. So a moved stationary partial overlap-adds to a steady tone
   * at its new frequency, with no hop-rate sidebands (-89 dB at most, at
   * any r, N = 256 to 4096, hops N/4 and N/8; 0.001 dB off in level).
   * Of the taps that meet those three constraints, the kernel takes the
   * nearest to the exact modulation in squared error weighted by Hann^4,
   * with a cost on the taps beyond 1.5 bins that grows without bound at
   * 2.5, so that the kernel moves continuously as s passes a half-integer
   * (and then I changes) and is the identity at r = 0. Designed offline;
   * owl-fx eval/checks/blk_phasevocoder/shiftkernel regenerates it.
   */
  static float kernel(float v){
    static const float k[81] = {
      1.00000000f, 9.98606145e-01f, 9.94146407e-01f, 9.85791326e-01f, 9.72213745e-01f, 9.51799929e-01f,
      9.23156559e-01f, 8.85917842e-01f, 8.41491759e-01f, 7.93067276e-01f, 7.44566321e-01f, 6.99181378e-01f,
      6.58524454e-01f, 6.22724533e-01f, 5.91038883e-01f, 5.62453806e-01f, 5.36054373e-01f, 5.09494305e-01f,
      4.80663210e-01f, 4.49075311e-01f, 4.14183795e-01f, 3.75599593e-01f, 3.33450198e-01f, 2.88746953e-01f,
      2.43446201e-01f, 1.99941084e-01f, 1.60184413e-01f, 1.25058219e-01f, 9.43778455e-02f, 6.73429817e-02f,
      4.30305637e-02f, 2.07121707e-02f, 0.0f, -1.90952010e-02f, -3.61292697e-02f, -5.01976535e-02f,
      -5.99601567e-02f, -6.38247952e-02f, -6.04234710e-02f, -4.93851565e-02f, -3.20557617e-02f, -1.15072597e-02f,
      8.47672671e-03f, 2.48231310e-02f, 3.60047854e-02f, 4.19574752e-02f, 4.34961990e-02f, 4.17386293e-02f,
      3.77503075e-02f, 3.29928473e-02f, 2.83099897e-02f, 2.36960109e-02f, 1.91574972e-02f, 1.47364009e-02f,
      1.05336411e-02f, 6.71472959e-03f, 3.47553403e-03f, 9.71170608e-04f, -7.47432408e-04f, -1.74111745e-03f,
      -2.13622325e-03f, -2.06742412e-03f, -1.64317875e-03f, -9.37877689e-04f, 0.0f, 1.13337685e-03f,
      2.41994229e-03f, 3.79437604e-03f, 5.15109580e-03f, 6.33423729e-03f, 7.14933174e-03f, 7.41263060e-03f,
      7.03288289e-03f, 6.07796712e-03f, 4.76447679e-03f, 3.36656440e-03f, 2.11267406e-03f, 1.13444647e-03f,
      4.72719927e-04f, 1.09590706e-04f, 0.0f
    };
    float a = fabsf(v) * 32.0f;
    if(!(a < 80.0f))
      return 0.0f;
    int i = (int)a;
    float t = a - (float)i;
    return k[i] + t * (k[i + 1] - k[i]);
  }

  /** Hann's transform, centred and normalised: sin(pi v) / (pi v (1 - v^2)) */
  static float lobe(float v){
    float a = fabsf(v);
    if(a < 1e-3f)
      return 1.0f;
    if(fabsf(a - 1.0f) < 1e-3f)
      return 0.5f;
    return sinf(0.5f * twopi * a) / (0.5f * twopi * a * (1.0f - a * a));
  }

  /**
   * Add a sinusoid's Hann lobe to y (bins 0..half): (-1)^k a lobe(k - f) at
   * bins k within lobe_span of f, a its amplitude at the frame's centre, the
   * negative-frequency image folded in at 0 and N/2.
   */
  void addLobe(ComplexFloat* y, float f, ComplexFloat a){
    long kc = lroundf(f);
    // (-1)^k sin(pi (k - f)) = -sin(pi f): one sine for the lobe, unless f is a whole bin
    float sf = sinf(0.5f * twopi * f);
    bool fast = fabsf(sf) > 1e-3f;
    ComplexFloat c(-a.re * sf * (2.0f / twopi), -a.im * sf * (2.0f / twopi));
    for(long k = kc - (long)lobe_span; k <= kc + (long)lobe_span; ++k){
      float v = k - f;
      ComplexFloat val;
      if(fast){
        float g = 1.0f / (v - v * v * v);
        val = ComplexFloat(c.re * g, c.im * g);
      }else{
        float g = lobe(v);
        if(k & 1)
          g = -g;
        val = ComplexFloat(a.re * g, a.im * g);
      }
      if(k >= 0 && k <= (long)half){
        y[k].re += val.re;
        y[k].im += val.im;
      }
      if(k <= 0 && -k <= (long)half){
        y[-k].re += val.re;
        y[-k].im -= val.im;
      }else if(k >= (long)half && (long)size - k >= 0){
        y[size - k].re += val.re;
        y[size - k].im -= val.im;
      }
    }
  }

  /**
   * The amplitude, at the frame's centre, of a sinusoid at f whose lobe has
   * its peak at bin p of x, if bins p - 1 and p + 1 fit the lobe; else 0.
   */
  ComplexFloat fit(const ComplexFloat* x, size_t p, float f){
    float v = (float)p - f;
    if(p < 1 || p >= half || !(fabsf(v) <= 1.0f))
      return ComplexFloat(0, 0);
    // its main lobe has one phase at the frame's centre: (-1)^k x[k] at p - 1
    // and p + 1 within about 0.1 radian of p's (cheap, and noise mostly fails it)
    ComplexFloat x0 = x[p];
    for(int j = -1; j <= 1; j += 2){
      ComplexFloat t = x[p + j];
      float dot = -(t.re * x0.re + t.im * x0.im);
      float cross = t.im * x0.re - t.re * x0.im;
      if(!(dot > 0) || fabsf(cross) > 0.1f * dot)
        return ComplexFloat(0, 0);
    }
    float l[3];
    float sv = sinf(0.5f * twopi * v);
    if(fabsf(sv) > 1e-3f){
      for(int j = -1; j <= 1; ++j){
        float u = v + (float)j;
        l[j + 1] = (j ? -sv : sv) / (0.5f * twopi * u * (1.0f - u * u));
      }
    }else{
      for(int j = -1; j <= 1; ++j)
        l[j + 1] = lobe(v + (float)j);
    }
    float sign = (p & 1) ? -1.0f : 1.0f;
    float g0 = sign / l[1];
    ComplexFloat a(x0.re * g0, x0.im * g0);
    float err = 0, ref = 0;
    for(int j = -1; j <= 1; j += 2){
      float g = -sign * l[j + 1];
      ComplexFloat t = x[p + j];
      float er = t.re - a.re * g, ei = t.im - a.im * g;
      err += er * er + ei * ei;
      ref += t.re * t.re + t.im * t.im;
    }
    return err <= model_fit * ref ? a : ComplexFloat(0, 0);
  }

  /** Mirror bins 1, 2 and half - 1, half - 2 of x into -1, -2 and half + 1, half + 2 */
  void mirror(ComplexFloat* x){
    for(size_t j = 1; j <= 2; ++j){
      x[-(long)j] = ComplexFloat(x[j].re, -x[j].im);
      x[half + j] = ComplexFloat(x[half - j].re, -x[half - j].im);
    }
  }

  /**
   * The peak regions of S (magnitudes smag, S: X, heard or snap), played at
   * magnitudes m (scaled: m is not smag), moved and rotated into Y. With
   * settle > 0 (on the way to the exact path) each region's rotation is
   * turned towards 1 by up to settle radians; true when every one reached it.
   */
  bool synthesise(const ComplexFloat* S, const float* smag, const float* m, bool scaled, bool isFrozen, float w,
                  float settle = 0){
    bool settled = true;
    bool snapSource = S == snap;
    bool blurred = blur > 0;
    findPeaks(m);
    if(npeaks > maxPeaks)
      npeaks = maxPeaks;

    // the regions, and where each takes its source: the live analysis, or (a
    // snapshot, or a fading bin under blur) S
    size_t lo = 0;
    size_t found = 0;
    for(size_t i = 0; i < npeaks; ++i){
      size_t p = (size_t)peaks[i];
      size_t hi = half + 1;
      if(i + 1 < npeaks){
        // the lowest bin between the peaks (peaks are 3 or more bins apart) starts the next region
        size_t next = (size_t)peaks[i + 1];
        hi = p + 1;
        for(size_t k = p + 2; k < next; ++k)
          if(m[k] < m[hi])
            hi = k;
      }
      Peak& pk = info[found];
      pk.p = p;
      pk.lo = lo;
      pk.hi = hi;
      lo = hi;
      if(smag[p] <= 0)
        continue;
      pk.live = !snapSource && mag[p] >= heard_floor * blurMag[p];
      pk.freq = isFrozen ? snapFreq[p] : frequency(p);
      pk.liveAmp = ComplexFloat(0, 0);
      pk.amp = ComplexFloat(0, 0);
      pk.level = mag[p];
      found++;
    }

    // the live analysis less its modelled sinusoids; each again from its own
    // bin less the other lobes: its frequency from its phase advance since
    // the last frame, its amplitude, and its level for the region's gain
    ComplexFloat* t = cleanPrev;
    cleanPrev = clean;
    clean = t;
    bool b0 = cleanPrevSet;
    cleanPrevSet = cleanSet;
    cleanSet = false;
    if(b0)
      for(size_t k = 0; k <= half; ++k)
        clean[k] = ComplexFloat(0, 0);
    bool modelledLive = false;
    if(!isFrozen){
      for(size_t i = 0; i < found; ++i){
        Peak& pk = info[i];
        if(mag[pk.p] >= heard_floor * blurMag[pk.p])
          pk.liveAmp = fit(X, pk.p, pk.freq);
        modelledLive = modelledLive || pk.liveAmp.re != 0 || pk.liveAmp.im != 0;
      }
    }
    // with none, the regions that read res read X (and take no taps either side)
    const ComplexFloat* liveRes = X;
    if(modelledLive){
      liveRes = res;
      cleanSet = true;
      for(size_t k = 0; k <= half; ++k)
        res[k] = X[k];
      for(size_t i = 0; i < found; ++i){
        Peak& pk = info[i];
        if(pk.liveAmp.re != 0 || pk.liveAmp.im != 0)
          addLobe(res, pk.freq, ComplexFloat(-pk.liveAmp.re, -pk.liveAmp.im));
      }
      for(size_t i = 0; i < found; ++i){
        Peak& pk = info[i];
        if(pk.liveAmp.re == 0 && pk.liveAmp.im == 0)
          continue;
        size_t p = pk.p;
        float sign = (p & 1) ? -1.0f : 1.0f;
        float g = sign * lobe((float)p - pk.freq);
        ComplexFloat c(res[p].re + pk.liveAmp.re * g, res[p].im + pk.liveAmp.im * g);
        clean[p] = c;
        float f = pk.freq;
        ComplexFloat b = cleanPrev[p];
        if(tracked && (b.re != 0 || b.im != 0)){
          float dphi = atan2f(c.im * b.re - c.re * b.im, c.re * b.re + c.im * b.im);
          float expected = twopi * (float)p * (float)hop / (float)size;
          float live = (float)p + princarg(dphi - expected) * (float)size / (twopi * (float)hop);
          if(fabsf((float)p - live) <= 1.0f)
            f = heldFreq[p] = live;
        }
        float l = sign * lobe((float)p - f);
        ComplexFloat a(c.re / l, c.im / l);
        addLobe(res, pk.freq, pk.liveAmp);
        addLobe(res, f, ComplexFloat(-a.re, -a.im));
        pk.freq = f;
        pk.liveAmp = a;
        pk.level = sqrtf(c.re * c.re + c.im * c.im);
        if(blurred) // the blurred level of a modelled peak follows its own lobe's, not its bin's
          blurMag[p] += (1 - blur) * (pk.level - mag[p]);
      }
      mirror(res);
    }

    // S, less its modelled sinusoids, for the modelled regions that take it;
    // a region not modelled reads its source as it is: the live analysis
    // (less the modelled lobes), or S at the played magnitudes, bin by bin
    bool plain = S == X && !scaled;
    bool any = false;
    for(size_t i = 0; i < found; ++i){
      Peak& pk = info[i];
      if(pk.live && (pk.liveAmp.re != 0 || pk.liveAmp.im != 0)){
        pk.amp = pk.liveAmp;
        continue;
      }
      pk.amp = plain ? ComplexFloat(0, 0) : fit(S, pk.p, pk.freq);
      bool modelled = pk.amp.re != 0 || pk.amp.im != 0;
      pk.live = plain && !modelled;
      any = any || modelled;
    }
    if(any){
      for(size_t k = 0; k <= half; ++k)
        src[k] = S[k];
      for(size_t i = 0; i < found; ++i){
        Peak& pk = info[i];
        if(!pk.live && (pk.amp.re != 0 || pk.amp.im != 0))
          addLobe(src, pk.freq, ComplexFloat(-pk.amp.re, -pk.amp.im));
      }
      mirror(src);
    }

    t = ownPrev;
    ownPrev = own;
    own = t;
    for(size_t k = 0; k <= half; ++k){
      Y[k] = ComplexFloat(0, 0);
      own[k] = ComplexFloat(0, 0);
    }
    for(size_t i = 0; i < found; ++i){
      Peak& pk = info[i];
      size_t p = pk.p;
      bool modelled = pk.amp.re != 0 || pk.amp.im != 0;
      const ComplexFloat* x = pk.live ? liveRes : (modelled ? src : S);
      bool binGains = !pk.live && !modelled && scaled;
      // f: the frequency played; fs: where the source's lobe is
      float live = pk.freq;
      float fs = snapSource ? snapFreq[p] : live;
      float f = isFrozen ? snapFreq[p] : (w > 0 ? (1 - w) * live + w * snapFreq[p] : live);
      float shifted = f * ratio;
      float s = shifted - fs;
      long shift = lroundf(s);
      float r = s - (float)shift;
      long d = (long)p + shift;
      if(d < 0 || d > (long)half)
        continue;
      // a modelled region's gain: its level played over its source's
      // a modelled region's gain: its sinusoid's amplitude played over its
      // source's, each a level at bin p over the lobe there
      float gain = 1.0f;
      if(modelled && scaled){
        float played = (blurred ? blurMag[p] : pk.level) / lobe((float)p - pk.freq);
        if(w > 0){
          float captured = snapMag[p] / lobe((float)p - snapFreq[p]);
          played = expf((1 - w) * logf(played + 1e-20f) + w * logf(captured + 1e-20f));
        }
        float source = sqrtf(pk.amp.re * pk.amp.re + pk.amp.im * pk.amp.im);
        gain = played / source;
      }
      // the kernel's taps, real, and e^(i pi r) (r = 0: the identity, one
      // tap); a region not modelled moves by whole bins, as noise is no
      // steadier for the kernel
      float kv[5] = {0, 0, 1, 0, 0};
      ComplexFloat q(1, 0);
      int taps = 0;
      if(r != 0 && modelled){
        q = ComplexFloat(cosf(0.5f * twopi * r), sinf(0.5f * twopi * r));
        for(int j = -2; j <= 2; ++j)
          kv[j + 2] = (j & 1) ? -kernel((float)j - r) : kernel((float)j - r);
        taps = 2;
      }
      // z: the peak's own moved source at bin d, its new bin: the residual's, and the model's
      float zr0 = 0, zi0 = 0;
      for(int j = -taps; j <= taps; ++j){
        zr0 += kv[j + 2] * x[(long)p - j].re;
        zi0 += kv[j + 2] * x[(long)p - j].im;
      }
      ComplexFloat z(q.re * zr0 - q.im * zi0, q.re * zi0 + q.im * zr0);
      // the model moved by s: its amplitude at the centre turns by pi s
      float fd = fs + s;
      ComplexFloat b(0, 0);
      if(modelled){
        float sc = 0.5f * twopi * s;
        float cs = cosf(sc), ss = sinf(sc);
        b = ComplexFloat(pk.amp.re * cs - pk.amp.im * ss, pk.amp.re * ss + pk.amp.im * cs);
        float g = lobe((float)d - fd);
        if(d & 1)
          g = -g;
        z.re += b.re * g;
        z.im += b.im * g;
      }
      float zm = sqrtf(z.re * z.re + z.im * z.im);
      if(!(zm > 1e-20f))
        continue;
      // rot: the rotation that gives bin d the peak's synthesis phase, its own
      // value there in the last frame (or, if it was elsewhere, the output's)
      // advanced by the new frequency over a hop; a new peak: none
      ComplexFloat rot(1, 0);
      ComplexFloat prev = tracked ? ownPrev[d] : ComplexFloat(0, 0);
      if(prev.re == 0 && prev.im == 0)
        prev = Yprev[d];
      float pm = sqrtf(prev.re * prev.re + prev.im * prev.im);
      if(pm > 1e-20f){
        float a = princarg(twopi * shifted * (float)hop / (float)size);
        float ca = cosf(a), sa = sinf(a);
        float ur = prev.re / pm, ui = prev.im / pm;
        ComplexFloat e(ur * ca - ui * sa, ur * sa + ui * ca);
        float zr = z.re / zm, zi = z.im / zm;
        rot = ComplexFloat(e.re * zr + e.im * zi, e.im * zr - e.re * zi);
        if(settle > 0){
          float a = atan2f(rot.im, rot.re);
          if(fabsf(a) > settle){
            settled = false;
            a -= copysignf(settle, a);
            rot = ComplexFloat(cosf(a), sinf(a));
          }else{
            rot = ComplexFloat(1, 0);
          }
        }
      }
      own[d] = ComplexFloat(z.re * rot.re - z.im * rot.im, z.re * rot.im + z.im * rot.re);
      rot = ComplexFloat(rot.re * gain, rot.im * gain);
      q = ComplexFloat(q.re * rot.re - q.im * rot.im, q.re * rot.im + q.im * rot.re);
      long from = (long)pk.lo + shift, to = (long)pk.hi + shift;
      if(from < 0)
        from = 0;
      if(to > (long)half + 1)
        to = (long)half + 1;
      if(taps){
        for(long dst = from; dst < to; ++dst){
          const ComplexFloat* u = x + (dst - shift);
          float yr = 0, yi = 0;
          for(int j = -2; j <= 2; ++j){
            yr += kv[j + 2] * u[-j].re;
            yi += kv[j + 2] * u[-j].im;
          }
          Y[dst].re += q.re * yr - q.im * yi;
          Y[dst].im += q.re * yi + q.im * yr;
        }
      }else{
        for(long dst = from; dst < to; ++dst){
          long k = dst - shift;
          float g = 1.0f;
          if(binGains)
            g = smag[k] > 0 ? m[k] / smag[k] : 0.0f;
          float yr = x[k].re * g, yi = x[k].im * g;
          Y[dst].re += q.re * yr - q.im * yi;
          Y[dst].im += q.re * yi + q.im * yr;
        }
      }
      if(modelled)
        addLobe(Y, fd, ComplexFloat(b.re * rot.re - b.im * rot.im, b.re * rot.im + b.im * rot.re));
    }
    tracked = true;
    return settled;
  }

  void processFrame(){
    for(size_t k = 0; k < size; ++k)
      frame[k] = input[(pos + k) & mask] * window[k];
    fft->fft(frame, spectrum);
    for(size_t k = 0; k <= half; ++k){
      X[k] = getBin(k);
      mag[k] = sqrtf(X[k].re * X[k].re + X[k].im * X[k].im);
      blurMag[k] = blur * blurMag[k] + (1 - blur) * mag[k];
      // a blurred bin rings on after its input stops, with the phase relations it had before it faded
      if(mag[k] >= heard_floor * blurMag[k]){
        heard[k] = X[k];
        heardMag[k] = mag[k];
      }
    }
    bool blurred = blur > 0;
    if(captureRequested){
      for(size_t k = 0; k <= half; ++k){
        float g = heardMag[k] > 0 ? blurMag[k] / heardMag[k] : 0.0f;
        snap[k] = ComplexFloat(heard[k].re * g, heard[k].im * g);
        snapMag[k] = g > 0 ? blurMag[k] : 0.0f;
        snapFreq[k] = frequency(k);
      }
      hasSnapshot = true;
      captureRequested = false;
    }

    // S, smag: the spectrum whose phase relations each region keeps, and its magnitudes;
    // m: the magnitudes played (scaled: m differs from smag)
    const ComplexFloat* S = X;
    const float* smag = mag;
    const float* m = mag;
    bool scaled = false;
    if(blurred){
      S = heard;
      smag = heardMag;
      m = blurMag;
      scaled = true;
    }
    bool isFrozen = frozen && hasSnapshot;
    float w = isFrozen ? 1.0f : (hasSnapshot ? morph : 0.0f);
    if(isFrozen){
      S = snap;
      smag = snapMag;
      m = snapMag;
      scaled = false;
    }else if(w > 0){
      const float tiny = 1e-20f;
      for(size_t k = 0; k <= half; ++k)
        target[k] = expf((1 - w) * logf(m[k] + tiny) + w * logf(snapMag[k] + tiny));
      m = target;
      scaled = true;
      if(w >= 0.5f){
        S = snap;
        smag = snapMag;
      }
    }
    if(ratio == 1.0f && w == 0 && !blurred && tracked){
      // on the way to the exact path: the synthesis phases turn to the
      // analysis phases by settle_step a frame, so that no frame's overlap
      // with the last cancels a partial whose phase had drifted by up to pi
      if(synthesise(S, smag, m, scaled, isFrozen, w, settle_step))
        tracked = false;
    }else if(ratio == 1.0f && w == 0 && !blurred){
      // the synthesis phases are the analysis phases
      npeaks = 0;
      for(size_t k = 0; k <= half; ++k)
        Y[k] = X[k];
    }else{
      synthesise(S, smag, m, scaled, isFrozen, w);
    }

    for(size_t k = 0; k <= half; ++k){
      Yprev[k] = Y[k];
      Xprev[k] = X[k];
      setBin(k, Y[k]);
    }
    hasPrevious = true;
    fft->ifft(spectrum, frame);
    for(size_t k = 0; k < size; ++k)
      output[(pos + k) & mask] += frame[k] * synthWindow[k];
  }

public:
  PhaseVocoder(FastFourierTransform* fft, size_t size, size_t hop, float sr,
               float* window, float* synthWindow, float* input, float* output,
               FloatArray frame, ComplexFloatArray spectrum,
               ComplexFloat* bins, float* reals, int* peaks, Peak* info)
    : fft(fft), size(size), half(size / 2), hop(hop), mask(size - 1), sr(sr),
      window(window), synthWindow(synthWindow), input(input), output(output),
      frame(frame), spectrum(spectrum), peaks(peaks), info(info), maxPeaks(size / 6 + 1),
      ratio(1), morph(0), blur(0), frozen(false), captureRequested(false) {
    size_t n = half + 1;
    X = bins;
    Xprev = bins + n;
    Y = bins + 2 * n;
    Yprev = bins + 3 * n;
    snap = bins + 4 * n;
    heard = bins + 5 * n;
    src = bins + 6 * n + 2;
    res = bins + 7 * n + 6;
    own = bins + 8 * n + 8;
    ownPrev = bins + 9 * n + 8;
    clean = bins + 10 * n + 8;
    cleanPrev = bins + 11 * n + 8;
    mag = reals;
    blurMag = reals + n;
    heardMag = reals + 2 * n;
    heldFreq = reals + 3 * n;
    target = reals + 4 * n;
    snapMag = reals + 5 * n;
    snapFreq = reals + 6 * n;
    for(size_t k = 0; k < size; ++k)
      window[k] = 0.5f - 0.5f * cosf(twopi * (float)k / (float)size);
    // the squared windows' overlap-add, the same at every sample for hop <= N/4:
    // their sum over the frame divided by the hop, summed pairwise in place (N
    // a power of two) so that single precision loses no more than log2 N roundings
    for(size_t k = 0; k < size; ++k)
      synthWindow[k] = window[k] * window[k];
    for(size_t step = 1; step < size; step *= 2)
      for(size_t k = 0; k < size; k += 2 * step)
        synthWindow[k] += synthWindow[k + step];
    float scale = (float)hop / synthWindow[0];
    for(size_t k = 0; k < size; ++k)
      synthWindow[k] = window[k] * scale;
    reset();
  }

  /** Clear the audio, the snapshot and the blur; keep the settings. */
  void reset(){
    for(size_t k = 0; k < size; ++k){
      input[k] = 0;
      output[k] = 0;
    }
    size_t n = half + 1;
    for(size_t k = 0; k < n; ++k){
      X[k] = Xprev[k] = Y[k] = Yprev[k] = snap[k] = heard[k] = own[k] = ownPrev[k] = clean[k] = cleanPrev[k] = ComplexFloat(0, 0);
      mag[k] = blurMag[k] = heardMag[k] = target[k] = snapMag[k] = 0;
      heldFreq[k] = snapFreq[k] = (float)k;
    }
    pos = 0;
    count = 0;
    npeaks = 0;
    hasSnapshot = false;
    hasPrevious = false;
    tracked = false;
    cleanSet = cleanPrevSet = false;
    captureRequested = frozen;
  }

  /** The pitch ratio, clamped to [0.25, 4]. */
  void setRatio(float r){
    ratio = r < min_ratio ? min_ratio : (r > max_ratio ? max_ratio : r);
  }
  float getRatio() const { return ratio; }

  /** Freeze: on engaging, the next frame is captured and then played until released. */
  void setFrozen(bool f){
    if(f && !frozen){
      captureRequested = true;
      hasSnapshot = false;
    }
    frozen = f;
  }
  bool isFrozen() const { return frozen; }

  /** Take a snapshot of the next frame, for setMorph(), without freezing. */
  void capture(){
    captureRequested = true;
  }
  bool hasCapture() const { return hasSnapshot; }

  /** 0: the live input; 1: the snapshot; between, log magnitudes and linear frequencies. */
  void setMorph(float m){
    morph = m < 0 ? 0 : (m > 1 ? 1 : m);
  }
  float getMorph() const { return morph; }

  /** Blur time constant in seconds (0: off). */
  void setBlur(float seconds){
    blur = seconds > 0 ? expf(-(float)hop / (seconds * sr)) : 0.0f;
  }
  /** The per-frame retention of the blur's smoother */
  float getBlurCoefficient() const { return blur; }

  size_t getLatency() const { return size; }
  size_t getFftSize() const { return size; }
  size_t getHopSize() const { return hop; }
  /** Peaks found in the last frame */
  size_t getPeakCount() const { return npeaks; }

  float process(float x){
    input[pos] = x;
    float y = output[pos];
    output[pos] = 0;
    pos = (pos + 1) & mask;
    if(++count == hop){
      count = 0;
      processFrame();
    }
    return y;
  }

  /** In place is allowed. */
  void process(FloatArray in, FloatArray out){
    size_t len = min(in.getSize(), out.getSize());
    const float* src = in.getData();
    float* dst = out.getData();
    size_t n = 0;
    while(n < len){
      size_t k = min(hop - count, len - n);
      for(size_t i = 0; i < k; ++i){
        float x = src[n + i];
        dst[n + i] = output[pos];
        output[pos] = 0;
        input[pos] = x;
        pos = (pos + 1) & mask;
      }
      n += k;
      count += k;
      if(count == hop){
        count = 0;
        processFrame();
      }
    }
  }

  /**
   * fftSize: 256 to 4096, a power of two; hop: fftSize/4 or less, dividing it.
   */
  static PhaseVocoder* create(float sampleRate, size_t fftSize = default_fft_size, size_t hop = default_hop){
    ASSERT(fftSize >= 256 && fftSize <= 4096 && (fftSize & (fftSize - 1)) == 0, "PhaseVocoder: FFT size 256 to 4096, a power of two");
    ASSERT(hop >= 1 && hop <= fftSize / 4 && fftSize % hop == 0, "PhaseVocoder: hop at most N/4, dividing N");
    size_t n = fftSize / 2 + 1;
    return new PhaseVocoder(FastFourierTransform::create(fftSize), fftSize, hop, sampleRate,
                            new float[fftSize], new float[fftSize], new float[fftSize], new float[fftSize],
                            FloatArray::create(fftSize), ComplexFloatArray::create(fftSize),
                            new ComplexFloat[12 * n + 8], new float[7 * n], new int[n],
                            new Peak[fftSize / 6 + 1]);
  }

  static void destroy(PhaseVocoder* pv){
    FastFourierTransform::destroy(pv->fft);
    delete[] pv->window;
    delete[] pv->synthWindow;
    delete[] pv->input;
    delete[] pv->output;
    FloatArray::destroy(pv->frame);
    ComplexFloatArray::destroy(pv->spectrum);
    delete[] pv->X;
    delete[] pv->mag;
    delete[] pv->peaks;
    delete[] pv->info;
    delete pv;
  }
};

#endif /* __PhaseVocoder_h__ */
