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
 * Parker 2011's crossover and 4x downsampling of the low branch are not
 * used. M_hf = 0 (and fewer low sections) is the lite tank.
 *
 * Memory: the cascades, then the two delay lines (create() order, so the
 * cascades land in fast memory): 4 (M_lf + 1)(P + 1) bytes, P the power of
 * two at or above ceil(fs / (2 minFc)) + 1, and 12 (M_hf + 1) bytes; then
 * 4 maxPeriod fs and 4 maxPeriod fs / 2.3 bytes, rounded up to powers of
 * two.
 */
class SpringTank {
public:
  static constexpr size_t CHUNK = 32;
  static constexpr float HIGH_PERIOD_RATIO = 2.3f;
  static constexpr float HIGH_DECAY = 2.5f;
  static constexpr float DRIP_HZ = 1000;
  static constexpr float GLIDE = 0.05f;
  static constexpr size_t LOWPASS_STAGES = 4;

private:
  typedef DelayLine<DELAY_LINEAR> Line;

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

  float shortestDelay() const {
    return CHUNK + depth + Line::min_delay + 1;
  }

  void configureBranch(Branch& b, float seconds){
    float maximum = b.line->getMaxDelay(CHUNK) - depth - 1;
    float d = seconds * sr - b.cascade->getDcDelay();
    b.target = min(max(d, shortestDelay()), maximum);
  }

  void configure(){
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

public:
  SpringTank(float sr, StretchedAllpassCascade* lowCascade, Line* lowLine,
             StretchedAllpassCascade* highCascade, Line* highLine, BiquadFilter* lowpass):
    sr(sr), lowpass(lowpass), fc(4300), period(0.056f), decay(2), drip(0),
    highLevel(0.0316f), depth(8 * sr / 48000), rate(100), dripLp(0), lfoChunk(0) {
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
   * 1.5, at most create()'s, and the lowpass.
   */
  void setFc(float hz){
    low.cascade->setStretch(sr / (2 * hz));
    fc = sr / (2 * low.cascade->getStretch());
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

  /** Delay line lengths, without modulation, after the glide */
  float getDelay() const {
    return low.target;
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
    low.line->clear();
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
      processBranch(low, x, yl, n);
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

  static void destroy(SpringTank* obj){
    StretchedAllpassCascade::destroy(obj->low.cascade);
    Line::destroy(obj->low.line);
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
