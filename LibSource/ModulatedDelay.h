#ifndef __ModulatedDelay_h__
#define __ModulatedDelay_h__

#include <stdint.h>
#include "basicmaths.h"
#include "DelayLine.h"
#include "RandomLFO.h"

/** The shape of a ModulatedDelay's LFO */
enum ModulationShape {
  MOD_SINE,     ///< sin(2 pi phase)
  MOD_TRIANGLE, ///< rises from 0 at phase 0, as the sine
  MOD_RANDOM    ///< RandomLFO wander: smoothed random knots at the rate
};

/**
 * A delay line whose read delay is a centre (the target) plus an LFO, moved
 * through a rate limit.
 *
 * The read delay d follows centre + depth * lfo, but changes by at most
 * the rate limit r samples per sample. A read that moves by dd/dn samples
 * per sample shifts the pitch by the ratio 1 - dd/dn, so the limit bounds
 * the pitch deviation to |1200 log2(1 - r)| cents (centsForRate()); a
 * lengthening delay lowers the pitch. A sine LFO's peak slope is
 * 2 pi depth rate / fs: below the limit the LFO passes unchanged, above it
 * the slopes are clipped and the excursion shrinks. A centre change glides
 * at the limit, so a jump of D samples takes D / r samples.
 *
 * Control runs at most CONTROL samples apart: each control point advances
 * the LFO and the limiter, and the read delay ramps linearly between
 * points (a DelayLine ramped block read). The pitch is therefore constant
 * within a control period; the limit holds for every sample.
 *
 * Stride moves (setStride()) are the option for fast centre changes: a
 * gliding read sweeps the pitch of every frequency by the ratio
 * 1 - D/T for a jump of D samples in T samples. A stride move instead reads
 * static taps spaced D/K apart (K = ceil(D/stride)), from one spacing
 * before the old delay to one past the new, and moves through them in T
 * samples with Catmull-Rom weights across four neighbouring taps
 * (Signalsmith's stride-interpolated delay). K = 1 (a stride of D or more)
 * is close to a crossfade of the old and new delays: little pitch change,
 * but a comb while it lasts. A stride of 1 sample is a glide. In between,
 * components with a period well above the stride still glide, and those
 * near or below it keep their pitch with a shallow comb. For a 500-sample
 * jump in 50 ms (Hermite): gliding gives 369 cents (per 43 ms frame) at 1
 * and 6 kHz; one stride 14 and 8 cents with envelope dips of 9 and 22 dB;
 * stride 16 gives 322 cents and a 3 dB dip at 1 kHz, 9 cents and 0.1 dB at
 * 6 kHz. The outer taps of a move near zero delay are clamped to min_delay.
 * Changes smaller than one stride, and every change while stride is 0, glide. A
 * change during a move is queued and starts when the move ends. The taps
 * follow the LFO and the limiter as the plain read does. With THIRAN_INTERPOLATION
 * the four tap reads share four heads, so each new tap rings for a few
 * samples; use it for static or slow delays.
 *
 * Delays are counted as DelayLine's: in process(), a delay of 0 copies the
 * input to the output. read() before write() of the same block (feedback
 * loops) needs delays of at least len + DelayLine<im>::min_delay; shorter
 * delays read as that. Delays above getMaxDelay() are clamped.
 *
 * Memory: create() allocates the line and nothing else; nothing is
 * allocated while processing.
 */
template<InterpolationMethod im = HERMITE_INTERPOLATION>
class ModulatedDelay {
private:
  static constexpr float LN2 = 0.693147181f;
  static constexpr float TWO_PI = 6.283185307f;

public:
  /** Most samples between two control points */
  static constexpr size_t CONTROL = 32;

  /** The pitch deviation, in cents, of a read moving r samples per sample */
  static float centsForRate(float r){
    return -1200.0f * logf(1.0f - r) * (1.0f / LN2);
  }

  /** The rate limit, in samples per sample, that bounds the pitch to cents */
  static float rateForCents(float cents){
    return 1.0f - expf(-cents * (LN2 / 1200.0f));
  }

private:
  DelayLine<im>* line;
  float sr;
  ModulationShape shape;
  float rate;
  float phase;
  float phaseOffset; // the phase reset() restarts from
  RandomLFO random;
  size_t randomPeriod;
  float lfoValue;
  float depth;
  float maxStep;
  DelayTime centre;   // the centre the read follows (during a move, the old one)
  DelayTime current;  // the limited read delay (during a move, the old one's track)
  DelayTime pending;  // the centre setDelay() asked for last
  // stride moves
  float stride;
  float strideSamples;
  bool moving;
  int taps;
  float tapStep;
  float position;
  float positionStep;
  DelayLineHead heads[4];

  static DelayTime offset(DelayTime d, float samples){
    return DelayTime(d.samples, d.fraction + samples);
  }

  static DelayTime offset(DelayTime d, int32_t samples){
    return DelayTime(d.samples + samples, d.fraction);
  }

  float lfo() const {
    switch(shape){
    case MOD_SINE:
      return sinf(TWO_PI * phase);
    case MOD_TRIANGLE:
      return phase < 0.25f ? 4 * phase : phase < 0.75f ? 2 - 4 * phase : 4 * phase - 4;
    default:
      return lfoValue;
    }
  }

  /** Advance the LFO and the limiter by n samples: the read delay after them */
  DelayTime control(size_t n){
    if(shape == MOD_RANDOM){
      if(n != randomPeriod){
        // one RandomLFO sample per control point: run it at the control rate
        random.setSampleRate(sr / n);
        randomPeriod = n;
      }
      random.generate();
      lfoValue = random.getSample();
    }else{
      phase += rate * n / sr;
      phase -= floorf(phase);
    }
    float limit = maxStep * n;
    float step = offset(centre, depth * lfo()).difference(current);
    step = max(-limit, min(limit, step));
    return offset(current, step);
  }

  void startMove(){
    float distance = pending.difference(centre);
    if(stride > 0 && fabsf(distance) >= stride){
      taps = (int)ceilf(fabsf(distance) / stride);
      tapStep = distance / taps;
      position = 0;
      positionStep = taps / strideSamples;
      for(int j = 0; j < 4; ++j)
        heads[j].reset();
      moving = true;
    }else{
      centre = pending;
    }
  }

  void finishMove(){
    // the read is on the last tap: centre and track jump by the distance
    float distance = taps * tapStep;
    current = offset(current, distance);
    moving = false;
    centre = offset(centre, distance);
    if(pending.difference(centre) != 0)
      startMove();
  }

  /**
   * out[i], i < n, of a chunk whose read delay ramps from begin to end;
   * newest is the delay, from the newest sample written, of the chunk's
   * first output's input (n - 1 after write(), n - 1 + pending samples
   * before it).
   */
  void readStride(float* out, size_t n, DelayTime begin, DelayTime end, int32_t newest){
    float slope = end.difference(begin) / n;
    for(size_t i = 0; i < n; ++i){
      float p = min(position, (float)taps);
      int k = (int)p;
      float t = p - k;
      if(k == taps){ // on the last tap
        k--;
        t = 1;
      }
      float t2 = t * t, t3 = t2 * t;
      float w[4] = {
        0.5f * (-t3 + 2 * t2 - t),
        0.5f * (3 * t3 - 5 * t2 + 2),
        0.5f * (-3 * t3 + 4 * t2 + t),
        0.5f * (t3 - t2)
      };
      DelayTime d = offset(begin, slope * i);
      d = offset(d, (int32_t)(newest - (int32_t)i));
      float y = 0;
      for(int j = 0; j < 4; ++j){
        int tap = k - 1 + j;
        y += w[j] * line->read(offset(d, tap * tapStep), heads[tap & 3]);
      }
      out[i] = y;
      position += positionStep;
    }
  }

  /** Read n outputs; shift is how far the chunk's first output lies after the newest sample */
  void readChunk(float* out, size_t n, int32_t shift){
    DelayTime begin = current;
    DelayTime end = control(n);
    if(moving){
      readStride(out, n, begin, end, (int32_t)n - 1 - shift);
    }else{
      line->read(out, n, offset(begin, -shift), offset(end, -shift));
    }
    current = end;
    if(moving && position >= taps)
      finishMove();
  }

public:
  ModulatedDelay(DelayLine<im>* line, float sr, uint32_t seed = 0)
    : line(line), sr(sr), shape(MOD_SINE), rate(0), phase(0), phaseOffset(0), random(sr, seed),
      randomPeriod(1), lfoValue(0), depth(0), maxStep(rateForCents(100)),
      stride(0), strideSamples(1), moving(false), taps(1), tapStep(0),
      position(0), positionStep(0) {
    random.setFrequency(0);
  }

  DelayLine<im>* getDelayLine(){
    return line;
  }

  float getSampleRate() const {
    return sr;
  }

  /** The longest read delay, LFO excursion included, that is not clamped */
  float getMaxDelay() const {
    return line->getMaxDelay(CONTROL);
  }

  /** The LFO's rate in Hz (for MOD_RANDOM, the knot rate) */
  void setRate(float hz){
    rate = hz;
    random.setFrequency(hz);
  }

  float getRate() const {
    return rate;
  }

  /** The LFO's peak excursion in samples, either side of the centre */
  void setDepth(float samples){
    depth = samples;
  }

  float getDepth() const {
    return depth;
  }

  void setShape(ModulationShape value){
    shape = value;
  }

  ModulationShape getShape() const {
    return shape;
  }

  /**
   * The sine or triangle LFO's phase, in cycles: offsets between voices.
   * reset() and clear() restart the LFO from it.
   */
  void setPhase(float cycles){
    phase = phaseOffset = cycles - floorf(cycles);
  }

  /** Restart the random LFO's sequence from this seed */
  void setSeed(uint32_t seed){
    random.setSeed(seed);
  }

  /** The rate limit, samples per sample, in [0, 0.5] */
  void setRateLimit(float samplesPerSample){
    maxStep = max(0.0f, min(samplesPerSample, 0.5f));
  }

  float getRateLimit() const {
    return maxStep;
  }

  /** The rate limit as the largest pitch deviation, in cents (at most 1200) */
  void setMaxCents(float cents){
    setRateLimit(rateForCents(cents));
  }

  float getMaxCents() const {
    return centsForRate(maxStep);
  }

  /**
   * Centre changes of at least `samples` move by stride in `seconds`;
   * smaller ones, and all changes when samples is 0, glide.
   */
  void setStride(float samples, float seconds){
    stride = max(samples, 0.0f);
    strideSamples = max(seconds * sr, 1.0f);
  }

  float getStride() const {
    return stride;
  }

  /** The centre (target) delay in samples */
  void setDelay(DelayTime delay){
    pending = delay;
    if(!moving)
      startMove();
  }

  /** The centre setDelay() asked for last */
  DelayTime getTarget() const {
    return pending;
  }

  /** The read delay at the end of the last block (during a stride move, the old delay's) */
  DelayTime getDelay() const {
    return current;
  }

  bool isMoving() const {
    return moving;
  }

  /** Jump to delay with no glide or move, and restart the LFO from setPhase()'s phase */
  void reset(DelayTime delay){
    centre = current = pending = delay;
    moving = false;
    phase = phaseOffset;
  }

  /** Clear the line and jump to delay */
  void clear(DelayTime delay = DelayTime()){
    line->clear();
    reset(delay);
  }

  /** Write in, then read out: in and out may be the same */
  void process(const float* in, float* out, size_t len){
    while(len){
      size_t n = min(len, CONTROL);
      line->write(in, n);
      readChunk(out, n, 0);
      in += n;
      out += n;
      len -= n;
    }
  }

  /** Read the next len outputs before write() of the same len inputs */
  void read(float* out, size_t len){
    int32_t ahead = 0;
    while(len){
      size_t n = min(len, CONTROL);
      readChunk(out, n, ahead + (int32_t)n);
      ahead += n;
      out += n;
      len -= n;
    }
  }

  void write(const float* in, size_t len){
    line->write(in, len);
  }

  /** A line long enough for maxDelay samples with the default block */
  static ModulatedDelay<im>* create(size_t maxDelay, float sr, uint32_t seed = 0){
    return new ModulatedDelay<im>(DelayLine<im>::create(maxDelay + CONTROL + 3), sr, seed);
  }

  static void destroy(ModulatedDelay<im>* obj){
    DelayLine<im>::destroy(obj->line);
    delete obj;
  }
};

#endif // __ModulatedDelay_h__
