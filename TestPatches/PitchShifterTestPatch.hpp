#include "TestPatch.hpp"
#include "PitchShifter.h"

/*
 * Unit test for PitchShifter: shifts are in tune up and down (including
 * past an octave), the heads' gains sum to exactly one for every layout and
 * law, the output stays continuous while the heads jump and while the grain
 * changes, the block size doesn't matter, and quantised shifts snap to
 * semitones with hysteresis. With pitch-synchronous jumps, tones that slip
 * or cancel with plain jumps come out in tune at a steady level, and the
 * gains, continuity and block-size independence still hold.
 */
class PitchShifterTestPatch : public TestPatch {
public:
  typedef PitchShifter<LINEAR_INTERPOLATION> Shifter;
  static const size_t LEN = 96000;

  struct Noise {
    uint32_t state = 12345;
    float next(){
      state = state*1664525u + 1013904223u;
      return (float)(int32_t)state * (1.0f/2147483648.0f);
    }
  };

  float* buffer;

  /** buffer = a unit sine of f Hz through s, in blocks of block */
  static void renderSine(Shifter* s, float* dst, size_t len, float f, size_t block = 32){
    float w = 2*M_PI*f/48000;
    for(size_t n=0; n<len; n+=block){
      size_t m = min(block, len - n);
      for(size_t i=0; i<m; ++i)
        dst[n+i] = sinf(w*(float)((n + i) % 48000));
      s->process(dst + n, dst + n, m);
    }
  }

  /** Frequency in Hz of x[from, len) from its rising zero crossings, interpolated */
  static float frequency(const float* x, size_t from, size_t len){
    double first = -1, last = -1;
    int count = 0;
    for(size_t i=from+1; i<len; ++i){
      if(x[i-1] < 0 && x[i] >= 0){
        double t = (i - 1) + x[i-1]/(double)(x[i-1] - x[i]);
        if(first < 0)
          first = t;
        last = t;
        count++;
      }
    }
    return count > 1 ? (float)((count - 1)*48000/(last - first)) : 0.0f;
  }

  static float cents(float f, float ref){
    return 1200*log2f(f/ref);
  }

  /** Largest |x[n] - x[n-1]| over [from, len) */
  static float largestStep(const float* x, size_t from, size_t len){
    float largest = 0;
    for(size_t i=from+1; i<len; ++i)
      largest = max(largest, fabsf(x[i] - x[i-1]));
    return largest;
  }

  PitchShifterTestPatch(){
    buffer = new float[LEN];
    {
      TEST("create");
      Shifter* s = Shifter::create(4800, 32);
      CHECK_EQUAL((int)s->getHeads(), 2);
      CHECK_EQUAL(s->getGrainSize(), Shifter::default_grain);
      CHECK_EQUAL(s->getMaxGrainSize(), 4800.0f);
      CHECK_EQUAL(s->getRatio(), 1.0f);
      CHECK_EQUAL(s->getCrossfade(), 1.0f);
      CHECK_EQUAL(s->getFadeLaw(), XFADE_EQUAL_POWER);
      CHECK_CLOSE(s->getLatency(), 2400.0f, 1e-3f);
      s->setGrainSize(10000);
      CHECK_EQUAL(s->getGrainSize(), 4800.0f);
      s->setGrainSize(1);
      CHECK_EQUAL(s->getGrainSize(), Shifter::min_grain);
      s->setShift(100);
      CHECK_EQUAL(s->getShift(), Shifter::max_shift);
      s->setRatio(0.5f);
      CHECK_CLOSE(s->getShift(), -12.0f, 1e-4f);
      Shifter::destroy(s);
      Shifter* t = Shifter::create(2400, 32, 9);
      CHECK_EQUAL((int)t->getHeads(), (int)Shifter::max_heads);
      Shifter::destroy(t);
    }
    {
      TEST("in tune");
      // 500 Hz is a whole number of periods in a grain of 2400, so the heads
      // are in phase and the output is exactly f*ratio. 523 Hz is 26.15
      // periods: each handoff slips the phase by 0.15 period, against the
      // heads' motion, at the handoff rate |1 - ratio| fs/G
      const float shifts[] = {12, 7, 5, -5, -7, -12, 19, 24, -24};
      for(float st : shifts){
        for(float f : {500.0f, 523.0f}){
          Shifter* s = Shifter::create(4800, 32);
          s->setShift(st);
          renderSine(s, buffer, 96000, f);
          float measured = frequency(buffer, 24000, 96000);
          float ratio = powf(2, st/12);
          float slip = f == 500.0f ? 0 : 0.15f*fabsf(1 - ratio)*48000/2400;
          float expected = f*ratio + (ratio > 1 ? -slip : slip);
          if(!CHECK_CLOSE(cents(measured, expected), 0.0f, 0.05f))
            debugMessage("shift, f, measured", st, f, measured);
          Shifter::destroy(s);
        }
      }
    }
    {
      TEST("Hermite in tune");
      PitchShifter<HERMITE_INTERPOLATION>* s = PitchShifter<HERMITE_INTERPOLATION>::create(4800, 32);
      s->setShift(-12);
      float w = 2*M_PI*500/48000;
      for(size_t n=0; n<LEN; n+=32){
        for(size_t i=0; i<32; ++i)
          buffer[n+i] = sinf(w*(float)((n + i) % 48000));
        s->process(buffer + n, buffer + n, 32);
      }
      CHECK_CLOSE(cents(frequency(buffer, 24000, LEN), 250), 0.0f, 0.05f);
      PitchShifter<HERMITE_INTERPOLATION>::destroy(s);
    }
    {
      TEST("gains sum to one");
      // equal gain and linear windows sum to 1 in amplitude: DC passes unchanged
      struct Layout { size_t heads; CrossfadeLaw law; float crossfade; };
      const Layout layouts[] = {
        {2, XFADE_EQUAL_GAIN, 1}, {2, XFADE_EQUAL_GAIN, 0.3f}, {2, XFADE_LINEAR, 1},
        {2, XFADE_LINEAR, 0.05f}, {3, XFADE_EQUAL_GAIN, 1}, {3, XFADE_LINEAR, 1},
        {4, XFADE_EQUAL_GAIN, 1}, {4, XFADE_LINEAR, 1}};
      for(const Layout& l : layouts){
        for(float st : {12.0f, -7.0f, 0.3f}){
          Shifter* s = Shifter::create(1200, 32, l.heads);
          s->setGrainSize(1000);
          s->setFadeLaw(l.law);
          s->setCrossfade(l.crossfade);
          s->setShift(st);
          float worst = 0;
          float in[32], out[32];
          for(size_t i=0; i<32; ++i)
            in[i] = 1;
          for(int k=0; k<1500; ++k){
            s->process(in, out, 32);
            if(k > 200)
              for(size_t i=0; i<32; ++i)
                worst = max(worst, fabsf(out[i] - 1));
          }
          if(!CHECK_CLOSE(worst, 0.0f, 1e-5f))
            debugMessage("heads, law, shift", (float)l.heads, (float)l.law, st);
          Shifter::destroy(s);
        }
      }
    }
    {
      TEST("equal power keeps the level of noise");
      // integer reads, so that interpolation loses no HF (linear reads at moving
      // fractions lose 1.76 dB of white noise: 1 - 2/3 E[f(1-f)])
      typedef PitchShifter<NO_INTERPOLATION> IntegerShifter;
      for(size_t heads : {(size_t)2, (size_t)3, (size_t)4}){
        IntegerShifter* s = IntegerShifter::create(2400, 32, heads);
        s->setShift(-5);
        Noise noise;
        double ein = 0, eout = 0;
        float in[32], out[32];
        for(int k=0; k<30000; ++k){
          for(size_t i=0; i<32; ++i)
            in[i] = noise.next();
          s->process(in, out, 32);
          if(k > 500)
            for(size_t i=0; i<32; ++i){
              ein += in[i]*in[i];
              eout += out[i]*out[i];
            }
        }
        float db = 10*log10f((float)(eout/ein));
        CHECK_CLOSE(db, 0.0f, 0.2f);
        IntegerShifter::destroy(s);
      }
    }
    {
      TEST("continuous through jumps and grain changes");
      // a unit sine of w changes by at most w per sample; a head jumping while it sounds would step by ~1
      for(float st : {12.0f, -12.0f, 7.0f}){
        Shifter* s = Shifter::create(4800, 32);
        s->setFadeLaw(XFADE_EQUAL_GAIN);
        s->setCrossfade(0.5f);
        const float f = 997;
        float w = 2*M_PI*f/48000;
        s->setShift(st);
        for(size_t n=0; n<LEN; n+=32){
          if(n == 24000)
            s->setGrainSize(900);
          if(n == 48000)
            s->setGrainSize(4100);
          if(n == 72000)
            s->setShift(st > 0 ? -st : st + 3);
          for(size_t i=0; i<32; ++i)
            buffer[n+i] = sinf(w*(float)((n + i) % 48000));
          s->process(buffer + n, buffer + n, 32);
        }
        float limit = 1.1f*w*max(s->getRatio(), powf(2, st/12)) + 0.01f;
        float step = largestStep(buffer, 6000, LEN);
        CHECK(step < limit);
        if(!(step < limit))
          debugMessage("shift, step, limit", st, step, limit);
        Shifter::destroy(s);
      }
    }
    {
      TEST("block size independent");
      Shifter* a = Shifter::create(2400, 64);
      Shifter* b = Shifter::create(2400, 64);
      Shifter* c = Shifter::create(2400, 7); // process() splits longer calls
      for(Shifter* s : {a, b, c})
        s->setShift(7);
      float x[64], ya[64], yb[64], yc[64];
      int n = 0;
      float worst = 0;
      for(int k=0; k<1000; ++k){
        for(size_t i=0; i<64; ++i)
          x[i] = sinf(0.05f*n++);
        a->process(x, ya, 64);
        b->process(x, yb, 32);
        b->process(x + 32, yb + 32, 32);
        c->process(x, yc, 64);
        for(size_t i=0; i<64; ++i)
          worst = max(worst, max(fabsf(ya[i] - yb[i]), fabsf(ya[i] - yc[i])));
      }
      CHECK_CLOSE(worst, 0.0f, 1e-4f);
      Shifter::destroy(a);
      Shifter::destroy(b);
      Shifter::destroy(c);
    }
    {
      TEST("ratio 1");
      // the heads stand still: after reset() head 1 alone sounds, at its full gain
      Shifter* s = Shifter::create(1000, 32);
      s->setGrainSize(1000);
      s->setFadeLaw(XFADE_EQUAL_GAIN);
      float in[32], out[32];
      for(size_t i=0; i<32; ++i)
        in[i] = 1;
      for(int k=0; k<100; ++k)
        s->process(in, out, 32);
      CHECK_CLOSE(out[31], 1.0f, 1e-6f);
      Shifter::destroy(s);
    }
    {
      TEST("pitch sync create");
      Shifter* s = Shifter::create(4800, 32, 2, 480);
      CHECK_EQUAL(s->getMaxSyncRange(), 480);
      CHECK_EQUAL(s->getSyncRange(), 0);
      CHECK_CLOSE(s->getLatency(), 2400.0f, 1e-3f);
      s->setSyncRange(1000);
      CHECK_EQUAL(s->getSyncRange(), 480);
      CHECK_CLOSE(s->getLatency(), 2640.0f, 1e-3f);
      s->setSyncRange(-3);
      CHECK_EQUAL(s->getSyncRange(), 0);
      Shifter::destroy(s);
      Shifter* t = Shifter::create(4800, 32);
      t->setSyncRange(100);
      CHECK_EQUAL(t->getSyncRange(), 0);
      Shifter::destroy(t);
    }
    {
      TEST("pitch sync in tune");
      // 523 Hz slips 0.15 period per handoff with plain jumps; 1234 Hz is
      // 96.1 periods in the grain, 1010 Hz meets the heads in antiphase.
      // Synchronous jumps put each head in phase with the one before it:
      // the output is f*ratio for every layout
      const float shifts[] = {12, 7, -5, -12, 19, -24};
      for(size_t heads : {(size_t)2, (size_t)3, (size_t)4}){
        for(float st : shifts){
          for(float f : {523.0f, 1234.0f, 1010.0f}){
            Shifter* s = Shifter::create(4800, 32, heads, 480);
            s->setSyncRange(480);
            s->setShift(st);
            renderSine(s, buffer, 96000, f);
            float measured = frequency(buffer, 24000, 96000);
            if(!CHECK_CLOSE(cents(measured, f*powf(2, st/12)), 0.0f, 0.2f))
              debugMessage("heads, shift, f", (float)heads, st, f);
            Shifter::destroy(s);
          }
        }
      }
    }
    {
      TEST("pitch sync keeps the envelope");
      // the heads in antiphase cancel with plain jumps; in phase, equal gain
      // windows sum a sine to a constant amplitude
      for(bool synced : {false, true}){
        Shifter* s = Shifter::create(4800, 32, 2, 480);
        s->setFadeLaw(XFADE_EQUAL_GAIN);
        s->setSyncRange(synced ? 480 : 0);
        s->setShift(12);
        renderSine(s, buffer, LEN, 1010);
        // the envelope: the largest |y| over each output period (2020 Hz, 23.8 samples)
        float lowest = 1, highest = 0;
        for(size_t n=24000; n+24<LEN; n+=24){
          float e = 0;
          for(size_t i=0; i<24; ++i)
            e = max(e, fabsf(buffer[n+i]));
          lowest = min(lowest, e);
          highest = max(highest, e);
        }
        float db = 20*log10f(highest/max(lowest, 1e-6f));
        bool ok = synced ? db < 0.3f : db > 20;
        CHECK(ok);
        if(!ok)
          debugMessage("synced, envelope dB", (float)synced, db);
        Shifter::destroy(s);
      }
    }
    {
      TEST("pitch sync continuous and unit gain");
      for(float st : {12.0f, -12.0f, 7.0f}){
        Shifter* s = Shifter::create(4800, 32, 2, 480);
        s->setSyncRange(480);
        s->setFadeLaw(XFADE_EQUAL_GAIN);
        s->setCrossfade(0.5f);
        const float f = 997;
        float w = 2*M_PI*f/48000;
        s->setShift(st);
        for(size_t n=0; n<LEN; n+=32){
          if(n == 24000)
            s->setGrainSize(900);
          if(n == 48000)
            s->setGrainSize(4100);
          if(n == 72000)
            s->setShift(st > 0 ? -st : st + 3);
          for(size_t i=0; i<32; ++i)
            buffer[n+i] = sinf(w*(float)((n + i) % 48000));
          s->process(buffer + n, buffer + n, 32);
        }
        float limit = 1.1f*w*max(s->getRatio(), powf(2, st/12)) + 0.01f;
        float step = largestStep(buffer, 6000, LEN);
        CHECK(step < limit);
        if(!(step < limit))
          debugMessage("shift, step, limit", st, step, limit);
        Shifter::destroy(s);
      }
      // DC through the line, the search reading it as perfectly correlated everywhere
      for(size_t heads : {(size_t)2, (size_t)4}){
        Shifter* s = Shifter::create(1200, 32, heads, 240);
        s->setGrainSize(1000);
        s->setFadeLaw(XFADE_EQUAL_GAIN);
        s->setSyncRange(240);
        s->setShift(-7);
        float worst = 0;
        float in[32], out[32];
        for(size_t i=0; i<32; ++i)
          in[i] = 1;
        for(int k=0; k<1500; ++k){
          s->process(in, out, 32);
          if(k > 200)
            for(size_t i=0; i<32; ++i)
              worst = max(worst, fabsf(out[i] - 1));
        }
        CHECK_CLOSE(worst, 0.0f, 1e-5f);
        Shifter::destroy(s);
      }
    }
    {
      TEST("pitch sync block size independent");
      Shifter* a = Shifter::create(2400, 64, 2, 300);
      Shifter* b = Shifter::create(2400, 64, 2, 300);
      for(Shifter* s : {a, b}){
        s->setShift(7);
        s->setSyncRange(300);
      }
      float x[64], ya[64], yb[64];
      int n = 0;
      float worst = 0;
      for(int k=0; k<1000; ++k){
        for(size_t i=0; i<64; ++i)
          x[i] = sinf(0.05f*n++);
        a->process(x, ya, 64);
        b->process(x, yb, 32);
        b->process(x + 32, yb + 32, 32);
        for(size_t i=0; i<64; ++i)
          worst = max(worst, fabsf(ya[i] - yb[i]));
      }
      CHECK_CLOSE(worst, 0.0f, 1e-3f);
      Shifter::destroy(a);
      Shifter::destroy(b);
    }
    {
      TEST("pitch sync spread over calls of any length");
      // the searches run ahead of the jumps on the same input whatever the
      // calls' lengths, so calls of 1 to 64 samples match blocks of 64
      for(float st : {12.0f, -12.0f, 7.0f, -5.0f}){
        Shifter* a = Shifter::create(2400, 64, 2, 480);
        Shifter* b = Shifter::create(2400, 64, 2, 480);
        for(Shifter* s : {a, b}){
          s->setFadeLaw(XFADE_EQUAL_GAIN);
          s->setShift(st);
          s->setSyncRange(480);
        }
        float* yb = new float[LEN];
        const float w = 2*M_PI*1234/48000;
        for(size_t n=0; n<LEN; ++n)
          buffer[n] = yb[n] = sinf(w*(float)(n % 48000));
        for(size_t n=0; n<LEN; n+=64)
          a->process(buffer + n, buffer + n, 64);
        uint32_t r = 7;
        for(size_t n=0; n<LEN;){
          r = r*1664525u + 1013904223u;
          size_t m = min((size_t)(1 + (r >> 26)), LEN - n);
          b->process(yb + n, yb + n, m);
          n += m;
        }
        float worst = 0;
        for(size_t n=0; n<LEN; ++n)
          worst = max(worst, fabsf(buffer[n] - yb[n]));
        if(!CHECK_CLOSE(worst, 0.0f, 1e-3f))
          debugMessage("shift, worst", st, worst);
        float measured = frequency(yb, 24000, LEN);
        if(!CHECK_CLOSE(cents(measured, 1234*powf(2, st/12)), 0.0f, 0.2f))
          debugMessage("shift, Hz", st, measured);
        delete[] yb;
        Shifter::destroy(a);
        Shifter::destroy(b);
      }
    }
    {
      TEST("pitch sync spread while the shift moves");
      // a vibrato on the shift moves every jump each block; the searches
      // follow the jumps, so no block runs much of one, and the heads still
      // jump in phase (equal gain windows keep the sine's envelope)
      for(size_t heads : {(size_t)2, (size_t)4}){
        for(float st : {12.0f, -12.0f, 7.0f}){
          Shifter* s = Shifter::create(4800, 32, heads, 480);
          s->setFadeLaw(XFADE_EQUAL_GAIN);
          s->setSyncRange(480);
          const float f = 1010;
          const float w = 2*M_PI*f/48000;
          uint32_t worst = 0;
          for(size_t n=0; n<LEN; n+=32){
            s->setShift(st + 0.5f*sinf(2*M_PI*5*n/48000));
            for(size_t i=0; i<32; ++i)
              buffer[n+i] = sinf(w*(float)((n + i) % 48000));
            uint32_t before = s->getSearchWork();
            s->process(buffer + n, buffer + n, 32);
            if(n >= 24000)
              worst = max(worst, s->getSearchWork() - before);
          }
          // one whole search: (480/7)² + 15*480, about 12k
          bool spread = worst < 600;
          CHECK(spread);
          if(!spread)
            debugMessage("heads, shift, worst block's multiply-adds", (float)heads, st, (float)worst);
          float lowest = 1, highest = 0;
          for(size_t n=24000; n+48<LEN; n+=48){
            float e = 0;
            for(size_t i=0; i<48; ++i)
              e = max(e, fabsf(buffer[n+i]));
            lowest = min(lowest, e);
            highest = max(highest, e);
          }
          float db = 20*log10f(highest/max(lowest, 1e-6f));
          bool aligned = db < 0.3f;
          CHECK(aligned);
          if(!aligned)
            debugMessage("heads, shift, envelope dB", (float)heads, st, db);
          Shifter::destroy(s);
        }
      }
    }
    {
      TEST("quantised");
      Shifter* s = Shifter::create(2400, 32);
      CHECK_EQUAL(s->getHysteresis(), Shifter::default_hysteresis);
      s->setShift(6.4f);
      CHECK_CLOSE(s->getShift(), 6.4f, 1e-6f);
      s->setQuantise(true);
      CHECK(s->isQuantised());
      CHECK_EQUAL(s->getShift(), 6.0f);
      s->setShift(6.55f); // within the hysteresis: stays
      CHECK_EQUAL(s->getShift(), 6.0f);
      s->setShift(6.65f);
      CHECK_EQUAL(s->getShift(), 7.0f);
      s->setShift(6.45f);
      CHECK_EQUAL(s->getShift(), 7.0f);
      s->setShift(6.35f);
      CHECK_EQUAL(s->getShift(), 6.0f);
      s->setShift(-11.8f);
      CHECK_EQUAL(s->getShift(), -12.0f);
      CHECK_CLOSE(s->getRatio(), 0.5f, 1e-6f);
      s->setShift(7.0f);
      CHECK_CLOSE(s->getRatio(), 1.4983071f, 1e-6f);
      s->setHysteresis(-1);
      CHECK_EQUAL(s->getHysteresis(), 0.0f);
      s->setHysteresis(0.25f);
      CHECK_EQUAL(s->getHysteresis(), 0.25f);
      s->setHysteresis(0);
      s->setShift(7.51f);
      CHECK_EQUAL(s->getShift(), 8.0f);
      s->setQuantise(false);
      CHECK_CLOSE(s->getShift(), 7.51f, 1e-6f);
      Shifter::destroy(s);
    }
    delete[] buffer;
  }
};
