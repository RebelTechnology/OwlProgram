#include "TestPatch.hpp"
#include "AdsrEnvelope.h"

/*
 * Unit test for AdsrEnvelope (linear and exponential specialisations). Tests
 * assert the documented ADSR contract rather than the per-stage increment math:
 *  - with the gate held on, the envelope rises through attack then settles at
 *    the sustain level;
 *  - releasing the gate decays the level back towards zero;
 *  - a higher sustain setting holds a higher level;
 *  - setLevel/getLevel round-trip;
 *  - stage times: attack reaches 1 at the set time, decay and release go from
 *    1 to the minimum level in the set time;
 *  - setSampleRate() rescales the stage times;
 *  - gate(true) while gated re-attacks from the current level only with
 *    setRegate(true).
 * Both LinearAdsrEnvelope and ExponentialAdsrEnvelope are exercised.
 */
class AdsrEnvelopeTestPatch : public TestPatch {
  // seconds until generate() first returns a level >= threshold, or -1
  template<class E>
  static float timeToRise(E& env, float sr, float threshold, float maxTime){
    for(int i=0; i<sr*maxTime; ++i)
      if(env.generate() >= threshold)
        return (i+1)/sr;
    return -1;
  }
  // seconds until generate() first returns a level <= threshold, or -1
  template<class E>
  static float timeToFall(E& env, float sr, float threshold, float maxTime){
    for(int i=0; i<sr*maxTime; ++i)
      if(env.generate() <= threshold)
        return (i+1)/sr;
    return -1;
  }
  template<class E>
  static void hold(E& env, float sr, float time){
    for(int i=0; i<sr*time; ++i)
      env.generate();
  }
  template<class E>
  static void setStages(E& env, float a, float d, float s, float r){
    env.setAttack(a);
    env.setDecay(d);
    env.setSustain(s);
    env.setRelease(r);
  }
public:
  AdsrEnvelopeTestPatch(){
    const float sr = 48000;
    const float tol = 0.001; // 1ms
    const float expMin = 0.00001f; // exponential minimum level, -100dB
    {
      TEST("linear reaches sustain under gate");
      LinearAdsrEnvelope env(sr);
      env.setAttack(0.005f);
      env.setDecay(0.005f);
      env.setSustain(0.6f);
      env.setRelease(0.01f);
      env.gate(true);
      float level = 0;
      for(int i=0; i<sr*0.1f; ++i) // 100ms, past attack+decay
	level = env.generate();
      CHECK_CLOSE(level, 0.6f, 0.02); // settles at sustain
    }
    {
      TEST("attack rises from zero");
      LinearAdsrEnvelope env(sr);
      env.setAttack(0.05f);
      env.setDecay(0.01f);
      env.setSustain(1.0f);
      env.gate(true);
      float first = env.generate();
      float later = 0;
      for(int i=0; i<100; ++i) later = env.generate();
      CHECK(later > first); // level is rising during attack
    }
    {
      TEST("release decays to zero");
      LinearAdsrEnvelope env(sr);
      env.setAttack(0.001f);
      env.setDecay(0.001f);
      env.setSustain(0.8f);
      env.setRelease(0.01f);
      env.gate(true);
      for(int i=0; i<sr*0.05f; ++i) env.generate(); // reach sustain
      env.gate(false);
      float level = 1;
      for(int i=0; i<sr*0.2f; ++i) // 200ms release, past release time
	level = env.generate();
      CHECK_CLOSE(level, 0.0f, 0.001); // linear envelope returns to 0
    }
    {
      TEST("higher sustain holds higher level");
      LinearAdsrEnvelope lo(sr), hi(sr);
      lo.setAttack(0.002f); lo.setDecay(0.002f); lo.setSustain(0.3f);
      hi.setAttack(0.002f); hi.setDecay(0.002f); hi.setSustain(0.9f);
      lo.gate(true); hi.gate(true);
      float l = 0, h = 0;
      for(int i=0; i<sr*0.05f; ++i){ l = lo.generate(); h = hi.generate(); }
      CHECK(h > l);
      CHECK_CLOSE(l, 0.3f, 0.02);
      CHECK_CLOSE(h, 0.9f, 0.02);
    }
    {
      TEST("level accessor round trip");
      LinearAdsrEnvelope env(sr);
      env.setLevel(0.42f);
      CHECK_CLOSE(env.getLevel(), 0.42f, 0.0001);
    }
    {
      TEST("exponential reaches sustain under gate");
      ExponentialAdsrEnvelope env(sr);
      env.setAttack(0.005f);
      env.setDecay(0.01f);
      env.setSustain(0.5f);
      env.setRelease(0.01f);
      env.gate(true);
      float level = 0;
      for(int i=0; i<sr*0.2f; ++i)
	level = env.generate();
      CHECK_CLOSE(level, 0.5f, 0.05); // settles near sustain
    }
    {
      TEST("linear stage times");
      LinearAdsrEnvelope env(sr);
      setStages(env, 0.1f, 0.05f, 0.0f, 0.08f);
      env.gate(true);
      CHECK_CLOSE(timeToRise(env, sr, 1.0f, 1), 0.1f, tol);
      CHECK_CLOSE(timeToFall(env, sr, 0.0f, 1), 0.05f, tol); // decay to sustain 0
      env.setSustain(1.0f);
      hold(env, sr, 0.01f); // sustaining at 1
      env.gate(false);
      CHECK_CLOSE(timeToFall(env, sr, 0.0f, 1), 0.08f, tol);
    }
    {
      TEST("exponential attack reaches 1 at the set time");
      for(float t : {0.002f, 0.01f, 0.1f, 1.0f}){
        ExponentialAdsrEnvelope env(sr);
        setStages(env, t, 1.0f, 0.5f, 1.0f);
        env.gate(true);
        CHECK_CLOSE(timeToRise(env, sr, 1.0f, 2*t+0.01f), t, tol);
      }
    }
    {
      TEST("exponential attack curve");
      ExponentialAdsrEnvelope env(sr);
      setStages(env, 0.1f, 1.0f, 0.5f, 1.0f);
      env.gate(true);
      hold(env, sr, 0.05f);
      float mid = env.getLevel();
      CHECK(mid > 0.5f); // rises fastest at the start
      CHECK(mid < 0.99f);
    }
    {
      TEST("exponential decay and release times");
      ExponentialAdsrEnvelope env(sr);
      setStages(env, 0.001f, 0.1f, expMin, 0.05f);
      env.gate(true);
      CHECK_CLOSE(timeToRise(env, sr, 1.0f, 1), 0.001f, tol);
      CHECK_CLOSE(timeToFall(env, sr, expMin, 1), 0.1f, tol); // decay, 1 to -100dB
      env.gate(false);
      hold(env, sr, 0.01f);
      env.setSustain(1.0f);
      env.gate(true);
      hold(env, sr, 0.2f); // back at sustain 1
      env.gate(false);
      CHECK_CLOSE(timeToFall(env, sr, expMin, 1), 0.05f, tol); // release, 1 to -100dB
    }
    {
      TEST("setSampleRate rescales stage times");
      LinearAdsrEnvelope lin(sr);
      ExponentialAdsrEnvelope ex(sr);
      setStages(lin, 0.01f, 0.02f, 0.0f, 0.03f);
      setStages(ex, 0.01f, 0.02f, expMin, 0.03f);
      lin.setSampleRate(2*sr);
      ex.setSampleRate(2*sr);
      lin.gate(true);
      ex.gate(true);
      CHECK_CLOSE(timeToRise(lin, 2*sr, 1.0f, 1), 0.01f, tol);
      CHECK_CLOSE(timeToRise(ex, 2*sr, 1.0f, 1), 0.01f, tol);
      CHECK_CLOSE(timeToFall(lin, 2*sr, 0.0f, 1), 0.02f, tol);
      CHECK_CLOSE(timeToFall(ex, 2*sr, expMin, 1), 0.02f, tol);
    }
    {
      TEST("gate while gated is ignored by default");
      LinearAdsrEnvelope lin(sr);
      ExponentialAdsrEnvelope ex(sr);
      setStages(lin, 0.005f, 0.005f, 0.5f, 0.1f);
      setStages(ex, 0.005f, 0.05f, 0.5f, 0.1f);
      lin.gate(true);
      ex.gate(true);
      hold(lin, sr, 0.1f);
      hold(ex, sr, 0.5f);
      lin.gate(true);
      ex.gate(true);
      float lmax = 0, emax = 0;
      for(int i=0; i<sr*0.05f; ++i){
        lmax = std::max(lmax, lin.generate());
        emax = std::max(emax, ex.generate());
      }
      CHECK_CLOSE(lmax, 0.5f, 0.001);
      CHECK_CLOSE(emax, 0.5f, 0.001);
    }
    {
      TEST("setRegate: gate while gated re-attacks from the current level");
      LinearAdsrEnvelope lin(sr);
      ExponentialAdsrEnvelope ex(sr);
      setStages(lin, 0.01f, 0.005f, 0.5f, 0.1f);
      setStages(ex, 0.01f, 0.05f, 0.5f, 0.1f);
      lin.setRegate(true);
      ex.setRegate(true);
      lin.gate(true);
      ex.gate(true);
      hold(lin, sr, 0.1f);
      hold(ex, sr, 0.5f);
      lin.gate(true);
      ex.gate(true);
      CHECK(lin.generate() >= 0.5f); // no drop before the attack
      CHECK(ex.generate() >= 0.5f);
      // attack from 0.5 takes half the linear time; the exponential one-pole is faster still
      CHECK_CLOSE(timeToRise(lin, sr, 1.0f, 1), 0.005f, tol);
      float t = timeToRise(ex, sr, 1.0f, 1);
      CHECK(t > 0 && t < 0.01f);
      hold(lin, sr, 0.1f);
      hold(ex, sr, 0.5f);
      CHECK_CLOSE(lin.getLevel(), 0.5f, 0.001); // back at sustain
      CHECK_CLOSE(ex.getLevel(), 0.5f, 0.01);
      lin.gate(false);
      CHECK(timeToFall(lin, sr, 0.0f, 1) > 0); // release still follows
    }
    {
      TEST("setRegate re-attacks a delayed gate");
      LinearAdsrEnvelope env(sr);
      setStages(env, 0.01f, 0.005f, 0.5f, 0.1f);
      env.setRegate(true);
      env.gate(true);
      hold(env, sr, 0.1f);
      env.gate(true, 48);
      hold(env, sr, 47/sr);
      CHECK_CLOSE(env.getLevel(), 0.5f, 0.001); // still sustaining during the delay
      CHECK_CLOSE(timeToRise(env, sr, 1.0f, 1), 0.005f, tol);
    }
  }
};
