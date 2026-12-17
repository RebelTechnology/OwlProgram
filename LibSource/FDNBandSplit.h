#ifndef __FDNBandSplit_h__
#define __FDNBandSplit_h__

#include "basicmaths.h"
#include "Mixer.h"

/**
 * The band split of FDN<N>'s time-varying mode (FDN::setCrossover()): a
 * feedback matrix that is the static one, B, below a crossover and the
 * TVMatrix's B H D(n) H above it, lossless at every frequency and sample.
 *
 * Schlecht & Habets 2015 split each line by a one-pole low-pass, the low
 * part through B and the high part through A(n). That sum, B L + A(n) H,
 * is not orthogonal: B^T A(n) = H D(n) H has eigenvalues e^{+-j theta},
 * on which L + e^{j theta} H reaches sqrt(1 + sin theta) at the crossover,
 * where a one-pole's parts are in quadrature, and a lossless FDN<8>
 * spinning at 1 rad grows by over 400 dB a minute; split in phase (a
 * second-order Linkwitz-Riley pair), the loop is passive but drains
 * several dB a minute where the parts overlap.
 *
 * Here D(n)'s rotation of each Hadamard-domain pair by theta becomes
 *
 *   F = R(theta / 2) diag(A0, A1) R(-theta / 2) diag(A1, A0),
 *
 * A0 and A1 the first- and second-order allpasses whose half sum and half
 * difference are the third-order Butterworth low- and high-pass at the
 * crossover (a doubly complementary pair; Regalia, Mitra & Vaidyanathan
 * 1988): below it A1 = A0 and F is
 * A0 A1 times the identity, above it A1 = -A0 and F is -A0 A1 R(theta);
 * at theta = 0, A0 A1 times the identity at every frequency. What turns
 * with the spin falls as the Butterworth high-pass, 18 dB an octave below
 * the crossover. Every factor is lossless (allpasses and rotations, however
 * fast theta moves), so the loop keeps lossless mode's energy. The
 * feedback matrix is B H F H, F these pair filters (B H F at the Hadamard
 * base); the lines also pass A0 A1, whose group delay (getGroupDelay(),
 * 4 sr / (2 pi hz) samples at DC) FDN's line filters make up.
 *
 * The angles follow the TVMatrix's: triangles at its pair rates, peak
 * its depth, from phase 0 at reset(); half-angles stepped per sample by
 * rotation, as TVMatrix does, re-aimed every UPDATE samples.
 */
template<size_t M>
class FDNBandSplit {
  static_assert(M >= 2 && M <= 16 && (M & (M - 1)) == 0, "FDNBandSplit: M must be a power of two from 2 to 16");
public:
  static constexpr size_t PAIRS = M / 2;
  static constexpr int UPDATE = TVMatrix<M>::UPDATE;
private:
  /** A0 = (a + z^-1) / (1 + a z^-1), A1 = (d2 + d1 z^-1 + z^-2) / (1 + d1 z^-1 + d2 z^-2) */
  float a = 0, d1 = 0, d2 = 0;
  /**
   * Each pair's allpass states (before the turn, A1 on its first line and
   * A0 on its second; after, A0 and A1), the triangles' phases, the angles
   * and their steps, and the samples to the next update: all 0 at reset
   */
  struct State {
    float p1[PAIRS][2], q0[PAIRS];
    float p0[PAIRS], q1[PAIRS][2];
    float phase[PAIRS];
    float theta[PAIRS], dtheta[PAIRS];
    float c[PAIRS], s[PAIRS], cd[PAIRS], sd[PAIRS];
    int count;
  } st = {};

  static float triangle(float p){
    return p < 0.25f ? 4.0f * p : p < 0.75f ? 2.0f - 4.0f * p : 4.0f * p - 4.0f;
  }
  // the half-angles UPDATE samples from now, and the per-sample steps there
  void update(const TVMatrix<M>& tv){
    const float sr = tv.getSampleRate();
    const float half = 0.5f * tv.getDepth();
    for(size_t k = 0; k < PAIRS; ++k){
      float p = st.phase[k] + tv.getPairRate(k) / sr * UPDATE;
      p -= floorf(p);
      st.phase[k] = p;
      const float th = st.theta[k] + st.dtheta[k] * UPDATE;
      st.theta[k] = th;
      st.c[k] = cosf(th);
      st.s[k] = sinf(th);
      const float step = (half * triangle(p) - th) * (1.0f / UPDATE);
      st.dtheta[k] = step;
      st.cd[k] = cosf(step);
      st.sd[k] = sinf(step);
    }
    st.count = UPDATE;
  }
  MIXER_INLINE float first(float x, float& z) const {
    const float y = a * x + z;
    z = x - a * y;
    return y;
  }
  MIXER_INLINE float second(float x, float* z) const {
    const float y = d2 * x + z[0];
    z[0] = d1 * (x - y) + z[1];
    z[1] = x - d2 * y;
    return y;
  }
  /** The group delay of an allpass of denominator 1 + sum d[i] z^-i, i = 1 .. n, at w radians per sample */
  static float allpassDelay(const float* d, size_t n, float w){
    float re = 1, im = 0, sre = 0, sim = 0;
    for(size_t i = 1; i <= n; ++i){
      const float fi = (float)i;
      const float cr = d[i - 1] * cosf(fi * w), ci = -d[i - 1] * sinf(fi * w);
      re += cr;
      im += ci;
      sre += fi * cr;
      sim += fi * ci;
    }
    return (float)n - 2 * (sre * re + sim * im) / (re * re + im * im);
  }

public:
  /** The crossover at hz in (0, sr / 2) */
  void setCrossover(float hz, float sr){
    const float k = tanf((float)M_PI * hz / sr);
    a = (k - 1) / (k + 1);
    const float n = 1 / (1 + k + k * k);
    d1 = 2 * (k * k - 1) * n;
    d2 = (1 - k + k * k) * n;
  }

  /** The group delay of A0 A1 at hz, in samples */
  float getGroupDelay(float hz, float sr) const {
    const float w = 2 * (float)M_PI * hz / sr;
    const float d[2] = {d1, d2};
    return allpassDelay(&a, 1, w) + allpassDelay(d, 2, w);
  }

  /** Clear the allpasses and restart the triangles at angle 0 */
  void reset(){
    st = State();
  }

  /** One frame x, in the Hadamard domain, through the pair filters; advances the angles, set from tv */
  MIXER_INLINE void process(float* x, const TVMatrix<M>& tv){
    if(st.count == 0)
      update(tv);
    for(size_t k = 0; k < PAIRS; ++k){
      const float c = st.c[k], s = st.s[k];
      const float x0 = second(x[2 * k], st.p1[k]);
      const float x1 = first(x[2 * k + 1], st.q0[k]);
      const float u = first(c * x0 + s * x1, st.p0[k]);
      const float v = second(c * x1 - s * x0, st.q1[k]);
      x[2 * k] = c * u - s * v;
      x[2 * k + 1] = s * u + c * v;
      st.c[k] = c * st.cd[k] - s * st.sd[k];
      st.s[k] = s * st.cd[k] + c * st.sd[k];
    }
    --st.count;
  }
};

#endif // __FDNBandSplit_h__
