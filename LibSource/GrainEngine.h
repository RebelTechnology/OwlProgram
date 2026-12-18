#ifndef __GrainEngine_h__
#define __GrainEngine_h__

#include <stdint.h>
#include <string.h>
#include "basicmaths.h"
#include "FloatArray.h"
#include "RandomLFO.h"

/**
 * A granular engine: a pool of up to MAX_GRAINS grains reading one mono
 * buffer, which holds a recording of the live input, a loaded sample or a
 * wavetable (Roads, Microsound; Truax's real-time granulation). The design
 * follows the grain engine of Mutable Instruments' Clouds (MIT; this is a
 * new implementation, no code copied): a fixed pool, a window from a
 * table, interpolated reads behind a recording head, and per-grain random
 * scatter of the grain parameters.
 *
 * Scheduling: grains start at a mean rate of setDensity() grains per
 * second. The interval to the next onset is T ((1 - j) + j E), T = 1 /
 * density, j = setJitter() and E an exponential variate of mean 1: jitter
 * 0 is periodic, 1 a Poisson process, and the intervals' coefficient of
 * variation is j. A grain that finds every voice busy is dropped (and
 * counted), not stolen. trigger() starts one at the next block. Onsets
 * keep their fraction of a sample: a grain due between two samples sounds
 * from the later one, its window and its read position advanced by the
 * time since the onset (the read position by that time x (ratio - v), v 1
 * recording, 0 frozen, so a grain at ratio 1 behind a moving head stays an
 * exact delay), so periodic grains at any interval, whole or not, stay in
 * phase with each other. The schedule is the same whatever the block size.
 *
 * Each grain draws, at its onset, from the engine's own seeded random
 * source (setSeed(): the same seed and settings give the same output):
 *
 *   length     duration (1 + s u), s = setDurationScatter() in [0, 0.95]
 *   ratio      pitch 2^(p u / 12), p = setPitchScatter() in semitones;
 *              negative (reversed) with probability setReverse()
 *   start      position + q u, q = setPositionScatter(): a fraction of the
 *              buffer behind the write head (0 the newest audio, 1 the
 *              oldest; a loaded sample ends at 0 and starts at 1)
 *   pan        equal-power, at pi/4 (1 + w u), w = setSpread()
 *
 * with u uniform in [-1, 1), a new draw for each. The start is clamped so
 * that a grain's reads never cross the write head nor the oldest sample
 * over its whole length: with the head moving at v (1 recording, 0
 * frozen), a grain at ratio r starting d samples behind it is d + (v - r) t
 * behind after t samples, kept in the buffer; a grain longer than the
 * buffer allows at its ratio is shortened.
 *
 * Window: a Tukey window, flat in the middle, its cosine-squared flanks
 * alpha / 2 of the grain each, alpha = 1 - 0.95 setWindowShape(): shape 0
 * is a Hann window. Grains overlapping by 1 - alpha / 2 of their length sum
 * to a constant (Hann at half its length). Read from a 256-point table of
 * cos^2 over the flank, linearly interpolated. A grain's gain is
 * 1 / sqrt(max(1, density x duration)), the mean number of grains
 * sounding, so a cloud of uncorrelated grains keeps its level as the
 * density rises.
 *
 * Reads: four-point cubic Hermite (Catmull-Rom), the position an integer
 * index and a 32-bit fraction, so a grain's pitch ratio is exact to 2^-32
 * sample per sample however long the buffer.
 *
 * Use: process(input, ...) records the input when recording is on and
 * renders the grains; call it every block while recording. generate()
 * renders without recording; load() writes samples at the write head as
 * recording does, to load a sample or wavetable before playing it. The
 * output is overwritten (mono: each grain at its gain; stereo: at its pan).
 *
 * Memory: create() takes one buffer of length + 3 floats and clears it;
 * nothing is allocated while processing. `new` takes from the patch heap
 * segments in order (CCM/ITCM, PATCHRAM, AXI SRAM on OWL3, then SDRAM),
 * so create the engine before larger buffers to keep its random reads in
 * internal RAM (OWL3: up to about 2.5 s at 48 kHz in AXI SRAM).
 *
 * Cost: about 20 cycles per grain per sample on the host (see
 * Tools/bench/GrainEngineBench.cpp), plus a few hundred per onset (an
 * exp2f, a logf, a sinf and a cosf).
 */
class GrainEngine {
public:
  static constexpr size_t MAX_GRAINS = 64;
  static constexpr size_t WINDOW_SIZE = 256;
  /** The largest block process() records in one call; longer ones are split */
  static constexpr size_t MAX_BLOCK = 512;
  static constexpr uint32_t MIN_LENGTH = 16;
  static constexpr uint32_t MAX_LENGTH = 1u << 24;
  static constexpr float MAX_DURATION_SCATTER = 0.95f;
  static constexpr float MAX_PITCH = 16.0f;

  /** The parameters drawn for the most recent grain */
  struct GrainEvent {
    uint32_t onset;  // the grain's first sample, samples since reset()
    float fraction;  // the onset fell this much of a sample before it, in [0, 1]
    uint32_t length; // samples
    float ratio;     // read rate, negative reversed
    uint32_t delay;  // start, samples behind the write head
    float left, right; // gains
  };

private:
  struct Grain {
    int32_t index;
    uint32_t frac;
    int32_t stepInt;
    uint32_t stepFrac;
    uint32_t k, n;
    float invN, phase; // the window at k: (k + phase) / n
    float windowScale, windowOffset;
    float gainL, gainR, gain;
    uint32_t start;
  };

  float* storage;
  float* data;
  int32_t length;
  int32_t writeIndex;
  bool recording;
  float sr;
  RandomSource rng;
  uint32_t seed;
  float window[WINDOW_SIZE + 2];
  Grain grains[MAX_GRAINS];
  uint8_t active[MAX_GRAINS];
  uint8_t idle[MAX_GRAINS];
  size_t poolSize, activeCount, idleCount;
  float density, jitter, duration, durationScatter;
  float pitch, pitchScatter, reverse;
  float position, positionScatter, windowShape, spread;
  // the next onset, from the current block's start: whole samples and a
  // fraction, so a block's length comes off exactly and the onsets fall on
  // the same samples whatever the block size
  int32_t onsetWhole;
  float onsetFrac;
  size_t pendingTriggers;
  uint32_t clock, started, dropped;
  GrainEvent last;

  GrainEngine(float sr, size_t len, size_t grains, uint32_t seed)
    : length((int32_t)len), writeIndex(0), recording(true), sr(sr), rng(seed), seed(seed),
      poolSize(min(max(grains, (size_t)1), MAX_GRAINS)),
      density(0), jitter(0), duration(0.05f), durationScatter(0),
      pitch(1), pitchScatter(0), reverse(0),
      position(0), positionScatter(0), windowShape(0), spread(0) {
    storage = new float[len + 3];
    data = storage + 1;
    memset(storage, 0, (len + 3) * sizeof(float));
    for(size_t i = 0; i <= WINDOW_SIZE; ++i){
      float c = cosf(float(M_PI) * 0.5f * i / WINDOW_SIZE);
      window[i] = c * c;
    }
    window[WINDOW_SIZE] = 0;
    window[WINDOW_SIZE + 1] = 0;
    memset(&last, 0, sizeof(last));
    reset();
  }
  ~GrainEngine(){
    delete[] storage;
  }

  void updateGuards(){
    data[-1] = data[length - 1];
    data[length] = data[0];
    data[length + 1] = data[1 % length];
  }

  float nextInterval(){
    float e = -logf(1.0f - rng.nextFloat());
    return sr / density * ((1.0f - jitter) + jitter * e);
  }

  // offset: the grain's first sample in the block; early: how long before
  // it the onset fell, in samples
  void spawn(uint32_t offset, float early, int32_t head, bool moving){
    float uDur = rng.nextBipolar();
    float uPitch = rng.nextBipolar();
    float uRev = rng.nextFloat();
    float uPos = rng.nextBipolar();
    float uPan = rng.nextBipolar();
    if(idleCount == 0){
      ++dropped;
      return;
    }
    float r = pitch * exp2f(pitchScatter * uPitch * (1.0f / 12.0f));
    if(uRev < reverse)
      r = -r;
    float len = duration * sr * (1.0f + durationScatter * uDur);
    float v = moving ? 1.0f : 0.0f;
    float lo = 4.0f, hi = (float)(length - 4) - (moving ? (float)MAX_BLOCK : 0.0f);
    float drift = v - r;
    float room = hi - lo;
    if(room < 1.0f)
      room = 1.0f;
    if(fabsf(drift) * len > room)
      len = room / fabsf(drift);
    uint32_t n = (uint32_t)clamp(len + 0.5f, (float)MIN_LENGTH, (float)MAX_LENGTH);
    float delta = drift * n;
    float dmin = lo - min(0.0f, delta);
    float dmax = hi - max(0.0f, delta);
    float d = lo + clamp(position + positionScatter * uPos, 0.0f, 1.0f) * room;
    d = clamp(d, dmin, max(dmin, dmax));
    int32_t delay = (int32_t)d;
    // a moving head is at head + offset at the first sample; a frozen one
    // stays put. The read position there: early samples into the grain,
    // relative to the head
    float lead = -early * drift;
    float leadWhole = floorf(lead);
    uint32_t leadFrac = (uint32_t)min((lead - leadWhole) * 4294967296.0f, 4294967040.0f);
    int32_t index = head + (moving ? (int32_t)offset : 0) - delay + (int32_t)leadWhole;
    while(index < 0)
      index += length;
    while(index >= length)
      index -= length;

    Grain& g = grains[idle[--idleCount]];
    active[activeCount++] = (uint8_t)(&g - grains);
    float ri = floorf(r);
    g.index = index;
    g.frac = leadFrac;
    g.stepInt = (int32_t)ri;
    g.stepFrac = (uint32_t)((r - ri) * 4294967296.0f);
    g.k = 0;
    g.n = n;
    g.invN = 1.0f / n;
    g.phase = early;
    float alpha = 1.0f - 0.95f * windowShape;
    g.windowScale = 1.0f / alpha;
    g.windowOffset = 0.5f / alpha - 0.5f;
    float overlap = density * duration;
    g.gain = overlap > 1.0f ? 1.0f / sqrtf(overlap) : 1.0f;
    float theta = float(M_PI) * 0.25f * (1.0f + spread * uPan);
    g.gainL = g.gain * cosf(theta);
    g.gainR = g.gain * sinf(theta);
    g.start = offset;
    ++started;
    last.onset = clock + offset;
    last.fraction = early;
    last.length = n;
    last.ratio = r;
    last.delay = (uint32_t)delay;
    last.left = g.gainL;
    last.right = g.gainR;
  }

  void schedule(size_t len, int32_t head, bool moving){
    for(; pendingTriggers > 0; --pendingTriggers)
      spawn(0, 0.0f, head, moving);
    if(density > 0){
      while(true){
        int32_t at = onsetWhole + (onsetFrac > 0.0f ? 1 : 0);
        if(at >= (int32_t)len)
          break;
        at = max(at, (int32_t)0);
        // at most a sample late (setDensity() may leave an onset overdue):
        // the window's table ends one step past its last point
        spawn((uint32_t)at, min((float)(at - onsetWhole) - onsetFrac, 1.0f), head, moving);
        float t = nextInterval();
        float whole = floorf(t);
        onsetWhole += (int32_t)whole;
        onsetFrac += t - whole;
        if(onsetFrac >= 1.0f){
          onsetFrac -= 1.0f;
          ++onsetWhole;
        }
      }
      onsetWhole -= (int32_t)len;
    }
  }

  template<bool STEREO>
  void renderGrain(Grain& g, float* left, float* right, size_t count){
    const float* d = data;
    const int32_t L = length;
    const float* win = window;
    int32_t idx = g.index;
    uint32_t frac = g.frac;
    const int32_t si = g.stepInt;
    const uint32_t sf = g.stepFrac;
    uint32_t k = g.k;
    const float invN = g.invN, phase = g.phase;
    const float scale = g.windowScale, offset = g.windowOffset;
    const float gl = STEREO ? g.gainL : g.gain, gr = g.gainR;
    for(size_t j = 0; j < count; ++j){
      float u = ((float)k + phase) * invN;
      float e = fabsf(u - 0.5f) * scale - offset;
      e = e > 0.0f ? e : 0.0f;
      float x = e * (2.0f * WINDOW_SIZE);
      int32_t wi = (int32_t)x;
      float w = win[wi] + (x - (float)wi) * (win[wi + 1] - win[wi]);
      const float* p = d + idx;
      float y0 = p[-1], y1 = p[0], y2 = p[1], y3 = p[2];
      float f = (float)frac * (1.0f / 4294967296.0f);
      float c1 = 0.5f * (y2 - y0);
      float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
      float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
      float s = (((c3 * f + c2) * f + c1) * f + y1) * w;
      left[j] += gl * s;
      if(STEREO)
        right[j] += gr * s;
      uint32_t old = frac;
      frac += sf;
      idx += si + (frac < old ? 1 : 0);
      if(idx >= L)
        idx -= L;
      else if(idx < 0)
        idx += L;
      ++k;
    }
    g.index = idx;
    g.frac = frac;
    g.k = k;
  }

  template<bool STEREO>
  void render(float* left, float* right, size_t len, int32_t head, bool moving){
    memset(left, 0, len * sizeof(float));
    if(STEREO)
      memset(right, 0, len * sizeof(float));
    schedule(len, head, moving);
    for(size_t i = 0; i < activeCount;){
      Grain& g = grains[active[i]];
      size_t start = g.start;
      size_t count = min((size_t)(g.n - g.k), len - start);
      renderGrain<STEREO>(g, left + start, STEREO ? right + start : NULL, count);
      g.start = 0;
      if(g.k >= g.n){
        idle[idleCount++] = active[i];
        active[i] = active[--activeCount];
      }else{
        ++i;
      }
    }
    clock += (uint32_t)len;
  }

  void writeSamples(const float* in, size_t len){
    while(len > 0){
      size_t n = min(len, (size_t)(length - writeIndex));
      memcpy(data + writeIndex, in, n * sizeof(float));
      writeIndex += (int32_t)n;
      if(writeIndex >= length)
        writeIndex = 0;
      in += n;
      len -= n;
    }
    updateGuards();
  }

  template<bool STEREO>
  void processBlock(const float* in, float* left, float* right, size_t len){
    while(len > 0){
      size_t n = min(len, MAX_BLOCK);
      int32_t head = writeIndex;
      if(recording)
        writeSamples(in, n);
      render<STEREO>(left, right, n, head, recording);
      in += n;
      left += n;
      if(STEREO)
        right += n;
      len -= n;
    }
  }

public:
  /**
   * An engine on a buffer of bufferLength samples (more than 2 MAX_BLOCK:
   * recording keeps a block's margin from the oldest sample), with a pool
   * of grains voices (1 to MAX_GRAINS) and a seed for its random draws.
   * Recording starts on; density 0, so no grain plays until it is set.
   */
  static GrainEngine* create(float sr, size_t bufferLength, size_t grains = 32, uint32_t seed = 0){
    return new GrainEngine(sr, max(bufferLength, 2 * MAX_BLOCK + 16), grains, seed);
  }
  static void destroy(GrainEngine* engine){
    delete engine;
  }

  /** Stop every grain, clear the schedule and restart the seed's draws; the buffer is kept */
  void reset(){
    activeCount = 0;
    idleCount = poolSize;
    for(size_t i = 0; i < poolSize; ++i)
      idle[i] = (uint8_t)(poolSize - 1 - i);
    onsetWhole = 0;
    onsetFrac = 0;
    pendingTriggers = 0;
    clock = 0;
    started = 0;
    dropped = 0;
    rng.setSeed(seed);
  }
  void setSeed(uint32_t value){
    seed = value;
    rng.setSeed(seed);
  }
  /** Zero the buffer and move the write head to its start */
  void clear(){
    memset(storage, 0, (length + 3) * sizeof(float));
    writeIndex = 0;
  }
  /** Move the write head (a loaded sample's end, say), modulo the buffer length */
  void setWriteIndex(size_t index){
    writeIndex = (int32_t)(index % (size_t)length);
  }

  /** Mean grain onsets per second; 0 stops the schedule (trigger() still plays) */
  void setDensity(float grainsPerSecond){
    float d = max(grainsPerSecond, 0.0f);
    d = min(d, sr);
    if(d == density)
      return;
    if(density > 0 && d > 0){
      // the time left to the next onset, rescaled to the new rate
      float left = ((float)onsetWhole + onsetFrac) * (density / d);
      float whole = floorf(left);
      onsetWhole = (int32_t)whole;
      onsetFrac = left - whole;
    }else if(d > 0){
      onsetWhole = 0;
      onsetFrac = 0;
    }
    density = d;
  }
  /** 0 periodic, 1 Poisson: the coefficient of variation of the onset intervals */
  void setJitter(float value){
    jitter = clamp(value, 0.0f, 1.0f);
  }
  /** Mean grain duration in seconds */
  void setDuration(float seconds){
    duration = max(seconds, 0.0f);
  }
  /** Durations uniform within (1 +- s) of the mean, s in [0, 0.95] */
  void setDurationScatter(float s){
    durationScatter = clamp(s, 0.0f, MAX_DURATION_SCATTER);
  }
  /** Read rate of every grain, 1 the recorded pitch, in [1/16, 16] */
  void setPitch(float ratio){
    pitch = clamp(ratio, 1.0f / MAX_PITCH, MAX_PITCH);
  }
  /** Each grain's pitch uniform within +- semitones of setPitch() */
  void setPitchScatter(float semitones){
    pitchScatter = clamp(semitones, 0.0f, 48.0f);
  }
  /** Probability that a grain plays reversed */
  void setReverse(float probability){
    reverse = clamp(probability, 0.0f, 1.0f);
  }
  /** Grain start, a fraction of the buffer behind the write head: 0 newest, 1 oldest */
  void setPosition(float value){
    position = clamp(value, 0.0f, 1.0f);
  }
  /** Starts uniform within +- s (a fraction of the buffer) of the position */
  void setPositionScatter(float s){
    positionScatter = clamp(s, 0.0f, 1.0f);
  }
  /** 0 Hann, 1 a Tukey window flat over 97.5% of the grain */
  void setWindowShape(float shape){
    windowShape = clamp(shape, 0.0f, 1.0f);
  }
  /** Pan scatter: 0 every grain centred, 1 anywhere from left to right */
  void setSpread(float value){
    spread = clamp(value, 0.0f, 1.0f);
  }
  /** Grains in the pool, 1 to MAX_GRAINS; stops every grain */
  void setPoolSize(size_t grains){
    poolSize = min(max(grains, (size_t)1), MAX_GRAINS);
    activeCount = 0;
    idleCount = poolSize;
    for(size_t i = 0; i < poolSize; ++i)
      idle[i] = (uint8_t)(poolSize - 1 - i);
  }
  /** Record the input of process(); off freezes the buffer */
  void setRecording(bool on){
    recording = on;
  }
  bool isRecording() const {
    return recording;
  }
  /** Start a grain at the start of the next block */
  void trigger(){
    if(pendingTriggers < MAX_GRAINS)
      ++pendingTriggers;
  }

  /** Write samples at the write head, as recording does (a sample, a wavetable) */
  void load(FloatArray input){
    writeSamples(input.getData(), input.getSize());
  }

  /** Record input (if recording) and render the grains, mono; in place allowed */
  void process(FloatArray input, FloatArray output){
    size_t len = min(input.getSize(), output.getSize());
    processBlock<false>(input.getData(), output.getData(), NULL, len);
  }
  /** Record input (if recording) and render the grains in stereo */
  void process(FloatArray input, FloatArray left, FloatArray right){
    size_t len = min(input.getSize(), min(left.getSize(), right.getSize()));
    processBlock<true>(input.getData(), left.getData(), right.getData(), len);
  }
  /** Render the grains without recording, mono */
  void generate(FloatArray output){
    float* out = output.getData();
    size_t len = output.getSize();
    while(len > 0){
      size_t n = min(len, MAX_BLOCK);
      render<false>(out, NULL, n, writeIndex, false);
      out += n;
      len -= n;
    }
  }
  /** Render the grains without recording, stereo */
  void generate(FloatArray left, FloatArray right){
    float* l = left.getData();
    float* r = right.getData();
    size_t len = min(left.getSize(), right.getSize());
    while(len > 0){
      size_t n = min(len, MAX_BLOCK);
      render<true>(l, r, n, writeIndex, false);
      l += n;
      r += n;
      len -= n;
    }
  }

  FloatArray getBuffer(){
    return FloatArray(data, length);
  }
  size_t getWriteIndex() const {
    return writeIndex;
  }
  float getSampleRate() const {
    return sr;
  }
  size_t getPoolSize() const {
    return poolSize;
  }
  /** Grains sounding */
  size_t getActiveCount() const {
    return activeCount;
  }
  /** Grains started since reset() */
  uint32_t getGrainCount() const {
    return started;
  }
  /** Onsets dropped for want of a free grain since reset() */
  uint32_t getDroppedCount() const {
    return dropped;
  }
  const GrainEvent& getLastGrain() const {
    return last;
  }
};

#endif /* __GrainEngine_h__ */
