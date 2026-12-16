#include "TestPatch.hpp"
#include "StepLfo.h"

/*
 * Unit test for StepLfo (StepLfo.h): the curves' closed forms, step values
 * and timing on the internal clock and on MIDI clock, no drift over 10
 * minutes on either (exact, non-integer and block-quantised clocks), the
 * glide's continuity, phase reset on a gate, the transport, the loop, the
 * clock timeout, and the same output whatever the block size.
 */
class StepLfoTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  static double refCurve(int c, double x){
    switch(c){
    case StepLfo::HOLD: return 1;
    case StepLfo::RAMP_UP: return 2 * x - 1;
    case StepLfo::RAMP_DOWN: return 1 - 2 * x;
    case StepLfo::TRIANGLE: return x < 0.5 ? 4 * x - 1 : 3 - 4 * x;
    case StepLfo::SINE: return -cos(2 * M_PI * x);
    case StepLfo::SQUARE: return x < 0.5 ? 1 : -1;
    case StepLfo::EXP_UP: return 2 * x * x * x - 1;
    case StepLfo::EXP_DOWN: return 2 * pow(1 - x, 3) - 1;
    case StepLfo::LOG_UP: return 1 - 2 * pow(1 - x, 3);
    case StepLfo::LOG_DOWN: return 1 - 2 * x * x * x;
    case StepLfo::S_UP: return 2 * x * x * (3 - 2 * x) - 1;
    case StepLfo::S_DOWN: return 1 - 2 * x * x * (3 - 2 * x);
    }
    return 0;
  }

  // Run n samples, calling clock(i) before each; record the samples where
  // the step changes. Returns the count of changes, at most cap stored.
  template<class F>
  static long boundaries(StepLfo* lfo, long n, long* at, long cap, F clock){
    long count = 0;
    int prev = lfo->getStep();
    for(long i = 0; i < n; ++i){
      clock(i);
      lfo->generate();
      if(lfo->getStep() != prev){
        if(count < cap)
          at[count] = i;
        ++count;
        prev = lfo->getStep();
      }
    }
    return count;
  }

  StepLfoTestPatch(){
    testCurves();
    testStepValues();
    testInternalTiming();
    testMidiClock();
    testDrift();
    testGlide();
    testGate();
    testTransport();
    testTimeout();
    testLoop();
    testBlocks();
  }

  void testCurves(){
    TEST("StepLfo curves against their closed forms");
    double worst = 0;
    bool bounded = true;
    for(int c = 0; c < StepLfo::CURVE_COUNT; ++c){
      for(int k = 0; k < 4096; ++k){
        float x = k / 4096.0f;
        float y = StepLfo::curve((StepLfo::Curve)c, x);
        worst = max(worst, fabs(y - refCurve(c, x)));
        bounded = bounded && y >= -1.000005f && y <= 1.000005f;
      }
    }
    CHECK(worst < 5e-6);
    CHECK(bounded);
    // the loop points: each ramp-like curve meets its start at x = 0 and 1
    CHECK_CLOSE(StepLfo::curve(StepLfo::SINE, 0), -1.0f, 5e-6f);
    CHECK_CLOSE(StepLfo::curve(StepLfo::SINE, 0.5f), 1.0f, 5e-6f);
    CHECK_CLOSE(StepLfo::curve(StepLfo::SINE, 0.999999f), -1.0f, 5e-6f);
    CHECK_EQUAL(StepLfo::curve(StepLfo::TRIANGLE, 0.5f), 1.0f);
    CHECK_EQUAL(StepLfo::curve(StepLfo::S_UP, 0.5f), 0.0f);
    CHECK_EQUAL(StepLfo::curve(StepLfo::EXP_UP, 0), -1.0f);
    CHECK_EQUAL(StepLfo::curve(StepLfo::LOG_UP, 0), -1.0f);
  }

  void testStepValues(){
    TEST("StepLfo steps: values and per-step curves at 120 bpm");
    StepLfo* lfo = StepLfo::create(SR);
    const float levels[] = {1, -0.5f, 0.25f, 0, -1, 0.75f, 0.5f, -0.25f};
    lfo->setSteps(8);
    for(int i = 0; i < 8; ++i)
      lfo->setStepLevel(i, levels[i]);
    lfo->setTempo(120);
    lfo->setSync(1, 16);
    CHECK_EQUAL(lfo->getStepSamples(), 6000.0f);
    bool exact = true;
    for(long i = 0; i < 3 * 8 * 6000; ++i){
      float y = lfo->generate();
      int k = (i / 6000) % 8;
      exact = exact && y == levels[k] && lfo->getStep() == k;
    }
    CHECK(exact);
    // performer: a curve per step, scaled by its level, over one step's phase
    lfo->setLoop(0, StepLfo::CURVE_COUNT - 1);
    for(int i = 0; i < StepLfo::CURVE_COUNT; ++i)
      lfo->setStep(i, 0.8f, (StepLfo::Curve)i);
    lfo->setSync(1, 8);
    lfo->reset();
    double worst = 0;
    for(long i = 0; i < StepLfo::CURVE_COUNT * 12000L; ++i){
      float y = lfo->generate();
      int k = i / 12000;
      double x = (i % 12000) / 12000.0;
      // the phase is the clock's: within a pulse's float resolution of the sample's
      worst = max(worst, fabs(y - 0.8 * refCurve(k, x)) * (k == StepLfo::SQUARE && fabs(x - 0.5) < 1e-3 ? 0 : 1));
    }
    CHECK(worst < 2e-5);
    lfo->setAmplitude(0.5f);
    lfo->reset();
    CHECK_CLOSE(lfo->generate(), 0.5f * 0.8f * StepLfo::curve(StepLfo::HOLD, 0), 1e-6f);
    StepLfo::destroy(lfo);
  }

  void testInternalTiming(){
    TEST("StepLfo internal clock: step boundaries at non-integer tempos and ratios");
    const float tempos[] = {133, 87.5f, 174};
    const int nums[] = {3, 1, 1};
    const int dens[] = {16, 3, 32};
    for(int t = 0; t < 3; ++t){
      StepLfo lfo(SR);
      lfo.setTempo(tempos[t]);
      lfo.setSync(nums[t], dens[t]);
      lfo.setSteps(16);
      double step = SR * 60.0 / tempos[t] * 4 * nums[t] / dens[t];
      CHECK_CLOSE(lfo.getStepSamples(), (float)step, step * 1e-6f);
      long at[64];
      long n = boundaries(&lfo, (long)(64.5 * step), at, 64, [](long){});
      CHECK_EQUAL(n, 64);
      double worst = 0;
      for(int k = 0; k < 64; ++k)
        // a step begins at the first sample at or past its start
        worst = max(worst, fabs(at[k] - ceil((k + 1) * step)));
      CHECK(worst <= 1);
    }
  }

  void testMidiClock(){
    TEST("StepLfo MIDI clock: Start, the downbeat, steps on the clocks");
    StepLfo* lfo = StepLfo::create(SR);
    lfo->setSteps(4);
    for(int i = 0; i < 4; ++i)
      lfo->setStepLevel(i, 0.1f * (i + 1));
    lfo->setSync(1, 16);
    lfo->setTempo(90); // the internal clock's tempo, overridden by the clock
    // run a while on the internal clock, then Start, and a clock every 1000
    // samples (120 bpm) from sample 500
    for(int i = 0; i < 7777; ++i)
      lfo->generate();
    lfo->midi(0xfa);
    CHECK(lfo->isExternal());
    CHECK_EQUAL(lfo->getStep(), 0);
    long at[64];
    long n = boundaries(lfo, 500 + 48 * 6000 + 1, at, 64, [lfo](long i){
      if(i >= 500 && (i - 500) % 1000 == 0)
        lfo->midi(0xf8);
    });
    CHECK_EQUAL(n, 48);
    bool onClock = true;
    for(int k = 0; k < 48; ++k)
      onClock = onClock && at[k] == 500 + (k + 1) * 6000;
    CHECK(onClock);
    CHECK_CLOSE(lfo->getTempo(), 120.0f, 1e-3f);
    CHECK_CLOSE(lfo->getStepSamples(), 6000.0f, 1e-2f);
    // between clocks the phase moves at their spacing (the last step began
    // on the last sample, a clock's; the next clocks are 1000 samples on)
    for(int i = 1; i <= 2500; ++i){
      if(i % 1000 == 0)
        lfo->midi(0xf8);
      lfo->generate();
    }
    CHECK_CLOSE(lfo->getPhase(), 2500 / 6000.0f, 1e-4f);
    // a clock of 1 pulse per quarter note, every 24000 samples: 1/16 is a
    // quarter of a pulse, its steps between the pulses
    StepLfo slow(SR);
    slow.setClockPpqn(1);
    slow.setSync(1, 16);
    slow.setSteps(16);
    n = boundaries(&slow, 40 * 6000 + 1, at, 64, [&slow](long i){
      if(i % 24000 == 0)
        slow.tick();
    });
    CHECK_EQUAL(n, 40);
    bool interpolated = true;
    for(int k = 0; k < n; ++k)
      interpolated = interpolated && fabs(at[k] - (k + 1) * 6000.0) <= 1;
    CHECK(interpolated);
    StepLfo::destroy(lfo);
  }

  void testDrift(){
    TEST("StepLfo: no drift over 10 minutes");
    const long TEN = (long)(600 * SR);
    // internal clock, 133 bpm (902.26 samples per pulse), 1/16
    {
      StepLfo lfo(SR);
      lfo.setTempo(133);
      lfo.setSync(1, 16);
      lfo.setSteps(2);
      double step = SR * 60.0 / 133 / 4;
      long first = -1, last = 0, count = 0;
      int prev = lfo.getStep();
      for(long i = 0; i < TEN; ++i){
        lfo.generate();
        if(lfo.getStep() != prev){
          prev = lfo.getStep();
          if(first < 0)
            first = i;
          last = i;
          ++count;
        }
      }
      long expected = (long)floor(TEN / step - 1e-9);
      CHECK_EQUAL(count, expected);
      double err0 = first - step;
      double err = last - count * step;
      // the last step starts where the first did, re its exact time: within 2 samples in 10 min
      CHECK(fabs(err - err0) <= 2);
      CHECK(fabs(err) <= 2);
    }
    // MIDI clock at 128 bpm (937.5 samples per clock), delivered at the
    // start of 64-sample blocks as the firmware does: each step on its clock
    {
      StepLfo lfo(SR);
      lfo.setSync(1, 16);
      lfo.setSteps(2);
      lfo.midi(0xfa);
      long clocks = 0, wrong = 0, count = 0;
      int prev = lfo.getStep();
      long lastClockAt = 0;
      for(long b = 0; b < TEN; b += 64){
        // the clocks due in this block, at its start
        while((long)(clocks * 937.5) < b + 64){
          lfo.midi(0xf8);
          lastClockAt = b;
          ++clocks;
        }
        for(long i = b; i < b + 64; ++i){
          lfo.generate();
          if(lfo.getStep() != prev){
            prev = lfo.getStep();
            ++count;
            // a step begins at the block its clock (1 + 6 count) came in
            wrong += (clocks - 1) % 6 != 0 || i != lastClockAt;
          }
        }
      }
      CHECK_EQUAL(wrong, 0);
      CHECK_EQUAL(count, (clocks - 1) / 6);
      CHECK_CLOSE(lfo.getTempo(), 128.0f, 0.2f);
    }
  }

  void testGlide(){
    TEST("StepLfo glide: no step discontinuity");
    StepLfo lfo(SR);
    lfo.setSteps(2);
    lfo.setStepLevel(0, 1);
    lfo.setStepLevel(1, -1);
    lfo.setTempo(120);
    lfo.setSync(1, 16);
    float prev = lfo.generate();
    float jump = 0;
    for(long i = 1; i < 10 * 6000; ++i){
      float y = lfo.generate();
      jump = max(jump, fabsf(y - prev));
      prev = y;
    }
    CHECK_EQUAL(jump, 2.0f); // glide off: the steps jump
    lfo.setGlide(0.5f);
    lfo.reset();
    prev = lfo.generate();
    jump = 0;
    bool reached = true;
    for(long i = 1; i < 10 * 6000; ++i){
      float y = lfo.generate();
      if(i > 6000)
        jump = max(jump, fabsf(y - prev));
      if(i % 6000 >= 3000)
        reached = reached && y == ((i / 6000) % 2 ? -1.0f : 1.0f);
      prev = y;
    }
    // a smoothstep over 3000 samples from -1 to 1: 1.5 x 2 / 3000 per sample at most
    CHECK(jump <= 2 * 1.5f / 3000 * 1.001f);
    CHECK(reached);
    // performer ramps, glide over a tenth: each step's fall from 1 to -1 is smoothed
    for(int i = 0; i < 2; ++i)
      lfo.setStep(i, 1, StepLfo::RAMP_UP);
    lfo.setGlide(0.1f);
    lfo.reset();
    prev = lfo.generate();
    jump = 0;
    for(long i = 1; i < 10 * 6000; ++i){
      float y = lfo.generate();
      if(i > 6000)
        jump = max(jump, fabsf(y - prev));
      prev = y;
    }
    CHECK(jump <= 2.0f / 6000 + 2 * 1.5f / 600 * 1.001f);
    // a step with its glide off still jumps
    lfo.setStepGlide(1, false);
    CHECK(!lfo.getStepGlide(1));
    lfo.reset();
    prev = lfo.generate();
    jump = 0;
    for(long i = 1; i < 4 * 6000; ++i){
      float y = lfo.generate();
      jump = max(jump, fabsf(y - prev));
      prev = y;
    }
    CHECK(jump > 1.99f);
  }

  void testGate(){
    TEST("StepLfo: phase reset on a gate");
    StepLfo lfo(SR);
    lfo.setSteps(4);
    lfo.setLoop(1, 3);
    lfo.setSync(1, 16);
    for(int i = 0; i < 13333; ++i)
      lfo.generate();
    CHECK(lfo.getStep() != 1 || lfo.getPhase() > 0.1f);
    lfo.gate(true);
    CHECK_EQUAL(lfo.getStep(), 1);
    long at[4];
    long n = boundaries(&lfo, 6001, at, 4, [&lfo](long i){
      if(i == 100)
        lfo.gate(true); // held: no reset
    });
    CHECK_EQUAL(n, 1);
    CHECK_EQUAL(at[0], 6000L); // the step after the reset: samples 0..5999
    lfo.gate(false);
    lfo.gate(true);
    CHECK_EQUAL(lfo.getStep(), 1);
    lfo.setRetrigger(false);
    for(int i = 0; i < 9000; ++i)
      lfo.generate();
    lfo.gate(false);
    lfo.gate(true);
    CHECK_EQUAL(lfo.getStep(), 2);
    // on an external clock, between clocks: the next step 6 clocks later
    StepLfo ext(SR);
    ext.setSync(1, 16);
    ext.setSteps(4);
    const long resetAt = 25000 + 437;
    for(long i = 0; i < resetAt; ++i){
      if(i % 1000 == 0)
        ext.midi(0xf8);
      ext.generate();
    }
    ext.gate(true);
    n = boundaries(&ext, 13000, at, 4, [&ext](long i){
      if((i + resetAt) % 1000 == 0)
        ext.midi(0xf8);
    });
    // the reset's sample is phase 0; a step is 6000 samples, give or take
    // the float rounding of the clock fraction it was reset at
    CHECK_EQUAL(n, 2L);
    CHECK(fabs(at[0] - 6000.0) <= 1);
    CHECK(fabs(at[1] - 12000.0) <= 1);
  }

  void testTransport(){
    TEST("StepLfo MIDI transport: Stop holds, Continue resumes");
    StepLfo lfo(SR);
    lfo.setSync(1, 16);
    lfo.setSteps(2);
    lfo.setStep(0, 1, StepLfo::RAMP_UP);
    lfo.setStep(1, 1, StepLfo::RAMP_DOWN);
    lfo.midi(0xfa);
    long i = 0;
    auto run = [&](long n){
      float y = 0;
      for(long end = i + n; i < end; ++i){
        if(i % 1000 == 0)
          lfo.midi(0xf8);
        y = lfo.generate();
      }
      return y;
    };
    run(9500);
    float phase = lfo.getPhase();
    int step = lfo.getStep();
    lfo.midi(0xfc);
    float held = run(1);
    bool still = true;
    for(int k = 0; k < 5000; ++k)
      still = still && run(1) == held;
    CHECK(still);
    CHECK_EQUAL(lfo.getStep(), step);
    CHECK(lfo.getPhase() >= phase);
    lfo.midi(0xfb);
    run(3000);
    CHECK(lfo.getPhase() != phase);
    // Start: the first step from the next clock
    lfo.midi(0xfa);
    CHECK_EQUAL(lfo.getStep(), 0);
    CHECK_EQUAL(lfo.getPhase(), 0.0f);
    long before = i;
    run(1000 - i % 1000); // up to the next clock
    CHECK_EQUAL(lfo.getPhase(), 0.0f);
    CHECK(i > before);
    run(3000);
    CHECK_CLOSE(lfo.getPhase(), 0.5f, 2e-3f);
  }

  void testTimeout(){
    TEST("StepLfo: a stopped clock hands back to the internal clock at its tempo");
    StepLfo lfo(SR);
    lfo.setTempo(80);
    lfo.setSync(1, 16);
    lfo.setSteps(16);
    lfo.setClockTimeout(0.5f);
    long i = 0;
    for(; i < 48000; ++i){
      if(i % 800 == 0)
        lfo.tick(); // 150 bpm
      lfo.generate();
    }
    CHECK(lfo.isExternal());
    CHECK_CLOSE(lfo.getTempo(), 150.0f, 0.01f);
    for(; i < 48000 + 24000; ++i)
      lfo.generate();
    CHECK(!lfo.isExternal());
    CHECK_CLOSE(lfo.getTempo(), 150.0f, 0.01f);
    CHECK_CLOSE(lfo.getStepSamples(), 4800.0f, 0.5f);
    // it runs again
    int step = lfo.getStep();
    for(int k = 0; k < 4800; ++k)
      lfo.generate();
    CHECK(lfo.getStep() != step);
  }

  void testLoop(){
    TEST("StepLfo loop range and setters");
    StepLfo lfo(SR);
    lfo.setLoop(2, 4);
    lfo.setSync(1, 32);
    for(int i = 0; i < StepLfo::MAX_STEPS; ++i)
      lfo.setStepLevel(i, i / 16.0f);
    lfo.reset();
    bool inLoop = true;
    for(long i = 0; i < 3000 * 9; ++i){
      lfo.generate();
      inLoop = inLoop && lfo.getStep() == 2 + (i / 3000) % 3;
    }
    CHECK(inLoop);
    lfo.setLoop(9, 3); // clamped: one step
    CHECK_EQUAL(lfo.getLoopStart(), 9);
    CHECK_EQUAL(lfo.getLoopEnd(), 9);
    lfo.setStepLevel(3, 7);
    CHECK_EQUAL(lfo.getStepLevel(3), 1.0f);
    lfo.setStepCurve(3, StepLfo::CURVE_COUNT);
    CHECK_EQUAL((int)lfo.getStepCurve(3), (int)StepLfo::HOLD);
    lfo.setSync(0, 200);
    CHECK_EQUAL(lfo.getSyncNumerator(), 1);
    CHECK_EQUAL(lfo.getSyncDenominator(), StepLfo::MAX_RATIO);
    lfo.setTempo(5000);
    CHECK_EQUAL(lfo.getTempo(), StepLfo::MAX_BPM);
    // a sync change keeps the phase
    StepLfo b(SR);
    b.setSync(1, 4);
    for(int i = 0; i < 6000; ++i)
      b.generate();
    float p = b.getPhase();
    b.setSync(1, 8);
    b.generate();
    CHECK_CLOSE(b.getPhase(), p + 1 / 12000.0f, 1e-4f);
  }

  void testBlocks(){
    TEST("StepLfo: the same output whatever the block size");
    StepLfo a(SR), b(SR);
    StepLfo* both[] = {&a, &b};
    for(StepLfo* l : both){
      l->setSteps(5);
      for(int i = 0; i < 5; ++i)
        l->setStep(i, 1 - 0.4f * i, (StepLfo::Curve)(i * 2));
      l->setSync(3, 32);
      l->setTempo(141);
      l->setGlide(0.3f);
    }
    const int n = 96000;
    float* ya = new float[n];
    float* yb = new float[n];
    for(int i = 0; i < n; ++i)
      ya[i] = a.generate();
    int i = 0, len = 1;
    while(i < n){
      int m = min(len, n - i);
      b.generate(FloatArray(yb + i, m));
      i += m;
      len = len % 61 + 7;
    }
    bool same = true;
    for(int k = 0; k < n; ++k)
      same = same && ya[k] == yb[k];
    CHECK(same);
    delete[] ya;
    delete[] yb;
  }
};
