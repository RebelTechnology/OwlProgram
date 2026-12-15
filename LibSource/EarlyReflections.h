#ifndef __EarlyReflections_h__
#define __EarlyReflections_h__

#include <stdint.h>
#include <string.h>
#include <cmath>
#include "basicmaths.h"
#include "DelayLine.h"
#include "RandomLFO.h"
#include "TimeChange.h"

/**
 * Early reflections as a sparse tapped FIR (Moorer 1979): each output is
 *
 *   y_c(n) = sum_m g_c(m) x(n - k_c(m))
 *
 * over its own table of taps, read from one shared DelayLine in contiguous
 * block runs. A table comes from one of three sources:
 *
 * - setTaps(): times (seconds) and gains as given.
 * - scatter(): `count` seeded taps over `length` seconds, one in each grid
 *   cell at a random place, random signs, with a DECAY (10^(-3 t / T60)),
 *   GATE (flat) or REVERSE (10^(-3 (length - t) / T60)) envelope, scaled to
 *   unit energy: the gated and reverse programs of the 80s units. Each
 *   output has its own sequence from the seed.
 * - setRoom(): a shoebox room's image sources (Allen & Berkley 1979) up to
 *   a reflection order, the geometry-to-taps half of a scattering delay
 *   network (De Sena et al. 2015) without its recursive part: a source and
 *   a listener inside a room of Lx by Ly by Lz metres, the two outputs'
 *   receivers spaced along x. The image of order n = |i| + |j| + |k| has,
 *   along x (y and z alike),
 *
 *     x_i = i Lx + xs (i even),  x_i = (i + 1) Lx - xs (i odd),
 *
 *   delay d / c and gain
 *
 *     beta_x0^h_x0 beta_x1^h_x1 ... beta_z1^h_z1 d0 / d,
 *
 *   with d its distance to the receiver, d0 the source's distance to the
 *   listener (the direct path at gain 1 for a receiver at the listener),
 *   beta_w wall w's pressure reflection coefficient and h_w the image's
 *   hits on it: along x, for i > 0, ceil(i / 2) on the x = Lx wall (x1) and
 *   floor(i / 2) on x = 0 (x0), for i < 0 the other way round. With every
 *   wall alike that is beta^n d0 / d. An image with a gain of 0 (it hits a
 *   wall of 0) is no tap. The direct path is a tap only if asked for.
 *   The image count grows as 4 pi (c t)^3 / (3 V): the echo density's
 *   build-up, complete up to the time the order limit reaches.
 *
 * Every table is a pattern at size 1; setSize() scales its times (the
 * "size spreads the taps" control) and keeps the gains. Taps land on whole
 * samples: taps that share one and a group are summed, and taps past the
 * line (maxLength seconds, after the size) are dropped, as are a pattern's
 * taps past maxTaps (setRoom() and setTaps() keep the earliest).
 *
 * Tap groups: every tap is in one of MAX_GROUPS groups (group 0 unless
 * setTaps() or setRoom() says otherwise), and each group's taps of an
 * output are summed and then go through that group's first-order shelf,
 * setGroupFilter(): a gain of `low` at DC and `high` at Nyquist, the pole at
 * `frequency` (bilinear, prewarped), so
 *
 *   H_g(z) = (b0 + b1 z^-1) / (1 + a1 z^-1),  K = tan(pi f / sr),
 *   b0 = (low K + high) / (K + 1),  b1 = (low K - high) / (K + 1),
 *   a1 = (K - 1) / (K + 1)
 *
 * (high 0: a one-pole lowpass; high < low: wall absorption, which an
 * image-source model applies once per reflection, so setRoom() can put each
 * order in its own group). A group with low = high = 1 (the default) is not
 * filtered: its taps add straight into the output, so a table with no
 * filtered group renders exactly as one without groups. The filters are
 * part of the table: setGroupFilter() crossfades like any change, the new
 * table's filters starting from the old one's state.
 *
 * A change to the table while running (any setter but setFadeLength())
 * crossfades from the old table to the new over setFadeLength() samples
 * (default DEFAULT_FADE, sin^2, equal gain), so a size control can move
 * live; a change during a fade waits for it to end. Before the first
 * process() after create() or clear(), or with a fade length of 0, a change
 * applies at once. The getters show the table in use.
 *
 * Cost: one multiply-add per tap per output per sample, plus three
 * multiplies per filtered group used by an output, twice that during a
 * fade. A setter costs a few operations per tap (setRoom(): per image, with
 * a sqrtf and a powf per distinct coefficient of the walls it hits),
 * plus sorting: not for per-block modulation, but fine
 * for a knob, since the fade hides the jump. All of that lands in the call
 * that makes the change; setStagedUpdate() spreads scatter()'s pattern and
 * the table's derive over the following process() calls instead, at most
 * STAGE_TAPS taps of a pattern or one output's table per call.
 *
 * Memory: one DelayLine of maxLength * sr + CHUNK + 1 samples rounded up to
 * a power of two (lands in SDRAM past a few hundred ms), 27 bytes per tap
 * per output (pattern, current and next table) and MAX_GROUPS * CHUNK
 * floats for the groups' sums, sized at create(); nothing is allocated while
 * processing.
 */
class EarlyReflections {
public:
  /** Block process() works on chunks of at most CHUNK frames */
  static constexpr size_t CHUNK = 64;
  static constexpr size_t MAX_OUTPUTS = 2;
  static constexpr size_t DEFAULT_FADE = 1024;
  static constexpr size_t MAX_GROUPS = 4;
  /** A staged scatter() writes at most this many taps of a pattern per process() call */
  static constexpr size_t STAGE_TAPS = 128;

  enum Shape {
    DECAY,
    GATE,
    REVERSE
  };

  /** A shoebox room for setRoom(); positions in metres from one corner */
  struct Room {
    float size[3] = {6.0f, 4.0f, 3.0f};
    float source[3] = {1.5f, 1.3f, 1.2f};
    float listener[3] = {4.1f, 2.2f, 1.5f};
    /** Distance between the two outputs' receivers along x (metres) */
    float spacing = 0.2f;
    /** Pressure reflection coefficient of every wall, 0 to 1 */
    float reflection = 0.8f;
    /**
     * Each wall's own coefficient, 0 to 1, in place of `reflection`: the
     * walls at x = 0, x = Lx, y = 0, y = Ly, z = 0, z = Lz. Negative (the
     * default): `reflection`.
     */
    float walls[6] = {-1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
    /** Highest reflection order */
    int order = 3;
    /** Include the direct path as a tap */
    bool direct = false;
    /** Speed of sound (m/s) */
    float c = 343.0f;
    /**
     * Tap groups by reflection order, 1 to MAX_GROUPS: order n in group
     * min(n, groups) - 1, the direct path in group 0
     */
    int groups = 1;
  };

private:
  struct Table {
    uint32_t* offsets; // outputs * capacity, ascending per output
    float* gains;
    uint8_t* groups;
    size_t count[MAX_OUTPUTS];
    // per group: the shelf, whether it filters at all, and its state per output
    float b0[MAX_GROUPS], b1[MAX_GROUPS], a1[MAX_GROUPS];
    bool filtered[MAX_GROUPS];
    float state[MAX_OUTPUTS][MAX_GROUPS];
    // the filtered groups each output's taps use, a bit per group
    uint32_t active[MAX_OUTPUTS];
  };

  DelayLine<DELAY_INTEGER>* line;
  size_t outputs;
  size_t capacity;  // taps per output
  float sr;
  float maxLength;
  size_t maxOffset;
  float size;
  // the pattern at size 1, ascending in time per output
  float* times;
  float* amps;
  uint8_t* groupOf;
  size_t patternCount[MAX_OUTPUTS];
  float groupLow[MAX_GROUPS], groupHigh[MAX_GROUPS], groupFrequency[MAX_GROUPS];
  float* groupSum; // MAX_GROUPS * CHUNK
  Table tables[2];
  Table* current;
  Table* next;
  size_t fadeLength;
  size_t fadeTotal, fadePosition;
  bool fading, pending, running;
  bool blocked = false;
  // staged changes (setStagedUpdate()): scatter()'s parameters, the next
  // output to scatter (outputs: none) and where in its pattern, and the
  // next output to derive
  bool staged = false;
  size_t scatterCount = 0;
  float scatterLength = 0, scatterCell = 0, scatterRate = 0;
  Shape scatterShape = DECAY;
  uint32_t scatterSeed = 0;
  size_t scatterNext;
  size_t scatterTap = 0;
  RandomSource scatterRng;
  float scatterEnergy = 0;
  bool deriveWanted = false;
  size_t deriveNext = 0;

  EarlyReflections(float sr, float maxLength, size_t maxTaps, size_t outputs)
    : outputs(outputs), capacity(max(maxTaps, (size_t)1)), sr(sr), maxLength(maxLength), size(1),
      fadeLength(DEFAULT_FADE), fadeTotal(0), fadePosition(0), fading(false), pending(false), running(false),
      scatterNext(outputs) {
    maxOffset = (size_t)ceilf(maxLength * sr);
    line = DelayLine<DELAY_INTEGER>::create(maxOffset + CHUNK + 1);
    times = new float[outputs * capacity];
    amps = new float[outputs * capacity];
    groupOf = new uint8_t[outputs * capacity];
    memset(groupOf, 0, outputs * capacity);
    groupSum = new float[MAX_GROUPS * CHUNK];
    for(size_t t = 0; t < 2; ++t){
      tables[t].offsets = new uint32_t[outputs * capacity];
      tables[t].gains = new float[outputs * capacity];
      tables[t].groups = new uint8_t[outputs * capacity];
      memset(tables[t].count, 0, sizeof(tables[t].count));
      memset(tables[t].state, 0, sizeof(tables[t].state));
      memset(tables[t].active, 0, sizeof(tables[t].active));
      for(size_t k = 0; k < MAX_GROUPS; ++k){
        tables[t].b0[k] = 1;
        tables[t].b1[k] = tables[t].a1[k] = 0;
        tables[t].filtered[k] = false;
      }
    }
    for(size_t k = 0; k < MAX_GROUPS; ++k){
      groupLow[k] = groupHigh[k] = 1;
      groupFrequency[k] = 1000;
    }
    memset(patternCount, 0, sizeof(patternCount));
    current = &tables[0];
    next = &tables[1];
  }
  ~EarlyReflections(){
    DelayLine<DELAY_INTEGER>::destroy(line);
    delete[] times;
    delete[] amps;
    delete[] groupOf;
    delete[] groupSum;
    for(size_t t = 0; t < 2; ++t){
      delete[] tables[t].offsets;
      delete[] tables[t].gains;
      delete[] tables[t].groups;
    }
  }

  /**
   * Insert a tap into output c's pattern in time order (after any equal
   * time); a full pattern keeps its earliest taps. False if not kept.
   */
  bool insert(size_t c, float t, float g, size_t group = 0){
    float* tc = times + c * capacity;
    float* ac = amps + c * capacity;
    uint8_t* gc = groupOf + c * capacity;
    size_t n = patternCount[c];
    if(n == capacity){
      if(t >= tc[n - 1])
        return false;
      --n;
    }
    size_t i = n;
    while(i > 0 && tc[i - 1] > t){
      tc[i] = tc[i - 1];
      ac[i] = ac[i - 1];
      gc[i] = gc[i - 1];
      --i;
    }
    tc[i] = t;
    ac[i] = g;
    gc[i] = (uint8_t)min(group, MAX_GROUPS - 1);
    patternCount[c] = n + 1;
    return true;
  }

  /** The pattern at the current size, and the group filters, into table t */
  void derive(Table* t){
    deriveFilters(t);
    for(size_t c = 0; c < outputs; ++c)
      deriveOutput(t, c);
  }

  void deriveFilters(Table* t){
    for(size_t k = 0; k < MAX_GROUPS; ++k){
      const float low = groupLow[k], high = groupHigh[k];
      t->filtered[k] = !(low == 1 && high == 1);
      const float K = tanf((float)M_PI * groupFrequency[k] / sr);
      const float norm = 1.0f / (K + 1);
      t->b0[k] = (low * K + high) * norm;
      t->b1[k] = (low * K - high) * norm;
      t->a1[k] = (K - 1) * norm;
    }
  }

  /** Output c's taps of table t, after deriveFilters(t) */
  void deriveOutput(Table* t, size_t c){
    const float* tc = times + c * capacity;
    const float* ac = amps + c * capacity;
    const uint8_t* gc = groupOf + c * capacity;
    uint32_t* k = t->offsets + c * capacity;
    float* g = t->gains + c * capacity;
    uint8_t* q = t->groups + c * capacity;
    size_t n = 0;
    uint32_t active = 0;
    const float scale = size * sr;
    for(size_t m = 0; m < patternCount[c]; ++m){
      float pos = tc[m] * scale + 0.5f;
      if(!(pos < (float)maxOffset + 1.0f))
        break;
      uint32_t off = (uint32_t)max(pos, 0.0f);
      // a tap of the same group on this sample, among those already there
      size_t j = n;
      while(j > 0 && k[j - 1] == off && q[j - 1] != gc[m])
        --j;
      if(j > 0 && k[j - 1] == off){
        g[j - 1] += ac[m];
      }else{
        k[n] = off;
        g[n] = ac[m];
        q[n] = gc[m];
        if(t->filtered[gc[m]])
          active |= 1u << gc[m];
        ++n;
      }
    }
    t->count[c] = n;
    t->active[c] = active;
  }

  /**
   * The next table's filters continue from the current one's, where both
   * use a group; the groups it doesn't use start from rest
   */
  void carryState(){
    for(size_t c = 0; c < outputs; ++c)
      for(size_t k = 0; k < MAX_GROUPS; ++k)
        next->state[c][k] = (next->active[c] & (1u << k)) ? current->state[c][k] : 0.0f;
  }

  /**
   * Up to `limit` more taps of output scatterNext's scatter() pattern, from
   * the stored parameters, then its unit-energy scale once all are there.
   * The default path calls it with no limit for every output in turn, so it
   * is the same arithmetic staged or not.
   */
  void scatterPart(size_t limit){
    const size_t c = scatterNext;
    const size_t count = scatterCount;
    const float length = scatterLength;
    const float cell = scatterCell;
    const float rate = scatterRate;
    const Shape shape = scatterShape;
    float* tc = times + c * capacity;
    float* ac = amps + c * capacity;
    if(scatterTap == 0){
      scatterRng.setSeed(scatterSeed + (uint32_t)c * 0x9e3779b9u);
      scatterEnergy = 0;
      memset(groupOf + c * capacity, 0, count);
    }
    const size_t end = count - scatterTap > limit ? scatterTap + limit : count;
    RandomSource rng = scatterRng;
    float energy = scatterEnergy;
    for(size_t m = scatterTap; m < end; ++m){
      float t = ((float)m + rng.nextFloat()) * cell;
      uint32_t bits = rng.next();
      float v = expf(rate * (shape == REVERSE ? length - t : t));
      tc[m] = t;
      ac[m] = (bits & 0x80000000u) ? v : -v;
      energy += v * v;
    }
    scatterRng = rng;
    scatterEnergy = energy;
    scatterTap = end;
    if(end < count)
      return;
    if(energy > 0){
      float scale = 1.0f / sqrtf(energy);
      for(size_t m = 0; m < count; ++m)
        ac[m] *= scale;
    }
    patternCount[c] = count;
    scatterTap = 0;
    ++scatterNext;
  }

  /** The staged scatter() taps not yet written, at once */
  void finishScatter(){
    while(scatterNext < outputs)
      scatterPart(capacity);
  }

  /**
   * One step of a staged change, at the start of process(): the next
   * STAGE_TAPS taps of a scatter() pattern; else, once no fade runs (the
   * fade renders the next table), the next output's taps of the next table. After the
   * last output's taps the new table starts its fade, or applies with a
   * fade length of 0. A change during the steps starts the taps again from
   * output 0, so the table always comes from one pattern and size.
   */
  void step(){
    if(scatterNext < outputs){
      scatterPart(STAGE_TAPS);
      return;
    }
    if(!deriveWanted || fading)
      return;
    if(deriveNext == 0)
      deriveFilters(next);
    deriveOutput(next, deriveNext++);
    if(deriveNext < outputs)
      return;
    deriveWanted = false;
    carryState();
    if(fadeLength == 0){
      swapTables();
    }else{
      fading = true;
      fadeTotal = fadeLength;
      fadePosition = 0;
    }
  }

  /** Apply the pattern: at once, or by a fade, or after the fade running */
  void update(){
    if(staged && running){
      // step() derives the table over the next process() calls
      deriveWanted = true;
      deriveNext = 0;
      return;
    }
    if(fading){
      pending = true;
      return;
    }
    derive(next);
    carryState();
    if(!running || fadeLength == 0){
      swapTables();
    }else{
      fading = true;
      fadeTotal = fadeLength;
      fadePosition = 0;
    }
  }

  void swapTables(){
    Table* t = current;
    current = next;
    next = t;
  }

  void endFade(){
    swapTables();
    fading = false;
    if(pending){
      pending = false;
      update();
    }
  }

  /** out[i] += g x(first + i), wrapping */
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

  /**
   * out[i] += g[0] p[0][i] + ... + g[3] p[3][i]: four taps in one pass, four
   * samples at a time, so out is loaded and stored once per four taps and
   * the four sums are independent (the Cortex-M7 doesn't wait on one
   * multiply-add's result for the next)
   */
  static void accumulate4(const float* const* p, const float* g, float* out, size_t len){
    const float* p0 = p[0];
    const float* p1 = p[1];
    const float* p2 = p[2];
    const float* p3 = p[3];
    const float g0 = g[0], g1 = g[1], g2 = g[2], g3 = g[3];
    size_t i = 0;
    for(; i + 4 <= len; i += 4){
      float o0 = out[i], o1 = out[i + 1], o2 = out[i + 2], o3 = out[i + 3];
      o0 += g0 * p0[i]; o1 += g0 * p0[i + 1]; o2 += g0 * p0[i + 2]; o3 += g0 * p0[i + 3];
      o0 += g1 * p1[i]; o1 += g1 * p1[i + 1]; o2 += g1 * p1[i + 2]; o3 += g1 * p1[i + 3];
      o0 += g2 * p2[i]; o1 += g2 * p2[i + 1]; o2 += g2 * p2[i + 2]; o3 += g2 * p2[i + 3];
      o0 += g3 * p3[i]; o1 += g3 * p3[i + 1]; o2 += g3 * p3[i + 2]; o3 += g3 * p3[i + 3];
      out[i] = o0; out[i + 1] = o1; out[i + 2] = o2; out[i + 3] = o3;
    }
    for(; i < len; ++i)
      out[i] += g0 * p0[i] + g1 * p1[i] + g2 * p2[i] + g3 * p3[i];
  }

  /**
   * accumulate() of every tap, four at a time where none of the four
   * wraps round the line; a tap that wraps goes on its own
   */
  static void renderBlocked(const float* data, size_t mask, size_t base, const uint32_t* k, const float* g,
                            size_t count, float* out, size_t len){
    size_t m = 0;
    while(m < count){
      const float* p[4];
      size_t j = 0;
      for(; j < 4 && m + j < count; ++j){
        const size_t start = (base - k[m + j]) & mask;
        if(start + len > mask + 1)
          break;
        p[j] = data + start;
      }
      if(j == 4){
        accumulate4(p, g + m, out, len);
        m += 4;
      }else{
        accumulate(data, mask, base - k[m], g[m], out, len);
        ++m;
      }
    }
  }

  /** Output c of table t for the chunk, the last len samples written */
  void render(Table* t, size_t c, float* out, size_t len){
    const float* data = line->getData();
    const size_t mask = line->getSize() - 1;
    const size_t base = line->getWriteIndex() - len;
    const uint32_t* k = t->offsets + c * capacity;
    const float* g = t->gains + c * capacity;
    memset(out, 0, len * sizeof(float));
    const uint32_t active = t->active[c];
    if(active == 0){
      if(blocked){
        renderBlocked(data, mask, base, k, g, t->count[c], out, len);
        return;
      }
      for(size_t m = 0; m < t->count[c]; ++m)
        accumulate(data, mask, base - k[m], g[m], out, len);
      return;
    }
    // unfiltered groups straight into out, filtered ones into their sums
    const uint8_t* q = t->groups + c * capacity;
    float* sums[MAX_GROUPS];
    for(size_t j = 0; j < MAX_GROUPS; ++j){
      sums[j] = (active & (1u << j)) ? groupSum + j * CHUNK : out;
      if(sums[j] != out)
        memset(sums[j], 0, len * sizeof(float));
    }
    for(size_t m = 0; m < t->count[c]; ++m)
      accumulate(data, mask, base - k[m], g[m], sums[q[m]], len);
    for(size_t j = 0; j < MAX_GROUPS; ++j){
      if(!(active & (1u << j)))
        continue;
      const float b0 = t->b0[j], b1 = t->b1[j], a1 = t->a1[j];
      const float* x = sums[j];
      float s = t->state[c][j];
      for(size_t i = 0; i < len; ++i){
        float y = b0 * x[i] + s;
        s = b1 * x[i] - a1 * y;
        out[i] += y;
      }
      t->state[c][j] = s;
    }
  }

  static float clampf(float x, float lo, float hi){
    return x < lo ? lo : x > hi ? hi : x;
  }

  /**
   * The product of beta[w]^hits[w] over the six walls. Walls of the same
   * coefficient share one powf() of their summed hits, so with every wall
   * alike it is powf(beta, n), the order-n gain, to the bit.
   */
  static float wallGain(const float* beta, const int* hits){
    float base[6];
    int power[6];
    int m = 0;
    for(int w = 0; w < 6; ++w){
      if(hits[w] == 0)
        continue;
      int p = 0;
      while(p < m && base[p] != beta[w])
        ++p;
      if(p == m){
        base[m] = beta[w];
        power[m++] = 0;
      }
      power[p] += hits[w];
    }
    float g = 1.0f;
    for(int p = 0; p < m; ++p)
      g *= powf(base[p], (float)power[p]);
    return g;
  }

  /** Hits of image i on an axis's walls at 0 and at l */
  static void wallHits(int i, int* low, int* high){
    const int far = (abs(i) + 1) / 2, near = abs(i) / 2;
    *high = i > 0 ? far : near;
    *low = i > 0 ? near : far;
  }

  /** Image coordinate i along an axis of length l, source at s */
  static float image(int i, float l, float s){
    return (i & 1) ? (float)(i + 1) * l - s : (float)i * l + s;
  }

public:
  /**
   * Output c's pattern: n taps at times (seconds, at size 1) with gains, in
   * groups (0 to MAX_GROUPS - 1; NULL: all in group 0)
   */
  void setTaps(size_t c, const float* t, const float* g, size_t n, const uint8_t* groups = NULL){
    if(c >= outputs)
      return;
    finishScatter();
    patternCount[c] = 0;
    for(size_t m = 0; m < n; ++m)
      insert(c, max(t[m], 0.0f), g[m], groups ? groups[m] : 0);
    update();
  }
  /** The same taps on every output */
  void setTaps(const float* t, const float* g, size_t n, const uint8_t* groups = NULL){
    scatterNext = outputs;
    scatterTap = 0;
    for(size_t c = 0; c < outputs; ++c){
      patternCount[c] = 0;
      for(size_t m = 0; m < n; ++m)
        insert(c, max(t[m], 0.0f), g[m], groups ? groups[m] : 0);
    }
    update();
  }

  /**
   * Group `group`'s shelf: gain `low` at DC, `high` at Nyquist, the pole at
   * `frequency` Hz (clamped to 1 Hz to 0.49 sr); low = high = 1 (the
   * default) leaves the group unfiltered
   */
  void setGroupFilter(size_t group, float low, float high, float frequency){
    if(group >= MAX_GROUPS)
      return;
    frequency = clampf(frequency, 1.0f, 0.49f * sr);
    if(low == groupLow[group] && high == groupHigh[group] && frequency == groupFrequency[group])
      return;
    groupLow[group] = low;
    groupHigh[group] = high;
    groupFrequency[group] = frequency;
    update();
  }
  /** As set, not necessarily the table in use (during a fade or a wait) */
  float getGroupLow(size_t group) const {
    return group < MAX_GROUPS ? groupLow[group] : 1;
  }
  float getGroupHigh(size_t group) const {
    return group < MAX_GROUPS ? groupHigh[group] : 1;
  }
  float getGroupFrequency(size_t group) const {
    return group < MAX_GROUPS ? groupFrequency[group] : 0;
  }
  /** The table in use's filter coefficients for a group (b0, b1, a1) */
  void getGroupCoefficients(size_t group, float* b0, float* b1, float* a1) const {
    group = min(group, MAX_GROUPS - 1);
    *b0 = current->b0[group];
    *b1 = current->b1[group];
    *a1 = current->a1[group];
  }

  /**
   * `count` seeded taps (at most maxTaps) over `length` seconds, one per
   * grid cell of length / count, with the envelope `shape` (t60 for DECAY
   * and REVERSE; INFINITY or GATE for flat), unit energy per output
   */
  void scatter(size_t count, float length, Shape shape, float t60, uint32_t seed){
    count = min(count, capacity);
    length = max(length, 0.0f);
    scatterCount = count;
    scatterLength = length;
    scatterCell = count ? length / count : 0;
    scatterRate = shape != GATE && t60 > 0 && std::isfinite(t60) ? -6.907755279f / t60 : 0.0f; // ln(10^-3)
    scatterShape = shape;
    scatterSeed = seed;
    scatterNext = 0;
    scatterTap = 0;
    if(!(staged && running))
      finishScatter();
    update();
  }

  /**
   * The image sources of a shoebox room up to room.order, within maxLength
   * seconds at size 1, the earliest maxTaps per output. Positions are
   * clamped inside the room. Returns the taps kept for output 0.
   */
  size_t setRoom(const Room& room){
    float l[3], s[3], r[3];
    for(int a = 0; a < 3; ++a){
      l[a] = max(room.size[a], 0.01f);
      s[a] = clampf(room.source[a], 0.0f, l[a]);
      r[a] = clampf(room.listener[a], 0.0f, l[a]);
    }
    float beta[6];
    for(int w = 0; w < 6; ++w)
      beta[w] = clampf(room.walls[w] < 0 ? room.reflection : room.walls[w], 0.0f, 1.0f);
    int hits[6];
    const float c0 = max(room.c, 1.0f);
    const float d0 = max(sqrtf((s[0] - r[0]) * (s[0] - r[0]) + (s[1] - r[1]) * (s[1] - r[1]) +
                               (s[2] - r[2]) * (s[2] - r[2])), 0.01f);
    const float reach = maxLength * c0;
    const int order = max(room.order, 0);
    const int groups = clamp(room.groups, 1, (int)MAX_GROUPS);
    scatterNext = outputs;
    scatterTap = 0;
    for(size_t c = 0; c < outputs; ++c){
      patternCount[c] = 0;
      float rx = outputs > 1 ? r[0] + ((float)c - 0.5f * (outputs - 1)) * room.spacing : r[0];
      for(int i = -order; i <= order; ++i){
        float dx = image(i, l[0], s[0]) - rx;
        int oi = abs(i);
        wallHits(i, &hits[0], &hits[1]);
        for(int j = oi - order; j <= order - oi; ++j){
          float dy = image(j, l[1], s[1]) - r[1];
          int oj = oi + abs(j);
          wallHits(j, &hits[2], &hits[3]);
          for(int k = oj - order; k <= order - oj; ++k){
            int n = oj + abs(k);
            if(n == 0 && !room.direct)
              continue;
            float dz = image(k, l[2], s[2]) - r[2];
            float d = sqrtf(dx * dx + dy * dy + dz * dz);
            if(d > reach)
              continue;
            wallHits(k, &hits[4], &hits[5]);
            const float w = wallGain(beta, hits);
            if(w == 0)
              continue;
            float g = w * d0 / max(d, 0.01f);
            insert(c, d / c0, g, (size_t)(min(max(n, 1), groups) - 1));
          }
        }
      }
    }
    update();
    return patternCount[0];
  }

  /** Scale the pattern's times (0.01 to 16; default 1), keeping the gains */
  void setSize(float scale){
    scale = clampf(scale, 0.01f, 16.0f);
    if(scale != size){
      size = scale;
      update();
    }
  }
  float getSize() const {
    return size;
  }
  /**
   * Render four taps per pass over the chunk instead of one (tables with no
   * filtered group; a filtered table renders as before). The same sums in
   * another order, so the output differs from the default by float
   * rounding; on the Cortex-M7 it takes about a third of the instructions
   * per tap. Off by default.
   */
  void setBlockedRender(bool on){
    blocked = on;
  }
  bool isBlockedRender() const {
    return blocked;
  }
  /**
   * Spread a change made while running over the process() calls that
   * follow, so no call carries all of it: a scatter() of n taps takes
   * ceil(n / STAGE_TAPS) calls per output for the patterns, then one per
   * output for the taps (six for 256 taps on 2 outputs); a size,
   * setTaps(), setRoom() or filter change, the taps' calls alone. The pattern steps
   * may run during a fade; the taps wait for its end, as a change during a
   * fade does. The new table then fades in (or applies, with a fade length
   * of 0) in the call of the last step: the same table and fade as by
   * default, that many calls later. Before
   * the first process(), a change still applies at once. Off by default;
   * turning it off completes a staged change at once.
   */
  void setStagedUpdate(bool on){
    if(on == staged)
      return;
    staged = on;
    if(!on){
      finishScatter();
      if(deriveWanted){
        deriveWanted = false;
        update();
      }
    }
  }
  bool isStagedUpdate() const {
    return staged;
  }
  /** A staged change is still being worked through */
  bool isStaging() const {
    return scatterNext < outputs || deriveWanted;
  }
  /** Crossfade length for table changes, in samples; 0 changes at once */
  void setFadeLength(size_t samples){
    fadeLength = samples;
  }
  size_t getFadeLength() const {
    return fadeLength;
  }
  bool isFading() const {
    return fading;
  }

  size_t getOutputs() const {
    return outputs;
  }
  size_t getMaxTaps() const {
    return capacity;
  }
  /** Taps of output c in the pattern, before rounding, merging and the size */
  size_t getPatternCount(size_t c) const {
    return c < outputs ? patternCount[c] : 0;
  }
  float getPatternTime(size_t c, size_t m) const {
    return times[c * capacity + m];
  }
  float getPatternGain(size_t c, size_t m) const {
    return amps[c * capacity + m];
  }
  size_t getPatternGroup(size_t c, size_t m) const {
    return groupOf[c * capacity + m];
  }
  /** Taps of output c in the table in use */
  size_t getTapCount(size_t c) const {
    return c < outputs ? current->count[c] : 0;
  }
  /** Delay of tap m of output c, in samples */
  uint32_t getTapOffset(size_t c, size_t m) const {
    return current->offsets[c * capacity + m];
  }
  float getTapGain(size_t c, size_t m) const {
    return current->gains[c * capacity + m];
  }
  size_t getTapGroup(size_t c, size_t m) const {
    return current->groups[c * capacity + m];
  }
  float getSampleRate() const {
    return sr;
  }
  /** Longest tap delay in seconds */
  float getMaxLength() const {
    return maxLength;
  }
  /**
   * Clear the line and the group filters; a fade running completes at once,
   * and the next change before process() applies at once
   */
  void clear(){
    line->clear();
    memset(tables[0].state, 0, sizeof(tables[0].state));
    memset(tables[1].state, 0, sizeof(tables[1].state));
    if(fading){
      fading = false;
      swapTables();
      if(pending){
        pending = false;
        derive(next);
        swapTables();
      }
    }
    finishScatter();
    if(deriveWanted){
      deriveWanted = false;
      derive(next);
      swapTables();
    }
    running = false;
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
  /** Output 0 over the shorter of input and output; the rest of output is left as it was */
  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }
  /** The first n outputs (at most getOutputs()) */
  void process(const float* in, float* const* outs, size_t len, size_t n){
    n = min(n, outputs);
    running = true;
    if(staged)
      step();
    float buf[MAX_OUTPUTS][CHUNK];
    float other[CHUNK];
    float fade[CHUNK];
    for(size_t done = 0; done < len;){
      size_t m = min(CHUNK, len - done);
      if(fading)
        m = min(m, fadeTotal - fadePosition);
      line->write(in + done, m);
      if(fading){
        const float inc = 1.0f / fadeTotal;
        for(size_t i = 0; i < m; ++i){
          float s = TimeChange<DELAY_INTEGER>::quarterSine((fadePosition + i + 1) * inc);
          fade[i] = s * s;
        }
      }
      for(size_t c = 0; c < n; ++c){
        render(current, c, buf[c], m);
        if(fading){
          render(next, c, other, m);
          float* a = buf[c];
          for(size_t i = 0; i < m; ++i)
            a[i] += fade[i] * (other[i] - a[i]);
        }
      }
      for(size_t c = 0; c < n; ++c)
        memcpy(outs[c] + done, buf[c], m * sizeof(float));
      done += m;
      if(fading){
        fadePosition += m;
        if(fadePosition >= fadeTotal)
          endFade();
      }
    }
  }

  /**
   * Taps up to maxLength seconds (after setSize()), at most maxTaps per
   * output, with 1 or 2 outputs; the table starts empty
   */
  static EarlyReflections* create(float sr, float maxLength, size_t maxTaps, size_t outputs = 1){
    size_t n = outputs < 1 ? 1 : outputs > MAX_OUTPUTS ? MAX_OUTPUTS : outputs;
    return new EarlyReflections(sr, max(maxLength, 0.0f), maxTaps, n);
  }
  static void destroy(EarlyReflections* obj){
    delete obj;
  }
};

#endif /* __EarlyReflections_h__ */
