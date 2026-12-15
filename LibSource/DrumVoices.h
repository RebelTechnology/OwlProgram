#ifndef __DrumVoices_h__
#define __DrumVoices_h__

#include <stdint.h>
#include <string.h>
#include "basicmaths.h"
#include "FloatArray.h"
#include "ModalBank.h"

/**
 * Synthetic drum voices, a melodic 808-style bass voice and a roll
 * generator:
 *
 *   BassDrum808  a resonator struck by the trigger, its pitch raised by its
 *                own energy, plus the trigger pulse as a click
 *   BassDrum909  a sine with an exponential pitch sweep, a noise click and
 *                drive
 *   SnareDrum    two struck resonators and band-limited noise
 *   HiHat        six PolyBLEP squares at the TR-808's metal ratios into two
 *                band-pass branches and a high-pass; open, closed and choke
 *   Clap         band-passed noise under a train of bursts and a tail
 *   Tom          a ModalBank of circular-membrane modes with a pitch drop
 *   TunedDrum    a sine bass with glide, punch, decay, release and drive
 *   Ratchet      sample-accurate rolls of hits at a set interval
 *
 * Every voice has trigger(velocity) and process(out, len), which overwrites
 * out; a trigger takes effect at the next process() call's first sample
 * (Ratchet::render() splits a block at its hits). Times are in seconds;
 * decays are T60s, the time to fall 60 dB. Allocation happens only in
 * create(); setters that compute coefficients (a sine, a tangent or an
 * exponential) are meant for parameter changes, not every sample.
 *
 * Each voice carries its own seeded noise generator (xorshift32), so two
 * instances never share a sequence and a render is reproducible.
 */

/** Per-instance white noise, uniform in [-1, 1) */
class DrumNoise {
  uint32_t state;
public:
  DrumNoise(uint32_t seed = 0x9e3779b9u): state(seed ? seed : 1) {}
  void seed(uint32_t s){
    state = s ? s : 1;
  }
  float next(){
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return (float)(int32_t)state * 4.6566129e-10f;
  }
};

/** Exponential decay from a struck level */
class DrumDecay {
  float level = 0;
  float k = 0;
public:
  /** Per-sample factor for a fall of 60 dB in t60 seconds (t60 <= 0: none) */
  static float factor(float t60, float sr){
    return t60 > 0 ? expf(-6.9077553f / (t60 * sr)) : 0.0f;
  }
  void setDecay(float t60, float sr){
    k = factor(t60, sr);
  }
  void setFactor(float f){
    k = f;
  }
  void trigger(float v){
    level = v;
  }
  float next(){
    float y = level;
    level *= k;
    return y;
  }
  float getLevel() const {
    return level;
  }
  /** Zeroes a level below floor, so that decays never reach denormals */
  void settle(float floor = 1e-9f){
    if(fabsf(level) < floor)
      level = 0;
  }
  void clear(){
    level = 0;
  }
};

/**
 * A damped "magic circle" resonator (as ModalBank's modes):
 *
 *   x' = r (x - e y) + u,   y' = r y + e x',   out = c y'
 *
 * e = 2 sin(theta / 2), c = cos(theta / 2), theta = 2 pi f / fs. The
 * quadratic form x^2 - e x y + y^2 is the square of the output's amplitude
 * and falls by r^2 a sample, so strike(a) on a resting resonator rings at
 * amplitude a.
 */
struct DrumResonator {
  float x = 0, y = 0;
  float e = 0, r = 1, c = 1;

  void setFrequency(float f, float sr){
    float half = (float)M_PI * clamp(f, 0.0f, 0.45f * sr) / sr;
    e = 2 * sinf(half);
    c = cosf(half);
  }
  void setDecay(float t60, float sr){
    r = t60 > 0 ? DrumDecay::factor(t60, sr) : 1.0f;
  }
  void strike(float a){
    x += a;
  }
  float energy() const {
    return x * x - e * x * y + y * y;
  }
  float tick(float u){
    x = r * (x - e * y) + u;
    y = r * y + e * x;
    return c * y;
  }
  void settle(float floor = 1e-18f){
    if(energy() < floor)
      x = y = 0;
  }
  void clear(){
    x = y = 0;
  }
};

/** Topology-preserving state-variable filter (Zavalishin), coefficients on set */
struct DrumSvf {
  float a1 = 0, a2 = 0, a3 = 0, k = 1;
  float ic1 = 0, ic2 = 0;
  float lp = 0, bp = 0, hp = 0;

  void set(float fc, float q, float sr){
    float g = tanf((float)M_PI * clamp(fc, 1.0f, 0.49f * sr) / sr);
    k = 1 / max(q, 0.05f);
    a1 = 1 / (1 + g * (g + k));
    a2 = g * a1;
    a3 = g * a2;
  }
  void tick(float v0){
    float v3 = v0 - ic2;
    float v1 = a1 * ic1 + a2 * v3;
    float v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2 * v1 - ic1;
    ic2 = 2 * v2 - ic2;
    lp = v2;
    bp = v1;
    hp = v0 - k * v1 - v2;
  }
  /** The band-pass normalised to unit gain at the centre */
  float bandpass(float v0){
    tick(v0);
    return k * bp;
  }
  float highpass(float v0){
    tick(v0);
    return hp;
  }
  void clear(){
    ic1 = ic2 = lp = bp = hp = 0;
  }
};

/** One-pole lowpass, y += a (x - y) */
struct DrumOnePole {
  float a = 1, y = 0;
  void set(float fc, float sr){
    a = fc >= 0.49f * sr ? 1.0f : 1 - expf(-2 * (float)M_PI * max(fc, 0.0f) / sr);
  }
  float tick(float x){
    y += a * (x - y);
    return y;
  }
  void clear(){
    y = 0;
  }
};

/** Helpers shared by the voices */
struct DrumMath {
  /** sin(2 pi p) for p in [0, 1), within 4e-6 (a ninth-order Taylor sine on +-pi/2) */
  static float sine(float p){
    float t = p < 0.75f ? p : p - 1; // [-0.25, 0.75)
    if(t > 0.25f)
      t = 0.5f - t;                 // [-0.25, 0.25]
    float z = 2 * (float)M_PI * t, z2 = z * z;
    return z * (1 + z2 * (-1.0f / 6 + z2 * (1.0f / 120 + z2 * (-1.0f / 5040 + z2 * (1.0f / 362880)))));
  }
  /** Pade tanh, x (27 + x^2) / (27 + 9 x^2) on [-3, 3], +-1 outside */
  static float softclip(float x){
    x = clamp(x, -3.0f, 3.0f);
    float x2 = x * x;
    return x * (27 + x2) / (27 + 9 * x2);
  }
  /** softclip(g x) / softclip(g), g = 1 + 4 drive: unity at full scale, the identity at drive 0 */
  static float drive(float x, float drive, float norm){
    return drive > 0 ? softclip((1 + 4 * drive) * x) * norm : x;
  }
  static float driveNorm(float drive){
    return drive > 0 ? 1 / softclip(1 + 4 * drive) : 1.0f;
  }
  /** 2-point PolyBLEP residual at phase t for an increment dt (Valimaki and Huovilainen) */
  static float blep(float t, float dt){
    if(t < dt){
      t /= dt;
      return t + t - t * t - 1;
    }
    if(t > 1 - dt){
      t = (t - 1) / dt;
      return t * t + t + t + 1;
    }
    return 0;
  }
};

/**
 * TR-808-style bass drum (after Werner, Abel and Smith 2014's bridged-T
 * analysis: a resonant filter rung by the trigger pulse, the pulse itself
 * leaking through as the click, a tone lowpass on the output).
 *
 * The resonator is struck with the velocity, so it rings at that
 * amplitude, and its frequency rises with its energy I (the square of its
 * amplitude, as a membrane's tension rises with the square of its
 * displacement: Reid, Synth Secrets):
 *
 *   f(t) = f0 (1 + bend min(I, 4)),  I(t) = v^2 10^(-6 t / T60)
 *
 * so a strike at velocity v starts bend v^2 above f0 and settles on f0 as
 * it decays (the multiplier is applied to e, which is linear in f within
 * (pi f / fs)^2 / 6: 7e-6 at 100 Hz). The click is a 1 ms pulse of
 * click v; the sum goes through a one-pole lowpass at tone Hz.
 *
 * Defaults: 56 Hz, decay 0.8 s, bend 0.12 (about two semitones at v = 1),
 * click 0.3, tone 6 kHz. About 15 operations a sample.
 */
class BassDrum808 {
  float sr;
  DrumResonator res;
  DrumOnePole tone;
  float e0 = 0;
  float bend = 0.12f;
  float click = 0.3f;
  float pulse = 0;      // click level while the pulse lasts
  int pulseLeft = 0;
  int pulseLength;
  float frequency = 56, decay = 0.8f, toneFrequency = 6000;
  float strike = 0;
public:
  BassDrum808(float sr): sr(sr), pulseLength(max((int)(0.001f * sr + 0.5f), 1)) {
    setFrequency(frequency);
    res.e = e0;
    setDecay(decay);
    setTone(toneFrequency);
  }
  float getSampleRate() const { return sr; }
  void setFrequency(float f){
    frequency = f;
    DrumResonator base;
    base.setFrequency(f, sr);
    e0 = base.e;
    res.c = base.c;
  }
  float getFrequency() const { return frequency; }
  void setDecay(float t60){
    decay = t60;
    res.setDecay(t60, sr);
  }
  float getDecay() const { return decay; }
  /** Relative pitch rise at energy 1 (velocity 1); 0 for none */
  void setBend(float b){ bend = max(b, 0.0f); }
  float getBend() const { return bend; }
  void setClick(float c){ click = c; }
  float getClick() const { return click; }
  void setTone(float fc){
    toneFrequency = fc;
    tone.set(fc, sr);
  }
  float getTone() const { return toneFrequency; }
  /** The pitch multiplier now, f / f0 */
  float getPitchRatio() const {
    return 1 + bend * min(res.energy(), 4.0f);
  }
  void trigger(float velocity = 1){
    strike += velocity;
    pulse = click * velocity;
    pulseLeft = pulseLength;
  }
  void process(float* out, size_t len){
    DrumResonator q = res;
    float u = strike;
    strike = 0;
    q.x += u;
    for(size_t i = 0; i < len; ++i){
      float energy = min(q.energy(), 4.0f);
      float e = e0 * (1 + bend * energy);
      q.e = min(e, 1.9f); // the magic circle is stable for e < 2
      float y = q.tick(0);
      if(pulseLeft > 0){
        y += pulse;
        --pulseLeft;
      }
      out[i] = tone.tick(y);
    }
    q.settle();
    res = q;
  }
  void process(FloatArray out){
    process(out.getData(), out.getSize());
  }
  void reset(){
    res.clear();
    tone.clear();
    pulseLeft = 0;
    strike = 0;
  }
  static BassDrum808* create(float sr){
    return new BassDrum808(sr);
  }
  static void destroy(BassDrum808* obj){
    delete obj;
  }
};

/**
 * TR-909-style bass drum: a sine whose frequency sweeps exponentially from
 * start to end,
 *
 *   f(t) = end + (start - end) exp(-t / sweep)
 *
 * (the fit owl-fx-kb's drum research measures kicks with), its phase reset
 * on each trigger, under a decay of T60 decay; plus a noise click (noise
 * through a one-pole lowpass at tone Hz, decaying with a time constant of
 * clickTime) and drive (DrumMath::drive). Defaults: 200 Hz to 50 Hz, sweep
 * 25 ms, decay 0.6 s, click 0.25 over 3 ms, tone 5 kHz, no drive.
 */
class BassDrum909 {
  float sr;
  DrumNoise noise;
  DrumDecay amp, clickEnv, sweepEnv;
  DrumOnePole tone;
  float phase = 0;
  float start = 200, end = 50, sweep = 0.025f, decay = 0.6f;
  float click = 0.25f, clickTime = 0.003f, toneFrequency = 5000;
  float drive = 0, norm = 1;
  float pending = 0;
public:
  BassDrum909(float sr, uint32_t seed = 909): sr(sr), noise(seed) {
    setSweep(sweep);
    setDecay(decay);
    setClickTime(clickTime);
    setTone(toneFrequency);
  }
  float getSampleRate() const { return sr; }
  void setStartFrequency(float f){ start = f; }
  void setEndFrequency(float f){ end = f; }
  float getStartFrequency() const { return start; }
  float getEndFrequency() const { return end; }
  /** The sweep's time constant (s) */
  void setSweep(float tau){
    sweep = tau;
    sweepEnv.setFactor(tau > 0 ? expf(-1 / (tau * sr)) : 0.0f);
  }
  float getSweep() const { return sweep; }
  void setDecay(float t60){
    decay = t60;
    amp.setDecay(t60, sr);
  }
  float getDecay() const { return decay; }
  void setClick(float c){ click = c; }
  void setClickTime(float tau){
    clickTime = tau;
    clickEnv.setFactor(tau > 0 ? expf(-1 / (tau * sr)) : 0.0f);
  }
  void setTone(float fc){
    toneFrequency = fc;
    tone.set(fc, sr);
  }
  void setDrive(float d){
    drive = clamp(d, 0.0f, 1.0f);
    norm = DrumMath::driveNorm(drive);
  }
  float getDrive() const { return drive; }
  void seed(uint32_t s){ noise.seed(s); }
  void trigger(float velocity = 1){
    pending = max(velocity, 1e-6f);
  }
  void process(float* out, size_t len){
    if(pending > 0){
      phase = 0;
      amp.trigger(pending);
      clickEnv.trigger(pending * click);
      sweepEnv.trigger(1);
      pending = 0;
    }
    const float is = 1 / sr;
    for(size_t i = 0; i < len; ++i){
      float f = end + (start - end) * sweepEnv.next();
      float s = DrumMath::sine(phase) * amp.next();
      phase += f * is;
      if(phase >= 1)
        phase -= 1;
      float c = tone.tick(noise.next() * clickEnv.next());
      out[i] = DrumMath::drive(s + c, drive, norm);
    }
    amp.settle();
    clickEnv.settle();
    sweepEnv.settle();
  }
  void process(FloatArray out){
    process(out.getData(), out.getSize());
  }
  void reset(){
    amp.clear();
    clickEnv.clear();
    sweepEnv.clear();
    tone.clear();
    phase = 0;
    pending = 0;
  }
  static BassDrum909* create(float sr){
    return new BassDrum909(sr);
  }
  static void destroy(BassDrum909* obj){
    delete obj;
  }
};

/**
 * Snare: two struck resonators (the shell's two lowest modes; the TR-808's
 * two bridged-T oscillators, about 180 and 330 Hz: Reid, Synth Secrets),
 * the second at ratio times the first and level modeLevel, decaying with
 * T60 toneDecay; plus white noise through a band-pass at noiseFrequency (Q
 * noiseQ, unit gain at the centre) or a high-pass (setNoiseHighpass(true)),
 * under its own decay, at level snappy. Defaults: 180 Hz, ratio 1.83,
 * mode level 0.6, tone 0.6 and decay 0.15 s, snappy 0.5, noise 5 kHz Q 0.7
 * and decay 0.2 s.
 */
class SnareDrum {
  float sr;
  DrumNoise noise;
  DrumResonator m1, m2;
  DrumSvf filter;
  DrumDecay noiseEnv;
  float frequency = 180, ratio = 1.83f, modeLevel = 0.6f;
  float toneLevel = 0.6f, toneDecay = 0.15f;
  float snappy = 0.5f, noiseFrequency = 5000, noiseQ = 0.7f, noiseDecay = 0.2f;
  bool highpass = false;
  float pending = 0;
  void design(){
    m1.setFrequency(frequency, sr);
    m2.setFrequency(frequency * ratio, sr);
    m1.setDecay(toneDecay, sr);
    m2.setDecay(toneDecay, sr);
  }
public:
  SnareDrum(float sr, uint32_t seed = 0x5a5e): sr(sr), noise(seed) {
    design();
    filter.set(noiseFrequency, noiseQ, sr);
    noiseEnv.setDecay(noiseDecay, sr);
  }
  float getSampleRate() const { return sr; }
  void setFrequency(float f){ frequency = f; design(); }
  float getFrequency() const { return frequency; }
  void setRatio(float r){ ratio = r; design(); }
  float getRatio() const { return ratio; }
  void setModeLevel(float l){ modeLevel = l; }
  void setToneLevel(float l){ toneLevel = l; }
  void setToneDecay(float t60){ toneDecay = t60; design(); }
  float getToneDecay() const { return toneDecay; }
  void setSnappy(float s){ snappy = s; }
  void setNoiseFilter(float fc, float q){
    noiseFrequency = fc;
    noiseQ = q;
    filter.set(fc, q, sr);
  }
  void setNoiseHighpass(bool hp){ highpass = hp; }
  void setNoiseDecay(float t60){
    noiseDecay = t60;
    noiseEnv.setDecay(t60, sr);
  }
  float getNoiseDecay() const { return noiseDecay; }
  void seed(uint32_t s){ noise.seed(s); }
  void trigger(float velocity = 1){
    pending += velocity;
  }
  void process(float* out, size_t len){
    if(pending > 0){
      m1.strike(pending * toneLevel);
      m2.strike(pending * toneLevel * modeLevel);
      noiseEnv.trigger(pending * snappy);
      pending = 0;
    }
    for(size_t i = 0; i < len; ++i){
      float n = noise.next();
      float f = highpass ? filter.highpass(n) : filter.bandpass(n);
      out[i] = m1.tick(0) + m2.tick(0) + f * noiseEnv.next();
    }
    m1.settle();
    m2.settle();
    noiseEnv.settle();
  }
  void process(FloatArray out){
    process(out.getData(), out.getSize());
  }
  void reset(){
    m1.clear();
    m2.clear();
    filter.clear();
    noiseEnv.clear();
    pending = 0;
  }
  static SnareDrum* create(float sr){
    return new SnareDrum(sr);
  }
  static void destroy(SnareDrum* obj){
    delete obj;
  }
};

/**
 * Hi-hat and cymbal (after Werner, Abel and Smith's TR-808 cymbal model):
 * six square waves at the 808's oscillator frequencies (205.3, 304.4,
 * 369.6, 522.7, 540 and 800 Hz) times tune, each anti-aliased with a
 * 2-point PolyBLEP at both edges, summed (with noise at level noise) into
 * two band-pass branches, low (3440 Hz) and high (7100 Hz), each under its
 * own decay and level, then a high-pass. A trigger strikes both branches;
 * open picks the open decays, else the closed ones, so a closed hit chokes a
 * ringing open one, and choke() damps it over about 5 ms without a hit.
 * Defaults: a hat (low level 0, high 1); closed 50 ms, open 0.5 s (high
 * branch), low branch 1.2 s; Q 1.5 and 2; high-pass 6 kHz. A branch whose
 * decay has reached zero is not computed, and a silent hat only advances
 * its oscillators.
 */
class HiHat {
public:
  static constexpr int OSCILLATORS = 6;
private:
  float sr;
  DrumNoise noiseGen;
  float phase[OSCILLATORS];
  float inc[OSCILLATORS];
  DrumSvf low, high, hp;
  DrumDecay lowEnv, highEnv;
  float tune = 1, noise = 0;
  float lowLevel = 0, highLevel = 1;
  float lowFrequency = 3440, highFrequency = 7100, lowQ = 1.5f, highQ = 2, hpFrequency = 6000;
  float closedDecay = 0.05f, openDecay = 0.5f, lowDecay = 1.2f;
  float pending = 0;
  bool pendingOpen = false, pendingChoke = false;
  void design(){
    static const float f808[OSCILLATORS] = {205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f};
    for(int k = 0; k < OSCILLATORS; ++k)
      inc[k] = min(f808[k] * tune / sr, 0.45f);
  }
public:
  HiHat(float sr, uint32_t seed = 0x4a7): sr(sr), noiseGen(seed) {
    for(int k = 0; k < OSCILLATORS; ++k)
      phase[k] = 0.137f * k; // spread, so the edges don't coincide at the start
    design();
    low.set(lowFrequency, lowQ, sr);
    high.set(highFrequency, highQ, sr);
    hp.set(hpFrequency, 0.7071068f, sr);
  }
  float getSampleRate() const { return sr; }
  /** Frequency multiplier of the six oscillators */
  void setTune(float t){ tune = max(t, 0.0f); design(); }
  float getTune() const { return tune; }
  float getOscillatorFrequency(int k) const { return inc[k] * sr; }
  void setNoise(float n){ noise = n; }
  void setLowBand(float fc, float q, float level){
    lowFrequency = fc; lowQ = q; lowLevel = level;
    low.set(fc, q, sr);
  }
  void setHighBand(float fc, float q, float level){
    highFrequency = fc; highQ = q; highLevel = level;
    high.set(fc, q, sr);
  }
  void setHighpass(float fc){
    hpFrequency = fc;
    hp.set(fc, 0.7071068f, sr);
  }
  void setClosedDecay(float t60){ closedDecay = t60; }
  void setOpenDecay(float t60){ openDecay = t60; }
  void setLowDecay(float t60){ lowDecay = t60; }
  float getClosedDecay() const { return closedDecay; }
  float getOpenDecay() const { return openDecay; }
  void seed(uint32_t s){ noiseGen.seed(s); }
  void trigger(float velocity = 1){
    trigger(velocity, false);
  }
  void trigger(float velocity, bool open){
    pending = velocity;
    pendingOpen = open;
    pendingChoke = false;
  }
  /** Damps both branches to silence over about 5 ms */
  void choke(){
    pendingChoke = true;
  }
  void process(float* out, size_t len){
    if(pendingChoke){
      lowEnv.setDecay(0.005f, sr);
      highEnv.setDecay(0.005f, sr);
      pendingChoke = false;
    }
    if(pending > 0){
      lowEnv.setDecay(lowDecay, sr);
      highEnv.setDecay(pendingOpen ? openDecay : closedDecay, sr);
      lowEnv.trigger(pending * lowLevel);
      highEnv.trigger(pending * highLevel);
      pending = 0;
    }
    const bool lowOn = lowEnv.getLevel() != 0, highOn = highEnv.getLevel() != 0;
    if(!lowOn && !highOn){
      // silent: the oscillators run on, nothing else
      for(int k = 0; k < OSCILLATORS; ++k){
        float p = phase[k] + inc[k] * len;
        phase[k] = p - floorf(p);
      }
      memset(out, 0, len * sizeof(float));
      return;
    }
    for(size_t i = 0; i < len; ++i){
      float metal = 0;
      for(int k = 0; k < OSCILLATORS; ++k){
        float p = phase[k], dt = inc[k];
        float q = p + 0.5f;
        if(q >= 1)
          q -= 1;
        metal += (p < 0.5f ? 1.0f : -1.0f) + DrumMath::blep(p, dt) - DrumMath::blep(q, dt);
        p += dt;
        if(p >= 1)
          p -= 1;
        phase[k] = p;
      }
      metal = metal * (1.0f / OSCILLATORS) + noise * noiseGen.next();
      float y = 0;
      if(lowOn)
        y += low.bandpass(metal) * lowEnv.next();
      if(highOn)
        y += high.bandpass(metal) * highEnv.next();
      out[i] = hp.highpass(y);
    }
    lowEnv.settle();
    highEnv.settle();
    // a branch that has fallen silent restarts from rest; so does the
    // high-pass once both have (its state is below -180 dB by then)
    if(lowOn && lowEnv.getLevel() == 0)
      low.clear();
    if(highOn && highEnv.getLevel() == 0)
      high.clear();
    if(lowEnv.getLevel() == 0 && highEnv.getLevel() == 0)
      hp.clear();
  }
  void process(FloatArray out){
    process(out.getData(), out.getSize());
  }
  void reset(){
    low.clear();
    high.clear();
    hp.clear();
    lowEnv.clear();
    highEnv.clear();
    pending = 0;
    pendingChoke = false;
  }
  static HiHat* create(float sr){
    return new HiHat(sr);
  }
  static void destroy(HiHat* obj){
    delete obj;
  }
};

/**
 * Hand clap (the TR-808's: band-passed noise under a few quick retriggered
 * bursts, then a longer tail): bursts bursts spacing apart, each restarting
 * a decay of T60 burstDecay at the velocity; from the last burst a tail of
 * T60 tailDecay at tailLevel times the velocity. Noise through a band-pass
 * at frequency Hz, Q q, unit gain at the centre. Defaults: 4 bursts 10 ms
 * apart, burst 30 ms, tail 0.3 s at 0.5, 1 kHz at Q 1.5.
 */
class Clap {
  float sr;
  DrumNoise noise;
  DrumSvf filter;
  DrumDecay burstEnv, tailEnv;
  int bursts = 4;
  float spacing = 0.01f, burstDecay = 0.03f, tailDecay = 0.3f, tailLevel = 0.5f;
  int spacingSamples;
  int left = 0;       // bursts still to start
  int wait = 0;       // samples until the next
  float velocity = 0;
  float pending = 0;
public:
  Clap(float sr, uint32_t seed = 0xc1a9): sr(sr), noise(seed) {
    setSpacing(spacing);
    setBurstDecay(burstDecay);
    setTailDecay(tailDecay);
    setFilter(1000, 1.5f);
  }
  float getSampleRate() const { return sr; }
  void setBursts(int n){ bursts = max(n, 1); }
  int getBursts() const { return bursts; }
  void setSpacing(float s){
    spacing = s;
    spacingSamples = max((int)(s * sr + 0.5f), 1);
  }
  /** Burst spacing in whole samples */
  int getSpacingSamples() const { return spacingSamples; }
  void setBurstDecay(float t60){
    burstDecay = t60;
    burstEnv.setDecay(t60, sr);
  }
  void setTailDecay(float t60){
    tailDecay = t60;
    tailEnv.setDecay(t60, sr);
  }
  void setTailLevel(float l){ tailLevel = l; }
  void setFilter(float fc, float q){
    filter.set(fc, q, sr);
  }
  void seed(uint32_t s){ noise.seed(s); }
  /** The level of the clap's envelope now (bursts and tail) */
  float getEnvelope() const {
    return burstEnv.getLevel() + tailEnv.getLevel();
  }
  void trigger(float v = 1){
    pending = max(v, 1e-6f);
  }
  void process(float* out, size_t len){
    if(pending > 0){
      velocity = pending;
      left = bursts;
      wait = 0;
      pending = 0;
    }
    for(size_t i = 0; i < len; ++i){
      if(left > 0 && wait-- == 0){
        burstEnv.trigger(velocity);
        if(--left == 0)
          tailEnv.trigger(velocity * tailLevel);
        else
          wait = spacingSamples - 1;
      }
      float env = burstEnv.next() + tailEnv.next();
      out[i] = filter.bandpass(noise.next()) * env;
    }
    burstEnv.settle();
    tailEnv.settle();
  }
  void process(FloatArray out){
    process(out.getData(), out.getSize());
  }
  void reset(){
    filter.clear();
    burstEnv.clear();
    tailEnv.clear();
    left = 0;
    pending = 0;
  }
  static Clap* create(float sr){
    return new Clap(sr);
  }
  static void destroy(Clap* obj){
    delete obj;
  }
};

/**
 * Tom: a ModalBank of the twelve lowest modes of an ideal circular
 * membrane, f_mn proportional to the Bessel zeros j_mn (Fletcher and
 * Rossing; Bilbao for modal synthesis of membranes): 1, 1.5933, 2.1355,
 * 2.2954, 2.6531, 2.9173, 3.1555, 3.5001, 3.5985, 3.6475, 4.0589, 4.1317
 * times the (0,1) mode, struck by an impulse. Mode k's
 * T60 is decay / ratio_k^damping, its gain brightness^k / sqrt(modes). The
 * pitch drops from (1 + bend v) f to f with a time constant of sweep after a
 * hit at velocity v, applied once a block (ModalBank ramps across it). Every
 * mode takes the impulse at unit input gain and the gains are its output
 * gains, so that a hit in the block after a change (which ModalBank ramps)
 * leaves no mode ringing at a wrong level past that block.
 * Defaults: 110 Hz, 6 modes, decay 0.8 s, damping 1, brightness 0.7, bend
 * 0.15, sweep 60 ms.
 */
class Tom {
public:
  static constexpr size_t MAX_MODES = 12;
  static const float* ratios(){
    static const float r[MAX_MODES] = {1.0f, 1.5933f, 2.1355f, 2.2954f, 2.6531f, 2.9173f,
                                       3.1555f, 3.5001f, 3.5985f, 3.6475f, 4.0589f, 4.1317f};
    return r;
  }
private:
  float sr;
  ModalBank* bank;
  float* in;
  float* right;
  size_t maxBlock;
  size_t modes;
  float frequency = 110, decay = 0.8f, damping = 1, brightness = 0.7f;
  float bend = 0.15f, sweep = 0.06f;
  DrumDecay bendEnv;
  float applied = 1;    // the pitch multiplier last set on the bank
  bool changed = true;  // a setter changed the modes
  float pending = 0;
  void design(float mult){
    const float* r = ratios();
    if(changed){
      float g = 1 / sqrtf((float)modes), w = 1;
      for(size_t k = 0; k < modes; ++k){
        bank->setMode(k, frequency * mult * r[k], decay / powf(r[k], damping), 1, w * g, 0);
        w *= brightness;
      }
      bank->setModeCount(modes);
      changed = false;
    }else{
      for(size_t k = 0; k < modes; ++k)
        bank->setFrequency(k, frequency * mult * r[k]);
    }
    applied = mult;
  }
public:
  Tom(float sr, ModalBank* bank, float* in, float* right, size_t maxBlock, size_t modes):
    sr(sr), bank(bank), in(in), right(right), maxBlock(maxBlock), modes(modes) {
    setSweep(sweep);
    design(1);
    bank->reset();
  }
  float getSampleRate() const { return sr; }
  size_t getModeCount() const { return modes; }
  void setFrequency(float f){ frequency = f; changed = true; }
  float getFrequency() const { return frequency; }
  void setDecay(float t60){ decay = t60; changed = true; }
  float getDecay() const { return decay; }
  void setDamping(float d){ damping = d; changed = true; }
  void setBrightness(float b){ brightness = clamp(b, 0.0f, 1.0f); changed = true; }
  /** The pitch multiplier now, f / frequency (ModalBank ramps to it over a block) */
  float getPitchRatio() const { return applied; }
  void setBend(float b){ bend = max(b, 0.0f); }
  void setSweep(float tau){
    sweep = tau;
    bendEnv.setFactor(tau > 0 ? expf(-1 / (tau * sr)) : 0.0f);
  }
  ModalBank* getModalBank(){ return bank; }
  void trigger(float velocity = 1){
    pending += velocity;
  }
  void process(float* out, size_t len){
    for(size_t pos = 0; pos < len; pos += maxBlock){
      size_t n = min(maxBlock, len - pos);
      memset(in, 0, n * sizeof(float));
      if(pending > 0){
        in[0] = pending;
        bendEnv.trigger(bend * pending);
        pending = 0;
      }
      // the multiplier at the block's end, which ModalBank ramps to
      for(size_t i = 0; i < n; ++i)
        bendEnv.next();
      bendEnv.settle(1e-5f);
      float m = 1 + bendEnv.getLevel();
      if(changed || m != applied)
        design(m);
      bank->process(in, out + pos, right, n);
    }
  }
  void process(FloatArray out){
    process(out.getData(), out.getSize());
  }
  void reset(){
    bendEnv.clear();
    changed = true;
    design(1);
    bank->reset();
    pending = 0;
  }
  static Tom* create(float sr, size_t modes = 6, size_t maxBlock = 128){
    modes = clamp(modes, (size_t)1, MAX_MODES);
    ModalBank* bank = ModalBank::create(sr, modes);
    float* in = new float[maxBlock];
    float* right = new float[maxBlock];
    return new Tom(sr, bank, in, right, maxBlock, modes);
  }
  static void destroy(Tom* obj){
    ModalBank::destroy(obj->bank);
    delete[] obj->in;
    delete[] obj->right;
    delete obj;
  }
};

/**
 * Tuned 808-style bass ("808 bass mode"): a sine at the note's frequency
 * with glide, punch, a long decay, a release and drive.
 *
 * Glide: a note-on while the voice sounds (its level above -80 dB) moves
 * the pitch from where it is to the new note in exactly glide seconds,
 * linearly in log frequency (constant semitones per second, as a slide),
 * the last sample landing on the note; with legato on it doesn't retrigger
 * the decay, punch or phase. A note-on to a silent voice, or with glide 0,
 * starts at the note. Punch multiplies the frequency by 1 + punch p, p
 * falling from the velocity with a time constant of punchTime on each
 * retrigger. noteOff() switches the decay to T60 release. Drive is
 * DrumMath::drive. Defaults: glide 0, legato on, punch 0.5 over 10 ms,
 * decay 2 s, release 0.1 s, drive 0.
 */
class TunedDrum {
  float sr;
  DrumDecay amp, punchEnv;
  float phase = 0;
  float frequency = 55;   // now, before punch
  float target = 55;
  float glideFrom = 55;
  float glideFactor = 1;  // per sample while gliding
  int glideLeft = 0;
  int glideLength = 0;
  float glide = 0, punch = 0.5f, punchTime = 0.01f, decay = 2, release = 0.1f;
  float drive = 0, norm = 1;
  bool legato = true;
  bool pendingOn = false, pendingOff = false;
  float pendingFrequency = 0, pendingVelocity = 0;
public:
  TunedDrum(float sr): sr(sr) {
    setPunchTime(punchTime);
    amp.setDecay(decay, sr);
  }
  float getSampleRate() const { return sr; }
  void setGlide(float seconds){ glide = max(seconds, 0.0f); }
  float getGlide() const { return glide; }
  void setLegato(bool on){ legato = on; }
  void setPunch(float p){ punch = max(p, 0.0f); }
  void setPunchTime(float tau){
    punchTime = tau;
    punchEnv.setFactor(tau > 0 ? expf(-1 / (tau * sr)) : 0.0f);
  }
  void setDecay(float t60){
    decay = t60;
    if(!pendingOff)
      amp.setDecay(t60, sr);
  }
  float getDecay() const { return decay; }
  void setRelease(float t60){ release = t60; }
  void setDrive(float d){
    drive = clamp(d, 0.0f, 1.0f);
    norm = DrumMath::driveNorm(drive);
  }
  /** The frequency now, before punch */
  float getFrequency() const { return frequency; }
  float getLevel() const { return amp.getLevel(); }
  bool isGliding() const { return glideLeft > 0; }
  void noteOn(float hz, float velocity = 1){
    pendingOn = true;
    pendingOff = false;
    pendingFrequency = max(hz, 1.0f);
    pendingVelocity = velocity;
  }
  void trigger(float velocity = 1){
    noteOn(target, velocity);
  }
  void noteOff(){
    pendingOff = true;
  }
  void process(float* out, size_t len){
    if(pendingOn){
      bool sounding = amp.getLevel() > 1e-4f;
      target = min(pendingFrequency, 0.45f * sr);
      if(glide > 0 && sounding){
        glideLength = glideLeft = max((int)(glide * sr + 0.5f), 1);
        glideFrom = frequency;
        glideFactor = powf(target / frequency, 1.0f / glideLeft);
      }else{
        glideLeft = 0;
        frequency = target;
      }
      if(!(legato && sounding && glide > 0)){
        phase = 0;
        amp.trigger(pendingVelocity);
        punchEnv.trigger(pendingVelocity * punch);
      }
      amp.setDecay(decay, sr);
      pendingOn = false;
    }
    if(pendingOff){
      amp.setDecay(release, sr);
      pendingOff = false;
    }
    if(glideLeft > 0) // exact at each block's start: no rounding carried over
      frequency = glideFrom * powf(target / glideFrom, (float)(glideLength - glideLeft) / glideLength);
    const float is = 1 / sr;
    for(size_t i = 0; i < len; ++i){
      if(glideLeft > 0){
        frequency = --glideLeft ? frequency * glideFactor : target;
      }
      float f = frequency * (1 + punchEnv.next());
      float s = DrumMath::sine(phase) * amp.next();
      phase += f * is;
      if(phase >= 1)
        phase -= 1;
      out[i] = DrumMath::drive(s, drive, norm);
    }
    amp.settle();
    punchEnv.settle();
  }
  void process(FloatArray out){
    process(out.getData(), out.getSize());
  }
  void reset(){
    amp.clear();
    punchEnv.clear();
    glideLeft = 0;
    frequency = target;
    phase = 0;
    pendingOn = pendingOff = false;
  }
  static TunedDrum* create(float sr){
    return new TunedDrum(sr);
  }
  static void destroy(TunedDrum* obj){
    delete obj;
  }
};

/**
 * Rolls (ratchets) of hits: start(count, from, to) schedules count hits
 * interval apart, the first at the next process() call's first sample, hit
 * k on sample ceil(k interval) after it (interval in samples, fractional
 * intervals accumulate exactly enough that hit 64 is within 0.01 samples),
 * velocities moving linearly from `from` to `to`. process(len, hit) calls
 * hit(offset, velocity) for each hit in the block; render(voice, out, len)
 * also splits the block at each hit, triggering the voice there, so its
 * hits are sample-accurate. setTempo() sets the interval from a tempo and
 * hits per beat (4: 16ths). A start() during a roll replaces it.
 */
class Ratchet {
  float sr;
  float interval;
  float wait = 0;     // samples from the block's start to the next hit
  int left = 0;
  int count = 0;
  float from = 1, to = 1;
public:
  Ratchet(float sr): sr(sr), interval(0.125f * sr) {}
  float getSampleRate() const { return sr; }
  void setInterval(float seconds){
    interval = max(seconds * sr, 1.0f);
  }
  void setIntervalSamples(float samples){
    interval = max(samples, 1.0f);
  }
  float getIntervalSamples() const { return interval; }
  void setTempo(float bpm, float perBeat){
    setIntervalSamples(60 * sr / (max(bpm, 1.0f) * max(perBeat, 0.01f)));
  }
  void start(int hits, float velocityFrom = 1, float velocityTo = 1){
    count = left = max(hits, 0);
    from = velocityFrom;
    to = velocityTo;
    wait = 0;
  }
  void stop(){
    left = 0;
  }
  bool isRunning() const { return left > 0; }
  int getRemaining() const { return left; }
  template<class Hit>
  void process(size_t len, Hit hit){
    while(left > 0){
      float at = ceilf(wait);
      if(at >= (float)len)
        break;
      int k = count - left;
      float v = count > 1 ? from + (to - from) * k / (count - 1) : from;
      hit((size_t)at, v);
      --left;
      wait += interval;
    }
    if(left > 0)
      wait -= (float)len;
  }
  template<class Voice>
  void render(Voice& voice, float* out, size_t len){
    size_t done = 0;
    process(len, [&](size_t at, float v){
      if(at > done){
        voice.process(out + done, at - done);
        done = at;
      }
      voice.trigger(v);
    });
    if(done < len)
      voice.process(out + done, len - done);
  }
  static Ratchet* create(float sr){
    return new Ratchet(sr);
  }
  static void destroy(Ratchet* obj){
    delete obj;
  }
};

#endif // __DrumVoices_h__
