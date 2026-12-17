#ifndef __TapeStage_h__
#define __TapeStage_h__

#include <stdint.h>
#include "basicmaths.h"
#include "SignalProcessor.h"
#include "BiquadFilter.h"
#include "DelayLine.h"
#include "RandomLFO.h"

/**
 * Tape colour, in four parts that a tape design can use together
 * (TapeStage) or apart (a tape echo records through TapeSaturator, reads
 * its own DelayLine at TapeTransport's head delays and plays back through
 * TapeEQ):
 *
 * - TapeSaturator: the record path's saturation, tanh with first-order
 *   antiderivative antialiasing (ADAA), drive and bias; or, on OWL3, a
 *   Jiles-Atherton hysteresis model.
 * - TapeEQ: the playback head's response, a head-bump peak and a gap/HF
 *   loss lowpass.
 * - TapeTransport: wow and flutter as one tape speed deviation shared by
 *   every head, and the record-to-playback delay of up to MAX_HEADS
 *   playback heads at set ratios of a base delay.
 * - TapeStage: the three in series (record, tape, playback) as one
 *   SignalProcessor, the tape a short line that wow and flutter modulate.
 *
 * All single precision; nothing is allocated outside create(). Single
 * channel: give each channel its own stage (seed the transports alike for
 * the same wow on both, as one tape would have).
 */

/**
 * Record-path saturation. With drive g and bias b, the static curve is
 *
 *   f(x) = (tanh(g x + b) - tanh(b)) / (g (1 - tanh(b)^2))
 *
 * unity gain at low level for every drive and bias, zero at zero; it
 * saturates at (1 - tanh(b)) / (g (1 - tanh(b)^2)) above and the mirror
 * below. A bias of 0 gives odd harmonics only; a bias moves the operating
 * point off the middle of the curve, so even harmonics appear (the
 * asymmetry of an under- or over-biased tape). Gain staging is the
 * caller's: at high drive the output peaks lower.
 *
 * TANH_ADAA (the default) replaces f(x[n]) by the mean of f between x[n-1]
 * and x[n] (Parker, Zavalishin and Le Bivic 2016; Bilbao et al. 2017), with
 * the antiderivative of tanh, log(cosh(u)) = |u| + log(1 + exp(-2|u|)) -
 * log(2): the |u| part's difference is taken exactly, so only the bounded
 * log term loses precision when the step is small; under EPSILON it falls
 * back to tanh at the midpoint. ADAA delays by half a sample and is a
 * gentle lowpass in the linear region (cos(pi f / fs): -0.47 dB at
 * 5 kHz, -1.9 dB at 10 kHz). For a 4990 Hz sine at full scale and a
 * drive of 4 it lowers the aliased energy from -18 to -23.5 dB of the
 * harmonics against TANH (plain tanh per sample); first-order ADAA helps
 * less with tanh than with a hard clipper, whose spectrum falls more
 * slowly. Cost: one expf and one log1pf a sample.
 *
 * HYSTERESIS (OWL3: see the cost below) is the Jiles-Atherton model in
 * Chowdhury's real-time form (DAFx 2019): the magnetisation M follows the
 * field H = HSCALE g x along
 *
 *   dM/dt = dH/dt (f1 + f2) / f3,   Q = (H + alpha M) / a,
 *   L(Q) = coth(Q) - 1/Q,   L'(Q) = 1/Q^2 - coth(Q)^2 + 1,
 *   f1 = (1 - c) dM (Man - M) / ((1 - c) d k - alpha (Man - M)),
 *   f2 = c L'(Q) / a,   f3 = 1 - c alpha L'(Q) / a,   Man = L(Q)
 *
 * with d the sign of dH/dt and dM 1 when M moves towards Man, else 0, in
 * units of the saturation magnetisation (Ms = 1): a = 0.0629, k = 0.0771,
 * alpha = 1.6e-3, c = 0.17, the ferric oxide constants of the paper's
 * table (Ms 3.5e5 A/m, a 22 kA/m, k 27 kA/m) divided by its Ms. The paper
 * takes dH/dt by the trapezoidal rule, hd = 2 fs (h - h1) - hd1, whose pole
 * at Nyquist sits on the unit circle, and takes a fourth-order Runge-Kutta
 * step at 16x oversampling. Here hd = (1 + D) fs (h - h1) - D hd1 with
 * D = DERIVATIVE_DAMPING = 0.75, which moves that pole inside, and M takes
 * one second-order Runge-Kutta step a sample, without oversampling; M is held
 * within +-Ms, which bounds the steps too large for RK2 that loud input at
 * high drive gives. The output is OUTPUT_GAIN M / g: with HSCALE = 3 a the
 * anhysteretic curve has unity slope, and OUTPUT_GAIN puts the gain of the
 * fundamental at 0 dB where it peaks, at an input of about 1 / g. Below
 * that the reversible part alone answers (the Rayleigh region), about
 * -10 dB at -40 dBFS: the low-level loss of tape without AC bias, so record
 * near 1 / g. The loop's memory gives the level-dependent phase of tape;
 * bias does not apply. Cost: two
 * tanhf and about eight divisions a sample, 5.9 times TANH_ADAA on the
 * host (Tools/bench/TapeStageBench.cpp: 113 against 19 ns a sample, tanhf
 * alone 14), which is why it is an OWL3 option and OWL2 designs use
 * TANH_ADAA. A state that goes non-finite resets to zero.
 */
class TapeSaturator : public SignalProcessor {
public:
  enum Mode {
    TANH,
    TANH_ADAA,
    HYSTERESIS
  };
  static constexpr float EPSILON = 1e-3f;
  static constexpr float LN2 = 0.69314718f;
  static constexpr float JA_A = 0.0628571f;
  static constexpr float JA_K = 0.0771429f;
  static constexpr float JA_ALPHA = 1.6e-3f;
  static constexpr float JA_C = 0.17f;
  static constexpr float HSCALE = 3.0f * JA_A;
  static constexpr float DERIVATIVE_DAMPING = 0.75f;
  static constexpr float OUTPUT_GAIN = 1.8f;

  TapeSaturator(float sr = 48000, float drive = 1.0f, float bias = 0.0f): sr(sr) {
    setDrive(drive);
    setBias(bias);
    reset();
  }

  void setSampleRate(float value){
    sr = value;
  }
  float getSampleRate() const {
    return sr;
  }

  /** Linear gain into the curve, at least 1e-3 */
  void setDrive(float drive){
    g = max(drive, 1e-3f);
    update();
  }
  float getDrive() const {
    return g;
  }
  /** Operating-point offset, within +-2 (tanh modes) */
  void setBias(float bias){
    b = min(max(bias, -2.0f), 2.0f);
    update();
  }
  float getBias() const {
    return b;
  }
  void setMode(Mode m){
    if(m != mode){
      mode = m;
      reset();
    }
  }
  Mode getMode() const {
    return mode;
  }

  void reset(){
    u1 = b;
    lu1 = logTerm(b);
    m = 0;
    h1 = 0;
    hd1 = 0;
  }

  /** The static curve f(x) (TANH), without antialiasing */
  float curve(float x) const {
    return (tanhf(g * x + b) - tb) * makeup;
  }

  float process(float x){
    if(mode == TANH)
      return curve(x);
    if(mode == TANH_ADAA){
      float u = g * x + b;
      float lu = logTerm(u);
      float y = averageTanh(u, u1, lu, lu1);
      u1 = u;
      lu1 = lu;
      return (y - tb) * makeup;
    }
    return hysteresis(x);
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  void process(const float* input, float* output, size_t len){
    for(size_t i = 0; i < len; ++i)
      output[i] = process(input[i]);
  }

  /** The mean of tanh over the segment from b to a, as TANH_ADAA takes it */
  static float averageTanh(float a, float b){
    return averageTanh(a, b, logTerm(a), logTerm(b));
  }

  static TapeSaturator* create(float sr, float drive = 1.0f, float bias = 0.0f){
    return new TapeSaturator(sr, drive, bias);
  }
  static void destroy(TapeSaturator* obj){
    delete obj;
  }

private:
  float sr;
  float g, b, tb, makeup;
  Mode mode = TANH_ADAA;
  float u1, lu1; // the previous sample's u and logTerm(u)
  float m, h1, hd1;

  // log(cosh(u)) - |u| + log(2), the bounded part of tanh's antiderivative
  static float logTerm(float u){
    return log1pf(expf(-2.0f * fabsf(u)));
  }
  // lb is logTerm(b) as process() kept it, so each sample takes one
  static float averageTanh(float a, float b, float la, float lb){
    float d = a - b;
    if(fabsf(d) < EPSILON)
      return tanhf(0.5f * (a + b));
    return ((fabsf(a) - fabsf(b)) + (la - lb)) / d;
  }

  void update(){
    tb = tanhf(b);
    makeup = 1.0f / (g * (1.0f - tb * tb));
  }

  // dM/dt over dH/dt, at (M, H) moving in the direction of hd
  static float slope(float M, float H, float hd){
    float Q = (H + JA_ALPHA * M) * (1.0f / JA_A);
    float L, Lp;
    if(fabsf(Q) < 1e-3f){
      L = Q * (1.0f / 3.0f);
      Lp = 1.0f / 3.0f;
    }else{
      float coth = 1.0f / tanhf(Q);
      L = coth - 1.0f / Q;
      Lp = 1.0f / (Q * Q) - coth * coth + 1.0f;
    }
    float diff = L - M;
    float d = hd >= 0.0f ? 1.0f : -1.0f;
    float f1 = 0.0f;
    if((diff >= 0.0f) == (d > 0.0f)){
      float den = (1.0f - JA_C) * d * JA_K - JA_ALPHA * diff;
      if(fabsf(den) > 1e-6f)
        f1 = (1.0f - JA_C) * diff / den;
    }
    float f2 = JA_C * (1.0f / JA_A) * Lp;
    float f3 = 1.0f - JA_C * JA_ALPHA * (1.0f / JA_A) * Lp;
    return (f1 + f2) / f3;
  }

  float hysteresis(float x){
    float h = HSCALE * g * x;
    float hd = (1.0f + DERIVATIVE_DAMPING) * sr * (h - h1) - DERIVATIVE_DAMPING * hd1;
    float T = 1.0f / sr;
    float k1 = T * hd1 * slope(m, h1, hd1);
    float hm = 0.5f * (h + h1), hdm = 0.5f * (hd + hd1);
    float k2 = T * hdm * slope(m + 0.5f * k1, hm, hdm);
    float next = m + k2;
    if(!(fabsf(next) <= 1.0f)){
      // a step too large for one RK2 step, or a non-finite state
      if(next == next){
        next = next > 0.0f ? 1.0f : -1.0f;
      }else{
        next = 0;
        hd = 0;
      }
    }
    m = next;
    h1 = h;
    hd1 = hd;
    return m * OUTPUT_GAIN / g;
  }
};

/**
 * The playback head's response: a head-bump peak (gain dB at freq, width
 * q), a 2nd-order Butterworth lowpass for the gap and HF losses, -3 dB at
 * the loss frequency, and a 1st-order low cut, -3 dB at its frequency (the
 * playback chain's LF roll-off; it also keeps DC out of an echo loop with
 * a gain above 1, which would otherwise latch). All bilinear with
 * prewarping, so the set frequencies are exact. Transposed direct form
 * II; nothing is allocated.
 *
 * gapLoss() and spacingLoss() give the -3 dB frequency of the two
 * physical losses for a tape speed, gap length and head-to-tape spacing:
 * the gap's sin(pi f g / v) / (pi f g / v) is -3 dB at 0.443 v / g, the
 * spacing's exp(-2 pi f d / v) at ln(sqrt 2) v / (2 pi d) = 0.0552 v / d.
 * At 19 cm/s (7.5 ips) a 4 um gap gives 21 kHz and 1 um of spacing
 * 10.5 kHz: worn or slow tape is a lower loss frequency.
 */
class TapeEQ : public SignalProcessor {
public:
  static constexpr float DEFAULT_BUMP_FREQ = 100.0f;
  static constexpr float DEFAULT_BUMP_GAIN = 3.0f;
  static constexpr float DEFAULT_BUMP_Q = 1.0f;
  static constexpr float DEFAULT_LOSS = 10000.0f;
  static constexpr float DEFAULT_LOW_CUT = 20.0f;

  TapeEQ(float sr = 48000): sr(sr), lowCut(0) {
    setHeadBump(DEFAULT_BUMP_FREQ, DEFAULT_BUMP_GAIN, DEFAULT_BUMP_Q);
    setLoss(DEFAULT_LOSS);
    setLowCut(DEFAULT_LOW_CUT);
    reset();
  }

  void setSampleRate(float value){
    sr = value;
    setHeadBump(bumpFreq, bumpGain, bumpQ);
    setLoss(loss);
    setLowCut(lowCut);
  }
  float getSampleRate() const {
    return sr;
  }

  /** Peak of gain dB at freq Hz, width q; a gain of 0 is flat */
  void setHeadBump(float freq, float gainDb, float q = DEFAULT_BUMP_Q){
    bumpFreq = min(max(freq, 1.0f), 0.45f * sr);
    bumpGain = gainDb;
    bumpQ = max(q, 0.1f);
    FilterStage::setPeak(bump.c, bumpFreq * float(M_PI) / sr, bumpQ, bumpGain);
  }
  float getHeadBumpFrequency() const {
    return bumpFreq;
  }
  float getHeadBumpGain() const {
    return bumpGain;
  }

  /** -3 dB frequency of the gap/HF loss, within 20 Hz to 0.45 fs */
  void setLoss(float freq){
    loss = min(max(freq, 20.0f), 0.45f * sr);
    FilterStage::setLowPass(lowpass.c, loss * float(M_PI) / sr, FilterStage::BUTTERWORTH_Q);
  }
  float getLoss() const {
    return loss;
  }

  /** -3 dB frequency of the low cut, at most 0.45 fs; 0 or less is no low cut */
  void setLowCut(float freq){
    lowCut = min(max(freq, 0.0f), 0.45f * sr);
    if(lowCut > 0.0f){
      float K = tanf(lowCut * float(M_PI) / sr);
      float b0 = 1.0f / (1.0f + K);
      highpass.c[0] = b0;
      highpass.c[1] = -b0;
      highpass.c[2] = 0;
      highpass.c[3] = (1.0f - K) * b0;
      highpass.c[4] = 0;
    }else{
      highpass.c[0] = 1;
      highpass.c[1] = highpass.c[2] = highpass.c[3] = highpass.c[4] = 0;
    }
  }
  float getLowCut() const {
    return lowCut;
  }

  static float gapLoss(float speed, float gap){
    return 0.443f * speed / gap;
  }
  static float spacingLoss(float speed, float spacing){
    return 0.0551589f * speed / spacing;
  }

  void reset(){
    bump.clear();
    lowpass.clear();
    highpass.clear();
  }

  float process(float x){
    return highpass.process(lowpass.process(bump.process(x)));
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  void process(const float* input, float* output, size_t len){
    for(size_t i = 0; i < len; ++i)
      output[i] = process(input[i]);
  }

  static TapeEQ* create(float sr){
    return new TapeEQ(sr);
  }
  static void destroy(TapeEQ* obj){
    delete obj;
  }

private:
  // b0, b1, b2, a1, a2 with a1, a2 negated (CMSIS order, as FilterStage sets them)
  struct Section {
    float c[5] = {1, 0, 0, 0, 0};
    float s1 = 0, s2 = 0;
    void clear(){
      s1 = s2 = 0;
    }
    float process(float x){
      float y = c[0] * x + s1;
      s1 = c[1] * x + c[3] * y + s2;
      s2 = c[2] * x + c[4] * y;
      return y;
    }
  };
  float sr;
  float bumpFreq, bumpGain, bumpQ, loss, lowCut;
  Section bump, lowpass, highpass;
};

/**
 * Wow and flutter, and the multi-head delays of a tape loop.
 *
 * The tape's speed is v0 (1 + e(t)), e the sum of two BandLimitedNoise
 * sources (RandomLFO.h): wow, by default 0.5-4 Hz, and flutter, 4-30 Hz,
 * each scaled to its depth, the RMS speed deviation as a fraction (0.001
 * is 0.1 % RMS). Its integral, the tape position's deviation
 * E(t) = sum of e in samples, is kept with a slow leak (LEAK Hz) so it
 * cannot drift in float, and limited to +-the excursion given to
 * create().
 *
 * Two uses:
 *
 * - Playback of a recording (TapeStage): read a line at a fixed delay
 *   plus getExcursion() - getPosition(); its pitch then follows 1 + e(t),
 *   the set wow and flutter exactly.
 * - A tape echo: a segment recorded at t - tau reaches a playback head at
 *   distance tau v0 when the tape between has moved that far, so the
 *   head's delay is tau - (E(t) - E(t - tau)). Every head sees the same
 *   tape, and its pitch is (1 + e(t)) / (1 + e(t - tau)): wow much slower
 *   than 1 / tau cancels between record and playback, and the farther a
 *   head, the more of it is heard. setHeads() places up to MAX_HEADS heads
 *   at ratios of the base delay (1, 2, 3 by default: evenly spaced heads);
 *   getHeadDelay(i) is head i's delay for a DelayLine read. E's history is
 *   kept at the control rate (fs / DECIMATION) and interpolated linearly,
 *   so the history costs maxDelay / DECIMATION floats.
 *
 * Call advance() once a sample, before reading the delays. Cost: the two
 * noise sources (a few multiplies a sample, their filters at the control
 * rate), and a history read per head.
 */
class TapeTransport {
public:
  static constexpr size_t MAX_HEADS = 4;
  static constexpr int DECIMATION = 32;
  static constexpr float LEAK = 0.05f;
  static constexpr float DEFAULT_WOW_LOW = BandLimitedNoise::WOW_LOW;
  static constexpr float DEFAULT_WOW_HIGH = BandLimitedNoise::WOW_HIGH;
  static constexpr float DEFAULT_FLUTTER_LOW = BandLimitedNoise::FLUTTER_LOW;
  static constexpr float DEFAULT_FLUTTER_HIGH = BandLimitedNoise::FLUTTER_HIGH;

  /**
   * excursion: the largest position deviation in samples; maxDelay: the
   * longest head delay in samples (0 for playback use only, no history).
   */
  TapeTransport(float sr, float excursion, size_t maxDelay, float* history, size_t historySize,
                uint32_t seed = 0)
    : wow(sr, 2 * seed, DEFAULT_WOW_LOW, DEFAULT_WOW_HIGH),
      flutter(sr, 2 * seed + 1, DEFAULT_FLUTTER_LOW, DEFAULT_FLUTTER_HIGH),
      sr(sr), excursion(excursion), maxDelay(maxDelay), history(history), historySize(historySize) {
    leak = 1.0f - 2.0f * float(M_PI) * LEAK / sr;
    float r[3] = {1, 2, 3};
    setHeads(3, r);
    setDelay(0);
    reset();
  }

  float getSampleRate() const {
    return sr;
  }

  /** Wow: RMS speed deviation (a fraction) in the band low-high Hz */
  void setWow(float depth, float low = DEFAULT_WOW_LOW, float high = DEFAULT_WOW_HIGH){
    wowDepth = max(depth, 0.0f);
    wow.setBand(low, high);
  }
  /** Flutter: RMS speed deviation (a fraction) in the band low-high Hz */
  void setFlutter(float depth, float low = DEFAULT_FLUTTER_LOW, float high = DEFAULT_FLUTTER_HIGH){
    flutterDepth = max(depth, 0.0f);
    flutter.setBand(low, high);
  }
  float getWowDepth() const {
    return wowDepth;
  }
  float getFlutterDepth() const {
    return flutterDepth;
  }

  /** The base record-to-playback delay in samples; head i is at ratio i times it */
  void setDelay(float samples){
    base = max(samples, 0.0f);
  }
  float getDelay() const {
    return base;
  }
  /** count heads (at most MAX_HEADS) at these ratios of the base delay */
  void setHeads(size_t count, const float* ratios){
    heads = min(count, MAX_HEADS);
    for(size_t i = 0; i < heads; ++i)
      ratio[i] = max(ratios[i], 0.0f);
  }
  size_t getHeads() const {
    return heads;
  }
  float getRatio(size_t i) const {
    return ratio[i];
  }

  void reset(){
    E = 0;
    e = 0;
    count = 0;
    hist = 0;
    if(history)
      for(size_t i = 0; i < historySize; ++i)
        history[i] = 0;
  }

  /** Move the tape on one sample; returns e, the speed deviation */
  float advance(){
    e = wowDepth * wow.generate() + flutterDepth * flutter.generate();
    E = E * leak + e;
    E = E > excursion ? excursion : E < -excursion ? -excursion : E;
    if(history && ++count == DECIMATION){
      count = 0;
      hist = hist + 1 == historySize ? 0 : hist + 1;
      history[hist] = E;
    }
    return e;
  }

  float getSpeedDeviation() const {
    return e;
  }
  /** E, the position deviation in samples (ahead is positive) */
  float getPosition() const {
    return E;
  }
  float getExcursion() const {
    return excursion;
  }

  /** E as it was delay samples ago (the history's length at most) */
  float getPositionAgo(float delay) const {
    if(!history)
      return E;
    float d = min(max(delay, 0.0f), (float)maxDelay);
    // history[hist] is E as it was count samples ago
    float k = (d - count) * (1.0f / DECIMATION);
    if(k <= 0.0f){
      float t = d / max((float)count, 1.0f);
      return E + t * (history[hist] - E);
    }
    int i = (int)k;
    float f = k - i;
    size_t a = (hist + historySize - (size_t)i) % historySize;
    size_t b = a == 0 ? historySize - 1 : a - 1;
    return history[a] + f * (history[b] - history[a]);
  }

  /** Head i's record-to-playback delay in samples, now */
  float getHeadDelay(size_t i) const {
    float tau = min(base * ratio[i], (float)maxDelay);
    return max(tau - (E - getPositionAgo(tau)), 0.0f);
  }

  static TapeTransport* create(float sr, float excursion, size_t maxDelay = 0, uint32_t seed = 0){
    size_t n = maxDelay ? maxDelay / DECIMATION + 3 : 0;
    float* h = n ? new float[n] : NULL;
    return new TapeTransport(sr, excursion, maxDelay, h, n, seed);
  }
  static void destroy(TapeTransport* obj){
    delete[] obj->history;
    delete obj;
  }

private:
  BandLimitedNoise wow, flutter;
  float sr;
  float excursion;
  size_t maxDelay;
  float* history;
  size_t historySize;
  size_t hist;
  int count;
  float leak;
  float wowDepth = 0, flutterDepth = 0;
  float base;
  size_t heads;
  float ratio[MAX_HEADS];
  float E, e;
};

/**
 * Record, tape and playback in series: TapeSaturator, then a short line
 * read at a fixed latency plus TapeTransport's position deviation (wow and
 * flutter), then TapeEQ. The latency, getLatency(), is the excursion given
 * to create() plus two samples (Hermite reads), 10 ms by default; with an
 * excursion of 0 there is no line, no latency and no wow or flutter. The
 * line is created first, so it lands in fast memory.
 *
 * Defaults: drive 1, bias 0, TANH_ADAA, head bump +3 dB at 100 Hz, loss
 * at 10 kHz, low cut at 20 Hz, no wow or flutter. Cost on the host, with
 * wow and flutter: about 58 ns a sample (TANH_ADAA 19, TapeEQ 5, the
 * transport and the Hermite read the rest). Memory: the line, 2 excursion
 * + 8 samples rounded up to a power of two (4 KB at 48 kHz and 10 ms);
 * a TapeTransport with heads adds maxDelay / 32 floats of history.
 */
class TapeStage : public SignalProcessor {
public:
  static constexpr float DEFAULT_EXCURSION = 0.01f;

  TapeStage(TapeSaturator* saturator, TapeEQ* eq, TapeTransport* transport,
            DelayLine<HERMITE_INTERPOLATION>* line)
    : saturator(saturator), eq(eq), transport(transport), line(line) {
    latency = line ? transport->getExcursion() + 2.0f : 0.0f;
  }

  TapeSaturator* getSaturator(){
    return saturator;
  }
  TapeEQ* getEQ(){
    return eq;
  }
  TapeTransport* getTransport(){
    return transport;
  }
  /** The fixed delay of the tape line in samples (0 without one) */
  float getLatency() const {
    return latency;
  }

  void reset(){
    saturator->reset();
    eq->reset();
    transport->reset();
    if(line)
      line->clear();
  }

  float process(float x){
    float y = saturator->process(x);
    if(line){
      transport->advance();
      line->write(y);
      y = line->read(DelayTime(latency - transport->getPosition()));
    }
    return eq->process(y);
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  void process(const float* input, float* output, size_t len){
    for(size_t i = 0; i < len; ++i)
      output[i] = process(input[i]);
  }

  /** excursion: the largest wow and flutter position deviation in seconds */
  static TapeStage* create(float sr, float excursion = DEFAULT_EXCURSION, uint32_t seed = 0){
    float ex = max(excursion, 0.0f) * sr;
    DelayLine<HERMITE_INTERPOLATION>* line = ex > 0 ? DelayLine<HERMITE_INTERPOLATION>::create(2 * (size_t)ex + 8) : NULL;
    TapeTransport* transport = TapeTransport::create(sr, ex, 0, seed);
    return new TapeStage(TapeSaturator::create(sr), TapeEQ::create(sr), transport, line);
  }
  static void destroy(TapeStage* obj){
    TapeSaturator::destroy(obj->saturator);
    TapeEQ::destroy(obj->eq);
    TapeTransport::destroy(obj->transport);
    if(obj->line)
      DelayLine<HERMITE_INTERPOLATION>::destroy(obj->line);
    delete obj;
  }

private:
  TapeSaturator* saturator;
  TapeEQ* eq;
  TapeTransport* transport;
  DelayLine<HERMITE_INTERPOLATION>* line;
  float latency;
};

#endif // __TapeStage_h__
