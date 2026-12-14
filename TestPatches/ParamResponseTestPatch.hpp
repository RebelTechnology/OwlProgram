#include "TestPatch.hpp"
#include "ParamResponse.h"

/*
 * Unit test for ParamResponse and ParamMorph: a glide's time constant is in
 * seconds and the same per sample and per block of any size, and lands on
 * its target exactly; getFloatParameter's lambda from parameterLambda()
 * gives the same time constant at any block size; a crossfade takes its set
 * length at any block size, is equal power with exact ends, and keeps only
 * the latest change that arrives during a fade; snap has hysteresis for the
 * knob only; takeover holds a set value until the knob reaches or crosses
 * it; morph endpoints are the snapshots exactly.
 */
class ParamResponseTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  // Per-sample glide values of a step from 0 to 1, n samples
  static void glideStep(ParamResponse* p, float* out, size_t n, size_t block){
    p->setControl(1.0f);
    for(size_t i = 0; i < n; i += block){
      size_t k = min(block, n - i);
      if(block == 1)
        out[i] = p->next(1);
      else{
        float v = p->next(k);
        out[i + k - 1] = v;
      }
    }
  }

  ParamResponseTestPatch(){
    {
      TEST("glide time constant");
      ParamResponse* p = ParamResponse::create(PARAM_GLIDE, 0, 1, 0, SR);
      p->setTakeover(false);
      p->setGlideTime(0.01f);
      CHECK_EQUAL(p->getValue(), 0.0f);
      p->setControl(1.0f);
      CHECK(p->isFading());
      float out[960];
      p->process(out, 480);
      p->process(out + 480, 480);
      // 480 samples of 10 ms: 1 - 1/e
      CHECK_CLOSE(out[479], 1 - expf(-1), 2e-5f);
      CHECK_CLOSE(out[959], 1 - expf(-2), 2e-5f);
      bool monotonic = true;
      for(size_t i = 1; i < 960; ++i)
        monotonic = monotonic && out[i] >= out[i-1];
      CHECK(monotonic);
      // within 1e-6 of the span it lands on the target exactly
      for(int i = 0; i < 20; ++i)
        p->process(out, 960);
      CHECK_EQUAL(out[959], 1.0f);
      CHECK_EQUAL(p->getValue(), 1.0f);
      CHECK(!p->isFading());
      ParamResponse::destroy(p);
    }
    {
      TEST("glide per block equals per sample");
      const size_t blocks[] = {16, 32, 64, 128};
      float ref[1920];
      ParamResponse* p = ParamResponse::create(PARAM_GLIDE, 0, 1, 0, SR);
      p->setTakeover(false);
      p->setGlideTime(0.005f);
      glideStep(p, ref, 1920, 1);
      ParamResponse::destroy(p);
      for(size_t b : blocks){
        ParamResponse* q = ParamResponse::create(PARAM_GLIDE, 0, 1, 0, SR);
        q->setTakeover(false);
        q->setGlideTime(0.005f);
        float out[1920];
        glideStep(q, out, 1920, b);
        float err = 0;
        for(size_t i = b - 1; i < 1920; i += b)
          err = max(err, fabsf(out[i] - ref[i]));
        CHECK(err < 1e-5f);
        // and process() is the per-sample glide whatever the block
        ParamResponse* r = ParamResponse::create(PARAM_GLIDE, 0, 1, 0, SR);
        r->setTakeover(false);
        r->setGlideTime(0.005f);
        r->setControl(1.0f);
        for(size_t i = 0; i < 1920; i += b)
          r->process(out + i, b);
        err = 0;
        for(size_t i = 0; i < 1920; ++i)
          err = max(err, fabsf(out[i] - ref[i]));
        CHECK(err < 1e-6f);
        ParamResponse::destroy(q);
        ParamResponse::destroy(r);
      }
    }
    {
      TEST("parameterLambda");
      const float tau = 0.05f;
      for(int b = 16; b <= 128; b *= 2){
        float l = SmoothValue<float>::normal(ParamResponse::parameterLambda(tau, SR), b);
        CHECK_CLOSE(l, ParamResponse::lambda(tau, SR, b), 1e-6f);
        // b samples per update: -b/ln(l) samples is the time constant
        CHECK_CLOSE(-b / logf(l) / SR, tau, 1e-4f);
      }
      CHECK_EQUAL(ParamResponse::lambda(0, SR), 0.0f);
    }
    {
      TEST("range and skew");
      ParamResponse* p = ParamResponse::create(PARAM_SNAP, 20, 20000, 0.5f, SR, 0.5f);
      CHECK_CLOSE(p->getValue(), 20 + 19980 * 0.25f, 1e-2f);
      p->setValue(1.0f);
      CHECK_EQUAL(p->getValue(), 20000.0f);
      p->setValue(0.0f);
      CHECK_EQUAL(p->getValue(), 20.0f);
      p->setValue(2.0f);
      CHECK_EQUAL(p->getTarget(), 1.0f);
      p->setRange(1, 3);
      CHECK_EQUAL(p->getValue(), 3.0f);
      ParamResponse::destroy(p);
    }
    {
      TEST("crossfade");
      const size_t L = 2400;
      const size_t blocks[] = {1, 32, 64, 128};
      for(size_t b : blocks){
        ParamResponse* p = ParamResponse::create(PARAM_CROSSFADE, 0, 10, 0.2f, SR);
        p->setTakeover(false);
        CHECK_EQUAL(p->getFadeLength(), L);
        CHECK(!p->isFading());
        p->setControl(0.7f);
        CHECK(p->isFading());
        float c[3200], s[3200];
        float a = -1, z = -1;
        for(size_t i = 0; i < 3200; i += b){
          p->crossfade(c + i, s + i, b);
          if(i == 0){
            a = p->getFrom();
            z = p->getTo();
          }
        }
        CHECK_EQUAL(a, 2.0f);
        CHECK_EQUAL(z, 7.0f);
        size_t moving = 0;
        double law = 0;
        for(size_t i = 0; i < 3200; ++i){
          moving += c[i] > 0 && c[i] < 1;
          law = std::max(law, fabs((double)c[i]*c[i] + (double)s[i]*s[i] - 1));
        }
        CHECK_EQUAL(moving + 1, L);
        CHECK(law < 1e-6);
        CHECK_EQUAL(c[L - 1], 0.0f);
        CHECK_EQUAL(s[L - 1], 1.0f);
        CHECK(c[L - 2] > 0.0f);
        CHECK_CLOSE(c[L/2 - 1], 0.70710678f, 1e-6f);
        CHECK(!p->isFading());
        ParamResponse::destroy(p);
      }
      // changes during a fade wait for it, and only the latest is kept
      ParamResponse* p = ParamResponse::create(PARAM_CROSSFADE, 0, 1, 0, SR);
      p->setTakeover(false);
      p->setFadeLength(100);
      float c[64], s[64];
      p->setControl(0.5f);
      p->crossfade(c, s, 64);
      p->setControl(0.6f);
      p->setControl(0.8f);
      p->crossfade(c, s, 64);
      CHECK_EQUAL(p->getFrom(), 0.0f);
      CHECK_EQUAL(p->getTo(), 0.5f);
      CHECK_EQUAL(c[35], 0.0f);
      CHECK_EQUAL(s[63], 1.0f);
      p->crossfade(c, s, 64);
      CHECK_EQUAL(p->getFrom(), 0.5f);
      CHECK_EQUAL(p->getTo(), 0.8f);
      CHECK(c[0] > 0.99f);
      // process(): the linear ramp along the fade, ending on the target
      float v[64];
      p->process(v, 64);
      CHECK_EQUAL(v[35], 0.8f);
      CHECK_CLOSE(v[0], 0.5f + 0.3f * 65 / 100, 1e-6f);
      // knob noise within the hysteresis starts no fade
      p->setControl(0.8005f);
      CHECK(!p->isFading());
      // a fade length of 0 is a switch
      p->setFadeLength(0);
      p->setControl(0.1f);
      p->crossfade(c, s, 4);
      CHECK_EQUAL(c[0], 0.0f);
      CHECK_EQUAL(s[0], 1.0f);
      CHECK_EQUAL(p->getTo(), 0.1f);
      ParamResponse::destroy(p);
    }
    {
      TEST("snap");
      ParamResponse* p = ParamResponse::create(PARAM_SNAP, 0, 1, 0.5f, SR);
      p->setTakeover(false);
      p->setControl(0.501f);
      CHECK_EQUAL(p->next(32), 0.5f);
      p->setControl(0.503f);
      CHECK_EQUAL(p->next(32), 0.503f);
      p->setValue(0.5031f);
      CHECK_EQUAL(p->getValue(), 0.5031f);
      float out[8];
      p->process(out, 8);
      CHECK_EQUAL(out[7], 0.5031f);
      CHECK(!p->isFading());
      ParamResponse::destroy(p);
    }
    {
      TEST("takeover");
      ParamResponse* p = ParamResponse::create(PARAM_SNAP, 0, 1, 0.1f, SR);
      p->setControl(0.1f);
      p->setValue(0.6f);
      CHECK(p->isLocked());
      p->setControl(0.1f);
      p->setControl(0.3f);
      CHECK_EQUAL(p->getValue(), 0.6f);
      p->setControl(0.595f);
      CHECK(p->isLocked());
      // picked up within the threshold, it follows the knob from there
      // (within the snap hysteresis, the value stays)
      p->setControl(0.5985f);
      CHECK(!p->isLocked());
      CHECK_EQUAL(p->getValue(), 0.6f);
      p->setControl(0.7f);
      CHECK_EQUAL(p->getValue(), 0.7f);
      // crossing between two readings picks it up too
      p->setValue(0.3f);
      p->setControl(0.5f);
      CHECK_EQUAL(p->getValue(), 0.3f);
      p->setControl(0.25f);
      CHECK(!p->isLocked());
      CHECK_EQUAL(p->getValue(), 0.25f);
      // from above
      p->setValue(0.9f);
      p->setControl(0.2f);
      CHECK_EQUAL(p->getValue(), 0.9f);
      CHECK(p->isLocked());
      // off: the knob jumps
      p->setTakeover(false);
      p->setControl(0.2f);
      CHECK_EQUAL(p->getValue(), 0.2f);
      ParamResponse::destroy(p);
    }
    {
      TEST("morph");
      const float a[4] = {0.125f, 0.8f, 0.0f, 0.33f};
      const float b[4] = {0.875f, 0.3f, 1.0f, 0.77f};
      ParamResponse* p[4];
      ParamMorph<4>* m = ParamMorph<4>::create();
      for(int i = 0; i < 4; ++i){
        p[i] = ParamResponse::create(i & 1 ? PARAM_SNAP : PARAM_GLIDE, 0, 1, a[i], SR);
        CHECK_EQUAL(m->add(p[i]), (size_t)i);
        m->setSnapshot(1, i, b[i]);
      }
      CHECK_EQUAL(m->add(p[0]), (size_t)4);
      for(float pos : {0.0f, 1.0f, 0.0f}){
        m->set(pos);
        float out[4096];
        for(int i = 0; i < 4; ++i){
          for(int k = 0; k < 8; ++k)
            p[i]->process(out, 4096);
          CHECK_EQUAL(p[i]->getValue(), pos ? b[i] : a[i]);
        }
      }
      m->set(0.5f);
      CHECK_CLOSE(p[1]->getValue(), 0.55f, 1e-6f);
      CHECK(p[1]->isLocked());
      m->set(7.0f);
      CHECK_EQUAL(m->getPosition(), 1.0f);
      CHECK_EQUAL(p[1]->getValue(), 0.3f);
      // store() takes the current settings
      p[1]->setValue(0.4f);
      m->store(0);
      CHECK_EQUAL(m->getSnapshot(0, 1), 0.4f);
      CHECK_EQUAL(ParamMorph<4>::pedal(0.0f), 0.0f);
      CHECK_EQUAL(ParamMorph<4>::pedal(4095.0f/4096), 1.0f);
      CHECK_CLOSE(ParamMorph<4>::pedal(0.5f), 0.5f, 1e-6f);
      // a macro, inverted on one parameter
      ParamMacro<2>* macro = ParamMacro<2>::create();
      macro->add(p[2], 0.0f, 1.0f);
      macro->add(p[3], 0.9f, 0.1f);
      macro->set(0.25f);
      CHECK_EQUAL(p[3]->getTarget(), 0.75f * 0.9f + 0.25f * 0.1f);
      CHECK_EQUAL(p[2]->getTarget(), 0.25f);
      ParamMacro<2>::destroy(macro);
      ParamMorph<4>::destroy(m);
      for(int i = 0; i < 4; ++i)
        ParamResponse::destroy(p[i]);
    }
  }
};
