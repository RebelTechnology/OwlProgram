#ifndef __AdditiveBank_h__
#define __AdditiveBank_h__

#include <stdint.h>
#include "basicmaths.h"
#include "FloatArray.h"
#include "Oscillator.h"

/**
 * A bank of N sine partials (additive synthesis), each at a ratio of the
 * fundamental with its own amplitude, and optionally a breakpoint envelope
 * of ratio and amplitude from an analysis file (loadAnalysis()).
 *
 * Each partial is a recursive sine, the "magic circle" (Gordon and Smith
 * 1985):
 *
 *   out += a y,   x' = x - e y,   y' = y + e x',   e = 2 sin(w / 2)
 *
 * three multiply-adds per partial per sample, four with an amplitude ramp
 * (partials go in fours, which share the output's load and store). With
 * y = sin(theta), x holds
 * cos(theta - w / 2), and x^2 + y^2 - e x y = cos^2(w / 2) exactly: the map
 * has determinant 1, so the level neither grows nor decays, and its
 * frequency is set by e, well conditioned down to DC (where the direct
 * two-pole form, 2 cos(w), loses its frequency in single precision).
 * Rounding still walks the level, so at the start of every generate() call
 * each sounding partial is put back on the unit orbit by one Newton step on
 * that invariant; the level then stays within about 1e-6 of its set value
 * however long the bank runs (ten minutes: under 1e-6 dB), and the phase
 * advances at the float e's frequency: within 0.001 cents of the set one,
 * but near Nyquist, where e nears 2 and its float steps are coarse, only
 * within a few 1e-6 (under 0.01 cents).
 *
 * A frequency change keeps the phase: theta is recovered from (x, y) and the
 * old e, and x is set from it for the new e. e comes from an 11th-order
 * Taylor sine (within 6e-8 up to Nyquist), so retuning costs a polynomial,
 * a square root and a division per partial per call, only for the partials
 * whose frequency changed; otherwise a call costs a Newton step (about ten
 * operations) per sounding partial.
 *
 * Nyquist culling: each call, a partial at or above the cutoff
 * (setCutoff(), at most fs / 2) is silent. Rounding in the recursion walks
 * each partial's phase, a skirt of noise around it that rises with its
 * frequency, as cos(w / 2) falls (at 48 kHz, its power off the partial's
 * lobe re the partial: -130 dB at 5 kHz, -95 dB at 20 kHz, -93 dB at
 * 0.49 fs, -78 dB 27 Hz below Nyquist). The default cutoff, 0.49 fs, leaves
 * out that last, noisiest and inaudible 1% below Nyquist. One that crosses it
 * after a pitch change fades out over that call at its old frequency, so it
 * never sounds above the cutoff; one that comes back below it fades in. A
 * silent partial costs nothing per sample: only the sounding ones are
 * processed (getActiveCount()).
 *
 * Changes (setFrequency(), the partial setters, the envelope time) take
 * effect over the next generate() call: each partial's frequency steps at its
 * start, phase-continuous, and its amplitude moves linearly across it, from
 * the value it reached to the new target, so block-rate changes add no step.
 * reset() also snaps the amplitudes to their targets for the next call.
 * generate(float) and generate(float fm) are one-sample calls, which do that
 * per-call work every sample: use the block calls.
 *
 * Analysis files: a flat float array (as stored in a resource),
 *
 *   P, N_0 ... N_{P-1}, then for each partial k, N_k breakpoints of
 *   (time s, frequency ratio re the fundamental, amplitude)
 *
 * with times non-decreasing within a partial. The bank keeps a pointer into
 * the array (it is not copied), so it must outlive the bank's use of it.
 * Each call's target is the envelope at the end of the call, linearly
 * interpolated, held at the first and last breakpoints, times the partial's
 * gain (setAmplitude(); 1 after loading). The envelope's time starts at 0 on
 * trigger() or reset() and advances at setEnvelopeRate() (1: real time).
 * A breakpoint on a call boundary is met exactly at that sample.
 *
 * Memory: 14 words per partial, allocated by create(); nothing while
 * processing.
 */
class AdditiveBank : public Oscillator {
public:
  static constexpr float MAX_CUTOFF = 0.5f; // of fs
  static constexpr float DEFAULT_CUTOFF = 0.49f; // of fs

private:
  // what the per-sample loop reads
  struct State {
    float x, y; // y = sin(theta), x = cos(theta - w / 2)
    float e;    // 2 sin(w / 2)
    float amp;  // the amplitude reached
  };
  struct Partial {
    float ich;         // 1 / cos(w / 2) of e
    float ratio, gain; // set ratio and amplitude
    float hz;          // the frequency of the last call
    const float* env;  // breakpoints (time, ratio, amplitude), or none
    uint32_t points, seg;
  };
  float sr;
  size_t size;
  size_t count = 0;  // partials in use
  size_t span = 0;   // partials to visit: count, or more while dropped ones fade
  size_t active = 0; // partials processed by the last call
  float freq = 0;
  float cutoff;
  float rate = 1;
  uint32_t whole = 0; // envelope time, samples
  float frac = 0;
  bool snap = false;
  bool rated = false; // the sample rate changed: retune every partial
  State* state;
  Partial* partial;
  uint32_t* list;
  float* ramp;
  float* goal;

  AdditiveBank(float sr, size_t size, State* state, Partial* partial, uint32_t* list,
               float* ramp, float* goal)
    : sr(sr), size(size), cutoff(DEFAULT_CUTOFF * sr), state(state), partial(partial),
      list(list), ramp(ramp), goal(goal) {
    for(size_t k = 0; k < size; ++k){
      state[k] = {1, 0, 0, 0};
      partial[k] = {1, (float)(k + 1), 0, 0, nullptr, 0, 0};
    }
  }

  /** sin(u) for |u| <= pi / 2, by its Taylor series to u^11 */
  static float sine(float u){
    float u2 = u * u;
    return u * (1 + u2 * (-1.0f / 6 + u2 * (1.0f / 120 + u2 * (-1.0f / 5040 +
                u2 * (1.0f / 362880 + u2 * (-1.0f / 39916800))))));
  }

  /**
   * Puts partial k on the unit orbit, retuned to e. Written in x - y and
   * 2 - e (exact in float for e >= 1), so that near Nyquist, where
   * cos(w / 2) is small, neither the invariant nor cos(theta) loses its
   * precision to cancellation.
   */
  void retune(size_t k, float e){
    State& s = state[k];
    Partial& p = partial[k];
    float d = s.x - s.y;
    float m = 2 - s.e;
    if(e == s.e){
      // (x^2 + y^2 - e x y) / cos^2(w / 2)
      float inv = (d * d + m * s.x * s.y) * p.ich * p.ich;
      float g = 1.5f - 0.5f * inv;
      s.x *= g;
      s.y *= g;
    }else{
      float c = (d + 0.5f * m * s.y) * p.ich; // cos(theta)
      float y = s.y;
      float g = 1.5f - 0.5f * (c * c + y * y);
      c *= g;
      y *= g;
      float ch = 0.5f * sqrtf(max((2 - e) * (2 + e), 1e-12f));
      s.x = c * ch + y * 0.5f * e;
      s.y = y;
      s.e = e;
      p.ich = 1 / ch;
    }
  }

  float envelopeTime() const {
    return ((float)whole + frac) / sr;
  }

  /** Partial k's envelope at time t: its ratio and amplitude */
  void envelope(Partial& p, float t, float& r, float& a){
    const float* e = p.env;
    uint32_t last = p.points - 1;
    while(p.seg < last && e[3 * (p.seg + 1)] <= t)
      p.seg++;
    const float* b = e + 3 * p.seg;
    if(p.seg == last || t <= b[0]){
      r = b[1];
      a = b[2];
    }else{
      float d = b[3] - b[0];
      float m = d > 0 ? (t - b[0]) / d : 1;
      r = b[1] + m * (b[4] - b[1]);
      a = b[2] + m * (b[5] - b[2]);
    }
  }

  void render(float* out, size_t n, float scale){
    for(size_t i = 0; i < n; ++i)
      out[i] = 0;
    if(n == 0)
      return;
    frac += n * rate;
    uint32_t step = (uint32_t)frac;
    whole += step;
    frac -= step;
    const float t = envelopeTime();
    const float inv = 1.0f / n;
    const float lim = cutoff;
    const float w = (float)M_PI / sr;
    size_t visit = max(span, count);
    size_t hi = 0;
    active = 0;
    for(size_t k = 0; k < visit; ++k){
      State& s = state[k];
      Partial& p = partial[k];
      float target = 0, f = p.hz;
      if(k < count){
        float r = p.ratio, a = 1;
        if(p.env)
          envelope(p, t, r, a);
        f = freq * scale * r;
        target = p.gain * a;
      }
      bool culled = !(fabsf(f) < lim);
      if(culled)
        target = 0;
      if(snap)
        s.amp = target;
      if(s.amp == 0 && target == 0)
        continue;
      // a culled partial fades out at the frequency it had
      if(culled || (f == p.hz && !rated))
        retune(k, s.e);
      else{
        retune(k, 2 * sine(w * f));
        p.hz = f;
      }
      list[active] = (uint32_t)k;
      ramp[active] = (target - s.amp) * inv;
      goal[active] = target;
      active++;
      hi = k + 1;
    }
    span = hi;
    snap = false;
    rated = false;
    size_t j = 0;
    // four partials at a time: four independent recurrences hide the
    // multiply-add latency each one's x -> y -> x chain waits on
    for(; j + 3 < active; j += 4){
      State& a = state[list[j]];
      State& b = state[list[j + 1]];
      State& c = state[list[j + 2]];
      State& d = state[list[j + 3]];
      float xa = a.x, ya = a.y, ea = a.e, ga = a.amp, da = ramp[j];
      float xb = b.x, yb = b.y, eb = b.e, gb = b.amp, db = ramp[j + 1];
      float xc = c.x, yc = c.y, ec = c.e, gc = c.amp, dc = ramp[j + 2];
      float xd = d.x, yd = d.y, ed = d.e, gd = d.amp, dd = ramp[j + 3];
      if(da == 0 && db == 0 && dc == 0 && dd == 0){
        for(size_t i = 0; i < n; ++i){
          out[i] += (ga * ya + gb * yb) + (gc * yc + gd * yd);
          xa -= ea * ya;
          xb -= eb * yb;
          xc -= ec * yc;
          xd -= ed * yd;
          ya += ea * xa;
          yb += eb * xb;
          yc += ec * xc;
          yd += ed * xd;
        }
      }else{
        for(size_t i = 0; i < n; ++i){
          out[i] += (ga * ya + gb * yb) + (gc * yc + gd * yd);
          xa -= ea * ya;
          xb -= eb * yb;
          xc -= ec * yc;
          xd -= ed * yd;
          ya += ea * xa;
          yb += eb * xb;
          yc += ec * xc;
          yd += ed * xd;
          ga += da;
          gb += db;
          gc += dc;
          gd += dd;
        }
      }
      a.amp = goal[j];
      b.amp = goal[j + 1];
      c.amp = goal[j + 2];
      d.amp = goal[j + 3];
      a.x = xa;
      a.y = ya;
      b.x = xb;
      b.y = yb;
      c.x = xc;
      c.y = yc;
      d.x = xd;
      d.y = yd;
    }
    for(; j + 1 < active; j += 2){
      State& a = state[list[j]];
      State& b = state[list[j + 1]];
      float xa = a.x, ya = a.y, ea = a.e, ga = a.amp, da = ramp[j];
      float xb = b.x, yb = b.y, eb = b.e, gb = b.amp, db = ramp[j + 1];
      if(da == 0 && db == 0){
        for(size_t i = 0; i < n; ++i){
          out[i] += ga * ya + gb * yb;
          xa -= ea * ya;
          ya += ea * xa;
          xb -= eb * yb;
          yb += eb * xb;
        }
      }else{
        for(size_t i = 0; i < n; ++i){
          out[i] += ga * ya + gb * yb;
          xa -= ea * ya;
          ya += ea * xa;
          xb -= eb * yb;
          yb += eb * xb;
          ga += da;
          gb += db;
        }
      }
      a.x = xa;
      a.y = ya;
      a.amp = goal[j];
      b.x = xb;
      b.y = yb;
      b.amp = goal[j + 1];
    }
    if(j < active){
      State& a = state[list[j]];
      float xa = a.x, ya = a.y, ea = a.e, ga = a.amp, da = ramp[j];
      for(size_t i = 0; i < n; ++i){
        out[i] += ga * ya;
        xa -= ea * ya;
        ya += ea * xa;
        ga += da;
      }
      a.x = xa;
      a.y = ya;
      a.amp = goal[j];
    }
  }

public:
  using Oscillator::generate;

  size_t getSize() const {
    return size;
  }
  /** Partials in use, at most getSize(); dropped ones fade over the next call */
  void setPartialCount(size_t n){
    count = min(n, size);
  }
  size_t getPartialCount() const {
    return count;
  }
  /** Partials processed by the last call: in use, below the cutoff and not
   * silent, or fading out */
  size_t getActiveCount() const {
    return active;
  }
  void setPartial(size_t k, float ratio, float amplitude){
    if(k < size){
      partial[k].ratio = ratio;
      partial[k].gain = amplitude;
    }
  }
  void setRatio(size_t k, float ratio){
    if(k < size)
      partial[k].ratio = ratio;
  }
  float getRatio(size_t k) const {
    return k < size ? partial[k].ratio : 0;
  }
  /** Partial k's amplitude (with an analysis loaded, its gain on the envelope) */
  void setAmplitude(size_t k, float amplitude){
    if(k < size)
      partial[k].gain = amplitude;
  }
  float getAmplitude(size_t k) const {
    return k < size ? partial[k].gain : 0;
  }
  /** The first n partials at the amplitudes given, and n in use */
  void setAmplitudes(const float* amplitudes, size_t n){
    n = min(n, size);
    for(size_t k = 0; k < n; ++k)
      partial[k].gain = amplitudes[k];
    count = n;
  }
  /**
   * The first n partials at the ratios of a stiff string,
   * k sqrt(1 + B k^2), k = 1..n (B = 0: harmonic), and n in use;
   * amplitudes are kept.
   */
  void setHarmonics(size_t n, float inharmonicity = 0){
    n = min(n, size);
    for(size_t k = 0; k < n; ++k){
      float h = (float)(k + 1);
      partial[k].ratio = h * sqrtf(1 + inharmonicity * h * h);
    }
    count = n;
  }
  /** The frequency partial k had over the last call, Hz (its cull test's) */
  float getPartialFrequency(size_t k) const {
    return k < size ? partial[k].hz : 0;
  }

  /** The fundamental, Hz; every partial is at its ratio of it */
  void setFrequency(float hz){
    freq = hz;
  }
  float getFrequency(){
    return freq;
  }
  void setSampleRate(float value){
    if(value > 0){
      // the cutoff keeps its fraction of fs
      cutoff *= value / sr;
      sr = value;
      rated = true;
    }
  }
  float getSampleRate() const {
    return sr;
  }
  /** Partials at or above hz are silent (at most fs / 2; DEFAULT_CUTOFF fs
   * until set) */
  void setCutoff(float hz){
    cutoff = clamp(hz, 0.0f, MAX_CUTOFF * sr);
  }
  float getCutoff() const {
    return cutoff;
  }

  /**
   * Envelopes from an analysis array (see the class notes): P partials in
   * use, each on its breakpoints with gain 1, and the envelope time at 0.
   * False, and the bank unchanged, if the array is malformed, longer or
   * shorter than its counts, or has more partials than the bank.
   */
  bool loadAnalysis(const float* data, size_t len){
    if(data == nullptr || len < 1)
      return false;
    float pf = data[0];
    if(!(pf >= 1 && pf <= (float)size) || pf != (float)(size_t)pf)
      return false;
    size_t np = (size_t)pf;
    if(len < 1 + np)
      return false;
    size_t at = 1 + np;
    for(size_t k = 0; k < np; ++k){
      float nf = data[1 + k];
      if(!(nf >= 1 && nf < 16777216.0f) || nf != (float)(size_t)nf)
        return false;
      size_t pts = (size_t)nf;
      if(at + 3 * pts > len)
        return false;
      const float* e = data + at;
      for(size_t i = 0; i < pts; ++i){
        float tm = e[3 * i], r = e[3 * i + 1], a = e[3 * i + 2];
        if(!(fabsf(tm) < 1e30f && fabsf(r) < 1e30f && fabsf(a) < 1e30f))
          return false;
        if(i > 0 && !(tm >= e[3 * i - 3]))
          return false;
      }
      at += 3 * pts;
    }
    if(at != len)
      return false;
    at = 1 + np;
    for(size_t k = 0; k < np; ++k){
      Partial& p = partial[k];
      p.env = data + at;
      p.points = (uint32_t)data[1 + k];
      p.seg = 0;
      p.gain = 1;
      at += 3 * p.points;
    }
    for(size_t k = np; k < size; ++k)
      partial[k].env = nullptr;
    count = np;
    trigger();
    return true;
  }
  /** Back to the set ratios and amplitudes, without envelopes */
  void clearAnalysis(){
    for(size_t k = 0; k < size; ++k)
      partial[k].env = nullptr;
  }
  bool hasAnalysis() const {
    return size > 0 && partial[0].env != nullptr;
  }
  /** The envelopes from time 0 */
  void trigger(){
    whole = 0;
    frac = 0;
    for(size_t k = 0; k < size; ++k)
      partial[k].seg = 0;
  }
  /** Envelope time per second of output (>= 0; 1 plays the analysis as is) */
  void setEnvelopeRate(float r){
    rate = max(r, 0.0f);
  }
  float getEnvelopeRate() const {
    return rate;
  }
  /** Seconds into the envelopes, at the end of the last call */
  float getEnvelopeTime() const {
    return envelopeTime();
  }

  /** Every partial to phase ratio x phase (radians), its last call's ratio */
  void setPhase(float phase){
    for(size_t k = 0; k < size; ++k){
      Partial& p = partial[k];
      float r = freq != 0 && p.hz != 0 ? p.hz / freq : p.ratio;
      float th = r * phase;
      float c = cosf(th), y = sinf(th);
      state[k].y = y;
      state[k].x = c / p.ich + y * 0.5f * state[k].e;
    }
  }
  /** Partial 0's phase, in [0, 2 pi) */
  float getPhase(){
    const State& s = state[0];
    const Partial& p = partial[0];
    float th = atan2f(s.y, (s.x - s.y + 0.5f * (2 - s.e) * s.y) * p.ich);
    return th < 0 ? th + 2 * (float)M_PI : th;
  }
  /** Every phase to 0, the envelopes from time 0, and the amplitudes at
   * their targets (no ramp) on the next call */
  void reset(){
    for(size_t k = 0; k < size; ++k){
      state[k].y = 0;
      state[k].x = 1 / partial[k].ich;
    }
    trigger();
    snap = true;
  }

  void generate(FloatArray output){
    render(output.getData(), output.getSize(), 1);
  }
  /** A block with the fundamental scaled by 1 + the mean of fm over it */
  void generate(FloatArray output, FloatArray fm){
    size_t n = min(output.getSize(), fm.getSize());
    float m = 0;
    for(size_t i = 0; i < n; ++i)
      m += fm[i];
    render(output.getData(), n, n ? 1 + m / n : 1);
  }
  float generate(){
    float y;
    render(&y, 1, 1);
    return y;
  }
  float generate(float fm){
    float y;
    render(&y, 1, 1 + fm);
    return y;
  }

  static AdditiveBank* create(float sr, size_t partials){
    // the per-sample state first, so that it takes the fastest heap segment
    State* state = new State[partials];
    Partial* partial = new Partial[partials];
    uint32_t* list = new uint32_t[partials];
    float* ramp = new float[partials];
    float* goal = new float[partials];
    return new AdditiveBank(sr, partials, state, partial, list, ramp, goal);
  }
  static void destroy(AdditiveBank* obj){
    delete[] obj->state;
    delete[] obj->partial;
    delete[] obj->list;
    delete[] obj->ramp;
    delete[] obj->goal;
    delete obj;
  }
};

#endif // __AdditiveBank_h__
