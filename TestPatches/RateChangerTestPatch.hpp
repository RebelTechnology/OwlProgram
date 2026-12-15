#include "TestPatch.hpp"
#include "RateChanger.h"

/*
 * Unit test for RateChanger: the internal sample count follows the ratio,
 * a tone in the passband comes back at unit gain delayed by getLatency(), a
 * tone above the internal Nyquist frequency doesn't come back, a tank delay
 * of D internal samples sounds D/ratio fs samples long, the block size
 * doesn't matter, glides and steps of the ratio keep the output
 * continuous, several up() channels after one down() each match a
 * RateChanger of their own, getPhase() tracks the internal time, and the
 * scales snap with hysteresis.
 */
class RateChangerTestPatch : public TestPatch {
public:
  static const size_t LEN = 48000;
  static const size_t BLOCK = 32;

  /** A tank: a fixed delay of delay internal samples */
  struct Tank {
    float line[1024] = {};
    size_t pos = 0;
    size_t delay = 0;
    void process(float* x, size_t n){
      for(size_t i=0; i<n; ++i){
        line[pos] = x[i];
        x[i] = line[(pos + 1024 - delay) % 1024];
        pos = (pos + 1) % 1024;
      }
    }
  };

  float* in;
  float* out;
  float* internal;

  /**
   * out = in[0, len) through rc and a delay of delay internal samples, in
   * blocks of block; ratio(b) gives the ratio asked for at block b (or none)
   * @return the internal samples produced
   */
  template<class F>
  size_t render(RateChanger* rc, size_t len, size_t block, size_t delay, F ratio){
    Tank tank;
    tank.delay = delay;
    size_t total = 0;
    for(size_t n=0, b=0; n<len; n+=block, ++b){
      ratio(rc, b);
      size_t m = min(block, len - n);
      size_t k = rc->down(in + n, internal, m);
      CHECK(k <= m);
      total += k;
      tank.process(internal, k);
      rc->up(internal, k, out + n, m);
    }
    return total;
  }

  size_t render(RateChanger* rc, size_t len, size_t block = BLOCK, size_t delay = 0){
    return render(rc, len, block, delay, [](RateChanger*, size_t){});
  }

  void sine(float f, float amplitude = 0.5f){
    for(size_t i=0; i<LEN; ++i)
      in[i] = (float)(amplitude*sin(2*M_PI*(double)f*i/48000));
  }

  /** RMS of out[from, LEN) - amplitude sin(2 pi f (n - delay)/fs), and of out itself */
  float error(float f, float delay, size_t from, float amplitude = 0.5f){
    double e = 0;
    for(size_t i=from; i<LEN; ++i){
      double d = out[i] - amplitude*sin(2*M_PI*f*(i - (double)delay)/48000);
      e += d*d;
    }
    return (float)sqrt(e/(LEN - from));
  }

  float rms(size_t from){
    double e = 0;
    for(size_t i=from; i<LEN; ++i)
      e += out[i]*out[i];
    return (float)sqrt(e/(LEN - from));
  }

  float largestStep(size_t from){
    float largest = 0;
    for(size_t i=from+1; i<LEN; ++i)
      largest = max(largest, fabsf(out[i] - out[i-1]));
    return largest;
  }

  RateChangerTestPatch(){
    in = new float[LEN];
    out = new float[LEN];
    internal = new float[1024];
    const float ratios[4] = {1.0f, 2.0f/3, 29761.0f/48000, 0.5f};
    {
      TEST("create");
      RateChanger* rc = RateChanger::create(BLOCK);
      CHECK_EQUAL((int)rc->getTaps(), 32);
      CHECK_EQUAL(rc->getRatio(), 1.0f);
      CHECK_EQUAL(rc->getMinRatio(), 0.25f);
      CHECK_CLOSE(rc->getPassband(), 0.5f - 72.05f/(14.36f*32), 1e-6f);
      CHECK_CLOSE(rc->getLatency(), 64 + 16, 1e-4f);
      rc->setRatio(0.1f);
      CHECK_EQUAL(rc->getTargetRatio(), 0.25f);
      rc->setRatio(2);
      CHECK_EQUAL(rc->getTargetRatio(), 1.0f);
      CHECK_EQUAL((int)rc->getMaxInternalSize(BLOCK), (int)BLOCK);
      RateChanger::destroy(rc);
      rc = RateChanger::create(BLOCK, 0.5f, 15);
      CHECK_EQUAL((int)rc->getTaps(), 14);
      RateChanger::destroy(rc);
    }
    {
      TEST("internal count");
      memset(in, 0, LEN*sizeof(float));
      for(float r : ratios){
        RateChanger* rc = RateChanger::create(33, 0.5f);
        rc->setRatio(r);
        size_t k = render(rc, LEN, 33);
        CHECK(fabsf((float)k - r*LEN) <= 1.0f);
        RateChanger::destroy(rc);
      }
    }
    {
      TEST("passband");
      // 1 kHz and 6 kHz (in every ratio's passband) back at unit gain, getLatency() later
      for(float r : ratios){
        for(float f : {1000.0f, 6000.0f}){
          RateChanger* rc = RateChanger::create(BLOCK, 0.5f);
          rc->setRatio(r);
          rc->reset();
          sine(f);
          render(rc, LEN);
          float e = error(f, rc->getLatency(), 4800);
          CHECK(20*log10f(e/0.354f) < -70);
          RateChanger::destroy(rc);
        }
      }
    }
    {
      TEST("stopband");
      // tones above the internal Nyquist frequency are gone
      for(float r : ratios){
        for(float above : {1.05f, 1.5f}){
          float f = 0.5f*r*48000*above;
          if(f >= 23500)
            continue;
          RateChanger* rc = RateChanger::create(BLOCK, 0.5f);
          rc->setRatio(r);
          rc->reset();
          sine(f);
          render(rc, LEN);
          CHECK(20*log10f(rms(4800)/0.354f) < -80);
          RateChanger::destroy(rc);
        }
      }
    }
    {
      TEST("tank delay scales");
      // 100 internal samples sound 100/ratio fs samples long
      for(float r : ratios){
        RateChanger* rc = RateChanger::create(BLOCK, 0.5f);
        rc->setRatio(r);
        rc->reset();
        sine(1000);
        render(rc, LEN, BLOCK, 100);
        CHECK(20*log10f(error(1000, rc->getLatency() + 100/r, 9600)/0.354f) < -70);
        RateChanger::destroy(rc);
      }
    }
    {
      TEST("block size");
      sine(3000);
      float* first = new float[LEN];
      for(float r : ratios){
        RateChanger* rc = RateChanger::create(64, 0.5f);
        rc->setRatio(r);
        rc->reset();
        render(rc, LEN, 32, 7);
        memcpy(first, out, LEN*sizeof(float));
        rc->reset();
        render(rc, LEN, 17, 7);
        float worst = 0;
        for(size_t i=0; i<LEN; ++i)
          worst = max(worst, fabsf(first[i] - out[i]));
        CHECK(worst < 1e-4f);
        RateChanger::destroy(rc);
      }
      delete[] first;
    }
    {
      TEST("glide and steps are continuous");
      // a 1 kHz sine's largest step is 0.5*2 pi 1000/48000 = 0.065; through a
      // 200-sample tank delay the ratio's change slides the pitch, nothing jumps
      sine(1000);
      float bound = 0.5f*2*M_PI*1000/48000;
      RateChanger* rc = RateChanger::create(BLOCK, 0.5f);
      rc->setGlide(4800);
      render(rc, LEN, BLOCK, 200, [](RateChanger* c, size_t b){
        c->setRatio(b % 300 < 150 ? 0.5f : 1.0f);
      });
      CHECK(largestStep(4800) < 2.2f*bound);
      CHECK(rc->getRatio() < 1 && rc->getRatio() > 0.5f);
      rc->setGlide(0);
      rc->reset();
      render(rc, LEN, BLOCK, 200, [](RateChanger* c, size_t b){
        c->setRatio(b % 100 < 50 ? 2.0f/3 : 1.0f);
      });
      CHECK(largestStep(4800) < 2.2f*bound);
      RateChanger::destroy(rc);
    }
    {
      TEST("silence and reset");
      RateChanger* rc = RateChanger::create(BLOCK, 0.5f);
      rc->setRatio(0.5f);
      sine(1000);
      render(rc, LEN / 2);
      rc->reset();
      memset(in, 0, LEN*sizeof(float));
      render(rc, LEN);
      CHECK_EQUAL(rms(0), 0.0f);
      RateChanger::destroy(rc);
    }
    {
      TEST("channels");
      // one down() and three up()s, each channel its own tank delay, match
      // three single-channel RateChangers sample for sample
      sine(3000);
      const size_t delays[3] = {0, 7, 100};
      float* outs[3];
      for(float r : {1.0f, 29761.0f/48000, 0.5f}){
        for(size_t c=0; c<3; ++c){
          RateChanger* one = RateChanger::create(BLOCK, 0.5f);
          one->setRatio(r);
          one->reset();
          render(one, LEN / 4, BLOCK, delays[c]);
          outs[c] = new float[LEN / 4];
          memcpy(outs[c], out, LEN / 4*sizeof(float));
          RateChanger::destroy(one);
        }
        RateChanger* rc = RateChanger::create(BLOCK, 0.5f, RateChanger::default_taps,
                                              RateChanger::default_stopband, 3);
        CHECK_EQUAL((int)rc->getChannels(), 3);
        rc->setRatio(r);
        rc->reset();
        Tank tanks[3];
        float* ys[3];
        for(size_t c=0; c<3; ++c){
          tanks[c].delay = delays[c];
          ys[c] = new float[LEN / 4];
        }
        float y[BLOCK];
        for(size_t n=0; n<LEN / 4; n+=BLOCK){
          size_t k = rc->down(in + n, internal, BLOCK);
          for(size_t c=0; c<3; ++c){
            memcpy(y, internal, k*sizeof(float));
            tanks[c].process(y, k);
            rc->up(y, k, ys[c] + n, BLOCK, c);
          }
        }
        for(size_t c=0; c<3; ++c){
          float worst = 0;
          for(size_t i=0; i<LEN / 4; ++i)
            worst = max(worst, fabsf(outs[c][i] - ys[c][i]));
          CHECK_EQUAL(worst, 0.0f);
          delete[] outs[c];
          delete[] ys[c];
        }
        RateChanger::destroy(rc);
      }
    }
    {
      TEST("phase");
      // the internal time, samples produced plus getPhase(), advances by
      // ratio*len each block, at a fixed ratio and while it glides
      memset(in, 0, LEN*sizeof(float));
      for(float g : {0.0f, 4800.0f}){
        RateChanger* rc = RateChanger::create(64, 0.25f);
        rc->setGlide(g);
        rc->reset();
        CHECK_EQUAL(rc->getPhase(), 0.0f);
        double time = 0;
        size_t total = 0;
        float worst = 0;
        for(size_t n=0, b=0, m=0; n<LEN; n+=m, ++b){
          rc->setRatio(b % 400 < 200 ? 29761.0f/48000 : 0.3f);
          m = min(1 + (b*37) % 64, LEN - n); // any block length up to 64
          size_t k = rc->down(in + n, internal, m);
          rc->up(internal, k, out, m);
          time += (double)rc->getRatio()*m;
          total += k;
          float p = rc->getPhase();
          CHECK(p >= 0 && p < 1);
          worst = max(worst, (float)fabs(total + p - time));
        }
        CHECK(worst < 0.01f);
        RateChanger::destroy(rc);
      }
    }
    {
      TEST("scales");
      CHECK_EQUAL(RateChanger::quantise(0.6f, RATE_FIFTHS), 2.0f/3);
      CHECK_EQUAL(RateChanger::quantise(0.4f, RATE_FIFTHS), 1.0f/3);
      CHECK_EQUAL(RateChanger::quantise(0.3f, RATE_OCTAVES), 0.25f);
      CHECK_EQUAL(RateChanger::quantise(0.63f, RATE_ERAS), RateChanger::era_rate/48000);
      CHECK_EQUAL(RateChanger::quantise(0.66f, RATE_ERAS), 2.0f/3);
      CHECK_CLOSE(RateChanger::quantise(0.75f, RATE_SEMITONES), exp2f(-5.0f/12), 1e-6f);
      CHECK_EQUAL(RateChanger::quantise(0.7f, RATE_FREE), 0.7f);
      CHECK_EQUAL(RateChanger::quantise(0.1f, RATE_OCTAVES, 0.5f), 0.5f);
      RateChanger* rc = RateChanger::create(BLOCK, 0.25f);
      rc->setScale(RATE_OCTAVES);
      rc->setRatio(1);
      CHECK_EQUAL(rc->getTargetRatio(), 1.0f);
      // past the midpoint (log2 -0.5) but within the hysteresis: stay at 1
      rc->setRatio(exp2f(-0.53f));
      CHECK_EQUAL(rc->getTargetRatio(), 1.0f);
      rc->setRatio(exp2f(-0.65f));
      CHECK_EQUAL(rc->getTargetRatio(), 0.5f);
      // and back: stays at 1/2 until clearly nearer 1
      rc->setRatio(exp2f(-0.47f));
      CHECK_EQUAL(rc->getTargetRatio(), 0.5f);
      rc->setRatio(exp2f(-0.35f));
      CHECK_EQUAL(rc->getTargetRatio(), 1.0f);
      rc->setScale(RATE_FREE);
      CHECK_CLOSE(rc->getTargetRatio(), exp2f(-0.35f), 1e-6f);
      // a free ratio snaps when a scale is set, however near it is to the midpoint
      rc->setRatio(0.574f);
      CHECK_EQUAL(rc->getTargetRatio(), 0.574f);
      rc->setScale(RATE_OCTAVES);
      CHECK_EQUAL(rc->getTargetRatio(), 0.5f);
      // and a step of one scale that is not a step of the next
      rc->setScale(RATE_FIFTHS);
      rc->setRatio(0.66f);
      CHECK_EQUAL(rc->getTargetRatio(), 2.0f/3);
      rc->setScale(RATE_OCTAVES);
      CHECK_EQUAL(rc->getTargetRatio(), 0.5f);
      RateChanger::destroy(rc);
    }
    delete[] in;
    delete[] out;
    delete[] internal;
  }
};
