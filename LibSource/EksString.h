#ifndef __EksString_h__
#define __EksString_h__

#include <stdint.h>
#include <string.h>
#include "basicmaths.h"
#include "DelayLine.h"

/**
 * An extended Karplus-Strong plucked string (Jaffe and Smith 1983; Smith,
 * Physical Audio Signal Processing, "Extended Karplus-Strong Algorithm").
 *
 * The loop, run once per sample with y the string's output:
 *
 *   y[n] = e[n] + A(z) Hb(z) Hd(z) z^-M y[n]
 *
 *   Hd(z) = rho ((1 - S) + S z^-1)     decay: rho shortens, S stretches
 *   Hb(z) = (1 - b) / (1 - b z^-1)     brightness, a one-pole lowpass at
 *                                      2^(1 + 8 brightness) harmonics
 *   A(z)  = (eta + z^-1) / (1 + eta z^-1)   the tuning allpass
 *
 * The excitation e is the input plus a pluck's noise burst through
 *
 *   Hp(z) = (1 - p) / (1 - p z^-1)     pick direction, p in [0, 0.95]
 *   Hc(z) = 1 - z^-(beta P)            pick position, beta of the string
 *   HL: L^(4/3) x + (1 - L) lowpass(x) dynamics, L the level; the lowpass
 *                                      is a one-pole at the fundamental
 *
 * and the output is DC-blocked outside the loop (1 - z^-1) / (1 - R z^-1),
 * R at 5 Hz.
 *
 * Tuning: P = fs / f0 is the loop's phase delay at f0. Hd and Hb's phase
 * delays at w0 = 2 pi f0 / fs are computed exactly; z^-M takes the integer
 * part and the allpass the rest, D in [0.5, 1.5), its coefficient from the
 * exact formula eta = sin(w0 (1 - D) / 2) / sin(w0 (1 + D) / 2) (Jaffe and
 * Smith's tuning; exact at w0, unlike Thiran's eta = (1 - D) / (1 + D),
 * which is exact at DC and goes flat as w0 rises). A lossy loop's mode is
 * off the unit circle, and the loss filters' falling magnitude pulls it
 * below the frequency where the loop phase is 2 pi; the design solves the
 * phase a first-order correction above w0, so the mode lands on it.
 *
 * Decay: setDecay() sets the fundamental's T60. A mode at w decays by the
 * loop gain |H(w)| once per loop group delay tau(w) samples (|H| at radius
 * e^s off the unit circle is |H| e^(-s tau)), so its T60 is
 * -3 tau / (fs log10 |H|). rho is chosen so the loop gain at w0 is
 * 10^(-3 tau(w0) / (fs T60)), capped below 1 (rho < 1 keeps the
 * loop gain below 1 at every frequency, since |Hd| and |Hb| peak at DC at
 * 1). Partial k decays at |Hd Hb|(w_k) per period: S = 0.5 (stretch 0) is
 * the original Karplus-Strong two-point average, S = 0 (stretch 1) loses
 * nothing to Hd above the fundamental's rate; brightness sets the one-pole's
 * cutoff on top, from the second harmonic (0) to the 512th (1, flat over
 * the band but at the lowest notes). Tracking the fundamental keeps the
 * loss a period bounded (under 1 dB at w0) across the keyboard. Where the
 * filters alone lose more than the T60 allows, rho stops at its cap and
 * the string decays faster than set. setDecay(0) or below gives the
 * longest decay, rho at its cap.
 *
 * Pick position: the comb notches harmonics k with k beta whole (beta =
 * 1/4 removes 4, 8, ...); beta 0 turns it off; beta is held to [1 / P,
 * 0.5] (beta and 1 - beta notch the same harmonics). Read by Hermite
 * interpolation, so the notches stay deep at fractional beta P.
 *
 * pluck() starts a burst of uniform noise, P samples long (the classic
 * Karplus-Strong fill, fed in rather than written into the line), with the
 * dynamics level set to its velocity. The input of process() goes through
 * the same excitation chain; defaults (direction 0, position 0, level 1)
 * pass it unchanged, which suits a bow, an external exciter or a
 * sympathetic feed.
 *
 * Parameter changes take effect at the next process() call, unramped: a
 * frequency change moves the read point by whole samples. Memory:
 * create() takes a loop line of fs / minFrequency samples and a
 * pick-position line of half its length, each rounded up to a power of
 * two; nothing is allocated while processing.
 */
class EksString {
public:
  static constexpr float MAX_PICK_DIRECTION = 0.95f;
  static constexpr float MAX_RHO = 0.999999f;

private:
  DelayLine<NO_INTERPOLATION>* line;
  DelayLine<HERMITE_INTERPOLATION>* pick;
  float sr;
  float minPeriod, maxPeriod;
  // parameters
  float frequency = 440;
  float decay = 2;
  float stretch = 0;
  float brightness = 1;
  float position = 0;
  float direction = 0;
  float level = 1;
  // loop coefficients
  float period;
  int32_t loopDelay;
  float c0, c1, bp, eta;
  float rho;
  // excitation coefficients
  DelayTime pickDelay;
  bool comb = false;
  float pp = 0;
  float lp = 0, ld = 1, ll = 0;
  // state
  float s1 = 0, b1 = 0, ax1 = 0, ay1 = 0;
  float dcR, dcx1 = 0, dcy1 = 0;
  float p1 = 0, l1 = 0;
  int32_t burst = 0;
  uint32_t seed = 0x13579bdf;
  static constexpr size_t CHUNK = 32;
  float excitation[CHUNK];
  float delayed[CHUNK];

  static float phaseDelayOnePole(float b, float w){
    // -arg((1 - b) / (1 - b e^-jw)) / w
    return atan2f(b * sinf(w), 1 - b * cosf(w)) / w;
  }

  static float phaseDelayTwoPoint(float S, float w){
    return atan2f(S * sinf(w), 1 - S + S * cosf(w)) / w;
  }

  static float groupDelayOnePole(float b, float w){
    float c = cosf(w);
    return (b * c - b * b) / (1 - 2 * b * c + b * b);
  }

  static float groupDelayTwoPoint(float S, float w){
    float c = cosf(w);
    return (S * S + S * (1 - S) * c) / ((1 - S) * (1 - S) + S * S + 2 * S * (1 - S) * c);
  }

  static float groupDelayAllpass(float eta, float w){
    return (1 - eta * eta) / (1 + 2 * eta * cosf(w) + eta * eta);
  }

  /** d ln|H| / dw of the one-pole and of the two-point filter */
  static float slopeOnePole(float b, float w){
    return -b * sinf(w) / (1 - 2 * b * cosf(w) + b * b);
  }

  static float slopeTwoPoint(float S, float w){
    return -S * (1 - S) * sinf(w) / ((1 - S) * (1 - S) + S * S + 2 * S * (1 - S) * cosf(w));
  }

  static float magnitudeOnePole(float b, float w){
    return (1 - b) / sqrtf(1 - 2 * b * cosf(w) + b * b);
  }

  static float magnitudeTwoPoint(float S, float w){
    return sqrtf((1 - S) * (1 - S) + S * S + 2 * S * (1 - S) * cosf(w));
  }

  float stretchS() const {
    return 0.5f * (1 - stretch);
  }

  /** The one-pole at 2^(1 + 8 brightness) harmonics of the fundamental */
  float brightnessPole(float period) const {
    return expf(-2 * (float)M_PI * exp2f(1 + 8 * brightness) / period);
  }

  void updateLoop(){
    float S = stretchS();
    // the highest pitch the loop reaches: M >= 1 and D >= 0.5 with the
    // filters' largest delays (S at DC, and b / (1 - b) at DC)
    period = clamp(sr / frequency, minPeriod, maxPeriod);
    bp = brightnessPole(period);
    float lowest = 2.0f + S + bp / (1 - bp);
    if(period < lowest){
      period = lowest;
      bp = brightnessPole(period);
    }
    float w0 = 2 * (float)M_PI / period;
    float filters = magnitudeTwoPoint(S, w0) * magnitudeOnePole(bp, w0);
    float slope = slopeTwoPoint(S, w0) + slopeOnePole(bp, w0);
    // wt: where the loop phase is 2 pi; the mode sits there only on the
    // unit circle
    float wt = w0;
    for(int pass = 0; pass < 2; ++pass){
      float rest = 2 * (float)M_PI / wt - phaseDelayTwoPoint(S, wt) - phaseDelayOnePole(bp, wt);
      int32_t M = max((int32_t)floorf(rest - 0.5f), (int32_t)1);
      float D = rest - M;
      eta = sinf(0.5f * wt * (1 - D)) / sinf(0.5f * wt * (1 + D));
      this->loopDelay = M;
      // the fundamental decays by the loop gain once per loop group delay
      float tau = M + groupDelayTwoPoint(S, w0) + groupDelayOnePole(bp, w0) + groupDelayAllpass(eta, w0);
      float gain = decay > 0 ? powf(10.0f, -3 * tau / (sr * decay)) : 1.0f;
      rho = min(gain / filters, MAX_RHO);
      // The mode is at s = sigma + j w with H(e^s) = 1. To first order in
      // s - j wt, d ln H / ds = -tau - j d ln|H| / dw, so a loop losing
      // sigma = ln|H| / tau a sample sits -sigma slope / tau from wt:
      // a falling |H| pulls it flat. Solve the phase there instead.
      float sigma = logf(rho * filters) / tau;
      wt = w0 + sigma * slope / tau;
    }
    c0 = rho * (1 - S);
    c1 = rho * S;
    // dynamics lowpass at the fundamental
    lp = expf(-w0);
    updatePick();
  }

  void updatePick(){
    comb = position > 0;
    if(comb)
      pickDelay = DelayTime(clamp(position * period, 1.0f, pick->getMaxDelay()));
  }

  void updateDynamics(){
    ld = powf(level, 4.0f / 3);
    ll = 1 - level;
  }

  float noise(){
    seed = seed * 1664525u + 1013904223u;
    return (int32_t)seed * (1.0f / 2147483648.0f);
  }

public:
  EksString(float sr, DelayLine<NO_INTERPOLATION>* line, DelayLine<HERMITE_INTERPOLATION>* pick)
    : line(line), pick(pick), sr(sr) {
    // up to fs / 4: past it the allpass's tuning range runs out
    minPeriod = 4;
    maxPeriod = line->getMaxDelay() - 2;
    dcR = expf(-2 * (float)M_PI * 5 / sr);
    updateDynamics();
    updateLoop();
  }

  /** Hz; held to [fs / line length, fs / 4] and the filters' delays */
  void setFrequency(float f){
    frequency = max(f, 1.0f);
    updateLoop();
  }

  float getFrequency() const {
    return sr / period;
  }

  /** The loop's phase delay at the fundamental, fs / f0, in samples */
  float getPeriod() const {
    return period;
  }

  /** T60 of the fundamental, s; <= 0 for the longest the loop allows */
  void setDecay(float t60){
    decay = t60;
    updateLoop();
  }

  /** Decay stretch in [0, 1]: S = 0.5 (1 - stretch) */
  void setDecayStretch(float s){
    stretch = clamp(s, 0.0f, 1.0f);
    updateLoop();
  }

  /** Brightness in [0, 1]: the loop one-pole's cutoff, in harmonics */
  void setBrightness(float b){
    brightness = clamp(b, 0.0f, 1.0f);
    updateLoop();
  }

  /** Pick position beta, a fraction of the string from the bridge; 0 off */
  void setPickPosition(float beta){
    position = clamp(beta, 0.0f, 0.5f);
    updatePick();
  }

  /** Pick direction p in [0, 0.95]: the excitation one-pole's pole */
  void setPickDirection(float p){
    direction = clamp(p, 0.0f, MAX_PICK_DIRECTION);
    pp = direction;
  }

  /** Dynamics level L in [0, 1]: softer is quieter and darker */
  void setLevel(float L){
    level = clamp(L, 0.0f, 1.0f);
    updateDynamics();
  }

  float getRho() const {
    return rho;
  }

  float getBrightnessPole() const {
    return bp;
  }

  float getEta() const {
    return eta;
  }

  /** Seed of the pluck noise, for repeatable bursts */
  void setSeed(uint32_t s){
    seed = s;
  }

  /** A noise burst of one period at level velocity, into the string */
  void pluck(float velocity = 1){
    setLevel(velocity);
    burst = (int32_t)(period + 0.5f);
  }

  /** Clears the string, the excitation filters and any burst */
  void reset(){
    line->clear();
    pick->clear();
    s1 = b1 = ax1 = ay1 = p1 = l1 = dcx1 = dcy1 = 0;
    burst = 0;
  }

  /**
   * out = the string excited by in (nullptr for none) and any burst;
   * in and out may be the same
   */
  void process(const float* in, float* out, size_t len){
    const float c0 = this->c0, c1 = this->c1, bp = this->bp, eta = this->eta;
    const float pp = this->pp, lp = this->lp, ld = this->ld, ll = this->ll;
    const float dcR = this->dcR;
    float s1 = this->s1, b1 = this->b1, ax1 = this->ax1, ay1 = this->ay1;
    float p1 = this->p1, l1 = this->l1, dcx1 = this->dcx1, dcy1 = this->dcy1;
    while(len){
      // a chunk no longer than the loop delay reads only samples already
      // in the line, so the line is read and written a chunk at a time
      size_t n = min(min(len, CHUNK), (size_t)loopDelay);
      for(size_t i = 0; i < n; ++i){
        float e = in ? in[i] : 0.0f;
        if(burst > 0){
          e += noise();
          burst--;
        }
        p1 = e + pp * (p1 - e);
        excitation[i] = p1;
      }
      if(comb){
        pick->write(excitation, n);
        pick->read(delayed, n, pickDelay);
        for(size_t i = 0; i < n; ++i)
          excitation[i] -= delayed[i];
      }
      line->read(delayed, n, DelayTime(loopDelay - (int32_t)n, 0.0f));
      for(size_t i = 0; i < n; ++i){
        float e = excitation[i];
        l1 = e + lp * (l1 - e);
        e = ld * e + ll * l1;
        float x = delayed[i];
        float u = c0 * x + c1 * s1;
        s1 = x;
        b1 = u + bp * (b1 - u);
        float t = eta * (b1 - ay1) + ax1;
        ax1 = b1;
        ay1 = t;
        float y = e + t;
        excitation[i] = y;
        dcy1 = y - dcx1 + dcR * dcy1;
        dcx1 = y;
        out[i] = dcy1;
      }
      line->write(excitation, n);
      if(in)
        in += n;
      out += n;
      len -= n;
    }
    this->s1 = s1;
    this->b1 = b1;
    this->ax1 = ax1;
    this->ay1 = ay1;
    this->p1 = p1;
    this->l1 = l1;
    this->dcx1 = dcx1;
    this->dcy1 = dcy1;
  }

  void generate(float* out, size_t len){
    process(nullptr, out, len);
  }

  /** A string down to minFrequency Hz */
  static EksString* create(float sr, float minFrequency = 20){
    size_t n = (size_t)ceilf(sr / max(minFrequency, 1.0f)) + 8;
    DelayLine<NO_INTERPOLATION>* line = DelayLine<NO_INTERPOLATION>::create(n);
    // half the longest period the rounded-up line allows, read a chunk at a time
    DelayLine<HERMITE_INTERPOLATION>* pick = DelayLine<HERMITE_INTERPOLATION>::create(line->getSize() / 2 + CHUNK + 4);
    return new EksString(sr, line, pick);
  }

  static void destroy(EksString* obj){
    DelayLine<NO_INTERPOLATION>::destroy(obj->line);
    DelayLine<HERMITE_INTERPOLATION>::destroy(obj->pick);
    delete obj;
  }
};

/**
 * A bank of sympathetic strings: every string takes the same input, scaled
 * by the coupling, and the bank's output is their sum times the output
 * gain. Strings that share partials with the input ring on after it stops;
 * the rest stay quiet. Each string is an EksString, set through
 * getString(); pluck one to play it directly. Memory: create() takes
 * count strings and two buffers of maxBlock floats; longer process() calls
 * run in maxBlock chunks.
 */
class EksStringBank {
private:
  EksString** strings;
  size_t count;
  float* feed;
  float* tmp;
  size_t maxBlock;
  float coupling = 1;
  float gain = 1;

  EksStringBank(EksString** strings, size_t count, float* feed, float* tmp, size_t maxBlock)
    : strings(strings), count(count), feed(feed), tmp(tmp), maxBlock(maxBlock) {}

public:
  size_t getSize() const {
    return count;
  }

  EksString* getString(size_t i){
    return strings[i];
  }

  /** Input gain into every string */
  void setCoupling(float c){
    coupling = c;
  }

  /** Gain on the strings' sum */
  void setOutputGain(float g){
    gain = g;
  }

  void reset(){
    for(size_t k = 0; k < count; ++k)
      strings[k]->reset();
  }

  /** out = gain sum_k string_k(coupling in); in may be nullptr, or out */
  void process(const float* in, float* out, size_t len){
    while(len){
      size_t n = min(len, maxBlock);
      if(in){
        for(size_t i = 0; i < n; ++i)
          feed[i] = coupling * in[i];
      }
      memset(out, 0, n * sizeof(float));
      for(size_t k = 0; k < count; ++k){
        strings[k]->process(in ? feed : nullptr, tmp, n);
        for(size_t i = 0; i < n; ++i)
          out[i] += gain * tmp[i];
      }
      if(in)
        in += n;
      out += n;
      len -= n;
    }
  }

  static EksStringBank* create(float sr, size_t count, float minFrequency = 20, size_t maxBlock = 128){
    EksString** strings = new EksString*[count];
    for(size_t k = 0; k < count; ++k)
      strings[k] = EksString::create(sr, minFrequency);
    return new EksStringBank(strings, count, new float[maxBlock], new float[maxBlock], maxBlock);
  }

  static void destroy(EksStringBank* obj){
    for(size_t k = 0; k < obj->count; ++k)
      EksString::destroy(obj->strings[k]);
    delete[] obj->strings;
    delete[] obj->feed;
    delete[] obj->tmp;
    delete obj;
  }
};

#endif // __EksString_h__
