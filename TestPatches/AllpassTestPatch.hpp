#include "TestPatch.hpp"
#include "Allpass.h"
#include "RandomLFO.h"

/*
 * Unit test for Allpass, NestedAllpass and ModAllpass (Allpass.h).
 *
 * Unit magnitude: |H| within MAG_DB of 0 dB at 257 frequencies from DC to
 * Nyquist, from an impulse response long enough to decay below -200 dB,
 * and the impulse response's energy within ENERGY of 1 (an allpass is
 * lossless). Block processing gives the per-sample output at every block
 * length, including blocks longer than the delay.
 */
class AllpassTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  static constexpr double MAG_DB = 0.001;
  static constexpr double ENERGY = 1e-4;
  static constexpr size_t IR = 1 << 14;

  // Largest |20 log10 |H(f)|| over nf frequencies in [0, fs/2], and the energy of h
  static double magnitudeError(const float* h, size_t n, double& energy, int nf = 256){
    energy = 0;
    for(size_t i = 0; i < n; ++i)
      energy += (double)h[i] * h[i];
    double worst = 0;
    for(int k = 0; k <= nf; ++k){
      double w = M_PI * k / nf;
      double cr = cos(w), ci = -sin(w);
      double pr = 1, pi = 0, re = 0, im = 0;
      for(size_t i = 0; i < n; ++i){
        re += h[i] * pr;
        im += h[i] * pi;
        double t = pr * cr - pi * ci;
        pi = pr * ci + pi * cr;
        pr = t;
      }
      double db = 10 * log10(re * re + im * im);
      worst = max(worst, fabs(db));
    }
    return worst;
  }

  // The impulse response of p, in blocks of len
  template<typename P>
  static void impulse(P* p, float* h, size_t n, size_t len){
    memset(h, 0, n * sizeof(float));
    h[0] = 1;
    for(size_t i = 0; i < n; i += len)
      p->process(h + i, h + i, min(len, n - i));
  }

  template<typename P>
  void checkAllpass(P* p, size_t len){
    float* h = new float[IR];
    impulse(p, h, IR, len);
    double energy;
    double err = magnitudeError(h, IR, energy);
    CHECK(err < MAG_DB);
    CHECK_CLOSE(energy, 1.0, ENERGY);
    if(err >= MAG_DB || fabs(energy - 1) > ENERGY)
      debugMessage("magnitude error dB, energy", (float)err, (float)energy);
    delete[] h;
  }

  // Block output of p at each block length equals its per-sample output
  template<typename P, typename Clear>
  void checkBlocks(P* p, Clear clear){
    const size_t n = 2048;
    float* x = new float[n];
    float* ref = new float[n];
    float* y = new float[n];
    RandomSource rng(5);
    for(size_t i = 0; i < n; ++i)
      x[i] = rng.nextBipolar();
    clear();
    for(size_t i = 0; i < n; ++i)
      ref[i] = p->process(x[i]);
    const size_t lens[] = {1, 3, 7, 16, 32, 33, 64, 128, 256};
    for(size_t len : lens){
      clear();
      for(size_t i = 0; i < n; i += len){
        size_t m = min(len, n - i);
        memcpy(y + i, x + i, m * sizeof(float)); // in place
        p->process(y + i, y + i, m);
      }
      float diff = 0;
      for(size_t i = 0; i < n; ++i)
        diff = max(diff, fabsf(y[i] - ref[i]));
      CHECK(diff < 1e-5f);
      if(diff >= 1e-5f)
        debugMessage("block length, max difference", (float)len, diff);
    }
    delete[] x;
    delete[] ref;
    delete[] y;
  }

  AllpassTestPatch(){
    {
      TEST("Allpass impulse response: -g, then (1 - g^2) g^(k-1) at k M");
      const int M = 37;
      const float g = 0.7f;
      Allpass<>* ap = Allpass<>::create(M, g);
      const size_t n = 10 * M + 1;
      float h[n];
      impulse(ap, h, n, 64);
      bool exact = true;
      for(size_t i = 0; i < n; ++i){
        float expected = 0;
        if(i == 0)
          expected = -g;
        else if(i % M == 0)
          expected = (1 - g * g) * powf(g, i / M - 1);
        exact = exact && fabsf(h[i] - expected) < 1e-6f;
      }
      CHECK(exact);
      Allpass<>::destroy(ap);
    }
    {
      TEST("Allpass unit magnitude, integer and Thiran, positive and negative g");
      Allpass<>* a = Allpass<>::create(37, 0.7f);
      checkAllpass(a, 64);
      a->clear();
      a->setGain(-0.6f);
      checkAllpass(a, 32);
      Allpass<>::destroy(a);
      Allpass<THIRAN_INTERPOLATION>* t = Allpass<THIRAN_INTERPOLATION>::create(DelayTime(23.4f), 0.75f);
      checkAllpass(t, 64);
      t->clear();
      t->setDelay(DelayTime(23.7f));
      checkAllpass(t, 7);
      Allpass<THIRAN_INTERPOLATION>::destroy(t);
      // a delay shorter than the block
      Allpass<>* s = Allpass<>::create(3, 0.5f);
      checkAllpass(s, 64);
      Allpass<>::destroy(s);
    }
    {
      TEST("Allpass delay limits");
      Allpass<HERMITE_INTERPOLATION>* a = Allpass<HERMITE_INTERPOLATION>::create(100, DelayTime(0.2f), 0.5f);
      CHECK_EQUAL(a->getDelay().toFloat(), Allpass<HERMITE_INTERPOLATION>::getMinDelay());
      CHECK_EQUAL(Allpass<HERMITE_INTERPOLATION>::getMinDelay(), 2.0f);
      CHECK_EQUAL(Allpass<>::getMinDelay(), 1.0f);
      CHECK(a->getMaxDelay() >= 100);
      a->setDelay(DelayTime(1e6f));
      CHECK_EQUAL(a->getDelay().toFloat(), a->getMaxDelay());
      Allpass<HERMITE_INTERPOLATION>::destroy(a);
    }
    {
      TEST("Allpass block lengths match per-sample processing");
      Allpass<>* a = Allpass<>::create(5, 0.6f);
      checkBlocks(a, [a](){ a->clear(); });
      Allpass<>::destroy(a);
      Allpass<THIRAN_INTERPOLATION>* t = Allpass<THIRAN_INTERPOLATION>::create(DelayTime(2.3f), 0.6f);
      checkBlocks(t, [t](){ t->clear(); });
      Allpass<THIRAN_INTERPOLATION>::destroy(t);
      Allpass<HERMITE_INTERPOLATION>* h = Allpass<HERMITE_INTERPOLATION>::create(DelayTime(41.6f), -0.6f);
      checkBlocks(h, [h](){ h->clear(); });
      Allpass<HERMITE_INTERPOLATION>::destroy(h);
    }
    {
      TEST("NestedAllpass is allpass, singly and doubly nested");
      Allpass<>* inner = Allpass<>::create(13, 0.6f);
      NestedAllpass<Allpass<>>* outer = NestedAllpass<Allpass<>>::create(50, 0.5f, inner);
      checkAllpass(outer, 64);
      checkBlocks(outer, [outer](){ outer->clear(); });
      typedef NestedAllpass<NestedAllpass<Allpass<>>> Double;
      outer->clear();
      Double* twice = Double::create(DelayTime(107), -0.4f, outer);
      checkAllpass(twice, 32);
      // an inner allpass longer than the outer delay, and a short outer delay
      Allpass<THIRAN_INTERPOLATION>* longInner = Allpass<THIRAN_INTERPOLATION>::create(DelayTime(71.3f), 0.7f);
      NestedAllpass<Allpass<THIRAN_INTERPOLATION>>* shortOuter =
        NestedAllpass<Allpass<THIRAN_INTERPOLATION>>::create(2, 0.5f, longInner);
      checkAllpass(shortOuter, 64);
      checkBlocks(shortOuter, [shortOuter](){ shortOuter->clear(); });
      Double::destroy(twice);
      NestedAllpass<Allpass<>>::destroy(outer);
      Allpass<>::destroy(inner);
      NestedAllpass<Allpass<THIRAN_INTERPOLATION>>::destroy(shortOuter);
      Allpass<THIRAN_INTERPOLATION>::destroy(longInner);
    }
    {
      TEST("ModAllpass unmodulated is the fixed Allpass");
      ModAllpass<NO_INTERPOLATION>* m = ModAllpass<NO_INTERPOLATION>::create(SR, 37, 0, 0.7f);
      checkAllpass(m, 64);
      ModAllpass<NO_INTERPOLATION>::destroy(m);
      ModAllpass<THIRAN_INTERPOLATION>* t = ModAllpass<THIRAN_INTERPOLATION>::create(SR, 23.4f, 8, 0.7f);
      checkAllpass(t, 32); // rate 0: the sine stays at 0
      ModAllpass<THIRAN_INTERPOLATION>::destroy(t);
    }
    {
      TEST("ModAllpass sine: delay within centre +- depth, reaching both ends");
      const size_t len = 32;
      ModAllpass<>* m = ModAllpass<>::create(SR, 672, 24, 0.7f);
      m->setRate(1);
      float x[len];
      float lo = 1e9f, hi = 0;
      for(int k = 0; k < 2 * (int)SR / (int)len; ++k){
        memset(x, 0, sizeof(x));
        m->process(x, x, len);
        float d = m->getDelay().toFloat();
        lo = min(lo, d);
        hi = max(hi, d);
      }
      CHECK(lo >= 672 - 24 - 1e-3f && hi <= 672 + 24 + 1e-3f);
      CHECK(lo < 672 - 23.9f && hi > 672 + 23.9f);
      // a range past the shortest delay is clamped to it
      m->setCentre(10);
      m->setDepth(40);
      lo = 1e9f;
      for(int k = 0; k < (int)SR / (int)len; ++k){
        m->process(x, x, len);
        lo = min(lo, m->getDelay().toFloat());
      }
      CHECK_EQUAL(lo, ModAllpass<>::getMinDelay());
      ModAllpass<>::destroy(m);
    }
    {
      TEST("ModAllpass delay ramps: the output of a swept delay has no step");
      // an allpass of gain 0 is a plain delay: v = x, y = u
      const size_t len = 64;
      ModAllpass<LINEAR_INTERPOLATION>* m = ModAllpass<LINEAR_INTERPOLATION>::create(SR, 200, 50, 0.0f);
      m->setRate(5);
      float x[len];
      float n = 0, worst = 0;
      for(int k = 0; k < 2000; ++k){
        for(size_t i = 0; i < len; ++i)
          x[i] = n++;
        float begin = m->getDelay().toFloat();
        m->process(x, x, len);
        float end = m->getDelay().toFloat();
        if(k > 10)
          for(size_t i = 0; i < len; ++i){
            float expected = (n - len + i) - (begin + (end - begin) * i / len);
            worst = max(worst, fabsf(x[i] - expected));
          }
      }
      CHECK(worst < 0.02f);
      ModAllpass<LINEAR_INTERPOLATION>::destroy(m);
    }
    {
      TEST("ModAllpass stable under sine and random modulation, decays after the input stops");
      const size_t len = 32;
      ModAllpass<LINEAR_INTERPOLATION>* lin = ModAllpass<LINEAR_INTERPOLATION>::create(SR, 30, 28, 0.95f);
      ModAllpass<HERMITE_INTERPOLATION>* her = ModAllpass<HERMITE_INTERPOLATION>::create(SR, 908, 400, -0.75f);
      ModAllpass<LINEAR_INTERPOLATION>* rnd = ModAllpass<LINEAR_INTERPOLATION>::create(SR, 400, 300, 0.9f);
      ModAllpass<THIRAN_INTERPOLATION>* thi = ModAllpass<THIRAN_INTERPOLATION>::create(SR, 672, 16, 0.7f);
      lin->setRate(3);
      her->setRate(0.5f);
      thi->setRate(1);
      RandomLFO lfo(SR / len, 3);
      lfo.setFrequency(10);
      RandomSource noise(11);
      float a[len], b[len], c[len], d[len];
      float peak = 0, tail = 0;
      bool finite = true;
      const int blocks = 10 * (int)SR / (int)len, input = 5 * (int)SR / (int)len;
      for(int k = 0; k < blocks; ++k){
        for(size_t i = 0; i < len; ++i)
          a[i] = b[i] = c[i] = d[i] = k < input ? noise.nextBipolar() : 0;
        lin->process(a, a, len);
        her->process(b, b, len);
        rnd->process(c, c, len, lfo.generate());
        thi->process(d, d, len);
        for(size_t i = 0; i < len; ++i){
          float v = max(max(fabsf(a[i]), fabsf(b[i])), max(fabsf(c[i]), fabsf(d[i])));
          finite = finite && v == v && v < 1e30f;
          peak = max(peak, v);
          if(k >= blocks - 100)
            tail = max(tail, v);
        }
      }
      CHECK(finite);
      CHECK(peak < 20);
      CHECK(tail < 1e-6f);
      if(peak >= 20 || tail >= 1e-6f)
        debugMessage("peak, tail", peak, tail);
      ModAllpass<LINEAR_INTERPOLATION>::destroy(lin);
      ModAllpass<HERMITE_INTERPOLATION>::destroy(her);
      ModAllpass<LINEAR_INTERPOLATION>::destroy(rnd);
      ModAllpass<THIRAN_INTERPOLATION>::destroy(thi);
    }
  }
};
