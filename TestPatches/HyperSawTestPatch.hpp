#include "TestPatch.hpp"
#include "HyperSaw.h"

/*
 * Unit test for HyperSaw (HyperSaw.h): the detune curve and mix law against
 * Szabo's figures, the output against seven separately run BlepOscs, the
 * same output whatever the internal buffer size, the three phase modes
 * (random phases decorrelate successive notes), reproducible seeds, drift
 * within its bound, and the tracking high-pass.
 */
class HyperSawTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  static constexpr size_t BLOCK = 32;

  static double cents(double ratio){
    return 1200.0 * log2(ratio);
  }

  static double correlation(const float* a, const float* b, size_t n){
    double sa = 0, sb = 0, saa = 0, sbb = 0, sab = 0;
    for(size_t i = 0; i < n; ++i){
      sa += a[i]; sb += b[i]; saa += a[i] * a[i]; sbb += b[i] * b[i]; sab += a[i] * b[i];
    }
    double cov = sab - sa * sb / n;
    return cov / sqrt((saa - sa * sa / n) * (sbb - sb * sb / n));
  }

  // |DFT| at f of x[0..n), n holding whole periods of f
  static double amplitude(const float* x, size_t n, double f){
    double re = 0, im = 0;
    for(size_t i = 0; i < n; ++i){
      double w = 2 * M_PI * f * i / SR;
      re += x[i] * cos(w);
      im -= x[i] * sin(w);
    }
    return 2 * sqrt(re * re + im * im) / n;
  }

  static void render(HyperSaw* saw, float* out, size_t n, size_t block = BLOCK){
    for(size_t i = 0; i < n; i += block)
      saw->generate(FloatArray(out + i, min(block, n - i)));
  }

  HyperSawTestPatch(){
    testDetuneCurve();
    testMixLaw();
    testAgainstVoices();
    testBufferSize();
    testRandomPhases();
    testResetAndFree();
    testSeeds();
    testDrift();
    testHighPass();
    testExtremes();
  }

  void testDetuneCurve(){
    TEST("detune curve");
    for(int i = 0; i < HyperSaw::CURVE_POINTS; ++i)
      CHECK_CLOSE(HyperSaw::detuneCurve(HyperSaw::CURVE_X[i]), HyperSaw::CURVE_D[i], 1e-6f);
    // monotonic, linear between the points, clamped outside [0, 1]
    float prev = -1;
    for(int i = 0; i <= 1000; ++i){
      float d = HyperSaw::detuneCurve(i / 1000.0f);
      CHECK(d >= prev);
      prev = d;
    }
    CHECK_CLOSE(HyperSaw::detuneCurve(0.5f * (0.433f + 0.496f)), 0.5f * (0.08385f + 0.09673f), 1e-6f);
    CHECK_EQUAL(HyperSaw::detuneCurve(-1), 0.0f);
    CHECK_EQUAL(HyperSaw::detuneCurve(2), 1.0f);
    HyperSaw* saw = HyperSaw::create(SR, BLOCK);
    saw->setDetune(0);
    for(int k = 0; k < HyperSaw::VOICES; ++k)
      CHECK_EQUAL(saw->getVoiceRatio(k), 1.0f);
    saw->setDetune(1);
    // Szabo's offsets at maximum detune: the outer pair about -202 and +177 cents
    CHECK_CLOSE(cents(saw->getVoiceRatio(0)), -201.8, 0.5);
    CHECK_CLOSE(cents(saw->getVoiceRatio(6)), 176.9, 0.5);
    CHECK_EQUAL(saw->getVoiceRatio(HyperSaw::CENTRE), 1.0f);
    saw->setDetune(0.937f);
    for(int k = 0; k < HyperSaw::VOICES; ++k)
      CHECK_CLOSE(saw->getVoiceRatio(k), 1 + HyperSaw::OFFSETS[k] * 0.3928f, 1e-6f);
    HyperSaw::destroy(saw);
  }

  void testMixLaw(){
    TEST("mix law");
    HyperSaw* saw = HyperSaw::create(SR, BLOCK);
    const float xs[] = {0, 0.25f, 0.5f, 0.75f, 1};
    for(float x : xs){
      saw->setMix(x);
      CHECK_CLOSE(saw->getVoiceGain(HyperSaw::CENTRE), -0.55366f * x + 0.99785f, 1e-6f);
      for(int k = 0; k < HyperSaw::VOICES; ++k)
        if(k != HyperSaw::CENTRE)
          CHECK_CLOSE(saw->getVoiceGain(k), -0.73764f * x * x + 1.2841f * x + 0.044372f, 1e-6f);
    }
    // the centre and side levels cross near 0.75 (MIDI 95), at 0.737
    saw->setMix(0.73f);
    CHECK(saw->getVoiceGain(0) < saw->getVoiceGain(HyperSaw::CENTRE));
    saw->setMix(0.745f);
    CHECK(saw->getVoiceGain(0) > saw->getVoiceGain(HyperSaw::CENTRE));
    // LEVEL holds the largest gain sum within 1
    float most = 0;
    for(int i = 0; i <= 1000; ++i){
      float x = i / 1000.0f;
      most = max(most, HyperSaw::centreGain(x) + 6 * HyperSaw::sideGain(x));
    }
    CHECK(most * HyperSaw::LEVEL <= 1.0f);
    CHECK(most * HyperSaw::LEVEL > 0.99f);
    HyperSaw::destroy(saw);
  }

  // The sum against seven BlepOscs run on their own, at the same phases
  void testAgainstVoices(){
    TEST("sum of seven BlepOscs");
    const BlepOsc::Quality qualities[] = {BlepOsc::NAIVE, BlepOsc::TWO_POINT, BlepOsc::FOUR_POINT};
    for(BlepOsc::Quality q : qualities){
      HyperSaw* saw = HyperSaw::create(SR, BLOCK, 9);
      saw->setQuality(q);
      saw->setFrequency(311.1f);
      saw->setDetune(0.7f);
      saw->setMix(0.6f);
      BlepOsc* ref[HyperSaw::VOICES];
      for(int k = 0; k < HyperSaw::VOICES; ++k){
        ref[k] = BlepOsc::create(SR);
        ref[k]->setQuality(q);
        ref[k]->setPhase(saw->getVoice(k)->getPhase());
        ref[k]->setFrequency(311.1f * saw->getVoiceRatio(k));
      }
      const size_t n = 4800;
      float* out = new float[n];
      float* sum = new float[n];
      float* tmp = new float[BLOCK];
      render(saw, out, n);
      for(size_t i = 0; i < n; ++i)
        sum[i] = 0;
      for(int k = 0; k < HyperSaw::VOICES; ++k){
        float g = saw->getVoiceGain(k) * HyperSaw::LEVEL;
        for(size_t i = 0; i < n; i += BLOCK){
          ref[k]->generate(FloatArray(tmp, BLOCK));
          for(size_t j = 0; j < BLOCK; ++j)
            sum[i + j] += g * tmp[j];
        }
      }
      // the first block ramps the gains from mix 0
      float err = 0;
      for(size_t i = BLOCK; i < n; ++i)
        err = max(err, fabsf(out[i] - sum[i]));
      CHECK(err < 2e-5f);
      CHECK(saw->getLatency() == ref[0]->getLatency());
      for(int k = 0; k < HyperSaw::VOICES; ++k)
        BlepOsc::destroy(ref[k]);
      delete[] out;
      delete[] sum;
      delete[] tmp;
      HyperSaw::destroy(saw);
    }
  }

  // An internal buffer smaller than the block renders the same, the gains
  // ramped across its chunks
  void testBufferSize(){
    TEST("buffer size");
    HyperSaw* a = HyperSaw::create(SR, 64, 3);
    HyperSaw* b = HyperSaw::create(SR, 7, 3);
    HyperSaw* saws[] = {a, b};
    const size_t n = 64 * 40;
    float* out[2] = {new float[n], new float[n]};
    for(int s = 0; s < 2; ++s){
      saws[s]->setFrequency(1000);
      saws[s]->setDetune(0.9f);
      // one sample first, so both ramp the voices' frequencies from 0 alike
      float first;
      saws[s]->generate(FloatArray(&first, 1));
      for(size_t i = 0; i < n; i += 64){
        saws[s]->setMix((i / 64) % 2 ? 0.2f : 0.9f);
        saws[s]->generate(FloatArray(out[s] + i, 64));
      }
    }
    float err = 0;
    for(size_t i = 0; i < n; ++i)
      err = max(err, fabsf(out[0][i] - out[1][i]));
    CHECK(err < 1e-5f);
    // the mix change is ramped: no sample-to-sample step at a block edge
    // larger than the waveform's own
    float step = 0;
    for(size_t i = 65; i < n; ++i)
      if(i % 64 == 0)
        step = max(step, fabsf(out[0][i] - out[0][i - 1]));
    CHECK(step < 0.5f);
    delete[] out[0];
    delete[] out[1];
    HyperSaw::destroy(a);
    HyperSaw::destroy(b);
  }

  // Szabo's supersaw_phase: with random phases, successive notes'
  // waveforms correlate below 0.9
  void testRandomPhases(){
    TEST("random phases");
    HyperSaw* saw = HyperSaw::create(SR, BLOCK, 11);
    saw->setPhaseMode(HyperSaw::RANDOM);
    saw->setFrequency(220);
    saw->setDetune(0.5f);
    saw->setMix(0.75f);
    const size_t n = 4800;
    const int notes = 8;
    float* note[notes];
    float worst = 0;
    for(int m = 0; m < notes; ++m){
      note[m] = new float[n];
      saw->trigger();
      float p = saw->getVoice(0)->getPhase();
      CHECK(p >= 0 && p < 2 * M_PI);
      render(saw, note[m], n);
      if(m > 0)
        worst = max(worst, (float)fabs(correlation(note[m - 1], note[m], n)));
    }
    CHECK(worst < 0.9f);
    // the phases differ between the voices too
    saw->trigger();
    for(int k = 1; k < HyperSaw::VOICES; ++k)
      CHECK(saw->getVoice(k)->getPhase() != saw->getVoice(0)->getPhase());
    for(int m = 0; m < notes; ++m)
      delete[] note[m];
    HyperSaw::destroy(saw);
  }

  void testResetAndFree(){
    TEST("reset and free-running phases");
    HyperSaw* saw = HyperSaw::create(SR, BLOCK, 4);
    saw->setFrequency(220);
    saw->setDetune(0.5f);
    saw->setMix(0.75f);
    const size_t n = 4800;
    float* a = new float[n];
    float* b = new float[n];
    // a free-running instance starts at random phases
    float p0 = saw->getVoice(0)->getPhase();
    bool differ = false;
    for(int k = 1; k < HyperSaw::VOICES; ++k)
      differ = differ || saw->getVoice(k)->getPhase() != p0;
    CHECK(differ);
    saw->setPhaseMode(HyperSaw::FREE_RUNNING);
    render(saw, a, n);
    float before[HyperSaw::VOICES];
    for(int k = 0; k < HyperSaw::VOICES; ++k)
      before[k] = saw->getVoice(k)->getPhase();
    saw->trigger();
    for(int k = 0; k < HyperSaw::VOICES; ++k)
      CHECK_EQUAL(saw->getVoice(k)->getPhase(), before[k]);
    saw->setPhaseMode(HyperSaw::RESET);
    saw->trigger();
    for(int k = 0; k < HyperSaw::VOICES; ++k)
      CHECK_EQUAL(saw->getVoice(k)->getPhase(), 0.0f);
    render(saw, a, n);
    saw->trigger();
    render(saw, b, n);
    // the same note each time, but for the corrections carried over the
    // reset in BlepOsc's latency
    float err = 0;
    for(size_t i = 4; i < n; ++i)
      err = max(err, fabsf(a[i] - b[i]));
    CHECK(err < 1e-4f);
    CHECK(correlation(a, b, n) > 0.999);
    delete[] a;
    delete[] b;
    HyperSaw::destroy(saw);
  }

  void testSeeds(){
    TEST("seeds");
    const size_t n = 2400;
    float* out[3] = {new float[n], new float[n], new float[n]};
    const uint32_t seeds[] = {21, 21, 22};
    for(int s = 0; s < 3; ++s){
      HyperSaw* saw = HyperSaw::create(SR, BLOCK, 0);
      saw->setSeed(seeds[s]);
      saw->setFrequency(440);
      saw->setDetune(0.6f);
      saw->setMix(0.5f);
      saw->setDrift(8, 2);
      saw->trigger();
      render(saw, out[s], n);
      HyperSaw::destroy(saw);
    }
    bool same = true, differ = false;
    for(size_t i = 0; i < n; ++i){
      same = same && out[0][i] == out[1][i];
      differ = differ || out[0][i] != out[2][i];
    }
    CHECK(same);
    CHECK(differ);
    for(int s = 0; s < 3; ++s)
      delete[] out[s];
  }

  void testDrift(){
    TEST("drift");
    // off: bit-identical to a HyperSaw that never had drift set
    {
      HyperSaw* a = HyperSaw::create(SR, BLOCK, 5);
      HyperSaw* b = HyperSaw::create(SR, BLOCK, 5);
      b->setDrift(20, 3);
      b->setDrift(0, 3);
      const size_t n = 4800;
      float* x = new float[n];
      float* y = new float[n];
      HyperSaw* saws[] = {a, b};
      float* outs[] = {x, y};
      for(int s = 0; s < 2; ++s){
        saws[s]->setFrequency(500);
        saws[s]->setDetune(0.4f);
        saws[s]->setMix(0.5f);
        render(saws[s], outs[s], n);
      }
      bool same = true;
      for(size_t i = 0; i < n; ++i)
        same = same && x[i] == y[i];
      CHECK(same);
      delete[] x;
      delete[] y;
      HyperSaw::destroy(a);
      HyperSaw::destroy(b);
    }
    // on: each voice's frequency within the bound of its detuned frequency,
    // reaching near it, and the voices walking apart
    HyperSaw* saw = HyperSaw::create(SR, BLOCK, 6);
    saw->setFrequency(500);
    saw->setDetune(0.4f);
    saw->setDrift(10, 5);
    float buf[BLOCK];
    double peak = 0;
    double sum[HyperSaw::VOICES] = {}, cross = 0;
    const int blocks = 48000 * 20 / BLOCK;
    for(int b = 0; b < blocks; ++b){
      saw->generate(FloatArray(buf, BLOCK));
      double c[HyperSaw::VOICES];
      for(int k = 0; k < HyperSaw::VOICES; ++k){
        c[k] = cents(saw->getVoice(k)->getFrequency() / (500.0 * saw->getVoiceRatio(k)));
        peak = max(peak, fabs(c[k]));
        sum[k] += c[k] * c[k];
      }
      cross += c[0] * c[6];
    }
    CHECK(peak <= 10.01);
    CHECK(peak > 7);
    double r = cross / sqrt(sum[0] * sum[6]);
    CHECK(fabs(r) < 0.5);
    HyperSaw::destroy(saw);
  }

  // The tracking high-pass, 2-pole Butterworth at the set frequency: the
  // fundamental -3 dB, the second harmonic -0.26 dB
  void testHighPass(){
    TEST("high-pass");
    const float f = 480; // 100 samples a period
    const size_t n = 9600, skip = 4800;
    float* plain = new float[n + skip];
    float* hp = new float[n + skip];
    for(int s = 0; s < 2; ++s){
      HyperSaw* saw = HyperSaw::create(SR, BLOCK, 8);
      saw->setFrequency(f);
      saw->setPhaseMode(HyperSaw::RESET);
      saw->trigger();
      saw->setHighPass(s == 1);
      CHECK(saw->getHighPass() == (s == 1));
      render(saw, s ? hp : plain, n + skip);
      HyperSaw::destroy(saw);
    }
    double r1 = amplitude(hp + skip, n, f) / amplitude(plain + skip, n, f);
    double r2 = amplitude(hp + skip, n, 2 * f) / amplitude(plain + skip, n, 2 * f);
    CHECK_CLOSE(r1, M_SQRT1_2, 0.01);
    CHECK_CLOSE(r2, 4 / sqrt(17.0), 0.01);
    delete[] plain;
    delete[] hp;
  }

  void testExtremes(){
    TEST("extremes");
    HyperSaw* saw = HyperSaw::create(SR, BLOCK, 1);
    saw->setFrequency(22000);
    saw->setDetune(1);
    saw->setMix(0.8f);
    saw->setDrift(Drift::MAX_CENTS, Drift::MAX_RATE);
    saw->setHighPass(true);
    float buf[BLOCK];
    bool finite = true;
    for(int b = 0; b < 1000; ++b){
      saw->generate(FloatArray(buf, BLOCK));
      for(size_t i = 0; i < BLOCK; ++i)
        finite = finite && isfinite(buf[i]) && fabsf(buf[i]) < 4;
    }
    CHECK(finite);
    for(int k = 0; k < HyperSaw::VOICES; ++k)
      CHECK(fabsf(saw->getVoice(k)->getFrequency()) <= SR / 2);
    // the sample at a time path
    saw->setFrequency(440);
    saw->setDrift(0);
    saw->setHighPass(false);
    float most = 0;
    for(int i = 0; i < 4800; ++i)
      most = max(most, fabsf(saw->generate()));
    CHECK(most > 0.1f && most < 1.1f);
    HyperSaw::destroy(saw);
  }
};
