#include "TestPatch.hpp"
#include "Drift.h"
#include "SineOscillator.h"

/*
 * Unit test for Drift and RcEnvelope (Drift.h): Drift off is exactly a ratio
 * of 1, seeds repeat and differ whatever the block size, the walks stay in
 * their bounds with the spread and rate they are set to, and the RC envelope
 * stages follow their exponential curves with the stated times.
 */
class DriftTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  static constexpr int BLOCK = 64;

  static double cents(float ratio){
    return 1200.0 * log2((double)ratio);
  }

  // Walk statistics of one ratio stream, read once per walk step: peak and
  // RMS in cents, and the lag (s) where the autocorrelation falls to 1/e.
  struct Stats {
    double peak, rms, tau;
  };
  static Stats stats(const float* r, size_t n){
    double* c = new double[n];
    double mean = 0;
    for(size_t i = 0; i < n; ++i){
      c[i] = cents(r[i]);
      mean += c[i];
    }
    mean /= n;
    Stats s = {0, 0, 0};
    double var = 0;
    for(size_t i = 0; i < n; ++i){
      s.peak = max(s.peak, fabs(c[i]));
      var += (c[i] - mean) * (c[i] - mean);
    }
    s.rms = sqrt(var / n);
    double prev = 1;
    for(size_t lag = 1; lag < n / 4; ++lag){
      double acc = 0;
      for(size_t i = 0; i + lag < n; ++i)
        acc += (c[i] - mean) * (c[i + lag] - mean);
      double rho = acc / var * n / (n - lag);
      if(rho <= exp(-1.0)){
        double frac = (prev - exp(-1.0)) / (prev - rho);
        s.tau = (lag - 1 + frac) * Drift::CONTROL / SR;
        break;
      }
      prev = rho;
    }
    delete[] c;
    return s;
  }

  static double correlation(const float* a, const float* b, size_t n){
    double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
    for(size_t i = 0; i < n; ++i){
      double x = cents(a[i]), y = cents(b[i]);
      sa += x; sb += y; saa += x * x; sbb += y * y; sab += x * y;
    }
    double cov = sab - sa * sb / n;
    return cov / sqrt((saa - sa * sa / n) * (sbb - sb * sb / n));
  }

  DriftTestPatch(){
    testOff();
    testSeeds();
    testWalk();
    testRamp();
    testRcAttack();
    testRcDecayRelease();
    testRcGates();
  }

  void testOff(){
    TEST("Drift off is exact");
    Drift* d = Drift::create(SR, 5);
    d->setRate(3);
    SineOscillator* a = SineOscillator::create(SR);
    SineOscillator* b = SineOscillator::create(SR);
    FloatArray p = FloatArray::create(BLOCK);
    FloatArray c = FloatArray::create(BLOCK);
    FloatArray fa = FloatArray::create(BLOCK);
    FloatArray fb = FloatArray::create(BLOCK);
    bool unit = true, same = true;
    for(int i = 0; i < 10 * SR / BLOCK; ++i){
      d->generate(p, c);
      for(int k = 0; k < BLOCK; ++k){
        unit = unit && p[k] == 1.0f && c[k] == 1.0f;
        a->setFrequency(440.0f * p[k]);
        fa[k] = a->generate();
        b->setFrequency(440.0f);
        fb[k] = b->generate();
        same = same && fa[k] == fb[k];
      }
    }
    CHECK(unit);
    CHECK(same);
    CHECK_EQUAL(d->getPitchRatio(), 1.0f);
    CHECK_EQUAL(d->getCutoffRatio(), 1.0f);
    // and back to exact after drifting
    d->setDetune(30);
    d->advance(SR);
    CHECK(d->getPitchRatio() != 1.0f);
    d->setDetune(0);
    d->advance(2 * Drift::CONTROL);
    CHECK_EQUAL(d->getPitchRatio(), 1.0f);
    Drift::destroy(d);
    SineOscillator::destroy(a);
    SineOscillator::destroy(b);
    FloatArray::destroy(p);
    FloatArray::destroy(c);
    FloatArray::destroy(fa);
    FloatArray::destroy(fb);
  }

  void testSeeds(){
    TEST("Drift seeds repeat and differ, whatever the block size");
    const int n = 4 * SR;
    Drift* a = Drift::create(SR, 11);
    Drift* b = Drift::create(SR, 11);
    Drift* c = Drift::create(SR, 12);
    Drift* d = Drift::create(SR, 11);
    Drift* e = Drift::create(SR, 11);
    Drift* all[] = {a, b, c, d, e};
    for(Drift* x : all){
      x->setRate(2);
      x->setDetune(15);
      x->setCutoffSlop(100);
    }
    float* pa = new float[n];
    float* ca = new float[n];
    float* pb = new float[n];
    float* cb = new float[n];
    float* pc = new float[n];
    float* pd = new float[n];
    for(int i = 0; i < n; i += BLOCK)
      a->generate(FloatArray(pa + i, BLOCK), FloatArray(ca + i, BLOCK));
    // odd block sizes, pitch only, then pitch and cutoff
    int i = 0, len = 1;
    while(i < n){
      int m = min(len, n - i);
      if(len % 2)
        b->generate(FloatArray(pb + i, m));
      else
        b->generate(FloatArray(pb + i, m), FloatArray(cb + i, m));
      i += m;
      len = len % 97 + 13;
    }
    for(int i = 0; i < n; i += BLOCK)
      c->generate(FloatArray(pc + i, BLOCK));
    // one ratio per block
    bool perBlock = true;
    for(int i = 0; i < n; i += 48){
      pd[i] = d->getPitchRatio();
      perBlock = perBlock && pd[i] == pa[i] && d->getCutoffRatio() == ca[i];
      d->advance(48);
    }
    bool same = true, differs = false;
    for(int i = 0; i < n; ++i){
      same = same && pa[i] == pb[i];
      differs = differs || pa[i] != pc[i];
    }
    CHECK(same);
    CHECK(differs);
    CHECK(perBlock);
    CHECK(pa[2 * Drift::CONTROL] != pc[2 * Drift::CONTROL]); // voices differ from the first steps
    e->advance(1001);
    e->setSeed(11); // restarts at seed 11's start
    bool reseeded = true;
    // a started at a ratio of 1, before its setDetune(); from the second step on they agree
    for(int i = 0; i < n; ++i){
      reseeded = reseeded && (i < 2 * Drift::CONTROL || e->getPitchRatio() == pa[i]);
      e->advance(1);
    }
    CHECK(reseeded);
    for(Drift* x : all)
      Drift::destroy(x);
    delete[] pa;
    delete[] ca;
    delete[] pb;
    delete[] cb;
    delete[] pc;
    delete[] pd;
  }

  void testWalk(){
    TEST("Drift walks: bound, spread, rate, independence");
    const float rates[] = {0.5f, 4.0f};
    for(float rate : rates){
      const size_t steps = (size_t)(400 * SR / Drift::CONTROL);
      Drift* a = Drift::create(SR, 21);
      Drift* b = Drift::create(SR, 22);
      a->setRate(rate);
      b->setRate(rate);
      a->setDetune(20);
      b->setDetune(20);
      a->setCutoffSlop(400);
      b->setCutoffSlop(400);
      float* pa = new float[steps];
      float* ca = new float[steps];
      float* pb = new float[steps];
      for(size_t i = 0; i < steps; ++i){
        pa[i] = a->getPitchRatio();
        ca[i] = a->getCutoffRatio();
        pb[i] = b->getPitchRatio();
        a->advance(Drift::CONTROL);
        b->advance(Drift::CONTROL);
      }
      Stats p = stats(pa, steps);
      Stats c = stats(ca, steps);
      CHECK(p.peak <= 20.001);
      CHECK(p.peak >= 18);
      CHECK(c.peak <= 400.01);
      CHECK(c.peak >= 360);
      CHECK(fabs(p.rms / (Drift::SIGMA * 20) - 1) < 0.1);
      CHECK(fabs(c.rms / (Drift::SIGMA * 400) - 1) < 0.1);
      double fc = 1 / (2 * M_PI * p.tau);
      CHECK(fabs(fc / rate - 1) < 0.15);
      if(fabs(fc / rate - 1) >= 0.15)
        debugMessage("rate, measured", rate, (float)fc);
      CHECK(fabs(1 / (2 * M_PI * c.tau) / rate - 1) < 0.15);
      CHECK(fabs(correlation(pa, ca, steps)) < 0.1);
      CHECK(fabs(correlation(pa, pb, steps)) < 0.1);
      Drift::destroy(a);
      Drift::destroy(b);
      delete[] pa;
      delete[] ca;
      delete[] pb;
    }
    {
      Drift d(SR, 3);
      d.setDetune(10000);
      CHECK_EQUAL(d.getDetune(), Drift::MAX_CENTS);
      d.setRate(1000);
      CHECK_EQUAL(d.getRate(), Drift::MAX_RATE);
      d.setRate(0);
      d.setDetune(50);
      d.advance(2 * Drift::CONTROL);
      float held = d.getPitchRatio();
      d.advance(SR);
      CHECK_EQUAL(d.getPitchRatio(), held); // rate 0 holds the walk
      // the ratio polynomial at the bound
      d.setDetune(Drift::MAX_CENTS);
      d.setSeed(3);
      d.setRate(50);
      double worst = 0;
      for(int i = 0; i < 2000; ++i){
        d.advance(Drift::CONTROL);
        worst = max(worst, fabs(cents(d.getPitchRatio())));
      }
      CHECK(worst <= Drift::MAX_CENTS + 0.01);
    }
  }

  void testRamp(){
    TEST("Drift ratios ramp between walk steps");
    Drift d(SR, 9);
    d.setRate(MAX_RATE_TEST);
    d.setDetune(100);
    FloatArray p = FloatArray::create(SR);
    d.generate(p);
    // a step is at most SIGMA sqrt(3) of the bound, over CONTROL samples
    double worst = 0;
    for(size_t i = 1; i < p.getSize(); ++i)
      worst = max(worst, fabs(cents(p[i]) - cents(p[i - 1])));
    CHECK(worst <= 2 * 100 * Drift::SIGMA * 1.7321 / Drift::CONTROL + 0.01);
    CHECK(worst > 0);
    FloatArray::destroy(p);
  }
  static constexpr float MAX_RATE_TEST = Drift::MAX_RATE;

  void testRcAttack(){
    TEST("RcEnvelope attack: an RC charge to the overshoot, 0 to 1 in the attack time");
    const float overshoots[] = {1.2f, 1.5f, 4.0f};
    for(float T : overshoots){
      RcEnvelope* env = RcEnvelope::create(SR);
      env->setOvershoot(T);
      env->setAttack(0.02f);
      env->setDecay(0.5f);
      env->setSustain(0.5f);
      env->gate(true);
      // level after n samples: T - T ((T - 1) / T)^(n / (A sr))
      double worst = 0;
      int n = 0;
      while(env->getStage() == RcEnvelope::kIdle || env->getStage() == RcEnvelope::kAttack){
        float v = env->generate();
        ++n;
        if(env->getStage() == RcEnvelope::kAttack){
          double model = T - T * pow((T - 1.0) / T, n / (0.02 * SR));
          worst = max(worst, fabs(v - model));
        }
        if(n > SR)
          break;
      }
      // float resolution of the per-sample factor near 1 bounds the match
      CHECK(worst < 2e-4);
      if(worst >= 2e-4)
        debugMessage("overshoot, worst", T, (float)worst);
      CHECK(abs(n - 0.02f * SR) <= 1);
      CHECK_EQUAL(env->getLevel(), 1.0f);
      RcEnvelope::destroy(env);
    }
    // a high overshoot is nearly linear, a low one rounded
    RcEnvelope lin(SR), round(SR);
    lin.setOvershoot(100);
    round.setOvershoot(1.05f);
    lin.setAttack(0.01f);
    round.setAttack(0.01f);
    lin.gate(true);
    round.gate(true);
    float l = 0, r = 0;
    for(int i = 0; i < 240; ++i){
      l = lin.generate();
      r = round.generate();
    }
    CHECK_CLOSE(l, 0.5f, 0.01f);
    CHECK(r > 0.75f);
    // an instant attack
    RcEnvelope inst(SR);
    inst.setAttack(0);
    inst.gate(true);
    CHECK_EQUAL(inst.generate(), 1.0f);
  }

  void testRcDecayRelease(){
    TEST("RcEnvelope decay and release reach -60 dB in their times");
    RcEnvelope env(SR);
    env.setAttack(0);
    env.setDecay(0.1f);
    env.setSustain(0.25f);
    env.setRelease(0.2f);
    env.gate(true);
    env.generate(); // at 1
    int n = 0;
    while(env.getStage() == RcEnvelope::kDecay && n < SR){
      float v = env.generate();
      ++n;
      double model = 0.25 + 0.75 * pow(1000.0, -n / (0.1 * SR));
      if(fabs(v - model) > 2e-5){
        CHECK_CLOSE(v, (float)model, 2e-5f);
        break;
      }
    }
    CHECK(abs(n - 0.1f * SR) <= 1);
    CHECK_EQUAL(env.getStage(), RcEnvelope::kSustain);
    for(int i = 0; i < SR; ++i)
      env.generate();
    CHECK_CLOSE(env.getLevel(), 0.25f, 1e-6f);
    env.gate(false);
    float start = env.getLevel();
    n = 0;
    float v = start;
    while(v > start * 0.001f && n < SR){
      v = env.generate();
      ++n;
    }
    CHECK(abs(n - 0.2f * SR) <= 1);
    while(!env.isIdle() && n < 2 * SR){
      v = env.generate();
      ++n;
    }
    CHECK(env.isIdle());
    CHECK_EQUAL(env.getLevel(), 0.0f);
    // idles below -100 dB re 1: from sustain 0.25 that is 0.2 s log(0.25 / 1e-5) / log(1000)
    CHECK(abs(n - 0.2 * SR * log(0.25 / 1e-5) / log(1000.0)) <= 2);
    CHECK_EQUAL(env.generate(), 0.0f);
  }

  void testRcGates(){
    TEST("RcEnvelope gates: delay, release mid-attack, re-attack from the release, trigger");
    RcEnvelope env(SR);
    env.setAttack(0.01f);
    env.setDecay(0.05f);
    env.setSustain(0.5f);
    env.setRelease(0.05f);
    env.gate(true, 10);
    for(int i = 0; i < 10; ++i)
      CHECK_EQUAL(env.generate(), 0.0f);
    CHECK(env.generate() > 0.0f);
    for(int i = 0; i < 100; ++i)
      env.generate();
    float mid = env.getLevel();
    CHECK(mid > 0 && mid < 1);
    env.gate(false);
    CHECK(env.generate() < mid); // releases from inside the attack
    for(int i = 0; i < 1000; ++i)
      env.generate();
    float low = env.getLevel();
    CHECK(low > 0);
    env.gate(true);
    float first = env.generate();
    CHECK(first > low && first < 0.1f); // attacks from where the release got to
    int n = 1;
    while(env.getStage() == RcEnvelope::kAttack){
      env.generate();
      ++n;
    }
    CHECK(n < 0.01f * SR);
    // a gate already on is ignored, unless regate is set
    for(int i = 0; i < SR; ++i)
      env.generate();
    env.gate(true);
    env.generate();
    CHECK_EQUAL(env.getStage(), RcEnvelope::kSustain);
    env.setRegate(true);
    env.gate(true);
    env.generate();
    CHECK_EQUAL(env.getStage(), RcEnvelope::kAttack);
    // trigger: attack, decay, then release with no gate off
    RcEnvelope trig(SR);
    trig.setAttack(0.001f);
    trig.setDecay(0.01f);
    trig.setSustain(0.5f);
    trig.setRelease(0.01f);
    trig.trigger();
    bool decayed = false;
    int i = 0;
    for(; i < SR && (i == 0 || !trig.isIdle()); ++i){
      trig.generate();
      decayed = decayed || trig.getStage() == RcEnvelope::kDecay;
      CHECK(trig.getStage() != RcEnvelope::kSustain);
    }
    CHECK(decayed);
    CHECK(trig.isIdle());
    CHECK(i < 0.05f * SR);
    // process() multiplies
    RcEnvelope a(SR), b(SR);
    a.gate(true);
    b.gate(true);
    FloatArray in = FloatArray::create(BLOCK);
    FloatArray out = FloatArray::create(BLOCK);
    in.setAll(0.5f);
    a.process(in, out);
    CHECK_EQUAL(out[BLOCK - 1], 0.5f * [&]{ float v = 0; for(int k = 0; k < BLOCK; ++k) v = b.generate(); return v; }());
    FloatArray::destroy(in);
    FloatArray::destroy(out);
  }
};
