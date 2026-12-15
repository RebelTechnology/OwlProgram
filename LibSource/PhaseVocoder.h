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
 * next. A region keeps its own analysis spectrum, multiplied by one complex
 * rotation: the one that gives its peak bin the synthesis phase. That keeps
 * the phase relations of the bins around a peak (the window's main lobe)
 * as analysed, and costs one sine and cosine and one atan2 per peak, none
 * per bin. A peak's synthesis phase is the previous frame's synthesis phase
 * in the same output bin, advanced by the peak's frequency, times the pitch
 * ratio, over a hop. The peak's frequency is the bin's instantaneous
 * frequency from the phase difference of the last two analysis frames.
 *
 * - Pitch shift (setRatio, 0.25 to 4): each region is moved by the whole
 *   number of bins nearest its peak's frequency times (ratio - 1), and its
 *   peak's phase advances at the shifted frequency. The output tone is at the
 *   shifted frequency (the phase advance sets it: within 0.004 cents on
 *   sines of 220 Hz to 3.15 kHz at ratios 0.3 to 3, N = 1024), but its
 *   spectrum is the input's moved by up to half a bin from there, so the
 *   overlapping frames are up to an eighth of a cycle apart (at N/4 hops):
 *   the level drops by up to 2.4 dB and ripples at the hop rate by up to
 *   1.1 dB. Partials are moved, not resampled, so formants move with them.
 * - Freeze (setFrozen): the spectrum of the next frame is captured, and
 *   played every frame from then on, its peaks advancing at their captured
 *   frequencies (times the ratio), until released. The input is still
 *   analysed, so release returns to it with no stale state.
 * - Capture and morph (capture, setMorph): capture() takes a snapshot of the
 *   next frame without freezing; setMorph(m) plays magnitudes interpolated
 *   in the log domain, |X|^(1-m) |S|^m, and peak frequencies interpolated
 *   linearly, between the live input X and the snapshot S. The phase
 *   relations within a region come from X below m = 0.5 and from S above.
 *   Freezing captures a new snapshot.
 * - Blur (setBlur): a one-pole smoother on each bin's magnitude across
 *   frames, time constant in seconds; it smears attacks and lets the
 *   spectrum ring on after the input stops. A bin that falls more than
 *   1 dB below its blurred magnitude keeps the analysis and the frequency
 *   it had before, so a stopped tone decays at its own pitch (a 1 kHz sine
 *   cut off: 0.6 cents flat). Blur always takes the phase-propagation
 *   path, as a ratio other than 1 does.
 *
 * With a ratio of 1, no freeze and no morph, the synthesis phases are the
 * analysis phases (the rotation is 1), so with no blur the output is the
 * input delayed by N samples, to the FFT's rounding (unit test: -120 dB).
 * Switching into or out of that state, or releasing a freeze, moves the
 * phases in one frame; the overlap-add crossfades the change over N
 * samples.
 *
 * process() takes any block length: the work is a frame every hop
 * samples. Everything is allocated by create(); nothing is allocated in
 * process(). Memory: 16.5 N + 19 floats and N/2 + 1 ints (70 KB at
 * N = 1024), plus the FastFourierTransform's own.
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
  float* mag;           // |X|
  float* blurMag;       // |X| smoothed across frames
  float* heardMag;      // |heard|
  float* heldFreq;      // per bin, the last frequency measured while heard, in bins
  float* target;        // the morphed magnitudes
  float* snapMag;       // the snapshot's magnitudes
  float* snapFreq;      // the snapshot's bin frequencies, in bins
  int* peaks;
  size_t npeaks;
  float ratio;
  float morph;
  float blur;           // per-frame retention of blurMag
  bool frozen;
  bool captureRequested;
  bool hasSnapshot;
  bool hasPrevious;

  static constexpr float twopi = 6.28318530717958647692f;
  // a bin more than 1 dB below its blurred magnitude is fading: the frames that
  // cut a tone off measure a biased frequency (23 cents on a 1 kHz sine at
  // -60 dB, 0.6 cents at -1 dB), so it keeps the analysis it last had
  static constexpr float heard_floor = 0.89f;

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

  /** The peak regions of S (magnitudes smag), played at magnitudes m, moved and rotated into Y */
  void synthesise(const ComplexFloat* S, const float* smag, const float* m, bool scaled, bool isFrozen, float w){
    findPeaks(m);
    for(size_t k = 0; k <= half; ++k)
      Y[k] = ComplexFloat(0, 0);
    size_t lo = 0;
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
      float sp = smag[p];
      if(sp <= 0){
        lo = hi;
        continue;
      }
      float f;
      if(isFrozen)
        f = snapFreq[p];
      else if(w > 0)
        f = (1 - w) * frequency(p) + w * snapFreq[p];
      else
        f = frequency(p);
      float shifted = f * ratio;
      long shift = lroundf(shifted - (float)p);
      long d = (long)p + shift;
      if(d < 0 || d > (long)half){
        lo = hi;
        continue;
      }
      // the unit phasor of the peak's synthesis phase
      ComplexFloat e;
      ComplexFloat prev = Yprev[d];
      float pm = sqrtf(prev.re * prev.re + prev.im * prev.im);
      if(pm > 1e-20f){
        float a = twopi * shifted * (float)hop / (float)size;
        a = princarg(a);
        float c = cosf(a), s = sinf(a);
        float ur = prev.re / pm, ui = prev.im / pm;
        e = ComplexFloat(ur * c - ui * s, ur * s + ui * c);
      }else{
        // a new peak: its analysis phase
        e = ComplexFloat(S[p].re / sp, S[p].im / sp);
      }
      // rot = e conj(S[p]) / |S[p]|
      float ur = S[p].re / sp, ui = S[p].im / sp;
      ComplexFloat rot(e.re * ur + e.im * ui, e.im * ur - e.re * ui);
      for(size_t k = lo; k < hi; ++k){
        long dst = (long)k + shift;
        if(dst < 0 || dst > (long)half)
          continue;
        float g = 1.0f;
        if(scaled)
          g = smag[k] > 0 ? m[k] / smag[k] : 0.0f;
        Y[dst].re += (S[k].re * rot.re - S[k].im * rot.im) * g;
        Y[dst].im += (S[k].re * rot.im + S[k].im * rot.re) * g;
      }
      lo = hi;
    }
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
    if(ratio == 1.0f && w == 0 && !blurred){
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
               ComplexFloat* bins, float* reals, int* peaks)
    : fft(fft), size(size), half(size / 2), hop(hop), mask(size - 1), sr(sr),
      window(window), synthWindow(synthWindow), input(input), output(output),
      frame(frame), spectrum(spectrum), peaks(peaks),
      ratio(1), morph(0), blur(0), frozen(false), captureRequested(false) {
    size_t n = half + 1;
    X = bins;
    Xprev = bins + n;
    Y = bins + 2 * n;
    Yprev = bins + 3 * n;
    snap = bins + 4 * n;
    heard = bins + 5 * n;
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
      X[k] = Xprev[k] = Y[k] = Yprev[k] = snap[k] = heard[k] = ComplexFloat(0, 0);
      mag[k] = blurMag[k] = heardMag[k] = target[k] = snapMag[k] = 0;
      heldFreq[k] = snapFreq[k] = (float)k;
    }
    pos = 0;
    count = 0;
    npeaks = 0;
    hasSnapshot = false;
    hasPrevious = false;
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
                            new ComplexFloat[6 * n], new float[7 * n], new int[n]);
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
    delete pv;
  }
};

#endif /* __PhaseVocoder_h__ */
