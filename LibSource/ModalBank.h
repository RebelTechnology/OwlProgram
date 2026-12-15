#ifndef __ModalBank_h__
#define __ModalBank_h__

#include <string.h>
#include "basicmaths.h"
#include "FloatArray.h"

/** One mode of a ModalBank: frequency (Hz), T60 (s; <= 0 for no decay),
 * input gain and left and right output gains. */
struct ModalMode {
  float frequency;
  float t60;
  float input;
  float left;
  float right;
};

/**
 * A Kirchhoff thin plate, simply supported on all four edges, for
 * ModalBank::setPlate(). Its modes (Leissa 1969) are
 *
 *   f_mn = (pi / 2) sqrt(D / (rho h)) ((m / Lx)^2 + (n / Ly)^2),
 *   D = E h^3 / (12 (1 - nu^2)),   m, n = 1, 2, ...
 *
 * with shapes sin(m pi x / Lx) sin(n pi y / Ly). The loss is
 * sigma(f) = sigma0 + sigma2 f^2 (Bilbao 2009's frequency-dependent plate
 * loss), T60(f) = 3 ln(10) / sigma(f), set by the T60 at DC (t60Low) and at
 * highFrequency (t60High); sigma2 is held >= 0, so the T60 never rises with
 * frequency. Positions are relative, in (0, 1) along each side.
 * The defaults are a steel plate of the EMT 140's size.
 */
struct PlateModel {
  float width = 2;           // Lx, m
  float height = 1;          // Ly, m
  float thickness = 0.0005f; // h, m
  float youngs = 2.0e11f;    // E, Pa
  float density = 7850;      // rho, kg/m^3
  float poisson = 0.3f;      // nu
  float t60Low = 4;          // s
  float t60High = 1;         // s, at highFrequency
  float highFrequency = 4000;
  float inputX = 0.37f, inputY = 0.43f;
  float leftX = 0.81f, leftY = 0.29f;
  float rightX = 0.23f, rightY = 0.68f;
  float minFrequency = 0;    // modes below are left out
  float maxFrequency = 20000; // and above (at most 0.49 fs)
  float gain = 1;            // output scale, before the 1 / sqrt(modes) one
};

/**
 * A bank of M damped resonators with a mono input and stereo outputs.
 *
 * Each mode is a damped "magic circle" (modified coupled form; Gordon and
 * Smith 1985, Smith's phasor and coupled-form notes):
 *
 *   x' = r (x - e y) + b u,   y' = r y + e x',   out += (gL, gR) c y'
 *
 * Its matrix is r [[1, -e], [e, 1 - e^2]]: determinant r^2 and trace
 * r (2 - e^2), so the poles are r exp(+-j theta) exactly, with
 * e = 2 sin(theta / 2), theta = 2 pi f / fs. The pole radius is r for any
 * rounding of e, so r = 1 is lossless and r < 1 always decays (in single
 * precision, rounding walks a lossless mode's level within about 0.05 dB
 * over ten minutes, most near Nyquist, without growing); the mapping
 * from e to the frequency is well conditioned down to DC, where the direct
 * two-pole form loses its frequency in single precision.
 * r = 10^(-3 / (T60 fs)). For a long T60, r is within a few float steps
 * of 1: a float r sets the decay only roughly (5% off at 229 s, 48 kHz),
 * and a per-sample loss of a few steps of the state's own precision is
 * rounded with a bias. So the state also takes the rest of the loss,
 * r / float(r), once every CHUNK samples of the stream (whatever the block
 * length): x and y gain x c and y c, c = CHUNK (r / float(r) - 1), from
 * 1 - r computed to full precision; and where 1 - r is below LOSS_ONLY
 * (a T60 above 75 s at 48 kHz) float(r) is 1, so all the loss is in that
 * step, a step below 6e-5 of the level. A T60 is within 0.2% up to 300 s
 * (0.5% at 1000 s). The state's orbit is an ellipse whose y extent is
 * b / cos(theta / 2) for an impulse of b; c = cos(theta / 2) brings each
 * mode's output amplitude to b gL, b gR (exactly at r = 1).
 *
 * Changes (setMode(), setModes(), setPlate() and the single setters) take
 * effect over the next process() call: e, r, b and the output gains move
 * linearly across it, from where they were to the new values, and the state
 * is kept, so a ringing mode glides to its new frequency and decay without a
 * step. The pole radius is r whatever e is, and r moves between values
 * <= 1, so a ramp is stable too.
 *
 * Only the first getModeCount() modes are processed: the cost is that count
 * times eight floating-point operations per sample (modes go in pairs, which
 * share the input and output loads), plus two every CHUNK samples, about
 * twice that in a ramped call. Modes dropped
 * by a smaller count fade out over the next call, then stop, and their state
 * is cleared.
 *
 * Memory: 19 floats per mode, allocated by create() (first the 8 that
 * process() reads: 7 every sample, one every CHUNK); nothing while processing. Setters compute a sine, a cosine and an exponential per mode;
 * setPlate() also sorts the modes by frequency (so a plate change moves each
 * mode to the plate's mode of the same rank): call them on a change, not
 * every block.
 */
class ModalBank {
public:
  static constexpr size_t CHUNK = 32;
  static constexpr float MAX_FREQUENCY = 0.49f; // of fs
  // 1 - r below which r is 1 and the loss is all in the CHUNK step: 32
  // float steps below 1 (a T60 of 75 s at 48 kHz)
  static constexpr float LOSS_ONLY = 1.9073486e-6f; // 2^-19

private:
  struct Resonator {
    float x, y;  // state
    float e, r;  // coefficients
    float b, l, rr; // input gain, output gains (times c)
    float loss;  // CHUNK (r / float(r) - 1): the rest of r over CHUNK samples
  };
  struct Target {
    float e, r, b, l, rr, loss;
  };
  float sr;
  size_t size;
  size_t count;   // modes in use
  size_t active;  // modes processed: count, or more while dropped ones fade
  size_t phase;   // samples since the last loss step
  bool changed;
  Resonator* res;
  Target* target;
  ModalMode* modes;

  void design(size_t i){
    const ModalMode& m = modes[i];
    float f = clamp(m.frequency, 0.0f, MAX_FREQUENCY * sr);
    float half = (float)M_PI * f / sr;
    // d = 1 - r to full precision (below 0.01, its series to a^3: within
    // 5e-8 of d); float(r)'s own 1 - r is exact (r in [1/2, 1]). The
    // volatile keeps -ffast-math from folding (1 - (1 - d)) - d to 0.
    float a = m.t60 > 0 ? 6.9077553f / (m.t60 * sr) : 0.0f;
    float d = a < 0.01f ? a * (1 - a * (0.5f - a * (1.0f / 6))) : 1 - expf(-a);
    volatile float v = d < LOSS_ONLY ? 1 : 1 - d;
    float r = v;
    v = 1 - r;
    float c = cosf(half);
    Target& t = target[i];
    t.e = 2 * sinf(half);
    t.r = r;
    // r / float(r) - 1 is (v - d) / r: the divide would move the decay
    // rate by under 1e-7 of itself
    t.loss = CHUNK * (v - d);
    t.b = m.input;
    t.l = m.left * c;
    t.rr = m.right * c;
    changed = true;
  }

  static void processPair(Resonator* a, Resonator* z, const float* u, float* L, float* R, size_t n){
    float x0 = a->x, y0 = a->y, e0 = a->e, r0 = a->r, b0 = a->b, l0 = a->l, q0 = a->rr;
    float x1 = z->x, y1 = z->y, e1 = z->e, r1 = z->r, b1 = z->b, l1 = z->l, q1 = z->rr;
    for(size_t i = 0; i < n; ++i){
      float in = u[i];
      x0 = r0 * (x0 - e0 * y0) + b0 * in;
      y0 = r0 * y0 + e0 * x0;
      x1 = r1 * (x1 - e1 * y1) + b1 * in;
      y1 = r1 * y1 + e1 * x1;
      L[i] += l0 * y0 + l1 * y1;
      R[i] += q0 * y0 + q1 * y1;
    }
    a->x = x0; a->y = y0;
    z->x = x1; z->y = y1;
  }

  static void processOne(Resonator* a, const float* u, float* L, float* R, size_t n){
    float x = a->x, y = a->y, e = a->e, r = a->r, b = a->b, l = a->l, q = a->rr;
    for(size_t i = 0; i < n; ++i){
      x = r * (x - e * y) + b * u[i];
      y = r * y + e * x;
      L[i] += l * y;
      R[i] += q * y;
    }
    a->x = x; a->y = y;
  }

  // n samples of one mode whose coefficients move by k of the distance to
  // the target per sample
  static void processRamp(Resonator* a, const Target& t, float k, const float* u, float* L, float* R, size_t n){
    float x = a->x, y = a->y, e = a->e, r = a->r, b = a->b, l = a->l, q = a->rr;
    const float de = (t.e - e) * k, dr = (t.r - r) * k, db = (t.b - b) * k;
    const float dl = (t.l - l) * k, dq = (t.rr - q) * k;
    for(size_t i = 0; i < n; ++i){
      e += de; r += dr; b += db; l += dl; q += dq;
      x = r * (x - e * y) + b * u[i];
      y = r * y + e * x;
      L[i] += l * y;
      R[i] += q * y;
    }
    a->x = x; a->y = y;
    a->e = e; a->r = min(r, 1.0f); a->b = b; a->l = l; a->rr = q;
  }

  // the rest of each mode's loss over CHUNK samples
  static void processLoss(Resonator* a, size_t n){
    for(size_t i = 0; i < n; ++i){
      a[i].x += a[i].x * a[i].loss;
      a[i].y += a[i].y * a[i].loss;
    }
  }

  // a dropped mode's target: silent
  static Target fade(Target t){
    t.b = t.l = t.rr = 0;
    return t;
  }

  static float shape(int m, int n, float x, float y){
    return sinf((float)M_PI * m * x) * sinf((float)M_PI * n * y);
  }

  // the modes with qlo <= q <= qhi, q = (m / lx)^2 + (n / ly)^2, by m: for
  // each m with any, visit(m, nlo, nhi) for its n in [nlo, nhi], while visit
  // returns true
  template<typename Visit>
  static void plateRows(float lx, float ly, float qlo, float qhi, Visit visit){
    for(int m = 1; ; ++m){
      float qm = (m / lx) * (m / lx);
      if(qm > qhi)
        break;
      int nlo = qlo > qm ? (int)ceilf(ly * sqrtf(qlo - qm)) : 1;
      int nhi = (int)floorf(ly * sqrtf(qhi - qm));
      nlo = max(nlo, 1);
      if(nhi < nlo)
        continue;
      if(!visit(m, nlo, nhi))
        break;
    }
  }

  static size_t plateModes(float lx, float ly, float qlo, float qhi){
    size_t k = 0;
    plateRows(lx, ly, qlo, qhi, [&k](int, int nlo, int nhi){
      k += nhi - nlo + 1;
      return true;
    });
    return k;
  }

public:
  ModalBank(float sr, size_t size, Resonator* res, Target* target, ModalMode* modes):
    sr(sr), size(size), count(0), active(0), phase(0), changed(false), res(res), target(target), modes(modes) {
    for(size_t i = 0; i < size; ++i){
      modes[i] = {0, 0, 0, 0, 0};
      design(i);
    }
    reset();
  }

  size_t getSize() const {
    return size;
  }

  float getSampleRate() const {
    return sr;
  }

  /** Modes processed: those below count; the others fade out */
  void setModeCount(size_t n){
    count = min(n, size);
    changed = true;
  }

  size_t getModeCount() const {
    return count;
  }

  /**
   * Mode i; i at or above the mode count raises the count to i + 1 (the
   * modes between come back as they were last set)
   */
  void setMode(size_t i, const ModalMode& m){
    if(i >= size)
      return;
    modes[i] = m;
    design(i);
    if(i >= count)
      count = i + 1;
  }

  void setMode(size_t i, float frequency, float t60, float input, float left, float right){
    setMode(i, ModalMode{frequency, t60, input, left, right});
  }

  void setFrequency(size_t i, float f){
    if(i < size){ modes[i].frequency = f; design(i); }
  }

  void setT60(size_t i, float t60){
    if(i < size){ modes[i].t60 = t60; design(i); }
  }

  void setInputGain(size_t i, float g){
    if(i < size){ modes[i].input = g; design(i); }
  }

  void setOutputGains(size_t i, float left, float right){
    if(i < size){ modes[i].left = left; modes[i].right = right; design(i); }
  }

  /**
   * The whole table: modes 0 to n - 1 from table (n at most getSize()),
   * and n becomes the mode count. table may be getModes().
   */
  void setModes(const ModalMode* table, size_t n){
    n = min(n, size);
    if(table != modes)
      memcpy(modes, table, n * sizeof(ModalMode));
    for(size_t i = 0; i < n; ++i)
      design(i);
    setModeCount(n);
  }

  const ModalMode& getMode(size_t i) const {
    return modes[i];
  }

  const ModalMode* getModes() const {
    return modes;
  }

  float getFrequency(size_t i) const { return modes[i].frequency; }
  float getT60(size_t i) const { return modes[i].t60; }
  float getInputGain(size_t i) const { return modes[i].input; }
  float getLeftGain(size_t i) const { return modes[i].left; }
  float getRightGain(size_t i) const { return modes[i].right; }

  /** The plate's f_mn coefficient (pi / 2) sqrt(D / (rho h)), Hz m^2 */
  static float getPlateCoefficient(const PlateModel& p){
    float h = p.thickness;
    float d = p.youngs * h * h * h / (12 * (1 - p.poisson * p.poisson));
    return 0.5f * (float)M_PI * sqrtf(d / (p.density * h));
  }

  /** The plate's T60 at f Hz */
  static float getPlateT60(const PlateModel& p, float f){
    const float k = 6.9077553f; // 3 ln 10
    float s0 = k / p.t60Low;
    float s2 = max(k / p.t60High - s0, 0.0f) / (p.highFrequency * p.highFrequency);
    return k / (s0 + s2 * f * f);
  }

  /**
   * The lowest modes of a plate in [minFrequency, maxFrequency], at most
   * maxModes of them (at most getSize()), sorted by frequency, as the mode
   * table: T60 from the plate's loss, input gain the mode shape at the
   * input point, output gains the shape at each pickup, times
   * gain / sqrt(modes). The mode count becomes the number found.
   * Returns it.
   */
  size_t setPlate(const PlateModel& p, size_t maxModes = 0){
    if(maxModes == 0 || maxModes > size)
      maxModes = size;
    float a = getPlateCoefficient(p);
    float lx = p.width, ly = p.height;
    float qlo = max(p.minFrequency, 0.0f) / a;
    float qhi = min(p.maxFrequency, MAX_FREQUENCY * sr) / a;
    if(plateModes(lx, ly, qlo, qhi) > maxModes){
      // the largest qhi that keeps maxModes or fewer
      float lo = qlo, hi = qhi;
      for(int it = 0; it < 40; ++it){
        float mid = 0.5f * (lo + hi);
        if(plateModes(lx, ly, qlo, mid) > maxModes)
          hi = mid;
        else
          lo = mid;
      }
      qhi = lo;
    }
    // each (m, n) waits in the table entry it becomes, as floats (exact: m
    // and n are far below 2^24)
    size_t n = 0;
    plateRows(lx, ly, qlo, qhi, [&](int m, int nlo, int nhi){
      for(int j = nlo; j <= nhi && n < maxModes; ++j, ++n)
        modes[n] = {(float)m, (float)j, 0, 0, 0};
      return n < maxModes;
    });
    float scale = n ? p.gain / sqrtf((float)n) : 0;
    for(size_t k = 0; k < n; ++k){
      int m = (int)modes[k].frequency, j = (int)modes[k].t60;
      float f = a * ((m / lx) * (m / lx) + (j / ly) * (j / ly));
      modes[k] = {f, getPlateT60(p, f), shape(m, j, p.inputX, p.inputY),
                  scale * shape(m, j, p.leftX, p.leftY), scale * shape(m, j, p.rightX, p.rightY)};
    }
    std::sort(modes, modes + n, [](const ModalMode& u, const ModalMode& v){
      return u.frequency < v.frequency;
    });
    for(size_t k = 0; k < size; ++k)
      design(k);
    setModeCount(n);
    return n;
  }

  /** Clears the state and moves every coefficient to its target at once */
  void reset(){
    for(size_t i = 0; i < size; ++i){
      Resonator& q = res[i];
      const Target& t = i < count ? target[i] : fade(target[i]);
      q.x = q.y = 0;
      q.e = t.e; q.r = t.r; q.b = t.b; q.l = t.l; q.rr = t.rr; q.loss = t.loss;
    }
    active = count;
    phase = 0;
    changed = false;
  }

  /** Clears the state only */
  void clear(){
    for(size_t i = 0; i < size; ++i)
      res[i].x = res[i].y = 0;
  }

  /**
   * len samples of in into left and right (which it overwrites). in may be
   * left or right.
   */
  void process(const float* in, float* left, float* right, size_t len){
    const bool ramp = changed;
    size_t n = ramp ? max(count, active) : active;
    float u[CHUNK], L[CHUNK], R[CHUNK];
    // chunks end where the stream's CHUNK-sample loss steps fall
    for(size_t pos = 0, k; pos < len; pos += k){
      k = min(CHUNK - phase, len - pos);
      memcpy(u, in + pos, k * sizeof(float));
      memset(L, 0, k * sizeof(float));
      memset(R, 0, k * sizeof(float));
      if(ramp){
        float step = 1.0f / (len - pos);
        for(size_t i = 0; i < n; ++i)
          processRamp(res + i, i < count ? target[i] : fade(target[i]), step, u, L, R, k);
      }else{
        size_t i = 0;
        for(; i + 1 < n; i += 2)
          processPair(res + i, res + i + 1, u, L, R, k);
        if(i < n)
          processOne(res + i, u, L, R, k);
      }
      phase += k;
      if(phase == CHUNK){
        processLoss(res, n);
        phase = 0;
      }
      memcpy(left + pos, L, k * sizeof(float));
      memcpy(right + pos, R, k * sizeof(float));
    }
    if(ramp && len){
      for(size_t i = 0; i < n; ++i){
        Resonator& q = res[i];
        const Target& t = i < count ? target[i] : fade(target[i]);
        q.e = t.e; q.r = t.r; q.b = t.b; q.l = t.l; q.rr = t.rr; q.loss = t.loss;
        if(i >= count)
          q.x = q.y = 0;
      }
      active = count;
      changed = false;
    }
  }

  void process(FloatArray input, FloatArray left, FloatArray right){
    process(input.getData(), left.getData(), right.getData(),
            min(input.getSize(), min(left.getSize(), right.getSize())));
  }

  static ModalBank* create(float sr, size_t modes){
    // the per-sample data first, so that it takes the fastest heap segment
    Resonator* res = new Resonator[modes];
    Target* target = new Target[modes];
    ModalMode* table = new ModalMode[modes];
    return new ModalBank(sr, modes, res, target, table);
  }

  static void destroy(ModalBank* obj){
    delete[] obj->res;
    delete[] obj->target;
    delete[] obj->modes;
    delete obj;
  }
};

#endif // __ModalBank_h__
