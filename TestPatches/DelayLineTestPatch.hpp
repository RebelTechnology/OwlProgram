#include "TestPatch.hpp"
#include "DelayLine.h"

class DelayLineTestPatch : public TestPatch {
public:
  // A ramp is reproduced exactly by every interpolating method, so the
  // expected output of a fractional read of x[n] = n is n - delay.

  template<InterpolationMethod im>
  void checkRampPerSample(float delay, float expectedDelay, float tol){
    // size 16, so the 4-point taps straddle index 0 at every phase
    DelayLine<im>* line = DelayLine<im>::create(16);
    for(int n=0; n<100; ++n){
      line->write((float)n);
      if(n >= 20)
        CHECK_CLOSE(line->read(delay), n - expectedDelay, tol);
    }
    DelayLine<im>::destroy(line);
  }

  template<InterpolationMethod im>
  void checkRampBlocks(float delay, float expectedDelay, float tol){
    // block 24 on a line of 64: the contiguous runs split at every phase of the wrap
    const size_t len = 24;
    DelayLine<im>* line = DelayLine<im>::create(64);
    float in[len], out[len];
    float v = 0;
    for(int k=0; k<20; ++k){
      for(size_t i=0; i<len; ++i)
        in[i] = v++;
      line->process(in, out, len, delay);
      if(k > 2)
        for(size_t i=0; i<len; ++i)
          CHECK_CLOSE(out[i], in[i] - expectedDelay, tol);
    }
    DelayLine<im>::destroy(line);
  }

  template<InterpolationMethod im>
  void checkRampedDelay(float begin, float end){
    const size_t len = 32;
    DelayLine<im>* line = DelayLine<im>::create(128);
    float in[len], out[len];
    float v = 0;
    for(int k=0; k<6; ++k){
      for(size_t i=0; i<len; ++i)
        in[i] = v++;
      // ramp up, then down, each block starting where the last one ended
      bool up = k & 1;
      float b = up ? begin : end;
      float e = up ? end : begin;
      line->process(in, out, len, b, e);
      if(k > 1)
        for(size_t i=0; i<len; ++i)
          CHECK_CLOSE(out[i], in[i] - (b + (e - b)*i/len), 2e-3);
    }
    DelayLine<im>::destroy(line);
  }

  template<InterpolationMethod im>
  void checkLongLine(float tol){
    // x[n] = n mod 1024 on a 2^21 line read at 2 000 000.3: a float absolute
    // read position near 2^21 resolves only 1/4 sample and would read .25
    const size_t len = 256;
    const int32_t whole = 2000000;
    DelayLine<im>* line = DelayLine<im>::create(1<<21);
    CHECK_EQUAL((int)line->getSize(), 1<<21);
    float in[len], out[len];
    int32_t n = 0;
    int checked = 0;
    while(n < whole + 4*(int32_t)len){
      for(size_t i=0; i<len; ++i)
        in[i] = (float)((n + i) & 1023);
      line->process(in, out, len, DelayTime(whole, 0.3f));
      if(n > whole + 8){
        for(size_t i=0; i<len; ++i){
          int32_t m = (n + (int32_t)i - whole) & 1023;
          if(m >= 3 && m <= 1020){
            CHECK_CLOSE(out[i], m - 0.3f, tol);
            checked++;
          }
        }
      }
      n += len;
    }
    CHECK(checked > 0);
    DelayLine<im>::destroy(line);
  }

  /** Steady-state Thiran output for a sine of frequency w at a delay d */
  static float thiranSine(float w, int n, float d){
    int32_t N = (int32_t)floorf(d - 0.5f);
    float D = d - N;
    float a = (1 - D)/(1 + D);
    // H = (a + e^-jw) / (1 + a e^-jw)
    float nr = a + cosf(w), ni = -sinf(w);
    float dr = 1 + a*cosf(w), di = -a*sinf(w);
    float phase = atan2f(ni, nr) - atan2f(di, dr);
    return sinf(w*(n - N) + phase);
  }

  DelayLineTestPatch(){
    {
      TEST("DelayTime");
      DelayTime a(10.25f);
      CHECK_EQUAL(a.samples, 10);
      CHECK_EQUAL(a.fraction, 0.25f);
      DelayTime b(-0.25f);
      CHECK_EQUAL(b.samples, -1);
      CHECK_EQUAL(b.fraction, 0.75f);
      DelayTime c(5, 2.5f);
      CHECK_EQUAL(c.samples, 7);
      CHECK_EQUAL(c.fraction, 0.5f);
      DelayTime d(5, -0.25f);
      CHECK_EQUAL(d.samples, 4);
      CHECK_EQUAL(d.fraction, 0.75f);
      CHECK_EQUAL(c.difference(a), -2.75f);
      DelayTime e(2000000, 0.3f);
      CHECK_EQUAL(e.fraction, 0.3f);
    }
    {
      TEST("create");
      CHECK_EQUAL(DelayLine<NO_INTERPOLATION>::min_delay, 0.0f);
      CHECK_EQUAL(DelayLine<LINEAR_INTERPOLATION>::min_delay, 0.0f);
      CHECK_EQUAL(DelayLine<HERMITE_INTERPOLATION>::min_delay, 1.0f);
      CHECK_EQUAL(DelayLine<LAGRANGE3_INTERPOLATION>::min_delay, 1.0f);
      CHECK_EQUAL(DelayLine<THIRAN_INTERPOLATION>::min_delay, 0.5f);
      DelayLine<LINEAR_INTERPOLATION>* line = DelayLine<LINEAR_INTERPOLATION>::create(100);
      CHECK_EQUAL((int)line->getSize(), 128);
      CHECK_EQUAL((int)line->getWriteIndex(), 0);
      for(size_t i=0; i<line->getSize(); ++i)
        CHECK_EQUAL(line->getData()[i], 0.0f);
      line->write(1.0f);
      line->clear();
      CHECK_EQUAL(line->getData()[0], 0.0f);
      CHECK_EQUAL((int)line->getWriteIndex(), 0);
      DelayLine<LINEAR_INTERPOLATION>::destroy(line);
      line = DelayLine<LINEAR_INTERPOLATION>::create(64);
      CHECK_EQUAL((int)line->getSize(), 64);
      DelayLine<LINEAR_INTERPOLATION>::destroy(line);
    }
    {
      TEST("block write wraps");
      DelayLine<NO_INTERPOLATION>* line = DelayLine<NO_INTERPOLATION>::create(8);
      float in[5] = {1, 2, 3, 4, 5};
      line->write(in, 5);
      line->write(in, 5);
      CHECK_EQUAL((int)line->getWriteIndex(), 2);
      const float expect[8] = {4, 5, 3, 4, 5, 1, 2, 3};
      for(int i=0; i<8; ++i)
        CHECK_EQUAL(line->getData()[i], expect[i]);
      CHECK_EQUAL(line->read(0.0f), 5.0f);
      CHECK_EQUAL(line->read(6.0f), 4.0f);
      DelayLine<NO_INTERPOLATION>::destroy(line);
    }
    {
      TEST("integer delay");
      checkRampBlocks<NO_INTERPOLATION>(0, 0, 0);
      checkRampBlocks<NO_INTERPOLATION>(7, 7, 0);
      checkRampBlocks<NO_INTERPOLATION>(7.4f, 7, 0);
      checkRampBlocks<NO_INTERPOLATION>(7.5f, 8, 0);
      checkRampPerSample<NO_INTERPOLATION>(3.6f, 4, 0);
    }
    {
      TEST("fractional accuracy, per sample, wrapping at index 0");
      for(float d : {0.0f, 0.25f, 0.5f, 1.0f, 1.75f, 5.5f, 12.9f}){
        checkRampPerSample<LINEAR_INTERPOLATION>(d, d, 1e-4);
      }
      for(float d : {1.0f, 1.25f, 1.5f, 2.0f, 5.5f, 12.9f}){
        checkRampPerSample<HERMITE_INTERPOLATION>(d, d, 1e-4);
        checkRampPerSample<LAGRANGE3_INTERPOLATION>(d, d, 1e-4);
      }
    }
    {
      TEST("fractional accuracy, blocks, wrapping at index 0");
      for(float d : {0.0f, 0.3f, 0.5f, 3.7f, 16.5f, 37.25f}){
        checkRampBlocks<LINEAR_INTERPOLATION>(d, d, 2e-3);
      }
      for(float d : {1.0f, 1.3f, 1.5f, 3.7f, 16.5f, 37.25f}){
        checkRampBlocks<HERMITE_INTERPOLATION>(d, d, 2e-3);
        checkRampBlocks<LAGRANGE3_INTERPOLATION>(d, d, 2e-3);
      }
    }
    {
      TEST("Lagrange-3 is exact on a cubic");
      DelayLine<LAGRANGE3_INTERPOLATION>* line = DelayLine<LAGRANGE3_INTERPOLATION>::create(32);
      auto cubic = [](float t){ t *= 0.1f; return 0.5f*t*t*t - t*t + 0.25f*t; };
      for(int n=0; n<40; ++n){
        line->write(cubic(n));
        if(n > 8)
          CHECK_CLOSE(line->read(3.4f), cubic(n - 3.4f), 1e-4);
      }
      DelayLine<LAGRANGE3_INTERPOLATION>::destroy(line);
    }
    {
      TEST("Thiran allpass delay of a sine");
      for(float d : {0.5f, 0.8f, 1.0f, 1.49f, 7.3f}){
        for(float w : {0.05f, 0.5f, 1.5f}){
          DelayLine<THIRAN_INTERPOLATION>* line = DelayLine<THIRAN_INTERPOLATION>::create(32);
          for(int n=0; n<400; ++n){
            line->write(sinf(w*n));
            float y = line->read(d);
            if(n > 200)
              CHECK_CLOSE(y, thiranSine(w, n, d), 1e-4);
          }
          DelayLine<THIRAN_INTERPOLATION>::destroy(line);
        }
      }
      // at low frequency the phase delay is the nominal delay
      DelayLine<THIRAN_INTERPOLATION>* line = DelayLine<THIRAN_INTERPOLATION>::create(32);
      const float w = 0.01f;
      for(int n=0; n<2000; ++n){
        line->write(sinf(w*n));
        float y = line->read(3.3f);
        if(n > 1500)
          CHECK_CLOSE(y, sinf(w*(n - 3.3f)), 1e-3);
      }
      DelayLine<THIRAN_INTERPOLATION>::destroy(line);
    }
    {
      TEST("Thiran block read matches per-sample read");
      DelayLine<THIRAN_INTERPOLATION>* a = DelayLine<THIRAN_INTERPOLATION>::create(64);
      DelayLine<THIRAN_INTERPOLATION>* b = DelayLine<THIRAN_INTERPOLATION>::create(64);
      const size_t len = 24;
      float in[len], out[len];
      int n = 0;
      for(int k=0; k<10; ++k){
        for(size_t i=0; i<len; ++i)
          in[i] = sinf(0.3f*n++);
        a->process(in, out, len, 9.6f);
        for(size_t i=0; i<len; ++i){
          b->write(in[i]);
          CHECK_CLOSE(out[i], b->read(9.6f), 1e-6);
        }
      }
      DelayLine<THIRAN_INTERPOLATION>::destroy(a);
      DelayLine<THIRAN_INTERPOLATION>::destroy(b);
    }
    {
      TEST("two read heads");
      // two Thiran heads on one line give what two separate lines give
      DelayLine<THIRAN_INTERPOLATION>* shared = DelayLine<THIRAN_INTERPOLATION>::create(64);
      DelayLine<THIRAN_INTERPOLATION>* one = DelayLine<THIRAN_INTERPOLATION>::create(64);
      DelayLine<THIRAN_INTERPOLATION>* two = DelayLine<THIRAN_INTERPOLATION>::create(64);
      DelayLineHead h1, h2;
      const size_t len = 16;
      float in[len], o1[len], o2[len], r1[len], r2[len];
      int n = 0;
      for(int k=0; k<8; ++k){
        for(size_t i=0; i<len; ++i)
          in[i] = sinf(0.2f*n++);
        shared->write(in, len);
        shared->read(o1, len, 5.25f, h1);
        shared->read(o2, len, DelayTime(20.0f + 0.5f*k), DelayTime(20.5f + 0.5f*k), h2);
        one->process(in, r1, len, 5.25f);
        two->process(in, r2, len, 20.0f + 0.5f*k, 20.5f + 0.5f*k);
        for(size_t i=0; i<len; ++i){
          CHECK_EQUAL(o1[i], r1[i]);
          CHECK_EQUAL(o2[i], r2[i]);
        }
      }
      DelayLine<THIRAN_INTERPOLATION>::destroy(shared);
      DelayLine<THIRAN_INTERPOLATION>::destroy(one);
      DelayLine<THIRAN_INTERPOLATION>::destroy(two);
    }
    {
      TEST("ramped delay moves the right way");
      checkRampedDelay<LINEAR_INTERPOLATION>(10, 20);
      checkRampedDelay<LINEAR_INTERPOLATION>(3.25f, 4.0f);
      checkRampedDelay<HERMITE_INTERPOLATION>(10, 20);
      checkRampedDelay<HERMITE_INTERPOLATION>(1.0f, 2.5f);
      checkRampedDelay<LAGRANGE3_INTERPOLATION>(10, 20);
      checkRampedDelay<LAGRANGE3_INTERPOLATION>(30.5f, 31.0f);
    }
    {
      TEST("ramped delay keeps the long-line fraction");
      DelayLine<LINEAR_INTERPOLATION>* line = DelayLine<LINEAR_INTERPOLATION>::create(1<<21);
      const size_t len = 64;
      const int32_t whole = 2000000;
      float in[len], out[len];
      int32_t n = 0;
      while(n < whole + 2*(int32_t)len){
        for(size_t i=0; i<len; ++i)
          in[i] = (float)((n + i) & 255);
        line->process(in, out, len, DelayTime(whole, 0.1f), DelayTime(whole, 0.6f));
        if(n > whole + 8){
          for(size_t i=0; i<len; ++i){
            int32_t m = (n + (int32_t)i - whole) & 255;
            if(m >= 2 && m <= 254)
              CHECK_CLOSE(out[i], m - (0.1f + 0.5f*i/len), 1e-3);
          }
        }
        n += len;
      }
      DelayLine<LINEAR_INTERPOLATION>::destroy(line);
    }
    {
      TEST("long line keeps the fraction");
      checkLongLine<LINEAR_INTERPOLATION>(1e-3);
      checkLongLine<HERMITE_INTERPOLATION>(1e-3);
      checkLongLine<LAGRANGE3_INTERPOLATION>(1e-3);
    }
    {
      TEST("min delay");
      checkRampBlocks<LINEAR_INTERPOLATION>(-3, 0, 2e-3);
      checkRampBlocks<HERMITE_INTERPOLATION>(0, 1, 2e-3);
      checkRampBlocks<HERMITE_INTERPOLATION>(0.5f, 1, 2e-3);
      checkRampBlocks<LAGRANGE3_INTERPOLATION>(0.25f, 1, 2e-3);
      checkRampPerSample<HERMITE_INTERPOLATION>(0, 1, 1e-4);
      checkRampPerSample<LAGRANGE3_INTERPOLATION>(-1, 1, 1e-4);
      checkRampedDelay<HERMITE_INTERPOLATION>(1, 4);
      // Thiran below 0.5 reads at 0.5
      DelayLine<THIRAN_INTERPOLATION>* a = DelayLine<THIRAN_INTERPOLATION>::create(16);
      DelayLine<THIRAN_INTERPOLATION>* b = DelayLine<THIRAN_INTERPOLATION>::create(16);
      for(int n=0; n<50; ++n){
        a->write(sinf(0.4f*n));
        b->write(sinf(0.4f*n));
        CHECK_EQUAL(a->read(0.1f), b->read(0.5f));
      }
      DelayLine<THIRAN_INTERPOLATION>::destroy(a);
      DelayLine<THIRAN_INTERPOLATION>::destroy(b);
    }
    {
      TEST("max delay");
      const size_t len = 24;
      DelayLine<HERMITE_INTERPOLATION>* line = DelayLine<HERMITE_INTERPOLATION>::create(64);
      CHECK_EQUAL(line->getMaxDelay(len), 64.0f - 2 - len);
      CHECK_EQUAL(line->getMaxDelay(), 64.0f - 3);
      DelayLine<HERMITE_INTERPOLATION>::destroy(line);
      checkRampBlocks<HERMITE_INTERPOLATION>(64 - 2 - len, 64 - 2 - len, 2e-3);
      checkRampBlocks<HERMITE_INTERPOLATION>(100, 64 - 2 - len, 2e-3);
      checkRampBlocks<LINEAR_INTERPOLATION>(100, 64 - 1 - len, 2e-3);
      checkRampBlocks<NO_INTERPOLATION>(100, 64 - 1 - len, 0);
      checkRampPerSample<LINEAR_INTERPOLATION>(15, 14, 1e-4);
      checkRampPerSample<HERMITE_INTERPOLATION>(15, 13, 1e-4);
    }
  }
};
