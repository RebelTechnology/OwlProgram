#ifndef __VelvetNoise_h__
#define __VelvetNoise_h__

#include <stdint.h>
#include <string.h>
#include "basicmaths.h"
#include "DelayLine.h"
#include "RandomLFO.h"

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
 * length and T60 always give the same response. The pulse table is drawn
 * again by every setter, at once (a jump on a running signal: change it at
 * setup or while muted, or crossfade two instances), and costs a few RNG
 * calls and an expf() per pulse: not for per-block modulation.
 *
 * Memory: one DelayLine of maxLength + CHUNK + 1 samples, rounded up to a
 * power of two (create short sequences first to keep them out of SDRAM),
 * and 9 bytes per pulse per output for the table, sized at create() for
 * maxLength * maxDensity; nothing is allocated while processing. Block reads
 * per pulse are contiguous runs of the line, split only at the wrap.
 */
class VelvetNoise {
public:
  /** Block process() works on chunks of at most CHUNK frames */
  static constexpr size_t CHUNK = 64;
  static constexpr size_t MAX_OUTPUTS = 2;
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

  VelvetNoise(float sr, float maxLength, float maxDensity, size_t outputs)
    : outputs(outputs), count(0), sr(sr), maxLength(maxLength), density(maxDensity),
      length(maxLength), t60(INFINITY), seed(0), normalised(true) {
    capacity = (size_t)ceilf(maxLength * maxDensity) + 1;
    line = DelayLine<DELAY_INTEGER>::create((size_t)ceilf(maxLength * sr) + CHUNK + 1);
    offsets = new uint32_t[outputs * capacity];
    gains = new float[outputs * capacity];
    slots = new uint8_t[outputs * capacity];
  }
  virtual ~VelvetNoise(){
    DelayLine<DELAY_INTEGER>::destroy(line);
    delete[] offsets;
    delete[] gains;
    delete[] slots;
  }

  /** DarkVelvet's filter for a pulse at u (0 to 1) of the length, r uniform */
  virtual uint8_t slot(float, float){
    return 0;
  }

  /** Draw the pulse table from the current settings */
  void generate(){
    const float td = sr / density;
    const float span = max(td - 1.0f, 0.0f);
    const float end = length * sr;
    count = min((size_t)(end / td), capacity);
    const float decay = isfinite(t60) ? -6.907755279f / (t60 * sr) : 0.0f; // ln(10^-3)
    for(size_t c = 0; c < outputs; ++c){
      RandomSource rng(seed + (uint32_t)c * 0x9e3779b9u);
      uint32_t* k = offsets + c * capacity;
      float* g = gains + c * capacity;
      uint8_t* sl = slots + c * capacity;
      double energy = 0;
      for(size_t m = 0; m < count; ++m){
        float r1 = rng.nextFloat();
        uint32_t bits = rng.next();
        float r3 = rng.nextFloat();
        uint32_t pos = (uint32_t)(m * td + r1 * span + 0.5f);
        if(m > 0 && pos <= k[m - 1]) // float rounding at large m
          pos = k[m - 1] + 1;
        k[m] = pos;
        float v = expf(decay * (float)pos);
        g[m] = (bits & 0x80000000u) ? v : -v;
        sl[m] = slot((float)pos / end, r3);
        energy += (double)v * v;
      }
      if(normalised && energy > 0){
        float scale = 1.0f / sqrtf((float)energy);
        for(size_t m = 0; m < count; ++m)
          g[m] *= scale;
      }
    }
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

  /** Output c of one chunk; the chunk is the last len samples written */
  virtual void render(size_t c, float* out, size_t len){
    const float* data = line->getData();
    const size_t mask = line->getSize() - 1;
    const size_t base = line->getWriteIndex() - len;
    const uint32_t* k = offsets + c * capacity;
    const float* g = gains + c * capacity;
    memset(out, 0, len * sizeof(float));
    for(size_t m = 0; m < count; ++m)
      accumulate(data, mask, base - k[m], g[m], out, len);
  }

public:
  /**
   * Pulses per second, at most the maximum given to create() and half the
   * sample rate, at least 1
   */
  void setDensity(float value){
    density = min(max(value, 1.0f), 0.5f * sr);
    generate();
  }
  float getDensity() const {
    return density;
  }
  /** Length of the sequence in seconds, at most the maximum given to create() */
  void setLength(float seconds){
    length = min(max(seconds, 0.0f), maxLength);
    generate();
  }
  float getLength() const {
    return length;
  }
  /** Broadband T60 of the envelope in seconds; INFINITY for a flat sequence */
  void setT60(float seconds){
    t60 = seconds > 0 ? seconds : INFINITY;
    generate();
  }
  float getT60() const {
    return t60;
  }
  void setSeed(uint32_t value){
    seed = value;
    generate();
  }
  uint32_t getSeed() const {
    return seed;
  }
  /** Scale the gains to a unit-energy response (default on) */
  void setNormalised(bool value){
    normalised = value;
    generate();
  }
  /** Density, length and T60 at once, drawing the table once */
  void configure(float pulsesPerSecond, float seconds, float t60Seconds){
    density = min(max(pulsesPerSecond, 1.0f), 0.5f * sr);
    length = min(max(seconds, 0.0f), maxLength);
    t60 = t60Seconds > 0 ? t60Seconds : INFINITY;
    generate();
  }
  size_t getOutputs() const {
    return outputs;
  }
  /** Pulses per output */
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
  /** Clear the line and any filter state, keeping the table */
  virtual void clear(){
    line->clear();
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
  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), output.getSize());
  }
  /** The first n outputs (at most getOutputs()) */
  void process(const float* in, float* const* outs, size_t len, size_t n){
    n = min(n, outputs);
    float buf[MAX_OUTPUTS][CHUNK];
    for(size_t done = 0; done < len; done += CHUNK){
      size_t m = min(CHUNK, len - done);
      line->write(in + done, m);
      for(size_t c = 0; c < n; ++c)
        render(c, buf[c], m);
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
 * sample.
 */
class DarkVelvet : public VelvetNoise {
public:
  static constexpr size_t MAX_FILTERS = 8;
private:
  size_t filters;
  float bright, dark, spread;
  float coeff[MAX_FILTERS];
  float state[MAX_OUTPUTS][MAX_FILTERS][2];

  DarkVelvet(float sr, float maxLength, float maxDensity, size_t outputs)
    : VelvetNoise(sr, maxLength, maxDensity, outputs), filters(4), bright(12000), dark(1000), spread(0.5f) {
    design();
    clearFilters();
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
  void render(size_t c, float* out, size_t len) override {
    const float* data = line->getData();
    const size_t mask = line->getSize() - 1;
    const size_t base = line->getWriteIndex() - len;
    const uint32_t* k = offsets + c * capacity;
    const float* g = gains + c * capacity;
    const uint8_t* sl = slots + c * capacity;
    float bus[MAX_FILTERS][CHUNK];
    for(size_t j = 0; j < filters; ++j)
      memset(bus[j], 0, len * sizeof(float));
    for(size_t m = 0; m < count; ++m)
      accumulate(data, mask, base - k[m], g[m], bus[sl[m]], len);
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
   * K filters (2 to MAX_FILTERS) with corners from bright to dark Hz; the
   * pulses are assigned again, and the filters cleared
   */
  void setDictionary(size_t k, float brightHz, float darkHz){
    filters = min(max(k, (size_t)2), MAX_FILTERS);
    bright = max(brightHz, 1.0f);
    dark = max(darkHz, 1.0f);
    design();
    clearFilters();
    generate();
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
    generate();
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
