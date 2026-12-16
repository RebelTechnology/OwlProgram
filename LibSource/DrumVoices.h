#ifndef __DrumVoices_h__
#define __DrumVoices_h__

#include <stdint.h>
#include <string.h>
#include "basicmaths.h"
#include "FloatArray.h"

// -Os (the firmware's and the native Release build's) leaves the voices'
// per-sample helpers as calls, which cost more than their arithmetic
#define DRUM_INLINE inline __attribute__((always_inline))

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
 *   Tom          circular-membrane modes with a pitch drop
 *   TunedDrum    a sine bass with glide, punch, decay, release and drive
 *   Ratchet      sample-accurate rolls of hits at a set interval
 *
 * Every voice has trigger(velocity) and process(out, len), which overwrites
 * out; a trigger takes effect at the next process() call's first sample
 * (Ratchet::render() splits a block at its hits). Times are in seconds;
 * decays are T60s, the time to fall 60 dB. Allocation happens only in
 * create(); setters that compute coefficients (a sine, a cosine or an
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
  DRUM_INLINE float next(){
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
  DRUM_INLINE float next(){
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
  DRUM_INLINE float energy() const {
    return x * x - e * x * y + y * y;
  }
  DRUM_INLINE float tick(float u){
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

/**
 * A fixed band-pass (unit gain at the centre) or high-pass biquad: the
 * bilinear transform of the analog prototype prewarped at fc (Bristow-
 * Johnson's cookbook forms, the same responses as a topology-preserving
 * SVF's), in direct form I with each response's own numerator, g (1, 0, -1)
 * or g (1, -2, 1): bandpass() is 3 multiplies and 3 adds a sample,
 * highpass() one add more, where an SVF takes 10 operations in a chain twice
 * as deep. Set one response and tick that one. The voices' filters sit at
 * 1 kHz and above, where the direct form's rounding is no concern.
 */
struct DrumBiquad {
  float g = 0, a1 = 0, a2 = 0;
  float x1 = 0, x2 = 0, y1 = 0, y2 = 0;

  void setBandpass(float fc, float q, float sr){
    float c, alpha;
    prototype(fc, q, sr, c, alpha);
    g = alpha / (1 + alpha);
    poles(c, alpha);
  }
  void setHighpass(float fc, float q, float sr){
    float c, alpha;
    prototype(fc, q, sr, c, alpha);
    g = 0.5f * (1 + c) / (1 + alpha);
    poles(c, alpha);
  }
  DRUM_INLINE float bandpass(float x){
    float y = g * (x - x2) - a2 * y2 - a1 * y1;
    x2 = x1; x1 = x;
    y2 = y1; y1 = y;
    return y;
  }
  DRUM_INLINE float highpass(float x){
    float y = g * (x - 2 * x1 + x2) - a2 * y2 - a1 * y1;
    x2 = x1; x1 = x;
    y2 = y1; y1 = y;
    return y;
  }
  void clear(){
    x1 = x2 = y1 = y2 = 0;
  }
private:
  static void prototype(float fc, float q, float sr, float& c, float& alpha){
    float w = 2 * (float)M_PI * clamp(fc, 1.0f, 0.49f * sr) / sr;
    c = cosf(w);
    alpha = sinf(w) * 0.5f / max(q, 0.05f);
  }
  void poles(float c, float alpha){
    float n = 1 / (1 + alpha);
    a1 = -2 * c * n;
    a2 = (1 - alpha) * n;
  }
};

/** One-pole lowpass, y += a (x - y) */
struct DrumOnePole {
  float a = 1, y = 0;
  void set(float fc, float sr){
    a = fc >= 0.49f * sr ? 1.0f : 1 - expf(-2 * (float)M_PI * max(fc, 0.0f) / sr);
  }
  DRUM_INLINE float tick(float x){
    y += a * (x - y);
    return y;
  }
  void clear(){
    y = 0;
  }
};

/** Helpers shared by the voices */
struct DrumMath {
  /** sin(2 pi p) for p in [0, 1), within 1e-6 (a seventh-order minimax sine on +-pi/2) */
  static DRUM_INLINE float sine(float p){
    float t = p < 0.75f ? p : p - 1; // [-0.25, 0.75)
    if(t > 0.25f)
      t = 0.5f - t;                 // [-0.25, 0.25]
    float z = 2 * (float)M_PI * t, z2 = z * z;
    return z * (0.999996616f + z2 * (-0.1666482841f + z2 * (8.30632544e-3f + z2 * -1.836365931e-4f)));
  }
  /** Pade tanh, x (27 + x^2) / (27 + 9 x^2) on [-3, 3], +-1 outside */
  static DRUM_INLINE float softclip(float x){
    x = clamp(x, -3.0f, 3.0f);
    float x2 = x * x;
    return x * (27 + x2) / (27 + 9 * x2);
  }
  /** softclip(g x) / softclip(g), g = 1 + 4 drive: unity at full scale, the identity at drive 0 */
  static DRUM_INLINE float drive(float x, float drive, float norm){
    return drive > 0 ? softclip((1 + 4 * drive) * x) * norm : x;
  }
  /** drive() over a block, in place */
  static void drive(float* x, size_t n, float drive, float norm){
    if(drive <= 0)
      return;
    const float g = 1 + 4 * drive;
    for(size_t i = 0; i < n; ++i)
      x[i] = softclip(g * x[i]) * norm;
  }
  static float driveNorm(float drive){
    return drive > 0 ? 1 / softclip(1 + 4 * drive) : 1.0f;
  }
  /** 2-point PolyBLEP residual at phase t for an increment dt (Valimaki and Huovilainen) */
  static DRUM_INLINE float blep(float t, float dt){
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
    DrumOnePole t = tone;
    for(size_t i = 0; i < len; ++i){
      float energy = min(q.energy(), 4.0f);
      float e = e0 * (1 + bend * energy);
      q.e = min(e, 1.9f); // the magic circle is stable for e < 2
      float y = q.tick(0);
      if(pulseLeft > 0){
        y += pulse;
        --pulseLeft;
      }
      out[i] = t.tick(y);
    }
    tone = t;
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
    // the state in locals, which out[] can't alias
    DrumDecay a = amp, ce = clickEnv, se = sweepEnv;
    DrumOnePole t = tone;
    DrumNoise nz = noise;
    float ph = phase;
    for(size_t i = 0; i < len; ++i){
      float f = end + (start - end) * se.next();
      float s = DrumMath::sine(ph) * a.next();
      ph += f * is;
      if(ph >= 1)
        ph -= 1;
      float c = t.tick(nz.next() * ce.next());
      out[i] = s + c;
    }
    amp = a; clickEnv = ce; sweepEnv = se;
    tone = t;
    noise = nz;
    phase = ph;
    DrumMath::drive(out, len, drive, norm);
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
  DrumBiquad filter;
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
  // the modes' tick(0) as a matrix, x' = r x - b y, y' = b x + c y with
  // b = r e, c = r (1 - e^2): the same operations, a chain half as long
  template<bool hp>
  void render(float* out, size_t len){
    const float r1 = m1.r, b1 = r1 * m1.e, c1 = r1 * (1 - m1.e * m1.e), o1 = m1.c;
    const float r2 = m2.r, b2 = r2 * m2.e, c2 = r2 * (1 - m2.e * m2.e), o2 = m2.c;
    float x1 = m1.x, y1 = m1.y, x2 = m2.x, y2 = m2.y;
    DrumBiquad fl = filter;
    DrumDecay env = noiseEnv;
    DrumNoise nz = noise;
    for(size_t i = 0; i < len; ++i){
      float f = hp ? fl.highpass(nz.next()) : fl.bandpass(nz.next());
      float t1 = x1, t2 = x2;
      x1 = r1 * t1 - b1 * y1;
      x2 = r2 * t2 - b2 * y2;
      y1 = b1 * t1 + c1 * y1;
      y2 = b2 * t2 + c2 * y2;
      out[i] = o1 * y1 + o2 * y2 + f * env.next();
    }
    m1.x = x1; m1.y = y1;
    m2.x = x2; m2.y = y2;
    filter = fl;
    noiseEnv = env;
    noise = nz;
  }
  void designFilter(){
    if(highpass)
      filter.setHighpass(noiseFrequency, noiseQ, sr);
    else
      filter.setBandpass(noiseFrequency, noiseQ, sr);
  }
public:
  SnareDrum(float sr, uint32_t seed = 0x5a5e): sr(sr), noise(seed) {
    design();
    designFilter();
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
    designFilter();
  }
  void setNoiseHighpass(bool hp){
    highpass = hp;
    designFilter();
  }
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
    if(highpass)
      render<true>(out, len);
    else
      render<false>(out, len);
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
 *
 * The squares are rendered edge by edge rather than oscillator by
 * oscillator: their naive sum changes only at an edge, and an edge's
 * PolyBLEP residual touches only the samples either side of it, so a
 * sample costs a running sum and each edge a few operations (about 0.11
 * edges a sample at tune 1) instead of six phases and twelve residual tests
 * a sample. The output is the per-sample PolyBLEP squares' to rounding.
 */
class HiHat {
public:
  static constexpr int OSCILLATORS = 6;
  static constexpr size_t CHUNK = 32; // samples of squares rendered at a time
private:
  float sr;
  DrumNoise noiseGen;
  float inc[OSCILLATORS];
  float half[OSCILLATORS];  // half a period, in samples
  float next[OSCILLATORS];  // samples from the chunk's first sample to the next edge
  float step[OSCILLATORS];  // the next edge's step, +-2
  float level = 0;          // the naive squares' sum at the last chunk's last sample
  float carryStep = 0, carryAfter = 0; // an edge whose sample after is the next chunk's first
  float steps[CHUNK], residual[CHUNK];
  DrumBiquad low, high, hp;
  DrumDecay lowEnv, highEnv;
  float tune = 1, noise = 0;
  float lowLevel = 0, highLevel = 1;
  float lowFrequency = 3440, highFrequency = 7100, lowQ = 1.5f, highQ = 2, hpFrequency = 6000;
  float closedDecay = 0.05f, openDecay = 0.5f, lowDecay = 1.2f;
  float pending = 0;
  bool pendingOpen = false, pendingChoke = false;
  void design(){
    static const float f808[OSCILLATORS] = {205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f};
    for(int k = 0; k < OSCILLATORS; ++k){
      // a floor for tune 0, where the squares stand still
      float i = clamp(f808[k] * tune / sr, 1e-7f, 0.45f);
      next[k] *= inc[k] / i; // the same phase to go to the edge
      inc[k] = i;
      half[k] = 0.5f / i;
    }
  }
  /**
   * The edges of the next n (<= CHUNK) samples. An edge at fractional
   * sample t, a step s from the sample before ceil(t) to ceil(t), with
   * u = ceil(t) - t, is the 2-point PolyBLEP's (s / 2) u^2 on the sample
   * before and -(s / 2) (1 - u)^2 on the one after. With render, steps[]
   * and residual[] take each sample's steps and residuals; else only the
   * phases and level move on.
   */
  template<bool render>
  void edges(size_t n){
    if(render){
      memset(steps, 0, n * sizeof(float));
      memset(residual, 0, n * sizeof(float));
      steps[0] = carryStep;
      residual[0] = carryAfter;
    }
    level += carryStep;
    carryStep = carryAfter = 0;
    const float end = (float)n;
    for(int k = 0; k < OSCILLATORS; ++k){
      float t = next[k], s = step[k];
      for(float a = ceilf(t); a <= end; a = ceilf(t)){
        const float u = a - t, v = 1 - u;
        const size_t at = (size_t)a; // >= 1: an edge is never before the chunk
        if(render)
          residual[at - 1] += 0.5f * s * u * u;
        if(at < n){
          level += s;
          if(render){
            steps[at] += s;
            residual[at] -= 0.5f * s * v * v;
          }
        }else{
          carryStep += s;
          carryAfter -= 0.5f * s * v * v;
        }
        t += half[k];
        s = -s;
      }
      next[k] = t - end;
      step[k] = s;
    }
  }
public:
  HiHat(float sr, uint32_t seed = 0x4a7): sr(sr), noiseGen(seed) {
    for(int k = 0; k < OSCILLATORS; ++k){
      inc[k] = 0;
      next[k] = 0;
    }
    design();
    for(int k = 0; k < OSCILLATORS; ++k){
      // phases spread, so the edges don't coincide at the start
      float p = 0.137f * k;
      bool up = p < 0.5f;
      level += up ? 1.0f : -1.0f;
      step[k] = up ? -2.0f : 2.0f;
      next[k] = ((up ? 0.5f : 1.0f) - p) / inc[k];
    }
    low.setBandpass(lowFrequency, lowQ, sr);
    high.setBandpass(highFrequency, highQ, sr);
    hp.setHighpass(hpFrequency, 0.7071068f, sr);
  }
  float getSampleRate() const { return sr; }
  /** Frequency multiplier of the six oscillators */
  void setTune(float t){ tune = max(t, 0.0f); design(); }
  float getTune() const { return tune; }
  float getOscillatorFrequency(int k) const { return inc[k] * sr; }
  void setNoise(float n){ noise = n; }
  void setLowBand(float fc, float q, float level){
    lowFrequency = fc; lowQ = q; lowLevel = level;
    low.setBandpass(fc, q, sr);
  }
  void setHighBand(float fc, float q, float level){
    highFrequency = fc; highQ = q; highLevel = level;
    high.setBandpass(fc, q, sr);
  }
  void setHighpass(float fc){
    hpFrequency = fc;
    hp.setHighpass(fc, 0.7071068f, sr);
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
      for(size_t pos = 0; pos < len; pos += CHUNK)
        edges<false>(min(CHUNK, len - pos));
      memset(out, 0, len * sizeof(float));
      return;
    }
    for(size_t pos = 0; pos < len; pos += CHUNK){
      const size_t n = min(CHUNK, len - pos);
      float sum = level;
      edges<true>(n);
      float* o = out + pos;
      for(size_t i = 0; i < n; ++i){
        sum += steps[i];
        o[i] = (sum + residual[i]) * (1.0f / OSCILLATORS);
      }
      if(noise != 0){
        DrumNoise nz = noiseGen;
        for(size_t i = 0; i < n; ++i)
          o[i] += noise * nz.next();
        noiseGen = nz;
      }
      // the state in locals, which o[] can't alias
      DrumBiquad lo = low, hi = high, h = hp;
      DrumDecay le = lowEnv, he = highEnv;
      if(lowOn && highOn){
        for(size_t i = 0; i < n; ++i){
          float metal = o[i];
          float y = lo.bandpass(metal) * le.next() + hi.bandpass(metal) * he.next();
          o[i] = h.highpass(y);
        }
      }else if(highOn){
        for(size_t i = 0; i < n; ++i)
          o[i] = h.highpass(hi.bandpass(o[i]) * he.next());
      }else{
        for(size_t i = 0; i < n; ++i)
          o[i] = h.highpass(lo.bandpass(o[i]) * le.next());
      }
      low = lo; high = hi; hp = h;
      lowEnv = le; highEnv = he;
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
  DrumBiquad filter;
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
    filter.setBandpass(fc, q, sr);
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
    DrumDecay be = burstEnv, te = tailEnv;
    DrumBiquad fl = filter;
    DrumNoise nz = noise;
    int l = left, w = wait;
    for(size_t i = 0; i < len; ++i){
      if(l > 0 && w-- == 0){
        be.trigger(velocity);
        if(--l == 0)
          te.trigger(velocity * tailLevel);
        else
          w = spacingSamples - 1;
      }
      float env = be.next() + te.next();
      out[i] = fl.bandpass(nz.next()) * env;
    }
    burstEnv = be; tailEnv = te;
    filter = fl;
    noise = nz;
    left = l; wait = w;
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
 * Tom: the twelve lowest modes of an ideal circular membrane, f_mn
 * proportional to the Bessel zeros j_mn (Fletcher and Rossing; Bilbao for
 * modal synthesis of membranes): 1, 1.5933, 2.1355, 2.2954, 2.6531,
 * 2.9173, 3.1555, 3.5001, 3.5985, 3.6475, 4.0589, 4.1317 times the (0,1)
 * mode, as DrumResonator's (and ModalBank's) magic circles, struck by an
 * impulse at unit input gain. Mode k's T60 is decay / ratio_k^damping, its
 * output gain brightness^k / sqrt(modes). The pitch drops from (1 + bend v)
 * f to f with a time constant of sweep after a hit at velocity v, set once
 * a block (of at most maxBlock samples) and ramped across it: each mode's
 * coefficients move linearly to those of its e at pitch 1 times the
 * multiplier, e being linear in f within (pi f m / fs)^2 / 6 (under 2 cents
 * for a 1.8 kHz mode bent by 0.15), and exact at rest. A setter's change ramps every mode's
 * coefficients and gains across the next block, so that a hit in that
 * block leaves no mode ringing at a wrong level past it. The pole radius
 * is a float r: T60s within 1% up to 10 s. Modes go in pairs (an odd count
 * with a silent one), which share the output's loads and stores: 8
 * operations a mode a sample, 10 while the pitch drops and 12 in a block
 * after a setter. A tom whose modes have all settled costs nothing until
 * its next hit.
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
  /*
   * A mode's step as a matrix: with b = r e and c = r (1 - e^2), the magic
   * circle's x' = r (x - e y) + u, y' = r y + e x' is
   *
   *   x' = r x - b y + u,   y' = b x + c y + e u
   *
   * the same operations, in a chain half as long.
   */
  struct Mode {
    float x, y;       // state
    float r, b, c, g; // coefficients, output gain (times cos(theta / 2))
  };
  // a block's ramp ends on these
  struct Target {
    float e1, r, g; // e at pitch 1
  };
  float sr;
  size_t maxBlock;
  size_t modes;
  Mode mode[MAX_MODES + 1]; // + 1: the silent partner of an odd count's last
  Target target[MAX_MODES + 1];
  float frequency = 110, decay = 0.8f, damping = 1, brightness = 0.7f;
  float bend = 0.15f, sweep = 0.06f;
  DrumDecay bendEnv;     // stepped a block at a time
  float bendFactor = 0;  // per sample
  size_t bendLength = 0; // the block length bendEnv's factor is for
  float applied = 1;    // the pitch multiplier the modes ramp to
  bool changed = true;  // a setter changed the modes
  bool silent = true;   // every mode at rest
  float pending = 0;
  void design(){
    const float* ratio = ratios();
    float g = 1 / sqrtf((float)modes), w = 1;
    for(size_t k = 0; k < modes; ++k){
      float half = (float)M_PI * clamp(frequency * ratio[k], 0.0f, 0.49f * sr) / sr;
      float t60 = decay / powf(ratio[k], damping);
      target[k].e1 = 2 * sinf(half);
      target[k].r = t60 > 0 ? DrumDecay::factor(t60, sr) : 1.0f;
      target[k].g = w * g * cosf(half);
      w *= brightness;
    }
    changed = false;
  }
  // mode k's coefficients at the pitch multiplier applied
  Mode goal(size_t k) const {
    const Target& t = target[k];
    float e = min(t.e1 * applied, 1.99f); // the magic circle is stable for e < 2
    return Mode{0, 0, t.r, t.r * e, t.r * (1 - e * e), t.g};
  }
  void snap(){
    for(size_t k = 0; k < modes; ++k){
      Mode m = goal(k);
      mode[k].r = m.r;
      mode[k].b = m.b;
      mode[k].c = m.c;
      mode[k].g = m.g;
    }
  }
  // n samples of modes p and q, each sample adding to out; ramp 0: none,
  // 1: b and c, 2: every coefficient (d: the steps, p's then q's, in
  // Mode's order); the impulse u enters the first sample: u / r added to x
  // before it is x' = r x - b y + u, y' = b x + c y + e u at that sample's
  // coefficients
  template<int ramp>
  static void pair(Mode& p, Mode& q, const float* d, float u, float* out, size_t n){
    float xp = p.x, yp = p.y, rp = p.r, bp = p.b, cp = p.c, gp = p.g;
    float xq = q.x, yq = q.y, rq = q.r, bq = q.b, cq = q.c, gq = q.g;
    if(u != 0){
      const float r0 = ramp >= 2 ? rp + d[0] : rp, r1 = ramp >= 2 ? rq + d[4] : rq;
      if(r0 > 1e-20f)
        xp += u / r0;
      if(r1 > 1e-20f)
        xq += u / r1;
    }
    for(size_t i = 0; i < n; ++i){
      if(ramp >= 1){ bp += d[1]; cp += d[2]; bq += d[5]; cq += d[6]; }
      if(ramp >= 2){ rp += d[0]; gp += d[3]; rq += d[4]; gq += d[7]; }
      float x0 = xp, x1 = xq;
      xp = rp * x0 - bp * yp;
      xq = rq * x1 - bq * yq;
      yp = bp * x0 + cp * yp;
      yq = bq * x1 + cq * yq;
      out[i] += gp * yp + gq * yq;
    }
    p.x = xp; p.y = yp;
    q.x = xq; q.y = yq;
    if(ramp >= 1){ p.b = bp; p.c = cp; q.b = bq; q.c = cq; }
    if(ramp >= 2){ p.r = rp; p.g = gp; q.r = rq; q.g = gq; }
  }
  void render(float u, bool full, bool bent, float* out, size_t n){
    memset(out, 0, n * sizeof(float));
    const float k = 1.0f / n;
    for(size_t j = 0; j < modes; j += 2){
      Mode& p = mode[j];
      Mode& q = mode[j + 1]; // the silent one past an odd count
      if(full || bent){
        Mode gp = goal(j), gq = j + 1 < modes ? goal(j + 1) : q;
        const float d[8] = {(gp.r - p.r) * k, (gp.b - p.b) * k, (gp.c - p.c) * k, (gp.g - p.g) * k,
                            (gq.r - q.r) * k, (gq.b - q.b) * k, (gq.c - q.c) * k, (gq.g - q.g) * k};
        if(full)
          pair<2>(p, q, d, u, out, n);
        else
          pair<1>(p, q, d, u, out, n);
      }else{
        pair<0>(p, q, nullptr, u, out, n);
      }
    }
    // land exactly on the targets
    if(full || bent)
      snap();
    silent = true;
    for(size_t j = 0; j < modes; ++j){
      Mode& m = mode[j];
      if(m.x * m.x + m.y * m.y < 1e-18f)
        m.x = m.y = 0;
      else
        silent = false;
    }
  }
public:
  Tom(float sr, size_t maxBlock, size_t modes): sr(sr), maxBlock(max(maxBlock, (size_t)1)), modes(modes) {
    memset(mode, 0, sizeof(mode));
    memset(target, 0, sizeof(target));
    setSweep(sweep);
    design();
    snap();
  }
  float getSampleRate() const { return sr; }
  size_t getModeCount() const { return modes; }
  void setFrequency(float f){ frequency = f; changed = true; }
  float getFrequency() const { return frequency; }
  void setDecay(float t60){ decay = t60; changed = true; }
  float getDecay() const { return decay; }
  void setDamping(float d){ damping = d; changed = true; }
  void setBrightness(float b){ brightness = clamp(b, 0.0f, 1.0f); changed = true; }
  /** The pitch multiplier now, f / frequency (the modes ramp to it over a block) */
  float getPitchRatio() const { return applied; }
  void setBend(float b){ bend = max(b, 0.0f); }
  void setSweep(float tau){
    sweep = tau;
    bendFactor = tau > 0 ? expf(-1 / (tau * sr)) : 0.0f;
    bendLength = 0;
  }
  void trigger(float velocity = 1){
    pending += velocity;
  }
  void process(float* out, size_t len){
    for(size_t pos = 0; pos < len; pos += maxBlock){
      size_t n = min(maxBlock, len - pos);
      float u = 0;
      if(pending > 0){
        u = pending;
        bendEnv.trigger(bend * pending);
        pending = 0;
      }
      // the multiplier at the block's end, which the modes ramp to: the
      // bend's factor for n samples, kept for the next block of n
      if(n != bendLength){
        bendLength = n;
        bendEnv.setFactor(powf(bendFactor, (float)n));
      }
      bendEnv.next();
      bendEnv.settle(1e-5f);
      float m = 1 + bendEnv.getLevel();
      const bool full = changed, bent = m != applied;
      if(full)
        design();
      applied = m;
      if(silent && u == 0){
        // nothing rings: the coefficients go straight to their targets
        if(full || bent)
          snap();
        memset(out + pos, 0, n * sizeof(float));
        continue;
      }
      render(u, full, bent, out + pos, n);
    }
  }
  void process(FloatArray out){
    process(out.getData(), out.getSize());
  }
  void reset(){
    bendEnv.clear();
    applied = 1;
    design();
    snap();
    for(size_t k = 0; k < modes; ++k)
      mode[k].x = mode[k].y = 0;
    silent = true;
    pending = 0;
  }
  static Tom* create(float sr, size_t modes = 6, size_t maxBlock = 128){
    return new Tom(sr, maxBlock, clamp(modes, (size_t)1, MAX_MODES));
  }
  static void destroy(Tom* obj){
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
    DrumDecay a = amp, pe = punchEnv;
    float ph = phase, fr = frequency;
    int gl = glideLeft;
    for(size_t i = 0; i < len; ++i){
      if(gl > 0){
        fr = --gl ? fr * glideFactor : target;
      }
      float f = fr * (1 + pe.next());
      float s = DrumMath::sine(ph) * a.next();
      ph += f * is;
      if(ph >= 1)
        ph -= 1;
      out[i] = s;
    }
    amp = a; punchEnv = pe;
    phase = ph; frequency = fr;
    glideLeft = gl;
    DrumMath::drive(out, len, drive, norm);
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
