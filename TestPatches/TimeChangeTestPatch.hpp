#include "TestPatch.hpp"
#include "TimeChange.h"

/*
 * Unit test for TimeChange: the output stays continuous when the delay
 * steps, an equal-power fade keeps the power of uncorrelated heads, a fade's
 * length doesn't depend on the block size, a length changed during a fade
 * keeps its gain, changes during a fade queue, and
 * QUANT snaps to the tempo with hysteresis, and a head read before the write
 * (a read offset) reads what one after it would, so a QUANT feedback head
 * lands on the division.
 */
class TimeChangeTestPatch : public TestPatch {
public:
  typedef DelayLine<LINEAR_INTERPOLATION> Line;
  typedef TimeChange<LINEAR_INTERPOLATION> Change;

  struct Noise {
    uint32_t state = 12345;
    float next(){
      state = state*1664525u + 1013904223u;
      return (float)(int32_t)state * (1.0f/2147483648.0f);
    }
  };

  // Largest |y[n] - y[n-1]| of a unit sine of frequency w through c on a
  // line of 4096, the delay stepping from 100 to 1100 at sample 4096.
  static float largestStep(Change* c, float w, size_t block){
    Line* line = Line::create(4096);
    c->reset(100);
    float in[64], out[64];
    float last = 0, largest = 0;
    int n = 0;
    while(n < 4096*4){
      if(n == 4096)
        c->setDelay(1100);
      for(size_t i=0; i<block; ++i)
        in[i] = sinf(w*(n + i));
      c->process(*line, in, out, block);
      for(size_t i=0; i<block; ++i){
        if(n + i > 2048)
          largest = max(largest, fabsf(out[i] - last));
        last = out[i];
      }
      n += block;
    }
    Line::destroy(line);
    return largest;
  }

  // Render len samples of x[n] = n through a fade from 100 to 200 of fade
  // samples, linear law, in blocks of block.
  static void renderFade(float* dst, size_t len, size_t block, size_t fade){
    Line* line = Line::create(1024);
    Change* c = Change::create(block, TIMECHANGE_XFADE, fade);
    c->setFadeLaw(XFADE_EQUAL_POWER);
    c->reset(100);
    float in[64];
    for(size_t n=0; n<len; n+=block){
      if(n == 960)
        c->setDelay(200);
      for(size_t i=0; i<block; ++i)
        in[i] = sinf(0.01f*(n + i));
      c->process(*line, in, dst + n, block);
    }
    Change::destroy(c);
    Line::destroy(line);
  }

  TimeChangeTestPatch(){
    {
      TEST("create");
      Change* c = Change::create(32);
      CHECK_EQUAL(c->getMode(), TIMECHANGE_XFADE);
      CHECK_EQUAL((int)c->getFadeLength(), 2400);
      CHECK_EQUAL(c->getFadeLaw(), XFADE_EQUAL_POWER);
      CHECK_EQUAL(c->getGlideRate(), Change::default_glide_rate);
      CHECK_EQUAL(c->getDelay().toFloat(), 0.0f);
      CHECK(!c->isFading());
      c->setFadeLength(0);
      CHECK_EQUAL((int)c->getFadeLength(), 1);
      Change::destroy(c);
    }
    {
      TEST("settled XFADE is one plain read");
      Line* a = Line::create(256);
      Line* b = Line::create(256);
      Change* c = Change::create(32);
      c->reset(DelayTime(37, 0.25f));
      float in[32], o1[32], o2[32];
      int n = 0;
      for(int k=0; k<20; ++k){
        for(size_t i=0; i<32; ++i)
          in[i] = sinf(0.3f*n++);
        c->process(*a, in, o1, 32);
        b->process(in, o2, 32, DelayTime(37, 0.25f));
        for(size_t i=0; i<32; ++i)
          CHECK_EQUAL(o1[i], o2[i]);
        CHECK(!c->isFading());
      }
      Change::destroy(c);
      Line::destroy(a);
      Line::destroy(b);
    }
    {
      TEST("no discontinuity on a step");
      // a unit sine moves by at most w per sample; a hard switch jumps
      const float w = 0.13f;
      Change* c = Change::create(64, TIMECHANGE_XFADE, 1000);
      float hard;
      {
        Line* line = Line::create(4096);
        float in[64], out[64], last = 0;
        hard = 0;
        for(int n=0; n<4096*2; n+=64){
          for(size_t i=0; i<64; ++i)
            in[i] = sinf(w*(n + i));
          line->process(in, out, 64, n < 4096 ? 100 : 1100);
          for(size_t i=0; i<64; ++i){
            if(n + i > 2048)
              hard = max(hard, fabsf(out[i] - last));
            last = out[i];
          }
        }
        Line::destroy(line);
      }
      CHECK(hard > 3*w);
      // XFADE: the heads' slopes, w*(|gA| + |gB|) <= w*sqrt(2), plus the gains' slopes
      for(CrossfadeLaw law : {XFADE_EQUAL_POWER, XFADE_EQUAL_GAIN, XFADE_LINEAR}){
        c->setFadeLaw(law);
        for(size_t block : {16, 64}){
          float s = largestStep(c, w, block);
          CHECK(s <= w*1.4143f + 4.0f/1000);
          CHECK(s >= w*0.99f);
        }
      }
      // GLIDE: the delay grows at most rate per sample, so the sine slows to w*(1 - rate)
      c->setMode(TIMECHANGE_GLIDE);
      c->setGlideRate(0.25f);
      float s = largestStep(c, w, 32);
      CHECK(s <= w*1.001f);
      CHECK(s >= w*0.99f);
      Change::destroy(c);
    }
    {
      TEST("GLIDE is rate limited and arrives");
      // x[n] = n through a delay d(n) reads n - d(n)
      Line* line = Line::create(4096);
      Change* c = Change::create(32, TIMECHANGE_GLIDE);
      c->setGlideRate(0.5f);
      c->reset(1000);
      float in[32], out[32];
      float last = 0;
      int n = 0;
      bool arrived = false;
      for(int k=0; k<100; ++k){
        if(k == 40){
          CHECK_EQUAL(c->getDelay().toFloat(), 1000.0f);
          c->setDelay(DelayTime(400, 0.5f));
        }
        for(size_t i=0; i<32; ++i)
          in[i] = (float)(n + i);
        c->process(*line, in, out, 32);
        for(size_t i=0; i<32; ++i){
          if(n + i > 1100){
            float d = (n + i) - out[i];
            CHECK(d >= 400.5f - 1e-3f);
            CHECK(d <= 1000.0f + 1e-3f);
            CHECK(fabsf(out[i] - last - 1.0f) <= 0.5f + 1e-3f);
          }
          last = out[i];
        }
        n += 32;
        if(c->getDelay().toFloat() == 400.5f && !arrived){
          arrived = true;
          // 599.5 samples at 0.5 per sample from 1280: 1199 samples
          CHECK(n >= 1280 + 1199);
          CHECK(n < 1280 + 1199 + 32);
        }
      }
      CHECK(arrived);
      for(size_t i=0; i<32; ++i)
        CHECK_CLOSE(out[i], (n - 32 + i) - 400.5f, 1e-3f);
      Change::destroy(c);
      Line::destroy(line);
    }
    {
      TEST("GLIDE target clamped to the line");
      Line* line = Line::create(1024);
      Change* c = Change::create(32, TIMECHANGE_GLIDE);
      c->setGlideRate(1);
      c->reset(100);
      c->setDelay(1000000.0f);
      float buf[32] = {};
      for(int k=0; k<100; ++k)
        c->process(*line, buf, buf, 32);
      CHECK_EQUAL(c->getDelay().toFloat(), line->getMaxDelay(32));
      c->setDelay(100);
      for(int k=0; k<40; ++k)
        c->process(*line, buf, buf, 32);
      CHECK_EQUAL(c->getDelay().toFloat(), 100.0f);
      Change::destroy(c);
      Line::destroy(line);
    }
    {
      TEST("constant power through a fade");
      // white noise, heads 3000 samples apart: uncorrelated
      const size_t fade = 16384;
      const size_t win = 2048;
      for(CrossfadeLaw law : {XFADE_EQUAL_POWER, XFADE_LINEAR}){
        Line* line = Line::create(8192);
        Change* c = Change::create(64, TIMECHANGE_XFADE, fade);
        c->setFadeLaw(law);
        c->reset(1000);
        Noise noise;
        float in[64], out[64];
        double inPower = 0, power = 0, lowest = 1e9, highest = 0, middle = 0;
        size_t count = 0, n = 0;
        while(n < 8192 + fade){
          if(n == 8192)
            c->setDelay(4000);
          for(size_t i=0; i<64; ++i)
            in[i] = noise.next();
          c->process(*line, in, out, 64);
          if(n >= 8192){
            for(size_t i=0; i<64; ++i){
              power += out[i]*out[i];
              inPower += in[i]*in[i];
            }
            count += 64;
            if(count == win){
              double ratio = power/inPower;
              lowest = min(lowest, ratio);
              highest = max(highest, ratio);
              if(n + 64 - 8192 == fade/2 + win)
                middle = ratio;
              power = inPower = count = 0;
            }
          }
          n += 64;
        }
        CHECK(!c->isFading());
        double lo = 10*log10(lowest), hi = 10*log10(highest), mid = 10*log10(middle);
        if(law == XFADE_EQUAL_POWER){
          CHECK(lo > -0.5);
          CHECK(hi < 0.5);
        }else{
          // linear: (1-t)^2 + t^2, -2.9 dB at t = 0.56
          CHECK(mid < -2.4);
          CHECK(mid > -3.6);
        }
        Change::destroy(c);
        Line::destroy(line);
      }
    }
    {
      TEST("gains");
      // DC through a fade: equal gain and linear keep 1, equal power peaks at sqrt(2)
      for(CrossfadeLaw law : {XFADE_EQUAL_POWER, XFADE_EQUAL_GAIN, XFADE_LINEAR}){
        Line* line = Line::create(1024);
        Change* c = Change::create(32, TIMECHANGE_XFADE, 320);
        c->setFadeLaw(law);
        c->reset(10);
        float in[32], out[32], peak = 0;
        for(size_t i=0; i<32; ++i)
          in[i] = 1;
        for(int k=0; k<40; ++k){
          if(k == 20)
            c->setDelay(500);
          c->process(*line, in, out, 32);
          if(k >= 20)
            for(size_t i=0; i<32; ++i){
              peak = max(peak, out[i]);
              if(law != XFADE_EQUAL_POWER)
                CHECK_CLOSE(out[i], 1.0f, 1e-5f);
            }
        }
        if(law == XFADE_EQUAL_POWER)
          CHECK_CLOSE(peak, sqrtf(2), 1e-3f);
        Change::destroy(c);
        Line::destroy(line);
      }
    }
    {
      TEST("fade length independent of the block size");
      const size_t len = 960*4;
      float* a = new float[len];
      float* b = new float[len];
      float* d = new float[len];
      // 1000-sample fade from 960: ends mid-block for 16, 48 and 64
      renderFade(a, len, 16, 1000);
      renderFade(b, len, 48, 1000);
      renderFade(d, len, 64, 1000);
      for(size_t i=0; i<len; ++i){
        CHECK_CLOSE(a[i], b[i], 1e-5f);
        CHECK_CLOSE(a[i], d[i], 1e-5f);
      }
      // before the fade the old delay, after it the new one
      for(size_t i=200; i<960; ++i)
        CHECK_CLOSE(a[i], sinf(0.01f*(i - 100.0f)), 1e-4f);
      for(size_t i=1960; i<len; ++i)
        CHECK_CLOSE(a[i], sinf(0.01f*(i - 200.0f)), 1e-4f);
      CHECK(fabsf(a[1959] - sinf(0.01f*1759)) < 1e-4f);
      CHECK(fabsf(a[1900] - sinf(0.01f*1700)) > 1e-3f);
      delete[] a;
      delete[] b;
      delete[] d;
    }
    {
      TEST("queueing");
      // x[n] = n: a fade from d0 to d1 with the linear law reads n - d0 - t (d1 - d0)
      Line* line = Line::create(2048);
      Change* c = Change::create(32, TIMECHANGE_XFADE, 100);
      c->setFadeLaw(XFADE_LINEAR);
      c->reset(100);
      float in[32], out[32];
      int n = 0;
      for(int k=0; k<40; ++k){
        if(k == 10)
          c->setDelay(200);
        if(k == 11){
          // during the first fade: both wait, the latest wins
          c->setDelay(300);
          c->setDelay(400);
        }
        for(size_t i=0; i<32; ++i)
          in[i] = (float)(n + i);
        c->process(*line, in, out, 32);
        for(size_t i=0; i<32; ++i){
          int m = n + (int)i;
          float expected;
          if(m < 320)
            expected = m - 100.0f;
          else if(m < 420)
            expected = m - 100.0f - 100.0f*(m - 319)/100.0f;
          else if(m < 520)
            expected = m - 200.0f - 200.0f*(m - 419)/100.0f;
          else
            expected = m - 400.0f;
          if(m > 120)
            CHECK_CLOSE(out[i], expected, 2e-3f);
        }
        if(k == 13){
          CHECK(c->isFading());
          CHECK_EQUAL(c->getDelay().toFloat(), 200.0f);
          CHECK_EQUAL(c->getTargetDelay().toFloat(), 400.0f);
        }
        n += 32;
      }
      CHECK(!c->isFading());
      CHECK_EQUAL(c->getDelay().toFloat(), 400.0f);
      Change::destroy(c);
      Line::destroy(line);
    }
    {
      TEST("fade length changed mid-fade keeps the gain");
      // the old head reads 0 and the new one 1 throughout the fade, so the
      // output is the linear law's incoming gain; a change of length half way
      // through goes on from the same gain at the new rate
      for(size_t length : {640, 160}){
        Line* line = Line::create(4096);
        Change* c = Change::create(32, TIMECHANGE_XFADE, 320);
        c->setFadeLaw(XFADE_LINEAR);
        c->reset(1500);
        float in[32], out[32], last = 0, largest = 0;
        for(size_t n=0; n<2496; n+=32){
          if(n == 1600)
            c->setDelay(10);
          if(n == 1760){
            CHECK_CLOSE(last, 0.5f, 1e-5f);
            c->setFadeLength(length);
            CHECK(c->isFading());
          }
          for(size_t i=0; i<32; ++i)
            in[i] = n + i < 1000 ? 0.0f : 1.0f;
          c->process(*line, in, out, 32);
          for(size_t i=0; i<32; ++i){
            if(n + i > 1600)
              largest = max(largest, fabsf(out[i] - last));
            if(n + i == 1760)
              CHECK_CLOSE(out[i], 0.5f + 1.0f/length, 1e-5f);
            last = out[i];
          }
          // half of the new length left after the change
          size_t end = 1760 + length/2;
          if(n < end && end <= n + 32){
            CHECK(!c->isFading());
          }
          if(n >= 1600 && n + 32 < end){
            CHECK(c->isFading());
          }
        }
        // a step of one sample's gain at the shorter of the two lengths
        CHECK(largest < 1.0f/min(length, (size_t)320) + 1e-5f);
        CHECK_CLOSE(last, 1.0f, 1e-6f);
        CHECK_EQUAL((int)c->getFadeLength(), (int)length);
        Change::destroy(c);
        Line::destroy(line);
      }
    }
    {
      TEST("GLIDE waits for a fade to end");
      Line* line = Line::create(2048);
      Change* c = Change::create(32, TIMECHANGE_XFADE, 100);
      c->reset(100);
      float buf[32] = {};
      c->setDelay(500);
      c->process(*line, buf, buf, 32);
      CHECK(c->isFading());
      c->setMode(TIMECHANGE_GLIDE);
      c->setDelay(600);
      CHECK_EQUAL(c->getMode(), TIMECHANGE_GLIDE);
      for(int k=0; k<5; ++k)
        c->process(*line, buf, buf, 32);
      // the fade to 500 ended at 100 samples, then the read glides towards 600
      CHECK(!c->isFading());
      CHECK(c->getDelay().toFloat() > 500.0f);
      CHECK(c->getDelay().toFloat() < 600.0f);
      Change::destroy(c);
      Line::destroy(line);
    }
    {
      TEST("QUANT snaps to the tempo");
      const float sr = 48000;
      CHECK_CLOSE(Change::quantise(11000, 24000), 12000.0f, 1e-2f);
      CHECK_CLOSE(Change::quantise(16500, 24000), 16000.0f, 1e-2f);
      CHECK_CLOSE(Change::quantise(35000, 24000), 36000.0f, 1e-2f);
      CHECK_CLOSE(Change::quantise(1, 24000), 3000.0f, 1e-2f);
      const float thirds[2] = {1.0f/3, 2.0f/3};
      CHECK_CLOSE(Change::quantise(14000, 24000, thirds, 2), 16000.0f, 1e-2f);
      TapTempo tempo(sr, 1<<17);
      tempo.setBeatsPerMinute(120); // 24000 samples
      Line* line = Line::create(1<<16);
      Change* c = Change::create(64, TIMECHANGE_QUANT, 480);
      c->setTempo(&tempo);
      c->setDelay(11000);
      CHECK_EQUAL(c->getTargetDelay().toFloat(), 12000.0f);
      // between 1/2 (12000) and 2/3 (16000) the boundary is 13856: 14000 keeps 1/2
      c->setDelay(14000);
      CHECK_EQUAL(c->getTargetDelay().toFloat(), 12000.0f);
      c->setDelay(15000);
      CHECK_EQUAL(c->getTargetDelay().toFloat(), 16000.0f);
      c->setDelay(13700);
      CHECK_EQUAL(c->getTargetDelay().toFloat(), 16000.0f);
      c->setDelay(13000);
      CHECK_EQUAL(c->getTargetDelay().toFloat(), 12000.0f);
      // a new tempo re-snaps, and the change crossfades
      c->reset(12000);
      c->setDelay(12000);
      float buf[64] = {};
      c->process(*line, buf, buf, 64);
      CHECK(!c->isFading());
      tempo.setPeriodInSamples(20000);
      c->process(*line, buf, buf, 64);
      CHECK(c->isFading());
      CHECK_EQUAL(c->getTargetDelay().toFloat(), 10000.0f);
      for(int k=0; k<10; ++k)
        c->process(*line, buf, buf, 64);
      CHECK(!c->isFading());
      CHECK_EQUAL(c->getDelay().toFloat(), 10000.0f);
      // without a tempo, QUANT is XFADE
      c->setTempo(NULL);
      c->setDelay(12345);
      CHECK_EQUAL(c->getTargetDelay().toFloat(), 12345.0f);
      Change::destroy(c);
      Line::destroy(line);
    }
    {
      TEST("QUANT feedback head read before the write");
      // an echo loop w = x + 0.5 y, y read before w is written: the echoes
      // land on the snapped division exactly, 12000 apart
      const size_t block = 64;
      TapTempo tempo(48000, 1<<17);
      tempo.setBeatsPerMinute(120);
      DelayLine<NO_INTERPOLATION>* line = DelayLine<NO_INTERPOLATION>::create(1<<15);
      TimeChange<NO_INTERPOLATION>* c = TimeChange<NO_INTERPOLATION>::create(block, TIMECHANGE_QUANT, 480);
      c->setTempo(&tempo);
      c->setReadOffset(block);
      CHECK_EQUAL(c->getReadOffset(), (int32_t)block);
      c->setDelay(11000);
      c->reset(c->getTargetDelay());
      c->setDelay(11000);
      CHECK_EQUAL(c->getTargetDelay().toFloat(), 12000.0f);
      float y[block], w[block];
      const int impulse = 1000, total = 40000;
      int largest[3] = {0, 0, 0};
      float level[3] = {0, 0, 0};
      for(int n=0; n<total; n+=block){
        c->read(*line, y, block);
        for(size_t i=0; i<block; ++i){
          w[i] = (n + (int)i == impulse ? 1.0f : 0.0f) + 0.5f*y[i];
          int k = (n + (int)i - impulse)/12000 - 1;
          if(n + (int)i > impulse && k >= 0 && k < 3 && fabsf(y[i]) > level[k]){
            level[k] = fabsf(y[i]);
            largest[k] = n + (int)i;
          }
        }
        line->write(w, block);
      }
      for(int k=0; k<3; ++k){
        CHECK_EQUAL(largest[k], impulse + 12000*(k + 1));
        CHECK_EQUAL(level[k], powf(0.5f, k));
      }
      CHECK(!c->isFading());
      CHECK_EQUAL(c->getDelay().toFloat(), 12000.0f);
      TimeChange<NO_INTERPOLATION>::destroy(c);
      DelayLine<NO_INTERPOLATION>::destroy(line);
    }
    {
      TEST("a read offset matches a read after the write");
      // a head read before the write with an offset of the block reads the
      // samples of one read after it, through glides, fades and snaps
      const size_t block = 32;
      TapTempo tempo(48000, 1<<17);
      tempo.setBeatsPerMinute(120);
      const TimeChangeMode modes[3] = {TIMECHANGE_GLIDE, TIMECHANGE_XFADE, TIMECHANGE_QUANT};
      for(TimeChangeMode mode : modes){
        Line* line = Line::create(1<<15);
        Change* before = Change::create(block, mode, 200);
        Change* after = Change::create(block, mode, 200);
        before->setReadOffset(block);
        before->setFadeLaw(XFADE_EQUAL_GAIN);
        after->setFadeLaw(XFADE_EQUAL_GAIN);
        Change* both[2] = {before, after};
        for(Change* h : both){
          h->setTempo(&tempo);
          h->reset(3000.5f);
        }
        float in[block], o1[block], o2[block];
        const float delays[4] = {3000.5f, 7000.25f, 2000, 12345.75f};
        int n = 0;
        for(int k=0; k<400; ++k){
          for(Change* h : both)
            h->setDelay(delays[(k/60) % 4]);
          for(size_t i=0; i<block; ++i)
            in[i] = sinf(0.05f*n++);
          before->read(*line, o1, block);
          line->write(in, block);
          after->read(*line, o2, block);
          for(size_t i=0; i<block; ++i)
            CHECK_CLOSE(o1[i], o2[i], 1e-5f);
        }
        CHECK_EQUAL(before->getDelay().toFloat(), after->getDelay().toFloat());
        Change::destroy(before);
        Change::destroy(after);
        Line::destroy(line);
      }
    }
    {
      TEST("a read offset keeps the clamp on the read");
      const size_t block = 64;
      Line* line = Line::create(4096);
      Change* c = Change::create(block, TIMECHANGE_XFADE, 64);
      c->setReadOffset(block);
      c->reset(1000);
      float buf[block] = {};
      c->setDelay(10);
      for(int k=0; k<4; ++k)
        c->read(*line, buf, block);
      CHECK_EQUAL(c->getDelay().toFloat(), (float)block);
      c->setDelay(10000);
      for(int k=0; k<4; ++k)
        c->read(*line, buf, block);
      CHECK_EQUAL(c->getDelay().toFloat(), block + line->getMaxDelay(block));
      Change::destroy(c);
      Line::destroy(line);
    }
    {
      TEST("Thiran heads");
      // each head keeps its own allpass state: a settled XFADE matches a plain Thiran line
      DelayLine<THIRAN_INTERPOLATION>* a = DelayLine<THIRAN_INTERPOLATION>::create(1024);
      DelayLine<THIRAN_INTERPOLATION>* b = DelayLine<THIRAN_INTERPOLATION>::create(1024);
      TimeChange<THIRAN_INTERPOLATION>* c = TimeChange<THIRAN_INTERPOLATION>::create(32, TIMECHANGE_XFADE, 64);
      c->reset(20.3f);
      float in[32], o1[32], o2[32];
      int n = 0;
      for(int k=0; k<30; ++k){
        if(k == 5)
          c->setDelay(300.6f);
        for(size_t i=0; i<32; ++i)
          in[i] = sinf(0.2f*n++);
        c->process(*a, in, o1, 32);
        b->process(in, o2, 32, k < 5 ? 20.3f : 300.6f);
        if(k < 5 || k > 25)
          for(size_t i=0; i<32; ++i)
            CHECK_CLOSE(o1[i], o2[i], 1e-3f);
      }
      TimeChange<THIRAN_INTERPOLATION>::destroy(c);
      DelayLine<THIRAN_INTERPOLATION>::destroy(a);
      DelayLine<THIRAN_INTERPOLATION>::destroy(b);
    }
  }
};
