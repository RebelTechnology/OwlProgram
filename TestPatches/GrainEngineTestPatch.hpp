#include "TestPatch.hpp"
#include "GrainEngine.h"

/*
 * Unit test for GrainEngine (GrainEngine.h), on known answers: the grain
 * count per second at a density, the onset intervals' coefficient of
 * variation at a jitter, the Hann and Tukey windows overlap-adding to a
 * constant, the pitch ratio of a grain (forwards and reversed), periodic
 * grains at a fractional interval summing in phase, the scatter bounds, reads behind a moving write head, the pool dropping grains it
 * cannot hold, equal-power panning, and the same output from the same seed
 * whatever the block size.
 */
class GrainEngineTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  static constexpr size_t BLOCK = 32;

  static void fill(GrainEngine* g, size_t len, float (*f)(size_t)){
    FloatArray b = FloatArray::create(len);
    for(size_t i = 0; i < len; ++i)
      b[i] = f(i);
    g->load(b);
    FloatArray::destroy(b);
  }
  static float one(size_t){
    return 1.0f;
  }
  static float sine500(size_t i){
    return sinf(2 * float(M_PI) * (float)(i % 96) / 96.0f);
  }
  static double sine1k(size_t m){
    return sin(2 * M_PI * (double)(m % 48) / 48.0);
  }

  // rising zero crossings of x[a, b), interpolated: frequency in Hz
  static double crossingFrequency(const float* x, size_t a, size_t b){
    double first = -1, last = -1;
    long count = 0;
    for(size_t i = a + 1; i < b; ++i){
      if(x[i - 1] < 0 && x[i] >= 0){
        double t = i - 1 + x[i - 1] / (double)(x[i - 1] - x[i]);
        if(first < 0)
          first = t;
        last = t;
        ++count;
      }
    }
    return count > 1 ? (count - 1) / (last - first) * SR : 0;
  }

  GrainEngineTestPatch(){
    testCount();
    testIntervals();
    testWindowSum();
    testPitch();
    testFractional();
    testScatter();
    testRecording();
    testPool();
    testPan();
    testDeterminism();
  }

  void testCount(){
    TEST("GrainEngine grains per second at a density");
    const float jitters[] = {0.0f, 0.5f, 1.0f};
    FloatArray out = FloatArray::create(BLOCK);
    for(float j : jitters){
      GrainEngine* g = GrainEngine::create(SR, 48000, 32, 3);
      g->setRecording(false);
      g->setDensity(50);
      g->setJitter(j);
      g->setDuration(0.005f);
      const long seconds = j == 0 ? 10 : 100;
      for(long i = 0; i < seconds * (long)SR / (long)BLOCK; ++i)
        g->generate(out);
      long n = g->getGrainCount() + g->getDroppedCount();
      if(j == 0){
        CHECK_EQUAL((float)n, 500.0f); // onsets at 0, 960, ..., 479040
      }else{
        // a renewal process's count: mean 5000, sd sqrt(5000) j; within 4 sd
        CHECK(fabs(n - 5000.0) < 4 * sqrt(5000.0) * j);
      }
      CHECK_EQUAL((float)g->getDroppedCount(), 0.0f);
      GrainEngine::destroy(g);
    }
    FloatArray::destroy(out);
  }

  void testIntervals(){
    TEST("GrainEngine onset intervals: mean 1 / density, CV the jitter");
    const float jitters[] = {0.0f, 0.25f, 0.5f, 1.0f};
    float out[1];
    for(float j : jitters){
      GrainEngine* g = GrainEngine::create(SR, 48000, 64, 7);
      g->setRecording(false);
      g->setDensity(200);
      g->setJitter(j);
      g->setDuration(0.0005f);
      // one sample a block, so every onset is the last grain of its block;
      // a Poisson interval under one sample puts two onsets on one sample
      uint32_t count = 0, prev = 0;
      double sum = 0, sum2 = 0;
      long n = 0, shared = 0;
      for(long i = 0; i < 20 * (long)SR; ++i){
        g->generate(FloatArray(out, 1));
        if(g->getGrainCount() != count){
          uint32_t onsets = g->getGrainCount() - count;
          uint32_t t = g->getLastGrain().onset;
          if(count > 0){
            double ioi = (double)(t - prev);
            sum += ioi;
            sum2 += ioi * ioi;
            ++n;
          }
          n += onsets - 1;
          shared += onsets - 1;
          count = g->getGrainCount();
          prev = t;
        }
      }
      // P(interval < 1 sample) = 1 - exp(-1 / (240 j)): 0.4% at j = 1
      CHECK(shared <= (j == 1 ? 40 : 0));
      double mean = sum / n;
      double sd = sqrt(max(sum2 / n - mean * mean, 0.0) * n / (n - 1));
      CHECK(n > 3500);
      CHECK_CLOSE((float)mean, 240.0f, 240.0f * 0.03f);
      CHECK_CLOSE((float)(sd / mean), j, 0.04f);
      if(j == 0)
        CHECK_EQUAL((float)sd, 0.0f);
      GrainEngine::destroy(g);
    }
  }

  void testWindowSum(){
    TEST("GrainEngine windows: Hann and Tukey overlap-add to a constant");
    // Hann at hop n / 2: 160 grains/s of 600 samples, overlap 2, gain 1/sqrt(2);
    // Tukey alpha 0.5 at hop 3n / 4: 400 samples, overlap 4/3, gain sqrt(3)/2
    const float shapes[] = {0.0f, 10.0f / 19.0f};
    const float durations[] = {600.0f / SR, 400.0f / SR};
    const float levels[] = {(float)M_SQRT1_2, 0.8660254f};
    FloatArray out = FloatArray::create(48000);
    for(int s = 0; s < 2; ++s){
      GrainEngine* g = GrainEngine::create(SR, 48000, 8, 1);
      fill(g, 48000, one);
      g->setRecording(false);
      g->setWindowShape(shapes[s]);
      g->setDuration(durations[s]);
      g->setDensity(160);
      for(size_t i = 0; i < 48000; i += BLOCK)
        g->generate(FloatArray(out.getData() + i, BLOCK));
      float worst = 0;
      for(size_t i = 600; i < 48000; ++i)
        worst = max(worst, fabsf(out[i] - levels[s]));
      CHECK(worst < 2e-5f);
      GrainEngine::destroy(g);
    }
    // one Hann grain: sin^2(pi k / n)
    GrainEngine* g = GrainEngine::create(SR, 48000, 8, 1);
    fill(g, 48000, one);
    g->setRecording(false);
    g->setDuration(1000 / SR);
    g->trigger();
    for(size_t i = 0; i < 2048; i += BLOCK)
      g->generate(FloatArray(out.getData() + i, BLOCK));
    float worst = 0;
    for(size_t k = 0; k < 2048; ++k){
      double w = k < 1000 ? sin(M_PI * k / 1000.0) : 0;
      worst = max(worst, fabsf(out[k] - (float)(w * w)));
    }
    CHECK(worst < 2e-5f);
    CHECK_EQUAL((float)g->getActiveCount(), 0.0f);
    GrainEngine::destroy(g);
    FloatArray::destroy(out);
  }

  void testPitch(){
    TEST("GrainEngine pitch ratio of a grain, forwards and reversed");
    const float ratios[] = {1.5f, 0.75f, 1.4983071f, 2.0f};
    const float reverse[] = {0.0f, 1.0f};
    FloatArray out = FloatArray::create(48000);
    for(float r : ratios){
      for(float rev : reverse){
        GrainEngine* g = GrainEngine::create(SR, 96000, 4, 2);
        fill(g, 96000, sine500); // 500 Hz, 96 samples a period, 1000 periods
        g->setRecording(false);
        g->setWindowShape(1);
        g->setPitch(r);
        g->setReverse(rev);
        g->setPosition(0.5f);
        g->setDuration(0.9f);
        g->trigger();
        for(size_t i = 0; i < 48000; i += BLOCK)
          g->generate(FloatArray(out.getData() + i, BLOCK));
        CHECK_EQUAL(g->getLastGrain().ratio, rev > 0 ? -r : r);
        double f = crossingFrequency(out.getData(), 4000, 40000);
        double cents = 1200 * log2(f / (500.0 * r));
        CHECK(fabs(cents) < 0.01);
        GrainEngine::destroy(g);
      }
    }
    FloatArray::destroy(out);
  }

  static float sine400(size_t i){
    return sinf(2 * float(M_PI) * (float)(i % 400) / 400.0f);
  }

  /*
   * Periodic Hann grains, each reading the same 400-sample sine (a period P)
   * at ratio r, every T = m P / |r - v| samples (v 1 recording, 0 frozen):
   * not a whole number. Buffer index j holds x(j) (a frozen head at 0), so
   * grain i, starting at t_i = t_0 + i T, reads
   * x(v t_i - delay + r (t - t_i)) = x(r t - delay - (r - v) t_i), the
   * same phase for every grain, so the sum is x(r t - delay - (r - v) t_0)
   * gain W(t), W the grains' windows summed: the error against it, in dB
   * of its peak (a sample's error in an onset is 2 pi r / P rad of phase:
   * -34 dB at r 1.3). onsetError: the largest error of the onset times the
   * engine reports (onset - fraction), in samples.
   */
  float fractionalGrains(float r, int m, bool record, double* onsetError){
    // 48000 a whole number of periods: a loaded buffer wraps in phase
    const size_t L = 48000;
    const double P = 400;
    GrainEngine* g = GrainEngine::create(SR, L, 8, 6);
    g->setRecording(record);
    g->setPitch(fabsf(r));
    g->setReverse(r < 0 ? 1 : 0);
    g->setPosition(0.5f);
    const double v = record ? 1 : 0;
    const float T = (float)(m * P / fabs(r - v));
    const float density = SR / T;
    const float duration = 2 * T / SR;
    g->setDuration(duration);
    FloatArray in = FloatArray::create(BLOCK);
    FloatArray out = FloatArray::create(BLOCK);
    size_t t = 0; // samples since the buffer's first, recorded or loaded
    if(record){
      for(; t < 24000; t += BLOCK){
        for(size_t i = 0; i < BLOCK; ++i)
          in[i] = sine400(t + i);
        g->process(in, out);
      }
    }else{
      fill(g, L, sine400);
    }
    g->setDensity(density);
    const double period = SR / density; // the engine's interval, from its density
    const uint32_t n = (uint32_t)(duration * SR + 0.5f);
    const double gain = 1 / sqrt(density * duration);
    const double t0 = (double)t;
    const size_t end = t + (size_t)(12 * T);
    double worst = 0, peak = 0;
    uint32_t seen = 0;
    *onsetError = 0;
    for(; t < end; t += BLOCK){
      for(size_t i = 0; i < BLOCK; ++i)
        in[i] = sine400(t + i);
      g->process(in, out);
      if(g->getGrainCount() != seen){
        seen = g->getGrainCount();
        const GrainEngine::GrainEvent& e = g->getLastGrain();
        double at = (double)e.onset - e.fraction - (seen - 1) * period;
        *onsetError = max(*onsetError, fabs(at - t0));
      }
      const double delay = g->getLastGrain().delay;
      for(size_t i = 0; i < BLOCK; ++i){
        double s = (double)(t + i);
        double w = 0;
        for(int k = 0; k <= 12; ++k){
          double u = (s - (t0 + k * period)) / n;
          if(u >= 0 && u < 1)
            w += sin(M_PI * u) * sin(M_PI * u);
        }
        double p = r * s - delay - (r - v) * t0;
        double want = gain * w * sin(2 * M_PI * p / P);
        // after the first grain's rise, while two overlap
        if(s >= t0 + period){
          worst = max(worst, fabs(out[i] - want));
          peak = max(peak, fabs(want));
        }
      }
    }
    FloatArray::destroy(in);
    FloatArray::destroy(out);
    GrainEngine::destroy(g);
    return (float)(20 * log10(worst / peak));
  }

  void testFractional(){
    TEST("GrainEngine: periodic grains at a fractional interval sum in phase");
    // frozen: T 923.08, 1558.4, 923.08 reversed; recording: T 1333.33
    double err;
    CHECK(fractionalGrains(1.3f, 3, false, &err) < -90);
    CHECK(err < 1e-4);
    CHECK(fractionalGrains(0.77f, 3, false, &err) < -90);
    CHECK(err < 1e-4);
    CHECK(fractionalGrains(-1.3f, 3, false, &err) < -90);
    CHECK(err < 1e-4);
    CHECK(fractionalGrains(1.3f, 1, true, &err) < -90);
    CHECK(err < 1e-4);
  }

  void testScatter(){
    TEST("GrainEngine scatter: durations, pitches and pans within their bounds");
    GrainEngine* g = GrainEngine::create(SR, 48000, 8, 5);
    fill(g, 48000, one);
    g->setRecording(false);
    g->setDensity(20); // one onset in 75 blocks
    g->setDuration(0.02f);
    g->setDurationScatter(0.5f);
    g->setPitchScatter(7);
    g->setSpread(1);
    FloatArray out = FloatArray::create(BLOCK);
    uint32_t count = 0;
    double lsum = 0, csum = 0, csum2 = 0, lmin = 1e9, lmax = 0, cmin = 1e9, cmax = -1e9;
    bool power = true, onePerBlock = true;
    long n = 0;
    while(g->getGrainCount() < 2000){
      g->generate(out);
      if(g->getGrainCount() != count){
        onePerBlock = onePerBlock && g->getGrainCount() == count + 1;
        count = g->getGrainCount();
        const GrainEngine::GrainEvent& e = g->getLastGrain();
        double c = 1200 * log2((double)e.ratio);
        lsum += e.length;
        lmin = min(lmin, (double)e.length);
        lmax = max(lmax, (double)e.length);
        csum += c;
        csum2 += c * c;
        cmin = min(cmin, c);
        cmax = max(cmax, c);
        // equal power: overlap 0.4, so the grain gain is 1
        power = power && fabs(e.left * e.left + e.right * e.right - 1.0) < 1e-5;
        ++n;
      }
    }
    CHECK(onePerBlock);
    CHECK(power);
    CHECK(lmin >= 480 && lmax <= 1440);
    CHECK(lmin < 500 && lmax > 1420);
    CHECK_CLOSE((float)(lsum / n), 960.0f, 15.0f);
    CHECK(cmin >= -700.01 && cmax <= 700.01);
    CHECK(cmin < -680 && cmax > 680);
    CHECK(fabs(csum / n) < 30);
    // uniform: sd = 700 / sqrt(3)
    CHECK_CLOSE((float)sqrt(csum2 / n - (csum / n) * (csum / n)), 404.1f, 20.0f);
    GrainEngine::destroy(g);
    FloatArray::destroy(out);
  }

  // record a 1 kHz sine for a second into a 0.1 s buffer, then play one
  // grain; its output against the input it should read, by Hermite
  float recordedGrain(float ratio, float position, uint32_t* delay, uint32_t* length){
    const size_t L = 4800;
    GrainEngine* g = GrainEngine::create(SR, L, 4, 9);
    g->setPitch(fabsf(ratio));
    g->setReverse(ratio < 0 ? 1 : 0);
    g->setPosition(position);
    g->setDuration(0.04f);
    FloatArray in = FloatArray::create(BLOCK);
    FloatArray out = FloatArray::create(BLOCK);
    size_t m = 0;
    for(; m < 48000; m += BLOCK){
      for(size_t i = 0; i < BLOCK; ++i)
        in[i] = (float)sine1k(m + i);
      g->process(in, out);
    }
    g->trigger();
    float worst = 0;
    long k = 0;
    for(; m < 48000 + 4800; m += BLOCK){
      for(size_t i = 0; i < BLOCK; ++i)
        in[i] = (float)sine1k(m + i);
      g->process(in, out);
      const GrainEngine::GrainEvent& e = g->getLastGrain();
      for(size_t i = 0; i < BLOCK; ++i, ++k){
        double want = 0;
        if(k < (long)e.length){
          double w = sin(M_PI * k / e.length);
          double p = 48000.0 - e.delay + ratio * k;
          want = w * w * sin(2 * M_PI * p / 48.0);
        }
        worst = max(worst, fabsf(out[i] - (float)want));
      }
    }
    *delay = g->getLastGrain().delay;
    *length = g->getLastGrain().length;
    FloatArray::destroy(in);
    FloatArray::destroy(out);
    GrainEngine::destroy(g);
    return worst;
  }

  void testRecording(){
    TEST("GrainEngine reads behind a moving write head");
    const float hi = 4800 - 4 - GrainEngine::MAX_BLOCK;
    uint32_t d, n;
    // faster than the head from the newest audio: starts far enough back
    CHECK(recordedGrain(1.5f, 0, &d, &n) < 2e-4f);
    CHECK_EQUAL((float)n, 1920.0f);
    CHECK(d >= 4 + 0.5f * n);
    CHECK(d < 4 + 0.5f * n + 2);
    // slower than the head from the oldest: starts near enough
    CHECK(recordedGrain(0.5f, 1, &d, &n) < 2e-4f);
    CHECK(d <= hi - 0.5f * n);
    CHECK(d > hi - 0.5f * n - 2);
    // reversed: the head and the grain part at twice the rate
    CHECK(recordedGrain(-1.0f, 1, &d, &n) < 2e-4f);
    CHECK(d <= hi - 2.0f * n);
    // too long for the buffer at ratio 4: shortened to fit
    CHECK(recordedGrain(4.0f, 0.5f, &d, &n) < 2e-4f);
    CHECK(n <= (hi - 4) / 3 + 1);
    CHECK(n < 1920);
  }

  void testPool(){
    TEST("GrainEngine drops the onsets a full pool cannot hold");
    GrainEngine* g = GrainEngine::create(SR, 48000, 4, 4);
    fill(g, 48000, one);
    g->setRecording(false);
    g->setDensity(1000);
    g->setDuration(0.1f);
    FloatArray out = FloatArray::create(BLOCK);
    size_t most = 0;
    for(size_t i = 0; i < 48000; i += BLOCK){
      g->generate(out);
      most = max(most, g->getActiveCount());
    }
    CHECK_EQUAL((float)most, 4.0f);
    CHECK_EQUAL((float)(g->getGrainCount() + g->getDroppedCount()), 1000.0f);
    // four grains every 0.1 s: 40 started in the second, 960 dropped
    CHECK_EQUAL((float)g->getGrainCount(), 40.0f);
    g->setPoolSize(64);
    CHECK_EQUAL((float)g->getPoolSize(), 64.0f);
    g->setPoolSize(100);
    CHECK_EQUAL((float)g->getPoolSize(), (float)GrainEngine::MAX_GRAINS);
    GrainEngine::destroy(g);
    FloatArray::destroy(out);
  }

  void testPan(){
    TEST("GrainEngine mono at the grain gain, stereo centred at -3 dB");
    GrainEngine* a = GrainEngine::create(SR, 48000, 16, 8);
    GrainEngine* b = GrainEngine::create(SR, 48000, 16, 8);
    GrainEngine* both[] = {a, b};
    for(GrainEngine* g : both){
      fill(g, 48000, sine500);
      g->setRecording(false);
      g->setDensity(100);
      g->setJitter(0.7f);
      g->setDuration(0.05f);
      g->setPitchScatter(3);
      g->setPositionScatter(0.5f);
    }
    FloatArray mono = FloatArray::create(BLOCK);
    FloatArray left = FloatArray::create(BLOCK);
    FloatArray right = FloatArray::create(BLOCK);
    float worst = 0, peak = 0;
    for(size_t i = 0; i < 48000; i += BLOCK){
      a->generate(mono);
      b->generate(left, right);
      for(size_t k = 0; k < BLOCK; ++k){
        worst = max(worst, fabsf(left[k] - mono[k] * (float)M_SQRT1_2));
        worst = max(worst, fabsf(right[k] - left[k]));
        peak = max(peak, fabsf(mono[k]));
      }
    }
    CHECK(worst < 1e-6f);
    CHECK(peak > 0.5f);
    GrainEngine::destroy(a);
    GrainEngine::destroy(b);
    FloatArray::destroy(mono);
    FloatArray::destroy(left);
    FloatArray::destroy(right);
  }

  void render(GrainEngine* g, float* l, float* r, size_t n, bool odd){
    g->reset();
    size_t i = 0, len = odd ? 1 : BLOCK;
    while(i < n){
      size_t m = min(len, n - i);
      g->generate(FloatArray(l + i, m), FloatArray(r + i, m));
      i += m;
      if(odd)
        len = len % 97 + 13;
    }
  }

  void testDeterminism(){
    TEST("GrainEngine: the same seed gives the same output, whatever the block size");
    const size_t n = 96000;
    GrainEngine* engines[3];
    const uint32_t seeds[] = {42, 42, 43};
    for(int e = 0; e < 3; ++e){
      GrainEngine* g = engines[e] = GrainEngine::create(SR, 48000, 32, seeds[e]);
      fill(g, 48000, sine500);
      g->setRecording(false);
      g->setDensity(150);
      g->setJitter(1);
      g->setDuration(0.08f);
      g->setDurationScatter(0.6f);
      g->setPitchScatter(5);
      g->setReverse(0.3f);
      g->setPosition(0.4f);
      g->setPositionScatter(0.3f);
      g->setWindowShape(0.3f);
      g->setSpread(0.8f);
    }
    float* l[4];
    float* r[4];
    for(int i = 0; i < 4; ++i){
      l[i] = new float[n];
      r[i] = new float[n];
    }
    render(engines[0], l[0], r[0], n, false);
    render(engines[1], l[1], r[1], n, false);
    render(engines[2], l[2], r[2], n, false);
    render(engines[1], l[3], r[3], n, true);
    bool same = true, differs = false, finite = true;
    float blockDiff = 0;
    for(size_t i = 0; i < n; ++i){
      same = same && l[0][i] == l[1][i] && r[0][i] == r[1][i];
      differs = differs || l[0][i] != l[2][i];
      blockDiff = max(blockDiff, max(fabsf(l[0][i] - l[3][i]), fabsf(r[0][i] - r[3][i])));
      finite = finite && !isnan(l[0][i]) && !isinf(l[0][i]);
    }
    CHECK(same);
    CHECK(differs);
    CHECK(finite);
    // the same grains; only the order the grains are summed in differs
    CHECK(blockDiff < 1e-6f);
    CHECK_EQUAL((float)engines[0]->getGrainCount(), (float)engines[1]->getGrainCount());
    for(int i = 0; i < 4; ++i){
      delete[] l[i];
      delete[] r[i];
    }
    for(GrainEngine* g : engines)
      GrainEngine::destroy(g);
  }
};
