#ifndef __VelvetNoise_h__
#define __VelvetNoise_h__

#include <stdint.h>
#include <string.h>
#include <cmath>
#include "basicmaths.h"
#include "DelayLine.h"
#include "RandomLFO.h"
#include "TimeChange.h"

/**
 * Velvet noise as a sparse FIR (Karjalainen & Jarvelainen 2007; Valimaki et
 * al. 2017; Fagerstrom et al. 2020): a late tail or early-reflection
 * generator. The input is convolved with a sequence of +-1 pulses, one per
 * grid cell of Td = sr / density samples, at a random place in its cell:
 *
 *   k(m) = round(m Td + r1(m) (Td - 1)),  s(m) = +-1 (r2(m)),
 *   g(m) = s(m) 10^(-3 k(m) / (T60 sr)),  y(n) = sum_m g(m) x(n - k(m))
 *
 * The decay envelope gives the response a broadband T60 (INFINITY: flat,
 * the plain VN15-style sequence for FDN inputs and outputs). With
 * normalisation on (the default) the gains are scaled so the response has
 * unit energy. Pulses stop at the length; a sequence of L seconds at density
 * rho has floor(L rho) pulses, each one multiply-add per sample.
 *
 * Each output has its own sequence from the seed: the same seed, density,
 * length and T60 always give the same response. Drawing a pulse costs a few
 * RNG calls and an expf(). Until the first process(), a setter draws the
 * table at once. From then on a setter only records the change, and
 * process() draws the new table into the second one: the first DRAW_AT_ONCE
 * pulses per output at once, then one pulse per output per sample, so a
 * table of n pulses applies n - DRAW_AT_ONCE samples after the change (at
 * once for up to DRAW_AT_ONCE pulses), at the same sample whatever the block
 * length; the setters called between two process() calls draw once. By default the new table then applies to the whole history (a
 * jump on a running signal). With setFadeLength() the output instead
 * crossfades from the old table to it, both read from the one input
 * history. A change that arrives while one is drawn or faded waits for it to
 * end, then goes from there to the newest settings. getPulseCount(),
 * getOffset() and getGain() give the table playing (the incoming one during
 * a fade); isChanging() says a change is under way.
 *
 * Memory: one DelayLine of maxLength + CHUNK + 1 samples, rounded up to a
 * power of two (create short sequences first to keep them out of SDRAM),
 * and two tables of 9 bytes per pulse per output, sized at create() for
 * maxLength * maxDensity; nothing is allocated after create(). Block reads
 * per pulse are contiguous runs of the line, split only at the wrap. A fade
 * reads the line for both tables' pulses.
 */
class VelvetNoise {
public:
  /** Block process() works on chunks of at most CHUNK frames */
  static constexpr size_t CHUNK = 64;
  static constexpr size_t MAX_OUTPUTS = 2;
  /** Pulses per output a running change draws without delay */
  static constexpr size_t DRAW_AT_ONCE = 64;
protected:
  DelayLine<DELAY_INTEGER>* line;
  size_t outputs;
  size_t capacity;   // pulses per output
  size_t count;      // pulses per output in the current table
  uint32_t* offsets; // outputs * capacity, ascending per output
  float* gains;
  uint8_t* slots;    // DarkVelvet's filter per pulse
  float sr;
  float maxLength;
  float density;
  float length;
  float t60;
  uint32_t seed;
  bool normalised;
  // the second table: the outgoing one during a fade, the one being drawn before
  uint32_t* oldOffsets;
  float* oldGains;
  uint8_t* oldSlots;
  size_t oldCount;
  size_t fadeLength;
  size_t fadePos;
  CrossfadeLaw law;     // the running fade's
  CrossfadeLaw nextLaw; // the next fade's
  bool fading;
  bool pending; // a change arrived during a draw or fade
  bool running; // process() has run: changes are drawn there
  // the draw under way, into drawOffsets, drawGains, drawSlots
  bool drawing;
  bool cut; // the drawn table applies without a fade
  uint32_t* drawOffsets;
  float* drawGains;
  uint8_t* drawSlots;
  size_t drawCount, drawn;
  size_t drawDelay, drawElapsed; // samples from the change to the table applying
  float drawTd, drawSpan, drawEnd, drawDecay;
  bool drawNormalised;
  RandomSource rng[MAX_OUTPUTS];
  float energy[MAX_OUTPUTS];

  VelvetNoise(float sr, float maxLength, float maxDensity, size_t outputs)
    : outputs(outputs), count(0), sr(sr), maxLength(maxLength), density(maxDensity),
      length(maxLength), t60(INFINITY), seed(0), normalised(true), oldCount(0),
      fadeLength(0), fadePos(0), law(XFADE_EQUAL_GAIN), nextLaw(XFADE_EQUAL_GAIN),
      fading(false), pending(false), running(false), drawing(false), cut(false),
      drawOffsets(NULL), drawGains(NULL), drawSlots(NULL), drawCount(0), drawn(0),
      drawDelay(0), drawElapsed(0), drawTd(1), drawSpan(0), drawEnd(0), drawDecay(0),
      drawNormalised(true) {
    capacity = (size_t)ceilf(maxLength * maxDensity) + 1;
    line = DelayLine<DELAY_INTEGER>::create((size_t)ceilf(maxLength * sr) + CHUNK + 1);
    offsets = new uint32_t[outputs * capacity];
    gains = new float[outputs * capacity];
    slots = new uint8_t[outputs * capacity];
    oldOffsets = new uint32_t[outputs * capacity];
    oldGains = new float[outputs * capacity];
    oldSlots = new uint8_t[outputs * capacity];
  }
  virtual ~VelvetNoise(){
    DelayLine<DELAY_INTEGER>::destroy(line);
    delete[] offsets;
    delete[] gains;
    delete[] slots;
    delete[] oldOffsets;
    delete[] oldGains;
    delete[] oldSlots;
  }

  /** DarkVelvet's filter for a pulse at u (0 to 1) of the length, r uniform */
  virtual uint8_t slot(float, float){
    return 0;
  }

  /** Start a draw of the current settings into the table k, g, sl */
  void beginDraw(uint32_t* k, float* g, uint8_t* sl){
    drawOffsets = k;
    drawGains = g;
    drawSlots = sl;
    drawTd = sr / density;
    drawSpan = max(drawTd - 1.0f, 0.0f);
    drawEnd = length * sr;
    drawCount = min((size_t)(drawEnd / drawTd), capacity);
    drawDecay = std::isfinite(t60) ? -6.907755279f / (t60 * sr) : 0.0f; // ln(10^-3)
    drawNormalised = normalised;
    for(size_t c = 0; c < outputs; ++c){
      rng[c].setSeed(seed + (uint32_t)c * 0x9e3779b9u);
      energy[c] = 0.0f;
    }
    drawn = 0;
  }
  /** Draw the pulses up to n per output */
  void drawTo(size_t n){
    n = min(n, drawCount);
    for(size_t c = 0; c < outputs; ++c){
      RandomSource& r = rng[c];
      uint32_t* k = drawOffsets + c * capacity;
      float* g = drawGains + c * capacity;
      uint8_t* sl = drawSlots + c * capacity;
      float e = energy[c];
      for(size_t m = drawn; m < n; ++m){
        float r1 = r.nextFloat();
        uint32_t bits = r.next();
        float r3 = r.nextFloat();
        uint32_t pos = (uint32_t)(m * drawTd + r1 * drawSpan + 0.5f);
        if(m > 0 && pos <= k[m - 1]) // float rounding at large m
          pos = k[m - 1] + 1;
        k[m] = pos;
        float v = expf(drawDecay * (float)pos);
        g[m] = (bits & 0x80000000u) ? v : -v;
        sl[m] = slot((float)pos / drawEnd, r3);
        e += v * v;
      }
      energy[c] = e;
    }
    drawn = max(drawn, n);
  }
  /** The drawn table's normalisation: one multiply per pulse */
  void finishDraw(){
    for(size_t c = 0; c < outputs; ++c){
      if(drawNormalised && energy[c] > 0){
        float scale = 1.0f / sqrtf(energy[c]);
        float* g = drawGains + c * capacity;
        for(size_t m = 0; m < drawCount; ++m)
          g[m] *= scale;
      }
    }
  }
  /** Draw the current table again from the current settings, at once */
  void generate(){
    beginDraw(offsets, gains, slots);
    drawTo(drawCount);
    finishDraw();
    count = drawCount;
  }

  /** out[i] += sum over the table of g x(i - k), the chunk already written */
  static void accumulate(const float* data, size_t mask, size_t first, float g, float* out, size_t len){
    size_t start = first & mask;
    size_t n = min(len, mask + 1 - start);
    const float* p = data + start;
    for(size_t i = 0; i < n; ++i)
      out[i] += g * p[i];
    p = data;
    for(size_t i = n; i < len; ++i)
      out[i] += g * p[i - n];
  }

  /** The n pulses k, g over one chunk, the last len samples written */
  void sum(const uint32_t* k, const float* g, size_t n, float* out, size_t len) const {
    const float* data = line->getData();
    const size_t mask = line->getSize() - 1;
    const size_t base = line->getWriteIndex() - len;
    memset(out, 0, len * sizeof(float));
    for(size_t m = 0; m < n; ++m)
      accumulate(data, mask, base - k[m], g[m], out, len);
  }

  /** Output c of one chunk; the chunk is the last len samples written */
  virtual void render(size_t c, float* out, size_t len){
    sum(offsets + c * capacity, gains + c * capacity, count, out, len);
  }

  /** As render(), the current table by gin and the outgoing one by gout */
  virtual void renderFade(size_t c, float* out, size_t len, const float* gin, const float* gout){
    float old[CHUNK];
    sum(offsets + c * capacity, gains + c * capacity, count, out, len);
    sum(oldOffsets + c * capacity, oldGains + c * capacity, oldCount, old, len);
    for(size_t i = 0; i < len; ++i)
      out[i] = gin[i] * out[i] + gout[i] * old[i];
  }

  void swapTables(){
    uint32_t* k = offsets; offsets = oldOffsets; oldOffsets = k;
    float* g = gains; gains = oldGains; oldGains = g;
    uint8_t* sl = slots; slots = oldSlots; oldSlots = sl;
    oldCount = count;
  }
  void beginFade(){
    law = nextLaw;
    fadePos = 0;
    fading = true;
  }

  /** The settings changed: draw the table, or record the change for process() */
  void update(){
    if(drawing && drawn == 0 && drawElapsed == 0){
      // not begun: draw the newest settings instead, so a block's setters draw once
      const bool c = cut;
      startDraw();
      cut = c;
    }else if(fading || drawing)
      pending = true;
    else if(running)
      startDraw();
    else if(fadeLength == 0)
      generate();
    else
      startFade();
  }
  /** Before the first process(): the new table at once, fading from the old */
  void startFade(){
    swapTables();
    generate();
    beginFade();
    pending = false;
  }
  /** A running change: draw the second table over the next chunks */
  void startDraw(){
    beginDraw(oldOffsets, oldGains, oldSlots);
    drawDelay = drawCount > DRAW_AT_ONCE ? drawCount - DRAW_AT_ONCE : 0;
    drawElapsed = 0;
    drawing = true;
    cut = false;
    pending = false;
  }
  /** The drawn table plays: by a fade, or at once */
  void applyDraw(){
    finishDraw();
    swapTables();
    count = drawCount;
    drawing = false;
    if(fadeLength > 0 && !cut)
      beginFade();
    else if(pending)
      startDraw();
    cut = false;
  }
  /**
   * End any fade on the incoming table; the newest settings at once before
   * the first process(), else drawn and then applied without a fade
   */
  void endFadeNow(){
    fading = false;
    if(!running){
      settle();
    }else if(drawing || pending){
      startDraw();
      cut = true;
    }
  }
  /** The fade's gains over the next len samples (t at 1 holds 1 and 0 exactly) */
  void ramp(float* gin, float* gout, size_t len) const {
    const float inc = 1.0f / (float)fadeLength;
    for(size_t i = 0; i < len; ++i){
      size_t n = fadePos + i + 1;
      if(n >= fadeLength){
        gin[i] = 1.0f;
        gout[i] = 0.0f;
        continue;
      }
      float t = (float)n * inc;
      if(law == XFADE_EQUAL_POWER){
        gin[i] = TimeChange<>::quarterSine(t);
        gout[i] = TimeChange<>::quarterSine(1.0f - t);
      }else if(law == XFADE_EQUAL_GAIN){
        float s = TimeChange<>::quarterSine(t);
        gin[i] = s * s;
        gout[i] = 1.0f - s * s;
      }else{
        gin[i] = t;
        gout[i] = 1.0f - t;
      }
    }
  }

public:
  /**
   * Pulses per second, at most the maximum given to create() and half the
   * sample rate, at least 1
   */
  void setDensity(float value){
    density = min(max(value, 1.0f), 0.5f * sr);
    update();
  }
  float getDensity() const {
    return density;
  }
  /** Length of the sequence in seconds, at most the maximum given to create() */
  void setLength(float seconds){
    length = min(max(seconds, 0.0f), maxLength);
    update();
  }
  float getLength() const {
    return length;
  }
  /** Broadband T60 of the envelope in seconds; INFINITY for a flat sequence */
  void setT60(float seconds){
    t60 = seconds > 0 ? seconds : INFINITY;
    update();
  }
  float getT60() const {
    return t60;
  }
  void setSeed(uint32_t value){
    seed = value;
    update();
  }
  uint32_t getSeed() const {
    return seed;
  }
  /** Scale the gains to a unit-energy response (default on) */
  void setNormalised(bool value){
    normalised = value;
    update();
  }
  bool isNormalised() const {
    return normalised;
  }
  /** Density, length and T60 at once, drawing the table once */
  void configure(float pulsesPerSecond, float seconds, float t60Seconds){
    density = min(max(pulsesPerSecond, 1.0f), 0.5f * sr);
    length = min(max(seconds, 0.0f), maxLength);
    t60 = t60Seconds > 0 ? t60Seconds : INFINITY;
    update();
  }
  size_t getOutputs() const {
    return outputs;
  }
  /** Pulses per output in the table playing */
  size_t getPulseCount() const {
    return count;
  }
  uint32_t getOffset(size_t output, size_t m) const {
    return offsets[output * capacity + m];
  }
  float getGain(size_t output, size_t m) const {
    return gains[output * capacity + m];
  }
  float getSampleRate() const {
    return sr;
  }
  /**
   * Crossfade table changes over samples (0, the default: apply them at
   * once) by law: XFADE_EQUAL_GAIN for tables that share their pulse places
   * and signs (a new T60 or length at the same density and seed: strongly
   * correlated), XFADE_EQUAL_POWER for unrelated ones (a new seed or
   * density), XFADE_LINEAR as equal gain with corners at the ends. A running
   * fade keeps its position as a fraction of the new length, and its law;
   * 0 ends it at once.
   */
  void setFadeLength(size_t samples, CrossfadeLaw fadeLaw = XFADE_EQUAL_GAIN){
    if(fading && samples > 0 && samples != fadeLength)
      fadePos = min((size_t)(((uint64_t)fadePos * samples + fadeLength / 2) / fadeLength), samples - 1);
    fadeLength = samples;
    nextLaw = fadeLaw;
    if(samples == 0)
      endFadeNow();
  }
  size_t getFadeLength() const {
    return fadeLength;
  }
  CrossfadeLaw getFadeLaw() const {
    return nextLaw;
  }
  /** A fade is running: both tables are read */
  bool isFading() const {
    return fading;
  }
  /** A change is waiting, being drawn or fading: the newest settings are not yet all that plays */
  bool isChanging() const {
    return fading || drawing || pending;
  }
  /**
   * Go to the newest settings at once, ending any fade: this draws what
   * a running change has not, up to a whole table, so it belongs in setup
   * code, not processAudio()
   */
  void settle(){
    fading = false;
    if(drawing || pending)
      generate();
    drawing = false;
    pending = false;
    cut = false;
  }
  /**
   * Clear the line and any filter state and end any fade; a change under
   * way applies, without a fade, once drawn (at once before the first
   * process())
   */
  virtual void clear(){
    line->clear();
    endFadeNow();
  }

  /** Output 0 of in; in and out may be the same */
  void process(const float* in, float* out, size_t len){
    float* outs[1] = {out};
    process(in, outs, len, 1);
  }
  /** Outputs 0 and 1 (create() with 2 outputs); in may be left or right */
  void process(const float* in, float* left, float* right, size_t len){
    float* outs[2] = {left, right};
    process(in, outs, len, 2);
  }
  /** As many frames as the shorter of input and output */
  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }
  /** The first n outputs (at most getOutputs()) */
  void process(const float* in, float* const* outs, size_t len, size_t n){
    n = min(n, outputs);
    running = true;
    float buf[MAX_OUTPUTS][CHUNK];
    size_t m;
    for(size_t done = 0; done < len; done += m){
      m = min(CHUNK, len - done);
      if(drawing){
        if(drawElapsed >= drawDelay){
          drawTo(drawCount);
          applyDraw();
        }else{
          // end the chunk where the table applies, whatever the block length
          m = min(m, drawDelay - drawElapsed);
          drawElapsed += m;
          drawTo(DRAW_AT_ONCE + drawElapsed);
        }
      }
      if(fading) // a change waiting for the fade starts at its last sample
        m = min(m, fadeLength - fadePos);
      line->write(in + done, m);
      if(fading){
        float gin[CHUNK], gout[CHUNK];
        ramp(gin, gout, m);
        for(size_t c = 0; c < n; ++c)
          renderFade(c, buf[c], m, gin, gout);
        fadePos += m;
        if(fadePos >= fadeLength){
          fading = false;
          if(pending)
            startDraw();
        }
      }else{
        for(size_t c = 0; c < n; ++c)
          render(c, buf[c], m);
      }
      for(size_t c = 0; c < n; ++c)
        memcpy(outs[c] + done, buf[c], m * sizeof(float));
    }
  }

  /**
   * A sequence of up to maxLength seconds at up to maxDensity pulses per
   * second, with 1 or 2 outputs, set to its maximum density and length,
   * flat (T60 INFINITY), seed 0
   */
  static VelvetNoise* create(float sr, float maxLength, float maxDensity, size_t outputs = 1){
    VelvetNoise* obj = new VelvetNoise(sr, maxLength, maxDensity, clampOutputs(outputs));
    obj->setDensity(maxDensity);
    return obj;
  }
  static void destroy(VelvetNoise* obj){
    delete obj;
  }
protected:
  static size_t clampOutputs(size_t n){
    return n < 1 ? 1 : n > MAX_OUTPUTS ? MAX_OUTPUTS : n;
  }
};

/**
 * Dark velvet noise (Fagerstrom et al. 2024): velvet noise whose pulses each
 * pass through one of a dictionary of lowpass filters, the choice moving
 * from the brightest towards the darkest over the length, so the response's
 * spectrum darkens as it decays. Pulse m at u = k(m) / length takes filter
 *
 *   j = round(u (K - 1) + spread (2 r3 - 1)), clamped to 0 .. K - 1
 *
 * of K filters with corners from `bright` (j = 0) to `dark` (j = K - 1) Hz,
 * spaced evenly in log frequency. Each filter is two identical one-pole
 * lowpasses in series (12 dB/octave, -6 dB at the corner, unity at DC), so
 * the low end decays at the envelope's T60 and the highs faster. The pulses
 * of one filter are summed before it, so the cost over VelvetNoise is K
 * filters per output, not one per pulse: 4 multiply-adds per filter per
 * sample. A fade (setFadeLength()) mixes the two tables' pulses on the
 * buses, before the filters, on 2 KB of buses allocated at create().
 */
class DarkVelvet : public VelvetNoise {
public:
  static constexpr size_t MAX_FILTERS = 8;
private:
  size_t filters;
  float bright, dark, spread;
  float coeff[MAX_FILTERS];
  float state[MAX_OUTPUTS][MAX_FILTERS][2];
  float (*fadeBus)[CHUNK]; // the outgoing table's buses during a fade

  DarkVelvet(float sr, float maxLength, float maxDensity, size_t outputs)
    : VelvetNoise(sr, maxLength, maxDensity, outputs), filters(4), bright(12000), dark(1000), spread(0.5f),
      fadeBus(NULL) {
    design();
    clearFilters();
    // after design(): with -Os -ffast-math, how this constructor inlines
    // decides whether design()'s powf is folded at compile time (an ulp)
    fadeBus = new float[MAX_FILTERS][CHUNK];
  }
  ~DarkVelvet(){
    delete[] fadeBus;
  }
  void design(){
    for(size_t j = 0; j < filters; ++j){
      float f = filters > 1 ? bright * powf(dark / bright, (float)j / (filters - 1)) : bright;
      coeff[j] = 1.0f - expf(-2.0f * (float)M_PI * min(f, 0.49f * sr) / sr);
    }
  }
  void clearFilters(){
    memset(state, 0, sizeof(state));
  }
protected:
  uint8_t slot(float u, float r) override {
    float v = u * (float)(filters - 1) + spread * (2.0f * r - 1.0f);
    int j = (int)floorf(v + 0.5f);
    return (uint8_t)(j < 0 ? 0 : j >= (int)filters ? filters - 1 : j);
  }
  /** The n pulses k, g, sl over one chunk, each on its filter's bus */
  void bin(const uint32_t* k, const float* g, const uint8_t* sl, size_t n,
           float (*bus)[CHUNK], size_t len) const {
    const float* data = line->getData();
    const size_t mask = line->getSize() - 1;
    const size_t base = line->getWriteIndex() - len;
    for(size_t j = 0; j < filters; ++j)
      memset(bus[j], 0, len * sizeof(float));
    for(size_t m = 0; m < n; ++m)
      accumulate(data, mask, base - k[m], g[m], bus[sl[m]], len);
  }
  void render(size_t c, float* out, size_t len) override {
    float bus[MAX_FILTERS][CHUNK];
    bin(offsets + c * capacity, gains + c * capacity, slots + c * capacity, count, bus, len);
    filter(c, bus, out, len);
  }
  /**
   * The fade mixes the two tables' buses before the filters, so the filters
   * run on, with their state, through it
   */
  void renderFade(size_t c, float* out, size_t len, const float* gin, const float* gout) override {
    float bus[MAX_FILTERS][CHUNK];
    bin(offsets + c * capacity, gains + c * capacity, slots + c * capacity, count, bus, len);
    bin(oldOffsets + c * capacity, oldGains + c * capacity, oldSlots + c * capacity, oldCount, fadeBus, len);
    for(size_t j = 0; j < filters; ++j){
      float* b = bus[j];
      const float* o = fadeBus[j];
      for(size_t i = 0; i < len; ++i)
        b[i] = gin[i] * b[i] + gout[i] * o[i];
    }
    filter(c, bus, out, len);
  }
  /** Output c: the buses through their filters, summed */
  void filter(size_t c, float (*bus)[CHUNK], float* out, size_t len){
    memset(out, 0, len * sizeof(float));
    for(size_t j = 0; j < filters; ++j){
      const float a = coeff[j];
      float s0 = state[c][j][0], s1 = state[c][j][1];
      const float* b = bus[j];
      for(size_t i = 0; i < len; ++i){
        s0 += a * (b[i] - s0);
        s1 += a * (s0 - s1);
        out[i] += s1;
      }
      state[c][j][0] = s0;
      state[c][j][1] = s1;
    }
  }
public:
  /**
   * K filters (2 to MAX_FILTERS) with corners from bright to dark Hz: the
   * filters change and clear at once, ending any fade, and the pulses are
   * assigned again without a fade (after the first process(), once drawn:
   * until then the old assignment plays, past K on the darkest filter)
   */
  void setDictionary(size_t k, float brightHz, float darkHz){
    filters = min(max(k, (size_t)2), MAX_FILTERS);
    bright = max(brightHz, 1.0f);
    dark = max(darkHz, 1.0f);
    design();
    clearFilters();
    fading = false;
    pending = false;
    if(running){
      // one compare per pulse: the playing table's filters stay in range
      for(size_t i = 0; i < outputs * capacity; ++i)
        slots[i] = min(slots[i], (uint8_t)(filters - 1));
      startDraw();
      cut = true;
    }else{
      drawing = false;
      generate();
    }
  }
  size_t getFilterCount() const {
    return filters;
  }
  /** Corner of filter j in Hz */
  float getCorner(size_t j) const {
    return filters > 1 ? bright * powf(dark / bright, (float)j / (filters - 1)) : bright;
  }
  /** Filter of pulse m of an output */
  uint8_t getSlot(size_t output, size_t m) const {
    return slots[output * capacity + m];
  }
  /**
   * How far a pulse's filter strays from its place on the bright-to-dark
   * path, in filters (0: strictly by time; default 0.5)
   */
  void setSpread(float value){
    spread = max(value, 0.0f);
    update();
  }
  float getSpread() const {
    return spread;
  }
  void clear() override {
    VelvetNoise::clear();
    clearFilters();
  }
  /** As VelvetNoise::create(), with 4 filters from 12 kHz to 1 kHz, spread 0.5 */
  static DarkVelvet* create(float sr, float maxLength, float maxDensity, size_t outputs = 1){
    DarkVelvet* obj = new DarkVelvet(sr, maxLength, maxDensity, clampOutputs(outputs));
    obj->setDensity(maxDensity);
    return obj;
  }
  static void destroy(DarkVelvet* obj){
    delete obj;
  }
};

#endif /* __VelvetNoise_h__ */
