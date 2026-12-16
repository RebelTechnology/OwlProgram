#ifndef __StepLfo_h__
#define __StepLfo_h__

#include <stdint.h>
#include "basicmaths.h"
#include "FloatArray.h"
#include "SignalGenerator.h"

/**
 * A tempo-synced step LFO: a stepper (one level per step) and a performer
 * (one curve per step, scaled by the step's level) in one, with glide into
 * each step, a loop range, and a phase reset on a gate.
 *
 * Each step lasts setSync(num, den) of a whole note: 1/16 is a sixteenth,
 * 3/16 three of them. The steps run on a clock of pulses: the internal
 * clock at setTempo() (24 pulses per quarter note, generated between
 * samples), or an external one, tick() once per pulse at
 * setClockPpqn() pulses per quarter note (24 for MIDI clock; midi() takes
 * the real-time bytes). Between external pulses the position moves on at
 * the mean spacing of the last PERIODS pulses, never past the next pulse
 * it hasn't had; at each pulse it is set from the count of pulses, so it
 * keeps to the clock without drift, however long it runs. An external
 * clock that stops for longer than setClockTimeout() hands back to the
 * internal clock, at the tempo it had.
 *
 * Glide: a step whose glide is on starts from where the output was and
 * reaches its own curve over getGlide() of the step, with a smoothstep, so
 * the output has no discontinuity at its start; off, the output jumps to
 * the step. The level and curve of the sounding step take effect at once.
 *
 * The output is level * curve(phase) * amplitude, -1 to 1 at amplitude 1.
 * generate() allocates nothing and uses single precision only.
 */
class StepLfo : public SignalGenerator {
public:
  static constexpr int MAX_STEPS = 16;
  /** The internal clock's pulses per quarter note */
  static constexpr int PPQN = 24;
  /** External pulse intervals averaged for the position between pulses */
  static constexpr int PERIODS = 24;
  /** The largest numerator and denominator of a step length */
  static constexpr int MAX_RATIO = 64;
  static constexpr float MIN_BPM = 1;
  static constexpr float MAX_BPM = 1000;
  /** How far between external pulses the position may run */
  static constexpr float FRAC_MAX = 0.999f;

  /** Step curves over the step's phase x, 0 to 1 */
  enum Curve {
    HOLD,      // 1: a stepper step
    RAMP_UP,   // -1 to 1
    RAMP_DOWN, // 1 to -1
    TRIANGLE,  // -1, 1 at x = 0.5, -1
    SINE,      // -cos(2 pi x): the triangle's phase, smooth
    SQUARE,    // 1, then -1 from x = 0.5
    EXP_UP,    // 2 x^3 - 1: slow, then fast
    EXP_DOWN,  // 2 (1 - x)^3 - 1: fast, then slow
    LOG_UP,    // 1 - 2 (1 - x)^3: fast, then slow
    LOG_DOWN,  // 1 - 2 x^3: slow, then fast
    S_UP,      // smoothstep, -1 to 1
    S_DOWN,    // smoothstep, 1 to -1
    CURVE_COUNT
  };

private:
  float sr;
  float bpm;
  float spp, invSpp;        // internal clock: samples per pulse
  float toPulse;            // samples to the internal clock's next pulse
  bool external;            // following tick()
  bool running;             // the external transport (Stop holds the position)
  bool armed;               // after a MIDI Start: the next pulse is the downbeat
  int ppqn;                 // external pulses per quarter note
  uint32_t sinceTick;       // samples since the last external pulse
  uint32_t timeout;         // samples without a pulse before the internal clock takes over
  uint32_t intervals[PERIODS];
  uint32_t intervalSum;
  int intervalCount, intervalIndex;
  float period, invPeriod;  // samples per external pulse, the mean of intervals
  int num, den;
  float len, invLen;        // a step, in 1/den pulses of the clock followed
  float rem;                // position in the step at the last pulse, 1/den pulses
  float frac;               // position since the last pulse, in pulses
  int crossed;              // steps begun between the last pulse and the next
  float phase;
  int step, first, last;
  bool stepped;             // a step began: set its glide
  float levels[MAX_STEPS];
  uint8_t curves[MAX_STEPS];
  bool glides[MAX_STEPS];
  float glide, invGlide;
  float amplitude;
  float offset;             // the glide's starting offset from the step's curve
  float out;                // the last output, before amplitude
  bool retrigger, gateOn;

  void setLength(){
    len = (float)(num * 4 * (external ? ppqn : PPQN));
    invLen = 1.0f / len;
  }
  void setPeriod(float p){
    period = max(p, 1.0f);
    invPeriod = 1.0f / period;
  }
  void advance(){
    step = (step >= last || step < first) ? first : step + 1;
    stepped = true;
  }
  void pulse(){
    rem += den;
    while(rem >= len){
      rem -= len;
      if(crossed > 0)
        --crossed;
      else
        advance();
    }
    crossed = 0;
    frac = 0;
  }
  // carry the phase over to the other clock
  void follow(bool ext){
    float x = phase;
    external = ext;
    setLength();
    rem = x * len;
    frac = 0;
    crossed = 0;
    toPulse = spp;
  }
  void clearIntervals(){
    intervalSum = 0;
    intervalCount = 0;
    intervalIndex = 0;
  }
  void addInterval(uint32_t n){
    if(intervalCount == PERIODS)
      intervalSum -= intervals[intervalIndex];
    else
      ++intervalCount;
    intervals[intervalIndex] = n;
    intervalSum += n;
    intervalIndex = (intervalIndex + 1) % PERIODS;
    setPeriod((float)intervalSum / intervalCount);
  }
  void clockSample(){
    if(external){
      if(sinceTick < timeout){
        if(running && !armed)
          frac = externalFrac();
        ++sinceTick;
        return;
      }
      // the clock went away: carry on at its tempo
      setTempo(60.0f * sr / (period * ppqn));
      follow(false);
    }
    // the sample at toPulse before the next pulse
    if(toPulse <= 0){
      toPulse += spp;
      pulse();
    }
    frac = 1.0f - toPulse * invSpp;
    toPulse -= 1.0f;
  }
  // the next sample's position past the last external pulse
  float externalFrac() const {
    return min(sinceTick * invPeriod, FRAC_MAX);
  }

public:
  StepLfo(float sr = 48000)
    : sr(sr), bpm(120), spp(0), external(false), running(true), armed(false), ppqn(PPQN),
      sinceTick(0), num(1), den(16), rem(0), frac(0), crossed(0), phase(0),
      step(0), first(0), last(MAX_STEPS - 1), stepped(true), glide(0), invGlide(0),
      amplitude(1), offset(0), out(0), retrigger(true), gateOn(false) {
    for(int i = 0; i < MAX_STEPS; ++i){
      levels[i] = 0;
      curves[i] = HOLD;
      glides[i] = true;
    }
    clearIntervals();
    setClockTimeout(1);
    setTempo(bpm);
    setPeriod(spp);
    setLength();
    toPulse = spp;
  }
  static StepLfo* create(float sr){
    return new StepLfo(sr);
  }
  static void destroy(StepLfo* lfo){
    delete lfo;
  }
  void setSampleRate(float value){
    float seconds = timeout / sr;
    float ratio = value / sr;
    sr = value;
    setTempo(bpm);
    setPeriod(period * ratio);
    sinceTick = (uint32_t)(sinceTick * ratio);
    setClockTimeout(seconds);
  }
  float getSampleRate() const {
    return sr;
  }

  /** The internal clock's tempo, MIN_BPM to MAX_BPM */
  void setTempo(float value){
    bpm = clamp(value, MIN_BPM, MAX_BPM);
    float s = sr * 60 / (bpm * PPQN);
    // keep the position in the pulse
    if(!external && spp > 0)
      toPulse *= s / spp;
    spp = s;
    invSpp = 1.0f / spp;
  }
  /** The tempo followed: the internal clock's, or the external clock's */
  float getTempo() const {
    return external ? 60.0f * sr / (period * ppqn) : bpm;
  }
  /** A step lasts num / den of a whole note, each 1 to MAX_RATIO */
  void setSync(int n, int d){
    n = clamp(n, 1, MAX_RATIO);
    d = clamp(d, 1, MAX_RATIO);
    if(n == num && d == den)
      return;
    float x = phase;
    num = n;
    den = d;
    setLength();
    rem = x * len - frac * den;
    crossed = 0;
  }
  int getSyncNumerator() const {
    return num;
  }
  int getSyncDenominator() const {
    return den;
  }
  /** Samples per step at the tempo followed */
  float getStepSamples() const {
    float pulses = (float)(num * 4 * (external ? ppqn : PPQN)) / den;
    return pulses * (external ? period : spp);
  }
  /** External pulses per quarter note: 24 for MIDI clock, 1 to 96 */
  void setClockPpqn(int value){
    value = clamp(value, 1, 96);
    if(value == ppqn)
      return;
    ppqn = value;
    clearIntervals();
    if(external)
      follow(true);
  }
  int getClockPpqn() const {
    return ppqn;
  }
  /** Seconds without an external pulse before the internal clock takes over */
  void setClockTimeout(float seconds){
    timeout = (uint32_t)(max(seconds, 0.01f) * sr);
  }
  bool isExternal() const {
    return external;
  }

  /**
   * One pulse of an external clock, at the start of the next sample
   * generated. The first after the internal clock ran starts following it.
   */
  void tick(){
    if(!external){
      // this pulse is the position now
      setPeriod(spp * PPQN / ppqn);
      clearIntervals();
      follow(true);
      sinceTick = 0;
      armed = false;
      return;
    }
    if(armed){
      // the downbeat: the position stays at the first step's start, and the
      // wait for it since Start is not a clock interval
      armed = false;
    }else{
      if(sinceTick > 0)
        addInterval(sinceTick);
      if(running)
        pulse();
    }
    sinceTick = 0;
  }
  /**
   * A MIDI real-time byte: clock (tick()), Start (the first step, from the
   * next clock), Continue, or Stop (hold the position). Others are ignored.
   */
  void midi(uint8_t status){
    switch(status){
    case 0xf8:
      tick();
      break;
    case 0xfa:
      if(!external){
        setPeriod(spp * PPQN / ppqn);
        clearIntervals();
        follow(true);
      }
      sinceTick = 0;
      running = true;
      armed = true;
      step = first;
      rem = 0;
      frac = 0;
      crossed = 0;
      phase = 0;
      stepped = true;
      break;
    case 0xfb:
      running = true;
      break;
    case 0xfc:
      running = false;
      break;
    }
  }
  bool isRunning() const {
    return !external || running;
  }

  /** Restart at the first step of the loop, now */
  void reset(){
    step = first;
    crossed = 0;
    armed = false;
    if(external){
      // the next sample is the step's start
      frac = running ? externalFrac() : frac;
      rem = -frac * den;
    }else{
      rem = 0;
      frac = 0;
      toPulse = spp;
    }
    phase = 0;
    stepped = true;
  }
  /** A gate: its rising edge resets the phase, when retrigger is on */
  void gate(bool on){
    if(on && !gateOn && retrigger)
      reset();
    gateOn = on;
  }
  void setRetrigger(bool on){
    retrigger = on;
  }
  bool getRetrigger() const {
    return retrigger;
  }

  /** The loop: steps from to to inclusive, within 0 to MAX_STEPS - 1 */
  void setLoop(int from, int to){
    first = clamp(from, 0, MAX_STEPS - 1);
    last = clamp(to, first, MAX_STEPS - 1);
  }
  int getLoopStart() const {
    return first;
  }
  int getLoopEnd() const {
    return last;
  }
  /** The loop's first n steps, from step 0 */
  void setSteps(int n){
    setLoop(0, n - 1);
  }
  void setStep(int i, float level, Curve curve = HOLD){
    setStepLevel(i, level);
    setStepCurve(i, curve);
  }
  /** A step's level, -1 to 1 */
  void setStepLevel(int i, float level){
    if(i >= 0 && i < MAX_STEPS)
      levels[i] = clamp(level, -1.0f, 1.0f);
  }
  float getStepLevel(int i) const {
    return (i >= 0 && i < MAX_STEPS) ? levels[i] : 0;
  }
  void setStepCurve(int i, Curve curve){
    if(i >= 0 && i < MAX_STEPS && (unsigned)curve < CURVE_COUNT)
      curves[i] = curve;
  }
  Curve getStepCurve(int i) const {
    return (i >= 0 && i < MAX_STEPS) ? (Curve)curves[i] : HOLD;
  }
  /** Whether a step glides in (all do by default, once getGlide() > 0) */
  void setStepGlide(int i, bool on){
    if(i >= 0 && i < MAX_STEPS)
      glides[i] = on;
  }
  bool getStepGlide(int i) const {
    return i >= 0 && i < MAX_STEPS && glides[i];
  }
  /** The glide into a step, as a fraction of the step, 0 (off) to 1 */
  void setGlide(float fraction){
    glide = clamp(fraction, 0.0f, 1.0f);
    invGlide = glide > 0 ? 1.0f / glide : 0;
  }
  float getGlide() const {
    return glide;
  }
  void setAmplitude(float value){
    amplitude = value;
  }
  float getAmplitude() const {
    return amplitude;
  }
  /** The sounding step */
  int getStep() const {
    return step;
  }
  /** The phase in the sounding step, 0 to 1 */
  float getPhase() const {
    return phase;
  }

  /** A curve at phase x, 0 to 1 */
  static float curve(Curve c, float x){
    switch(c){
    case HOLD:
      return 1;
    case RAMP_UP:
      return 2 * x - 1;
    case RAMP_DOWN:
      return 1 - 2 * x;
    case TRIANGLE:
      return x < 0.5f ? 4 * x - 1 : 3 - 4 * x;
    case SINE: {
      // sin(2 pi (x - 1/4)), folded to +-pi/2; to 9th order, within 4e-6
      float t = x - 0.25f;
      if(t > 0.25f)
        t = 0.5f - t;
      float z = 2 * (float)M_PI * t;
      float z2 = z * z;
      return z * (1 + z2 * (-1.0f / 6 + z2 * (1.0f / 120 + z2 * (-1.0f / 5040 + z2 * (1.0f / 362880)))));
    }
    case SQUARE:
      return x < 0.5f ? 1 : -1;
    case EXP_UP:
      return 2 * x * x * x - 1;
    case EXP_DOWN: {
      float y = 1 - x;
      return 2 * y * y * y - 1;
    }
    case LOG_UP: {
      float y = 1 - x;
      return 1 - 2 * y * y * y;
    }
    case LOG_DOWN:
      return 1 - 2 * x * x * x;
    case S_UP:
      return 2 * x * x * (3 - 2 * x) - 1;
    case S_DOWN:
      return 1 - 2 * x * x * (3 - 2 * x);
    default:
      return 0;
    }
  }

  float generate(){
    clockSample();
    float x = (rem + frac * den - crossed * len) * invLen;
    while(x >= 1){
      ++crossed;
      advance();
      x -= 1;
    }
    phase = x < 0 ? 0 : x;
    Curve c = (Curve)curves[step];
    float y = levels[step] * curve(c, phase);
    if(stepped){
      offset = (glide > 0 && glides[step]) ? out - levels[step] * curve(c, 0) : 0;
      stepped = false;
    }
    if(offset != 0){
      float t = phase * invGlide;
      if(t >= 1)
        offset = 0;
      else
        y += offset * (1 - t * t * (3 - 2 * t));
    }
    out = y;
    return y * amplitude;
  }
  void generate(FloatArray output){
    float* dst = output.getData();
    for(size_t i = 0; i < output.getSize(); ++i)
      dst[i] = generate();
  }
};

#endif // __StepLfo_h__
