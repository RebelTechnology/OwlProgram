#ifndef __SpringTank_h__
#define __SpringTank_h__

#include <string.h>
#include "basicmaths.h"
#include "DelayLine.h"
#include "BiquadFilter.h"
#include "RandomLFO.h"

/**
 * A cascade of M identical stretched first-order allpasses (spectral delay
 * filter, Välimäki, Parker & Abel 2010):
 *
 *   H(z) = [(a + D(z)) / (1 + a D(z))]^M,   D(z) = z^-k
 *
 * Group delay (samples) for an integer stretch k:
 *
 *   tau(w) = M k (1 - a^2) / (1 + 2 a cos(w k) + a^2)
 *
 * With a > 0 it peaks at w k = pi, the transition frequency fs / (2k), and
 * repeats every fs / k; with k = 1 and a < 0 it peaks at DC. Its DC value is
 * M k (1 - a) / (1 + a) for any k.
 *
 * A fractional stretch replaces one unit delay of z^-k with a first-order
 * Thiran allpass (Parker 2011): D(z) = z^-K (eta + z^-1) / (1 + eta z^-1),
 * delay d = k - K in [0.5, 1.5), eta = (1 - d) / (1 + d). D stays allpass, so
 * H does. Up to 0.9 fs / (2k) its group delay follows tau(w) within 2% at
 * k = 5.58 (4300 Hz at 48 kHz), 5% for k >= 6 and 8% for k >= 4.8 (the
 * worst case is d = 0.5 or 1.5); the peak stays within 0.8% of fs / (2k)
 * for k >= 4.8. Stretches below 1.5 are set to 1.
 *
 * Each section is the one-multiply form y = a (x - D{y}) + D{x}. The signal
 * between sections m and m+1 is section m's output and section m+1's input,
 * so D is applied once per signal: M + 1 signals, each with a short history.
 * An integer stretch costs 1 multiply per section, a fractional one 2.
 *
 * Memory: (M + 1) (P + 1) floats, P the power of two above the largest
 * stretch's history; allocated by create(), nothing while processing.
 */
class StretchedAllpassCascade {
  size_t sections;
  size_t width;   // sections + 1 signals per time slot
  size_t mask;    // slots - 1
  size_t maxk;
  float* ring;    // slots x width: ring[slot * width + m] = signal m
  float* thiran;  // width: the Thiran output per signal
  size_t pos;
  size_t whole;   // K
  float eta;
  float coefficient;
  float stretch;

public:
  StretchedAllpassCascade(float* ring, float* thiran, size_t sections, size_t slots, size_t maxk):
    sections(sections), width(sections + 1), mask(slots - 1), maxk(maxk),
    ring(ring), thiran(thiran), pos(0), whole(0), eta(0), coefficient(0), stretch(1) {
    clear();
    setStretch(1);
  }

  size_t getSections() const {
    return sections;
  }

  void setCoefficient(float a){
    coefficient = a;
  }

  float getCoefficient() const {
    return coefficient;
  }

  /**
   * Stretch k in samples, in [1, maxStretch]. A change keeps the state but
   * moves the read taps: the output steps, so change it between notes or
   * under a crossfade.
   */
  void setStretch(float k){
    if(k < 1.5f){
      // D = z^-1: K = 0 and a unit delay, which the Thiran path below
      // gives with eta = 0
      stretch = 1;
      whole = 0;
      eta = 0;
      return;
    }
    k = min(k, (float)maxk);
    whole = (size_t)(k - 0.5f);
    float d = k - whole;
    eta = (1 - d) / (1 + d);
    if(fabsf(eta) < 1e-6f)
      eta = 0;
    stretch = k;
  }

  float getStretch() const {
    return stretch;
  }

  /** Group delay at DC, samples */
  float getDcDelay() const {
    return sections * stretch * (1 - coefficient) / (1 + coefficient);
  }

  /** The integer-stretch group delay tau(w) at w radians per sample */
  float getGroupDelay(float w) const {
    float a = coefficient;
    return sections * stretch * (1 - a * a) / (1 + 2 * a * cosf(w * stretch) + a * a);
  }

  void clear(){
    memset(ring, 0, (mask + 1) * width * sizeof(float));
    memset(thiran, 0, width * sizeof(float));
  }

  /** Process n samples in place */
  void process(float* io, size_t n){
    const float a = coefficient;
    const size_t w = width;
    float* t = thiran;
    for(size_t i = 0; i < n; ++i){
      pos = (pos + 1) & mask;
      float* now = ring + pos * w;
      // D{s}[n] = Thiran(s[n - K]): it reads s[n - K] and s[n - K - 1]
      const float* r1 = ring + ((pos - whole) & mask) * w;
      const float* r2 = ring + ((pos - whole - 1) & mask) * w;
      float s = io[i];
      now[0] = s;
      float tm;
      if(eta == 0){
        tm = r2[0];
        for(size_t m = 1; m < w; ++m){
          float tn = r2[m];
          s = a * (s - tn) + tm;
          now[m] = s;
          tm = tn;
        }
      }else{
        const float e = eta;
        tm = t[0] = e * (r1[0] - t[0]) + r2[0];
        for(size_t m = 1; m < w; ++m){
          float tn = e * (r1[m] - t[m]) + r2[m];
          t[m] = tn;
          s = a * (s - tn) + tm;
          now[m] = s;
          tm = tn;
        }
      }
      io[i] = s;
    }
  }

  float process(float x){
    process(&x, 1);
    return x;
  }

  static StretchedAllpassCascade* create(size_t sections, float maxStretch){
    size_t maxk = (size_t)max(ceilf(maxStretch), 1.0f);
    // the history reaches s[n - K - 1], K <= maxk - 1 (and K = 0 for k < 1.5)
    size_t slots = 2;
    while(slots < maxk + 1)
      slots <<= 1;
    float* ring = new float[slots * (sections + 1)];
    float* thiran = new float[sections + 1];
    return new StretchedAllpassCascade(ring, thiran, sections, slots, maxk);
  }

  static void destroy(StretchedAllpassCascade* obj){
    delete[] obj->ring;
    delete[] obj->thiran;
    delete obj;
  }
};

/**
 * A fixed rational resampler between fs and an internal rate fs q / p
 * (q <= p, q <= MAX_Q): SpringTank's downsampled low branch.
 *
 * Both directions share one Kaiser-windowed sinc (80 dB) at the rate
 * fs q = fi p, cut off at the internal Nyquist frequency, 2 HALF internal
 * samples long: flat (to 1e-4) up to 0.29 fi, and stopped from 0.71 fi.
 * Content up to fi / 4 (SpringTank's fc) is neither aliased by down() nor
 * imaged by up(); the band from fi / 4 to fi / 2 is, partly, and the tank's
 * lowpass at fc removes it. The phases are exact: no table interpolation.
 *
 * down() then up() delays by 2 HALF internal samples (getLatency()), linear
 * phase. Cost per fs sample: about 2 HALF (1 + q / p) multiply-adds.
 * Memory: 2 HALF maxP + 1 floats of kernel, about 2 HALF maxP / MAX_Q fs
 * samples of input history and HISTORY internal samples.
 */
class SpringTankResampler {
public:
  static constexpr int32_t HALF = 6;
  static constexpr int32_t MAX_Q = 16;
  static constexpr size_t HISTORY = 64;

private:
  float* kernel;   // 2 H + 1 points, H = HALF p, unit sum
  float* input;
  float* internal;
  size_t inputMask;
  size_t inputPos;
  uint32_t written;  // internal samples given to up()
  uint32_t newest;   // the newest internal sample the next output reads
  int32_t maxP;
  int32_t p, q;
  int32_t downPhase; // F units from the newest input to the next internal sample
  int32_t upPhase;   // F units from the newest internal sample read to the output

  static float besselI0(float x){
    float sum = 1, term = 1, h = 0.25f * x * x;
    for(int k = 1; k < 50 && term > 1e-9f * sum; ++k){
      term *= h / ((float)k * k);
      sum += term;
    }
    return sum;
  }

  void design(){
    const int32_t h = HALF * p;
    const float beta = 0.1102f * (80 - 8.7f);
    const float norm = 1 / besselI0(beta);
    float sum = 0;
    for(int32_t k = 0; k <= 2 * h; ++k){
      float x = (float)(k - h) / p; // internal samples
      float u = x / HALF;
      float w = besselI0(beta * sqrtf(max(1 - u * u, 0.0f))) * norm;
      float s = k == h ? 1 : sinf((float)M_PI * x) / ((float)M_PI * x);
      kernel[k] = s * w;
      sum += kernel[k];
    }
    for(int32_t k = 0; k <= 2 * h; ++k)
      kernel[k] /= sum;
  }

  SpringTankResampler(int32_t maxP, size_t inputSize):
    maxP(maxP), p(1), q(1) {
    kernel = new float[2 * HALF * maxP + 1];
    input = new float[inputSize];
    internal = new float[HISTORY];
    inputMask = inputSize - 1;
    design();
    reset();
  }

public:
  /**
   * The ratio p / q nearest to fs / fi = r (r in [1, maxRatio]), q up to
   * MAX_Q, the smaller q of equals; clears the state if it changes
   */
  void setRatio(float r){
    int32_t bp = p, bq = q;
    float best = 1e9f;
    for(int32_t d = 1; d <= MAX_Q; ++d){
      int32_t n = (int32_t)(r * d + 0.5f);
      if(n < d || n > maxP)
        continue;
      float e = fabsf((float)n / d - r);
      if(e < best){
        best = e;
        bp = n;
        bq = d;
      }
    }
    if(bp != p || bq != q){
      p = bp;
      q = bq;
      design();
      reset();
    }
  }

  int32_t getP() const {
    return p;
  }

  int32_t getQ() const {
    return q;
  }

  /** fi / fs, q / p */
  float getRatio() const {
    return (float)q / p;
  }

  /** down() to up(), internal samples */
  int32_t getLatency() const {
    return 2 * HALF;
  }

  void reset(){
    memset(input, 0, (inputMask + 1) * sizeof(float));
    memset(internal, 0, HISTORY * sizeof(float));
    inputPos = 0;
    written = 0;
    newest = (uint32_t)-1;
    downPhase = 0;
    upPhase = p - q;
  }

  /** n fs samples in, the internal samples out (at most n): their count */
  size_t down(const float* in, float* out, size_t n){
    const int32_t h2 = 2 * HALF * p;
    const float gain = (float)q;
    size_t m = 0;
    for(size_t i = 0; i < n; ++i){
      inputPos = (inputPos + 1) & inputMask;
      input[inputPos] = in[i];
      if(downPhase < q){
        float s = 0;
        size_t j = inputPos;
        for(int32_t k = downPhase; k <= h2; k += q, --j)
          s += input[j & inputMask] * kernel[k];
        out[m++] = gain * s;
        downPhase += p;
      }
      downPhase -= q;
    }
    return m;
  }

  /** m internal samples (down()'s count for this block) in, n fs samples out */
  void up(const float* in, size_t m, float* out, size_t n){
    const int32_t h2 = 2 * HALF * p;
    const float gain = (float)p;
    for(size_t j = 0; j < m; ++j)
      internal[(written++) & (HISTORY - 1)] = in[j];
    for(size_t i = 0; i < n; ++i){
      upPhase += q;
      while(upPhase >= p){
        upPhase -= p;
        newest++;
      }
      float s = 0;
      uint32_t j = newest;
      for(int32_t k = upPhase; k <= h2; k += p, --j)
        s += internal[j & (HISTORY - 1)] * kernel[k];
      out[i] = gain * s;
    }
  }

  /** maxRatio: the largest fs / fi setRatio() reaches */
  static SpringTankResampler* create(float maxRatio){
    int32_t maxP = (int32_t)ceilf(maxRatio * MAX_Q);
    size_t need = (size_t)(2 * HALF * ceilf(maxRatio)) + 2;
    size_t size = 2;
    while(size < need)
      size <<= 1;
    return new SpringTankResampler(maxP, size);
  }

  static void destroy(SpringTankResampler* obj){
    delete[] obj->kernel;
    delete[] obj->input;
    delete[] obj->internal;
    delete obj;
  }
};

/**
 * Fractional reads of a DelayLine<DELAY_INTEGER> through an 8-tap
 * Kaiser-windowed sinc (60 dB), the weights interpolated linearly from a
 * table of PHASES per sample: flat within 0.01 dB up to 0.27 of the line's
 * rate, for any fraction and while the delay moves. SpringTank's
 * downsampled loop reads its line here, where fc is a quarter of the rate:
 * a linear read loses up to 3.9 dB per pass there, a Lagrange3 1 dB, and a
 * Thiran allpass, flat when still, rings at each step of its integer part
 * and lengthens a modulated loop's decay by about 10%.
 *
 * The taps reach 3 samples newer than the delay: delays from 4 up.
 * Memory: 8 PHASES + 2 floats. Cost per output: 8 multiply-adds and 8
 * weight interpolations.
 */
class SpringTankSincRead {
public:
  static constexpr int32_t TAPS = 8;
  static constexpr int32_t PHASES = 64;
  static constexpr float MIN_DELAY = TAPS / 2;

private:
  float* table; // h((j - TAPS / 2 PHASES) / PHASES), j in [0, TAPS PHASES + 1]

  SpringTankSincRead(){
    const int32_t n = TAPS * PHASES;
    table = new float[n + 2];
    const float beta = 0.1102f * (60 - 8.7f);
    float i0 = 1, term = 1, h = 0.25f * beta * beta;
    for(int k = 1; k < 50 && term > 1e-9f * i0; ++k){
      term *= h / ((float)k * k);
      i0 += term;
    }
    for(int32_t j = 0; j <= n; ++j){
      float t = (float)(j - n / 2) / PHASES;
      float u = 2 * t / TAPS;
      float x = beta * sqrtf(max(1 - u * u, 0.0f));
      float w = 1, e = 1, q = 0.25f * x * x;
      for(int k = 1; k < 50 && e > 1e-9f * w; ++k){
        e *= q / ((float)k * k);
        w += e;
      }
      table[j] = (j == n / 2 ? 1 : sinf((float)M_PI * t) / ((float)M_PI * t)) * w / i0;
    }
    table[n + 1] = 0;
  }

public:
  /**
   * As DelayLine's ramped block read, before the block's write: out[i] is
   * the i-th of the next len samples to be written delayed by the delay
   * ramping from begin (at out[0]) towards end (out[len]), here plus len
   */
  void read(const DelayLine<DELAY_INTEGER>& line, float* out, size_t len,
            DelayTime begin, DelayTime end) const {
    const float* data = const_cast<DelayLine<DELAY_INTEGER>&>(line).getData();
    const size_t mask = line.getSize() - 1;
    const float step = end.difference(begin) / len;
    DelayTime d = begin;
    size_t index = line.getWriteIndex() - len;
    for(size_t i = 0; i < len; ++i){
      // the sample at delay D + k weighs h(f - k), k from -3 to 4
      float position = d.fraction * PHASES;
      int32_t j = (int32_t)position;
      float frac = position - j;
      size_t b = index + i - d.samples;
      float s = 0;
      for(int32_t k = 1 - TAPS / 2; k <= TAPS / 2; ++k){
        const float* t = table + j + (TAPS / 2 - k) * PHASES;
        s += (t[0] + frac * (t[1] - t[0])) * data[(b - k) & mask];
      }
      out[i] = s;
      d.fraction += step;
      d.normalise();
    }
  }

  static SpringTankSincRead* create(){
    return new SpringTankSincRead();
  }

  static void destroy(SpringTankSincRead* obj){
    delete[] obj->table;
    delete obj;
  }
};

/**
 * Spring reverb tank after Välimäki, Parker & Abel 2010 (parametric spring
 * reverberation): two feedback loops, each a stretched allpass cascade and a
 * modulated delay line, summed at the output. Mono in, wet mono out.
 *
 * Low chirps (C_lf): M_lf sections of stretch k = fs / (2 fc) and
 * coefficient a_lf > 0, so the group delay peaks at the transition
 * frequency fc; the loop output goes through an 8th-order Butterworth
 * lowpass at fc, which removes the images of the chirp above fc. The
 * series repeats every period seconds at DC: the delay line holds the
 * period less the cascade's DC group delay.
 *
 *   u = C_lf(x + g_lf v),   v = z^-L u,   y_lf = LP_fc(v)
 *
 * Defaults (Välimäki 2010's parameters at 48 kHz): fc 4300 Hz, period 56 ms,
 * a_lf 0.75, decay 2 s.
 *
 * Wide-band chirps (C_hf): M_hf sections of stretch 1 and coefficient
 * a_hf < 0 (default -0.6: most delay at DC, where the spring's wide-band
 * series has it), a period of period / 2.3 at DC, mixed in at
 * getHighLevel() (default -30 dB). M_hf = 0 leaves the branch out.
 *
 * Successive echoes alternate in polarity: the feedback gains are negative,
 * -10^(-3 period / T60) for the decay T60 (seconds, at DC; frequencies with
 * more group delay recirculate more slowly and ring longer). The wide-band
 * series decays HIGH_DECAY times faster. The output is the loop signal after
 * the delay, so the first arrival comes one period (at DC) after the input.
 *
 * Each delay is modulated by a RandomLFO (getModulationDepth() samples,
 * default 8 at 48 kHz, knots at getModulationRate() Hz), which smears
 * successive echoes as in the paper's filtered-noise delay modulation. The
 * delay ramps linearly over each chunk of up to CHUNK samples; period
 * changes glide with a one-pole of time constant GLIDE seconds (the tape-
 * like "boing"), and keep the delay above the shortest a chunk needs.
 *
 * Drip in [0, 1]: the input's high end (above DRIP_HZ) is boosted up to
 * 4 times (+12 dB) and the result driven into a cubic soft clipper, the
 * drive rising from 1/4 to 4 (output divided by the drive, so small inputs
 * stay linear): loud transients splash. At drip 0 a full-scale input loses
 * under 0.1 dB. Decay, drip, levels and modulation are safe to change
 * live; setFc() moves the cascade taps and steps the output (a tension
 * preset), and setPeriod() glides.
 *
 * Stability: the cascades are allpass and the linear delay reads have gains
 * at most 1, so the loops are stable for any decay (|g| < 1).
 *
 * Cost per sample, per section: 1 multiply and 2 adds (integer stretch) or
 * 2 and 3 (fractional), plus about 50 operations of filters, drip and delay
 * reads: about 350 to 450 multiplies at the defaults (M_lf 100, M_hf 200).
 * M_hf = 0 (and fewer low sections) is the lite tank.
 *
 * Downsampled low branch (createDownsampled()): the low-chirp loop runs at
 * fi = 4 fc, where the stretch is exactly 2 (1 multiply per section). fi is
 * fs q / p, the ratio nearest fs / (4 fc) with q <= 16, so setFc() lands
 * within about 1% of the request (4307.7 Hz for 4300; 3000 and 5000 Hz
 * exact). A SpringTankResampler takes the drip's output down to fi and the
 * loop's output back up; the lowpass at fc stays at fs. The chirp is the
 * full-rate formula's for the fc in use, without the fractional stretch's
 * error. The loop's delay line is read through a SpringTankSincRead, flat
 * up to fc while the delay moves, so the loop stays allpass: no crossover
 * notch, and no loss per pass (the full-rate linear read loses up to
 * 0.2 dB near fc). The output reads a second tap of the line, nearer by the
 * resampler's latency, so the first arrival still comes one period after
 * the input. Per fs sample the 100-section cascade costs 100 fi / fs
 * multiplies (36 at 4300 Hz) instead of 200, the resampler about 24
 * multiply-adds and the two sinc reads about 12. Its line holds
 * maxPeriod fs / 2 samples: fc runs from minFc to fs / 8.
 *
 * Parker 2011's cheaper low branch (chirp straightening above a crossover
 * at fc / 2, run at fs / 4) is not used: its upper-band chirp is the
 * full-rate one compressed twice towards fc, up to 68% off it at
 * a 0.75, and the straight band below fc / 2 is up to 30% off.
 *
 * Memory: the cascades, then the two delay lines (create() order, so the
 * cascades land in fast memory): 4 (M_lf + 1)(P + 1) bytes, P the power of
 * two at or above ceil(fs / (2 minFc)) + 1, and 12 (M_hf + 1) bytes; then
 * 4 maxPeriod fs and 4 maxPeriod fs / 2.3 bytes, rounded up to powers of
 * two. Downsampled: 20 (M_lf + 1) bytes of low cascade, the resampler's
 * kernel (192 fs / minFc + 4 bytes, 4.6 KB at 2000 Hz) and the sinc
 * reader's table (2 KB), and a low line of 2 maxPeriod fs bytes (rounded
 * up to a power of two).
 */
class SpringTank {
public:
  static constexpr size_t CHUNK = 32;
  static constexpr float HIGH_PERIOD_RATIO = 2.3f;
  static constexpr float HIGH_DECAY = 2.5f;
  static constexpr float DRIP_HZ = 1000;
  static constexpr float GLIDE = 0.05f;
  static constexpr size_t LOWPASS_STAGES = 4;

  static constexpr float MAX_RATIO = 0.5f; // the downsampled branch's highest fi / fs

private:
  typedef DelayLine<DELAY_LINEAR> Line;
  typedef DelayLine<DELAY_INTEGER> FineLine;

  struct Branch {
    StretchedAllpassCascade* cascade;
    Line* line;
    RandomLFO* lfo;
    DelayTime delay;  // where the current chunk's read ends
    float base;       // the gliding delay without modulation, samples
    float target;     // where base glides to
    float gain;
  };

  float sr;
  Branch low, high;
  BiquadFilter* lowpass;
  float fc;
  float period;
  float decay;
  float drip;
  float highLevel;
  float depth;
  float rate;
  float dripLp;
  float dripCoefficient;
  float glide;
  size_t lfoChunk;
  // the downsampled low branch: NULL and 1 at full rate
  SpringTankResampler* resampler;
  FineLine* fine;
  SpringTankSincRead* sinc;
  float ratio;   // fi / fs
  float minFc;

  float shortestDelay() const {
    return CHUNK + depth + Line::min_delay + 1;
  }

  void configureDownsampled(){
    // the output tap reads resampler->getLatency() nearer than the loop's
    float shortest = shortestDelay() + resampler->getLatency();
    float maximum = fine->getMaxDelay(CHUNK) - depth - 1;
    float d = period * sr * ratio - low.cascade->getDcDelay();
    low.target = min(max(d, shortest), maximum);
  }

  void configureBranch(Branch& b, float seconds){
    float maximum = b.line->getMaxDelay(CHUNK) - depth - 1;
    float d = seconds * sr - b.cascade->getDcDelay();
    b.target = min(max(d, shortestDelay()), maximum);
  }

  void configure(){
    if(resampler)
      configureDownsampled();
    else
      configureBranch(low, period);
    float g = powf(10.0f, -3 * period / decay);
    low.gain = -g;
    if(high.cascade){
      configureBranch(high, period / HIGH_PERIOD_RATIO);
      high.gain = -powf(10.0f, -3 * HIGH_DECAY * period / HIGH_PERIOD_RATIO / decay);
    }
  }

  void processBranch(Branch& b, const float* x, float* y, size_t n){
    // the read ends where the delay is at the end of this chunk
    b.base += glide * (b.target - b.base);
    DelayTime end(b.base + depth * b.lfo->generate());
    DelayTime begin(b.delay.samples - (int32_t)n, b.delay.fraction);
    DelayTime next(end.samples - (int32_t)n, end.fraction);
    b.line->read(y, n, begin, next);
    b.delay = end;
    float u[CHUNK];
    const float g = b.gain;
    for(size_t i = 0; i < n; ++i)
      u[i] = x[i] + g * y[i];
    b.cascade->process(u, n);
    b.line->write(u, n);
  }

  /** processBranch() for the downsampled low branch: m internal samples, y the output tap */
  void processDownsampled(const float* x, float* y, size_t m){
    Branch& b = low;
    b.base += glide * (b.target - b.base);
    DelayTime end(b.base + depth * ratio * b.lfo->generate());
    if(m){
      const int32_t tap = resampler->getLatency();
      DelayTime begin(b.delay.samples - (int32_t)m, b.delay.fraction);
      DelayTime next(end.samples - (int32_t)m, end.fraction);
      float v[CHUNK];
      sinc->read(*fine, v, m, begin, next);
      sinc->read(*fine, y, m, DelayTime(begin.samples - tap, begin.fraction),
                 DelayTime(next.samples - tap, next.fraction));
      const float g = b.gain;
      for(size_t i = 0; i < m; ++i)
        v[i] = x[i] + g * v[i];
      b.cascade->process(v, m);
      fine->write(v, m);
    }
    b.delay = end;
  }

public:
  /**
   * A downsampled low branch takes lowLine NULL, its line as fine, a
   * resampler and a sinc reader; the full-rate one those NULL
   */
  SpringTank(float sr, StretchedAllpassCascade* lowCascade, Line* lowLine,
             StretchedAllpassCascade* highCascade, Line* highLine, BiquadFilter* lowpass,
             SpringTankResampler* resampler = NULL, FineLine* fine = NULL,
             SpringTankSincRead* sinc = NULL, float minFc = 2000):
    sr(sr), lowpass(lowpass), fc(4300), period(0.056f), decay(2), drip(0),
    highLevel(0.0316f), depth(8 * sr / 48000), rate(100), dripLp(0), lfoChunk(0),
    resampler(resampler), fine(fine), sinc(sinc), ratio(1), minFc(minFc) {
    if(resampler)
      lowCascade->setStretch(2);
    low.cascade = lowCascade;
    low.line = lowLine;
    low.lfo = RandomLFO::create(sr / CHUNK, 1);
    high.cascade = highCascade;
    high.line = highLine;
    high.lfo = highCascade ? RandomLFO::create(sr / CHUNK, 2) : NULL;
    low.cascade->setCoefficient(0.75f);
    if(high.cascade){
      high.cascade->setCoefficient(-0.6f);
      high.cascade->setStretch(1);
    }
    dripCoefficient = 1 - expf(-2 * (float)M_PI * DRIP_HZ / sr);
    glide = 1 - expf(-(float)CHUNK / (GLIDE * sr));
    setFc(fc);
    reset();
  }

  /**
   * Transition frequency fc (Hz), the spring's tension: the low chirps'
   * group delay peaks here. Sets the stretch fs / (2 fc), at least
   * 1.5, at most create()'s, and the lowpass. A downsampled branch sets
   * its rate fi to the nearest fs q / p to 4 fc, with fc from
   * createDownsampled()'s minFc to fs / 8; a new rate clears the
   * resampler, a click, and replays the loop at the new rate.
   */
  void setFc(float hz){
    if(resampler){
      hz = min(max(hz, minFc), sr * MAX_RATIO / 4);
      resampler->setRatio(sr / (4 * hz));
      ratio = resampler->getRatio();
      fc = sr * ratio / 4;
    }else{
      low.cascade->setStretch(sr / (2 * hz));
      fc = sr / (2 * low.cascade->getStretch());
    }
    for(size_t i = 0; i < LOWPASS_STAGES; ++i){
      // Butterworth: Q = 1 / (2 sin((2i + 1) pi / 16)) for the 8th order
      float q = 1 / (2 * sinf((2 * i + 1) * (float)M_PI / (4 * LOWPASS_STAGES)));
      lowpass->getFilterStage(i).setLowPass(fc, q, sr);
    }
    configure();
  }

  /** The transition frequency in use (fs / (2 k)) */
  float getFc() const {
    return fc;
  }

  /** The low chirps' DC period (seconds): two traversals of the spring */
  void setPeriod(float seconds){
    period = seconds;
    configure();
  }

  float getPeriod() const {
    return period;
  }

  /** The low chirps' DC T60, seconds */
  void setDecay(float t60){
    decay = max(t60, 0.01f);
    configure();
  }

  float getDecay() const {
    return decay;
  }

  /** Low branch dispersion: its cascade coefficient a_lf, in (0, 1) */
  void setDispersion(float a){
    low.cascade->setCoefficient(a);
    configure();
  }

  float getDispersion() const {
    return low.cascade->getCoefficient();
  }

  /** Wide-band branch dispersion: its coefficient a_hf, in (-1, 0) */
  void setHighDispersion(float a){
    if(high.cascade){
      high.cascade->setCoefficient(a);
      configure();
    }
  }

  void setDrip(float value){
    drip = min(max(value, 0.0f), 1.0f);
  }

  float getDrip() const {
    return drip;
  }

  /** Gain of the wide-band chirps at the output */
  void setHighLevel(float gain){
    highLevel = gain;
  }

  float getHighLevel() const {
    return highLevel;
  }

  /** Delay modulation: depth in samples, knot rate in Hz */
  void setModulation(float samples, float hz){
    depth = max(min(samples, (float)CHUNK), 0.0f);
    rate = hz;
    lfoChunk = 0;
    configure();
  }

  float getModulationDepth() const {
    return depth;
  }

  float getModulationRate() const {
    return rate;
  }

  /** The feedback gains: low and wide-band branch */
  float getFeedback() const {
    return low.gain;
  }

  float getHighFeedback() const {
    return high.gain;
  }

  /** Delay line lengths, without modulation, after the glide, fs samples */
  float getDelay() const {
    return resampler ? low.target / ratio : low.target;
  }

  /** The low branch's rate fi / fs: q / p downsampled, else 1 */
  float getRatio() const {
    return ratio;
  }

  /** The downsampled branch's resampler, or NULL */
  SpringTankResampler* getResampler(){
    return resampler;
  }

  float getHighDelay() const {
    return high.target;
  }

  StretchedAllpassCascade* getCascade(){
    return low.cascade;
  }

  StretchedAllpassCascade* getHighCascade(){
    return high.cascade;
  }

  /** Clears the state and jumps the delays to their targets */
  void reset(){
    low.cascade->clear();
    if(resampler){
      resampler->reset();
      fine->clear();
    }else{
      low.line->clear();
    }
    low.base = low.target;
    low.delay = DelayTime(low.base);
    if(high.cascade){
      high.cascade->clear();
      high.line->clear();
      high.base = high.target;
      high.delay = DelayTime(high.base);
    }
    FloatArray s = lowpass->getState();
    memset(s.getData(), 0, s.getSize() * sizeof(float));
    dripLp = 0;
  }

  /** out may be in */
  void process(const float* in, float* out, size_t len){
    float x[CHUNK], yl[CHUNK], yh[CHUNK];
    while(len){
      size_t n = min(len, CHUNK);
      if(n != lfoChunk){
        // one knot step per chunk: scale the rate to the chunk length
        low.lfo->setFrequency(rate * n / CHUNK);
        if(high.lfo)
          high.lfo->setFrequency(rate * n / CHUNK);
        lfoChunk = n;
      }
      const float emphasis = 3 * drip;
      const float drive = 0.25f + 3.75f * drip;
      const float c = dripCoefficient;
      for(size_t i = 0; i < n; ++i){
        dripLp += c * (in[i] - dripLp);
        float v = drive * (in[i] + emphasis * (in[i] - dripLp));
        // cubic soft clip: unity slope at 0, 1 from 1.5 up
        v = v > 1.5f ? 1.0f : v < -1.5f ? -1.0f : v - (4.0f / 27) * v * v * v;
        x[i] = v / drive;
      }
      if(resampler){
        float xi[CHUNK], yi[CHUNK];
        size_t m = resampler->down(x, xi, n);
        processDownsampled(xi, yi, m);
        resampler->up(yi, m, yl, n);
      }else{
        processBranch(low, x, yl, n);
      }
      lowpass->process(yl, yl, n);
      if(high.cascade){
        processBranch(high, x, yh, n);
        const float h = highLevel;
        for(size_t i = 0; i < n; ++i)
          out[i] = yl[i] + h * yh[i];
      }else{
        memcpy(out, yl, n * sizeof(float));
      }
      in += n;
      out += n;
      len -= n;
    }
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  /**
   * lowSections and highSections: M_lf and M_hf (0 leaves the wide-band
   * branch out); minFc, the lowest transition frequency setFc() reaches;
   * maxPeriod, the longest period, seconds.
   */
  static SpringTank* create(float sr, size_t lowSections = 100, size_t highSections = 200,
                            float minFc = 2000, float maxPeriod = 0.1f){
    StretchedAllpassCascade* lc = StretchedAllpassCascade::create(lowSections, sr / (2 * minFc));
    StretchedAllpassCascade* hc = highSections ? StretchedAllpassCascade::create(highSections, 1) : NULL;
    BiquadFilter* lp = BiquadFilter::create(sr, LOWPASS_STAGES);
    size_t extra = 2 * CHUNK + 8;
    Line* ll = Line::create((size_t)(maxPeriod * sr) + extra);
    Line* hl = highSections ? Line::create((size_t)(maxPeriod * sr / HIGH_PERIOD_RATIO) + extra) : NULL;
    return new SpringTank(sr, lc, ll, hc, hl, lp);
  }

  /**
   * The tank with the downsampled low branch (see above); the arguments as
   * create()'s, minFc at least fs / 64
   */
  static SpringTank* createDownsampled(float sr, size_t lowSections = 100, size_t highSections = 200,
                                       float minFc = 2000, float maxPeriod = 0.1f){
    minFc = min(max(minFc, sr / 64), sr * MAX_RATIO / 4);
    StretchedAllpassCascade* lc = StretchedAllpassCascade::create(lowSections, 2);
    StretchedAllpassCascade* hc = highSections ? StretchedAllpassCascade::create(highSections, 1) : NULL;
    SpringTankResampler* rs = SpringTankResampler::create(sr / (4 * minFc));
    BiquadFilter* lp = BiquadFilter::create(sr, LOWPASS_STAGES);
    size_t extra = 2 * CHUNK + 8;
    FineLine* fl = FineLine::create((size_t)(maxPeriod * sr * MAX_RATIO) + extra + SpringTankResampler::HALF * 2);
    Line* hl = highSections ? Line::create((size_t)(maxPeriod * sr / HIGH_PERIOD_RATIO) + extra) : NULL;
    return new SpringTank(sr, lc, NULL, hc, hl, lp, rs, fl, SpringTankSincRead::create(), minFc);
  }

  static void destroy(SpringTank* obj){
    StretchedAllpassCascade::destroy(obj->low.cascade);
    if(obj->resampler){
      SpringTankResampler::destroy(obj->resampler);
      FineLine::destroy(obj->fine);
      SpringTankSincRead::destroy(obj->sinc);
    }else{
      Line::destroy(obj->low.line);
    }
    RandomLFO::destroy(obj->low.lfo);
    if(obj->high.cascade){
      StretchedAllpassCascade::destroy(obj->high.cascade);
      Line::destroy(obj->high.line);
      RandomLFO::destroy(obj->high.lfo);
    }
    BiquadFilter::destroy(obj->lowpass);
    delete obj;
  }
};

#endif // __SpringTank_h__
