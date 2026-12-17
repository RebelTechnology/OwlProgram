#include "TestPatch.hpp"
#include "ModulatedDelay.h"

class ModulatedDelayTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  // Every interpolating method reproduces a ramp exactly, so a read of
  // x[n] = n at delay d gives n - d. The ramp stays below 2^14, where float
  // holds it to 1e-3 sample.
  template<InterpolationMethod im>
  void checkStatic(float delay, float tol){
    ModulatedDelay<im>* md = ModulatedDelay<im>::create(256, SR);
    md->reset(DelayTime(delay));
    const size_t len = 48; // not a multiple of CONTROL: a short chunk each block
    float in[len], out[len];
    float v = 0;
    for(int k = 0; k < 40; ++k){
      for(size_t i = 0; i < len; ++i)
        in[i] = v++;
      md->process(in, out, len);
      if(k > 8)
        for(size_t i = 0; i < len; ++i)
          CHECK_CLOSE(out[i], in[i] - delay, tol);
    }
    ModulatedDelay<im>::destroy(md);
  }

  /** The read delay at every control point of a block-32 run */
  template<typename F>
  void trace(ModulatedDelay<>* md, int blocks, F f){
    float buf[32] = {};
    for(int k = 0; k < blocks; ++k){
      md->process(buf, buf, 32);
      f(k, md->getDelay().toFloat());
    }
  }

  ModulatedDelayTestPatch(){
    {
      TEST("cents and rate");
      CHECK_CLOSE(ModulatedDelay<>::centsForRate(ModulatedDelay<>::rateForCents(10)), 10, 1e-3);
      CHECK_CLOSE(ModulatedDelay<>::rateForCents(1200), 0.5f, 1e-6);
      // 5.78 cents: Dattorro's excursion of 16 samples at 1 Hz and 29761 Hz
      float r = 2 * M_PI * 16 * 1 / 29761.0f;
      CHECK_CLOSE(ModulatedDelay<>::centsForRate(r), 5.85f, 0.01f);
    }
    {
      TEST("static delay");
      checkStatic<NO_INTERPOLATION>(10, 0);
      checkStatic<LINEAR_INTERPOLATION>(10.25f, 1e-3);
      checkStatic<HERMITE_INTERPOLATION>(10.5f, 1e-3);
      checkStatic<LAGRANGE3_INTERPOLATION>(10.75f, 1e-3);
      checkStatic<THIRAN_INTERPOLATION>(100.5f, 1e-3);
    }
    {
      TEST("sine depth and rate");
      ModulatedDelay<>* md = ModulatedDelay<>::create(1024, SR);
      md->reset(DelayTime(500.0f));
      md->setDepth(20);
      md->setRate(1.5f); // 32000 samples, 1000 blocks
      float lo = 1e9, hi = -1e9, at250 = 0, at1000 = 0;
      trace(md, 1000, [&](int k, float d){
        lo = min(lo, d);
        hi = max(hi, d);
        if(k == 249) at250 = d; // a quarter period: the peak
        if(k == 999) at1000 = d;
      });
      CHECK_CLOSE(hi, 520, 1e-3);
      CHECK_CLOSE(lo, 480, 1e-3);
      CHECK_CLOSE(at250, 520, 1e-3);
      CHECK_CLOSE(at1000, 500, 2e-3);
      ModulatedDelay<>::destroy(md);
    }
    {
      TEST("triangle");
      ModulatedDelay<>* md = ModulatedDelay<>::create(1024, SR);
      md->reset(DelayTime(500.0f));
      md->setShape(MOD_TRIANGLE);
      md->setDepth(20);
      md->setRate(1.5f);
      float prev = 500, slope = 0;
      trace(md, 1000, [&](int k, float d){
        // the slope is 4 depth rate / fs per sample, away from the turns
        if(k < 240)
          slope = max(slope, fabsf(d - prev) / 32);
        prev = d;
      });
      CHECK_CLOSE(slope, 4 * 20 * 1.5f / SR, 1e-6);
      CHECK_CLOSE(prev, 500, 2e-3);
      ModulatedDelay<>::destroy(md);
    }
    {
      TEST("random within depth, seeded");
      ModulatedDelay<>* a = ModulatedDelay<>::create(1024, SR, 7);
      ModulatedDelay<>* b = ModulatedDelay<>::create(1024, SR, 7);
      a->reset(DelayTime(500.0f));
      b->reset(DelayTime(500.0f));
      a->setShape(MOD_RANDOM);
      b->setShape(MOD_RANDOM);
      a->setDepth(20);
      b->setDepth(20);
      a->setRate(3);
      b->setRate(3);
      float peak = 0, sumsq = 0;
      bool same = true;
      float buf[32] = {}, buf2[32] = {};
      for(int k = 0; k < 15000; ++k){
        a->process(buf, buf, 32);
        // b in blocks of 16: twice the control points, the same LFO (up to
        // the rounding of its phase)
        b->process(buf2, buf2, 16);
        b->process(buf2, buf2, 16);
        float d = a->getDelay().toFloat() - 500;
        peak = max(peak, fabsf(d));
        sumsq += d * d;
        same = same && fabsf(a->getDelay().toFloat() - b->getDelay().toFloat()) < 0.01f;
      }
      CHECK(peak <= 20);
      CHECK(peak > 12);
      CHECK(sqrtf(sumsq / 15000) > 4);
      CHECK(same);
      ModulatedDelay<>::destroy(a);
      ModulatedDelay<>::destroy(b);
    }
    {
      TEST("rate limit glides a jump");
      ModulatedDelay<>* md = ModulatedDelay<>::create(4096, SR);
      md->reset(DelayTime(100.0f));
      md->setMaxCents(20);
      float r = md->getRateLimit();
      CHECK_CLOSE(md->getMaxCents(), 20, 1e-3);
      md->setDelay(DelayTime(1100.0f));
      float prev = 100, step = 0;
      int arrived = -1;
      trace(md, 4000, [&](int k, float d){
        step = max(step, fabsf(d - prev));
        if(arrived < 0 && d == 1100)
          arrived = k;
        prev = d;
      });
      CHECK_CLOSE(step, 32 * r, 1e-3);
      // 1000 samples at r per sample, in blocks of 32
      CHECK_EQUAL(arrived, (int)ceilf(1000 / (32 * r)) - 1);
      // and back down
      md->setDelay(DelayTime(100.0f));
      step = 0;
      trace(md, 4000, [&](int, float d){
        step = max(step, fabsf(d - prev));
        prev = d;
      });
      CHECK_CLOSE(step, 32 * r, 1e-3);
      CHECK_EQUAL(prev, 100.0f);
      ModulatedDelay<>::destroy(md);
    }
    {
      TEST("rate limit clips a fast LFO");
      ModulatedDelay<>* md = ModulatedDelay<>::create(1024, SR);
      md->reset(DelayTime(500.0f));
      md->setDepth(100);
      md->setRate(5); // peak slope 2 pi 100 5 / fs = 0.065
      md->setMaxCents(10);
      float r = md->getRateLimit();
      float prev = 500, step = 0;
      trace(md, 3000, [&](int, float d){
        step = max(step, fabsf(d - prev) / 32);
        prev = d;
      });
      CHECK(step <= r * 1.001f);
      CHECK(step > r * 0.999f);
      ModulatedDelay<>::destroy(md);
    }
    {
      TEST("read before write");
      // read(); write() and process() read the same delayed input
      ModulatedDelay<>* a = ModulatedDelay<>::create(1024, SR);
      ModulatedDelay<>* b = ModulatedDelay<>::create(1024, SR);
      a->reset(DelayTime(300.0f));
      b->reset(DelayTime(300.0f));
      a->setDepth(30);
      b->setDepth(30);
      a->setRate(4);
      b->setRate(4);
      const size_t len = 64;
      float in[len], oa[len], ob[len];
      float v = 0;
      float err = 0;
      for(int k = 0; k < 300; ++k){
        for(size_t i = 0; i < len; ++i)
          in[i] = sinf(0.01f * v++);
        a->process(in, oa, len);
        b->read(ob, len);
        b->write(in, len);
        for(size_t i = 0; i < len; ++i)
          err = max(err, fabsf(oa[i] - ob[i]));
      }
      CHECK(err < 1e-6);
      ModulatedDelay<>::destroy(a);
      ModulatedDelay<>::destroy(b);
    }
    {
      TEST("stride move");
      // on a ramp the Catmull-Rom weights across taps are exact, so the
      // output's delay moves linearly from the old delay to the new one
      ModulatedDelay<>* md = ModulatedDelay<>::create(4096, SR);
      md->reset(DelayTime(1000.0f));
      md->setStride(48, 0.02f); // 960 samples
      const size_t len = 32;
      float in[len], out[len];
      float v = 0;
      int k = 0;
      auto run = [&](int blocks, auto f){
        for(int j = 0; j < blocks; ++j, ++k){
          for(size_t i = 0; i < len; ++i)
            in[i] = v++;
          md->process(in, out, len);
          for(size_t i = 0; i < len; ++i)
            f(j * (int)len + (int)i, in[i] - out[i]);
        }
      };
      run(100, [&](int, float){});
      md->setDelay(DelayTime(1500.0f)); // 11 taps of 45.45
      CHECK(md->isMoving());
      float err = 0;
      run(40, [&](int n, float d){
        float expected = n < 960 ? 1000 + 500 * n / 960.0f : 1500;
        err = max(err, fabsf(d - expected));
      });
      CHECK(err < 0.02f);
      CHECK(!md->isMoving());
      CHECK_EQUAL(md->getDelay().toFloat(), 1500.0f);
      // a change of at most one stride glides
      md->setMaxCents(100);
      md->setDelay(DelayTime(1520.0f));
      CHECK(!md->isMoving());
      // a change during a move waits for it to end
      md->setDelay(DelayTime(1000.0f));
      run(10, [&](int, float){});
      md->setDelay(DelayTime(2000.0f));
      run(20, [&](int, float){});
      CHECK(md->isMoving());
      CHECK_CLOSE(md->getDelay().toFloat(), 1000, 1e-3);
      bool inside = true;
      run(40, [&](int, float d){
        inside = inside && d >= 999.99f && d <= 2000.01f;
      });
      CHECK(inside);
      CHECK(!md->isMoving());
      CHECK_CLOSE(md->getDelay().toFloat(), 2000, 1e-3);
      ModulatedDelay<>::destroy(md);
    }
    {
      TEST("reset and clear keep the phase offset");
      // a quarter cycle in: the first control point reads near the sine's peak
      ModulatedDelay<>* a = ModulatedDelay<>::create(1024, SR);
      ModulatedDelay<>* b = ModulatedDelay<>::create(1024, SR);
      ModulatedDelay<>* both[2] = {a, b};
      for(ModulatedDelay<>* md : both){
        md->setMaxCents(1200);
        md->setDepth(4);
        md->setRate(1);
      }
      a->setPhase(1.25f);
      a->reset(DelayTime(500.0f));
      b->reset(DelayTime(500.0f));
      b->setPhase(0.25f);
      float first[64];
      trace(a, 64, [&](int k, float d){ first[k] = d; });
      CHECK_CLOSE(first[0], 504, 1e-3);
      bool same = true;
      trace(b, 64, [&](int k, float d){ same = same && d == first[k]; });
      CHECK(same);
      a->reset(DelayTime(500.0f));
      same = true;
      trace(a, 64, [&](int k, float d){ same = same && d == first[k]; });
      CHECK(same);
      b->clear(DelayTime(500.0f));
      same = true;
      trace(b, 64, [&](int k, float d){ same = same && d == first[k]; });
      CHECK(same);
      ModulatedDelay<>::destroy(a);
      ModulatedDelay<>::destroy(b);
    }
    {
      TEST("max delay");
      ModulatedDelay<LINEAR_INTERPOLATION>* md = ModulatedDelay<LINEAR_INTERPOLATION>::create(1000, SR);
      CHECK(md->getMaxDelay() >= 1000);
      md->reset(DelayTime(5000.0f));
      float buf[32] = {};
      md->process(buf, buf, 32);
      CHECK_EQUAL(buf[0], 0.0f);
      ModulatedDelay<LINEAR_INTERPOLATION>::destroy(md);
    }
  }
};
