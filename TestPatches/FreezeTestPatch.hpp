#include "TestPatch.hpp"
#include "Freeze.h"
#include "Allpass.h"
#include "Mixer.h"
#include "T60Filter.h"
#include <type_traits>
#include <utility>

/*
 * Unit test for Freeze: the crossfade is equal power and ends exactly at the
 * gains 0 and 1.0, takes its set length whatever the block size, turns round
 * from where it is when reversed, keeps its position when the fade length
 * changes, and in infinite mode keeps the input; and a 4-line loop built on
 * DelayLine, Allpass, Mixer and T60Filter holds its level while frozen and
 * decays again once released.
 */
class FreezeTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  struct Noise {
    uint32_t state = 12345;
    float next(){
      state = state*1664525u + 1013904223u;
      return (float)(int32_t)state * (1.0f/2147483648.0f);
    }
  };

  /**
   * A lossless 4-line loop: per line a delay and an integer allpass, a
   * Hadamard mix, and a base gain per line for a T60 of 2 s; Freeze takes
   * the input and the gains to 1.0
   */
  struct Loop {
    static constexpr size_t N = 4;
    static constexpr size_t CHUNK = 32;
    const int32_t delays[N] = {1031, 1327, 1523, 1871};
    DelayLine<DELAY_INTEGER>* lines[N];
    Allpass<DELAY_INTEGER>* allpasses[N];
    Mixer<N>* mixer;
    Freeze* freeze;
    float base[N];
    float buf[N][CHUNK];
    float* bufs[N];

    Loop(size_t fade){
      static const int32_t ap[N] = {113, 163, 211, 257};
      for(size_t i = 0; i < N; ++i){
        lines[i] = DelayLine<DELAY_INTEGER>::create(2048);
        allpasses[i] = Allpass<DELAY_INTEGER>::create(DelayTime(ap[i], 0.0f), 0.6f);
        base[i] = powf(10.0f, T60Filter::gainDb(2.0f, delays[i] + ap[i], SR) / 20);
        bufs[i] = buf[i];
      }
      mixer = Mixer<N>::create(MIXER_HADAMARD);
      freeze = Freeze::create(fade);
    }
    ~Loop(){
      for(size_t i = 0; i < N; ++i){
        DelayLine<DELAY_INTEGER>::destroy(lines[i]);
        Allpass<DELAY_INTEGER>::destroy(allpasses[i]);
      }
      Mixer<N>::destroy(mixer);
      Freeze::destroy(freeze);
    }
    void process(const float* in, float* out, size_t len){
      for(size_t n0 = 0; n0 < len; n0 += CHUNK){
        size_t k = min(CHUNK, len - n0);
        float gin[CHUNK], hold[CHUNK];
        freeze->getHoldGains(gin, hold, k);
        for(size_t i = 0; i < N; ++i){
          lines[i]->read(buf[i], k, DelayTime(delays[i] - (int32_t)k, 0.0f));
          allpasses[i]->process(buf[i], buf[i], k);
        }
        for(size_t n = 0; n < k; ++n)
          out[n0 + n] = 0.5f * (buf[0][n] + buf[1][n] + buf[2][n] + buf[3][n]);
        mixer->process(bufs, bufs, k);
        for(size_t i = 0; i < N; ++i){
          const float b = i & 1 ? -0.5f : 0.5f;
          for(size_t n = 0; n < k; ++n)
            buf[i][n] = Freeze::feedbackGain(base[i], hold[n]) * buf[i][n] + b * gin[n] * in[n0 + n];
          lines[i]->write(buf[i], k);
        }
      }
    }
  };

  // RMS of the loop's output over len samples of input in (NULL: silence)
  static float level(Loop& loop, Noise* noise, size_t len){
    float in[64], out[64];
    double e = 0;
    for(size_t n = 0; n < len; n += 64){
      for(size_t i = 0; i < 64; ++i)
        in[i] = noise ? 0.5f * noise->next() : 0.0f;
      loop.process(in, out, 64);
      for(size_t i = 0; i < 64; ++i)
        e += (double)out[i] * out[i];
    }
    return (float)sqrt(e / len);
  }

  template<typename A, typename B, typename = void>
  struct CreateAccepts : std::false_type {};
  template<typename A, typename B>
  struct CreateAccepts<A, B, decltype((void)Freeze::create(std::declval<A>(), std::declval<B>()))>
    : std::true_type {};

  FreezeTestPatch(){
    {
      TEST("create forms");
      Freeze* a = Freeze::create();
      CHECK_EQUAL(a->getFadeLength(), Freeze::DEFAULT_FADE);
      CHECK_EQUAL(a->getFeedback(), 0.0f);
      Freeze* b = Freeze::create(2400, 0.7f);
      CHECK_EQUAL(b->getFadeLength(), (size_t)2400);
      CHECK_EQUAL(b->getFeedback(), 0.7f);
      Freeze* c = Freeze::createFadeTime(SR, 0.1f);
      CHECK_EQUAL(c->getFadeLength(), (size_t)4800);
      CHECK_EQUAL(c->getFeedback(), 0.0f);
      Freeze* d = Freeze::createFadeTime(SR, 0.2f, 0.5f);
      CHECK_EQUAL(d->getFadeLength(), (size_t)9600);
      CHECK_EQUAL(d->getFeedback(), 0.5f);
      Freeze* e = Freeze::create(SR, 0.2f, 0.5f);
      CHECK_EQUAL(e->getFadeLength(), (size_t)9600);
      CHECK_EQUAL(e->getFeedback(), 0.5f);
      Freeze::destroy(a);
      Freeze::destroy(b);
      Freeze::destroy(c);
      Freeze::destroy(d);
      Freeze::destroy(e);
      // a sample rate or a time in seconds is not taken as a length in samples
      static_assert(CreateAccepts<int, float>::value, "create(samples, feedback)");
      static_assert(CreateAccepts<size_t, float>::value, "create(samples, feedback)");
      static_assert(!CreateAccepts<float, float>::value, "create(sr, seconds) must not compile");
      static_assert(!CreateAccepts<double, float>::value, "create(sr, seconds) must not compile");
    }
    {
      TEST("released");
      Freeze* f = Freeze::create(100, 0.7f);
      CHECK(!f->isFrozen());
      CHECK(!f->isFading());
      CHECK_EQUAL(f->getMode(), FREEZE_MODE_FREEZE);
      CHECK_EQUAL(f->getFadeLength(), (size_t)100);
      float c, g;
      f->next(c, g);
      CHECK_EQUAL(c, 1.0f);
      CHECK_EQUAL(g, 0.7f);
      CHECK_EQUAL(Freeze::feedbackGain(0.3f, 0.0f), 0.3f);
      CHECK_EQUAL(Freeze::feedbackGain(0.3f, 1.0f), 1.0f);
      CHECK_EQUAL(Freeze::feedbackGain(0.999f, 1.0f), 1.0f);
      Freeze::destroy(f);
    }
    {
      TEST("equal power, monotonic, exact ends");
      const size_t L = 2400;
      Freeze* f = Freeze::create(L, 0.8f);
      f->setFrozen(true);
      CHECK(f->isFading());
      float c[L + 10], s[L + 10];
      f->getHoldGains(c, s, L + 10);
      double law = 0;
      bool monotonic = true;
      for(size_t n = 0; n < L + 10; ++n){
        law = std::max(law, fabs((double)c[n]*c[n] + (double)s[n]*s[n] - 1));
        if(n && (c[n] > c[n-1] || s[n] < s[n-1]))
          monotonic = false;
      }
      CHECK(law < 1e-6);
      CHECK(monotonic);
      // the fade takes L samples: the L-th is the first at the end
      CHECK(c[L-2] > 0.0f);
      CHECK(s[L-2] < 1.0f);
      CHECK_EQUAL(c[L-1], 0.0f);
      CHECK_EQUAL(s[L-1], 1.0f);
      CHECK(!f->isFading());
      // the midpoint is -3 dB on each
      CHECK_CLOSE(c[L/2 - 1], 0.70710678f, 1e-6f);
      CHECK_CLOSE(s[L/2 - 1], 0.70710678f, 1e-6f);
      CHECK_EQUAL(f->getFeedbackGain(), 1.0f);
      CHECK_EQUAL(f->getInputGain(), 0.0f);
      // feedback gains: from the base to exactly 1.0, never above
      f->setFrozen(false);
      float g[L];
      f->getGains(c, g, L);
      bool bounded = true;
      for(size_t n = 0; n < L; ++n)
        bounded = bounded && g[n] <= 1.0f && g[n] >= 0.8f;
      CHECK(bounded);
      CHECK_EQUAL(c[L-1], 1.0f);
      CHECK_EQUAL(g[L-1], 0.8f);
      CHECK(!f->isFading());
      Freeze::destroy(f);
    }
    {
      TEST("block size independent");
      const size_t L = 1000, LEN = 3000;
      static const size_t blocks[3] = {1, 32, 7};
      float c[3][LEN], g[3][LEN];
      for(int b = 0; b < 3; ++b){
        Freeze* f = Freeze::create(L, 0.5f);
        size_t n = 0;
        while(n < LEN){
          if(n == 0)
            f->setFrozen(true);
          size_t k = min(blocks[b], LEN - n);
          f->getGains(c[b] + n, g[b] + n, k);
          n += k;
        }
        Freeze::destroy(f);
      }
      bool same = true;
      for(size_t n = 0; n < LEN; ++n)
        same = same && c[0][n] == c[1][n] && c[0][n] == c[2][n] && g[0][n] == g[1][n] && g[0][n] == g[2][n];
      CHECK(same);
    }
    {
      TEST("reversal mid-fade is continuous");
      const size_t L = 1000;
      Freeze* f = Freeze::create(L, 0.0f);
      f->setFrozen(true);
      float c[L], s[L];
      f->getHoldGains(c, s, 300);
      float c300 = c[299], s300 = s[299];
      f->setFrozen(false);
      f->getHoldGains(c, s, L);
      // one step back from where it was, and back to rest after 300
      const float step = (float)M_PI / 2 / L;
      CHECK(fabsf(c[0] - c300) <= step);
      CHECK(fabsf(s[0] - s300) <= step);
      CHECK(c[0] > c300);
      CHECK_EQUAL(c[299], 1.0f);
      CHECK_EQUAL(s[299], 0.0f);
      CHECK_EQUAL(c[298] < 1.0f, true);
      Freeze::destroy(f);
    }
    {
      TEST("infinite mode keeps the input");
      const size_t L = 500;
      Freeze* f = Freeze::create(L, 0.5f);
      f->setMode(FREEZE_MODE_INFINITE);
      f->setFrozen(true);
      float c[L], g[L];
      f->getGains(c, g, L);
      bool kept = true;
      for(size_t n = 0; n < L; ++n)
        kept = kept && c[n] == 1.0f;
      CHECK(kept);
      CHECK_EQUAL(g[L-1], 1.0f);
      CHECK(!f->isFading());
      // to freeze while engaged: only the input fades
      f->setMode(FREEZE_MODE_FREEZE);
      CHECK(f->isFading());
      f->getGains(c, g, L);
      bool held = true;
      for(size_t n = 0; n < L; ++n)
        held = held && g[n] == 1.0f;
      CHECK(held);
      CHECK(c[0] < 1.0f && c[0] > 0.99f);
      CHECK_EQUAL(c[L-1], 0.0f);
      Freeze::destroy(f);
    }
    {
      TEST("fade length");
      Freeze* f = Freeze::createFadeTime(SR, 0.05f, 0.0f);
      CHECK_EQUAL(f->getFadeLength(), (size_t)2400);
      f->setFrozen(true);
      float c[4800], s[4800];
      f->getHoldGains(c, s, 1200);
      // half way; at a fade twice as long it stays half way
      f->setFadeLength(4800);
      f->getHoldGains(c, s, 1);
      CHECK_CLOSE(s[0], TimeChange<>::quarterSine(2401.0f / 4800), 1e-6f);
      f->getHoldGains(c, s, 2399);
      CHECK_EQUAL(s[2398], 1.0f);
      CHECK(s[2397] < 1.0f);
      // a fade of 0 switches from one sample to the next
      f->setFadeLength(0);
      CHECK_EQUAL(f->getFadeLength(), (size_t)0);
      f->setFrozen(false);
      f->getHoldGains(c, s, 2);
      CHECK_EQUAL(c[0], 1.0f);
      CHECK_EQUAL(s[0], 0.0f);
      CHECK(!f->isFading());
      f->setFrozen(true);
      f->getHoldGains(c, s, 1);
      CHECK_EQUAL(c[0], 0.0f);
      CHECK_EQUAL(s[0], 1.0f);
      // a switch half way through a fade lands at the end
      f->setFadeLength(100);
      f->setFrozen(false);
      f->getHoldGains(c, s, 50);
      f->setFadeLength(0);
      f->getHoldGains(c, s, 1);
      CHECK_EQUAL(c[0], 1.0f);
      CHECK_EQUAL(s[0], 0.0f);
      Freeze::destroy(f);
    }
    {
      TEST("process: the summing junction");
      Freeze* a = Freeze::create(256, 0.6f);
      Freeze* b = Freeze::create(256, 0.6f);
      a->setFrozen(true);
      b->setFrozen(true);
      Noise noise;
      float x[600], y[600], out[600], c[600], g[600];
      for(size_t n = 0; n < 600; ++n){
        x[n] = noise.next();
        y[n] = noise.next();
      }
      a->process(x, y, out, 600);
      b->getGains(c, g, 600);
      float err = 0;
      for(size_t n = 0; n < 600; ++n)
        err = max(err, fabsf(out[n] - (c[n]*x[n] + g[n]*y[n])));
      CHECK(err < 1e-6f);
      // in place
      a->setFrozen(false);
      b->setFrozen(false);
      memcpy(out, y, sizeof(out));
      a->process(x, out, out, 600);
      b->getGains(c, g, 600);
      err = 0;
      for(size_t n = 0; n < 600; ++n)
        err = max(err, fabsf(out[n] - (c[n]*x[n] + g[n]*y[n])));
      CHECK(err < 1e-6f);
      Freeze::destroy(a);
      Freeze::destroy(b);
    }
    {
      TEST("a frozen loop holds, and decays once released");
      Noise noise;
      Loop frozen(4800), free(4800);
      float before = level(frozen, &noise, 48000);
      level(free, &noise, 48000);
      frozen.freeze->setFrozen(true);
      // during the fade (100 ms) the input fades out, the tail settles
      level(frozen, &noise, 9600);
      level(free, NULL, 9600);
      float held[5], decayed[5];
      for(int i = 0; i < 5; ++i){
        held[i] = level(frozen, &noise, 24000);
        decayed[i] = level(free, NULL, 24000);
      }
      CHECK(before > 0.1f);
      float drift = 0;
      for(int i = 1; i < 5; ++i)
        drift = max(drift, fabsf(20 * log10f(held[i] / held[0])));
      CHECK(drift < 0.5f);
      // 2.5 s of a 2 s T60 is 75 dB less; the frozen loop lost nothing
      CHECK(20 * log10f(decayed[4] / decayed[0]) < -50);
      CHECK(20 * log10f(held[0] / before) > -6);
      // released, it decays at its T60 again: about 15 dB in 0.5 s
      frozen.freeze->setFrozen(false);
      float r0 = level(frozen, NULL, 24000);
      float r1 = level(frozen, NULL, 24000);
      CHECK(20 * log10f(r1 / r0) < -10);
      CHECK(20 * log10f(r1 / r0) > -20);
    }
  }
};
