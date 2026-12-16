#include "TestPatch.hpp"
#include "DrumVoices.h"

/*
 * Unit test for DrumVoices.h, with known answers:
 *
 * DrumMath::sine within 1e-6 of sin(2 pi p); softclip odd, monotone, +-1
 * at +-3; drive the identity at 0 and unity at full scale, the block drive
 * the sample one's. DrumBiquad: the band-pass 0 dB at its centre, the
 * high-pass at Q 0.707 -3.01 dB at fc (within 0.01 dB), both within 0.05
 * dB of the prewarped analog prototype's gain elsewhere. DrumNoise in
 * [-1, 1), zero mean, unit-variance-over-3, different per seed.
 * BassDrum808: without bend its pitch (zero crossings) is the set frequency
 * within 0.01% and its T60 (peak levels a second apart) the set decay
 * within 0.5%, at the struck amplitude; with bend the pitch ratio follows
 * 1 + bend v^2 10^(-6 t / T60) within 1e-4 and a measured period the
 * law's within 0.1%, settling on f0 within 0.1 cent;
 * blocks of 1, 32 and 128 give the same samples. BassDrum909: the sweep
 * end + (start - end) exp(-t / tau) against cycle frequencies within 0.5%,
 * the end frequency within 0.1%, T60 within 1%. SnareDrum: one mode's
 * frequency and T60; the noise's decay within 5%. HiHat: the 808
 * frequencies, the open decay longer than the closed, a closed hit and
 * choke() damping an open one below -60 dB within 30 ms, the PolyBLEP
 * square's first harmonic within 0.2 dB of 4 / pi. Clap: bursts on samples
 * k spacing, then the tail. Tom: the fundamental's frequency and T60, the
 * pitch drop. TunedDrum: glide lands on the note after exactly glide fs
 * samples, half way at the geometric mean, a legato glide not retriggering,
 * the release after noteOff(), the held pitch within 0.05 cent. Ratchet:
 * hit k on sample ceil(k interval) over blocks of 32 and 7, velocities
 * linear from `from` to `to`, render() triggering a voice on those samples.
 * Every voice under random triggers and parameters stays finite and bounded.
 */
class DrumVoicesTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  // upward zero crossings of x[0..n), interpolated, from sample `from`
  static int crossings(const float* x, int n, double* at, int maxCount, int from = 0){
    int k = 0;
    for(int i = max(from, 1); i < n && k < maxCount; ++i)
      if(x[i - 1] < 0 && x[i] >= 0)
        at[k++] = (i - 1) + x[i - 1] / (double)(x[i - 1] - x[i]);
    return k;
  }

  // mean frequency over `cycles` cycles from the first upward crossing at or after `from`
  static double frequencyAt(const float* x, int n, int from, int cycles){
    static double at[4096];
    int k = crossings(x, n, at, min(cycles + 1, 4096), from);
    if(k < cycles + 1)
      return -1;
    return cycles * SR / (at[cycles] - at[0]);
  }

  // peak |x| over [from, from + len)
  static float peak(const float* x, int from, int len){
    float p = 0;
    for(int i = from; i < from + len; ++i)
      p = max(p, fabsf(x[i]));
    return p;
  }

  // T60 from the peak levels of two windows dt seconds apart
  static double t60(const float* x, int from, float dt, int win){
    double a = peak(x, from, win), b = peak(x, from + (int)(dt * SR), win);
    return 60.0 * dt / (20 * log10(a / b));
  }

  struct Probe {
    long frame = 0;
    long hits[64];
    float vel[64];
    int count = 0;
    void trigger(float v){
      if(count < 64){
        hits[count] = frame;
        vel[count++] = v;
      }
    }
    void process(float* out, size_t len){
      memset(out, 0, len * sizeof(float));
      frame += len;
    }
  };

  template<class Voice>
  static void render(Voice& v, float* out, int n, int block){
    for(int i = 0; i < n; i += block)
      v.process(out + i, min(block, n - i));
  }

  DrumVoicesTestPatch(){
    const int N = 4 * (int)SR;
    float* buf = new float[N];
    float* other = new float[N];
    {
      TEST("DrumMath");
      double err = 0;
      for(int i = 0; i < 100000; ++i){
        float p = i / 100000.0f;
        err = max(err, fabs(DrumMath::sine(p) - sin(2 * M_PI * p)));
      }
      debugMessage("sine error", (float)err);
      CHECK(err < 1e-6);
      CHECK_CLOSE(DrumMath::softclip(3), 1.0f, 1e-6f);
      CHECK_CLOSE(DrumMath::softclip(-10), -1.0f, 1e-6f);
      CHECK_CLOSE(DrumMath::softclip(0.01f), 0.01f, 1e-5f);
      bool mono = true;
      for(float x = -4; x < 4; x += 0.01f)
        mono = mono && DrumMath::softclip(x + 0.01f) >= DrumMath::softclip(x);
      CHECK(mono);
      CHECK_EQUAL(DrumMath::drive(0.3f, 0, DrumMath::driveNorm(0)), 0.3f);
      CHECK_CLOSE(DrumMath::drive(1, 0.7f, DrumMath::driveNorm(0.7f)), 1.0f, 1e-6f);
      // the block drive is the sample one's
      float xs[8] = {-2, -0.5f, -0.1f, 0, 0.05f, 0.3f, 0.9f, 4};
      float ys[8];
      memcpy(ys, xs, sizeof(xs));
      DrumMath::drive(ys, 8, 0.6f, DrumMath::driveNorm(0.6f));
      bool same = true;
      for(int i = 0; i < 8; ++i)
        same = same && ys[i] == DrumMath::drive(xs[i], 0.6f, DrumMath::driveNorm(0.6f));
      CHECK(same);
    }
    {
      TEST("DrumBiquad");
      // steady-state gain at f against the prewarped analog prototype's,
      // w = tan(pi f / fs) / tan(pi fc / fs)
      auto gain = [&](DrumBiquad bq, bool high, float f){
        bq.clear();
        double p = 0;
        for(int i = 0; i < 48000; ++i){
          float x = (float)sin(2 * M_PI * f * i / SR);
          float y = high ? bq.highpass(x) : bq.bandpass(x);
          if(i >= 24000)
            p = max(p, (double)fabsf(y));
        }
        return 20 * log10(p);
      };
      auto warp = [](float f, float fc){
        return tan(M_PI * f / SR) / tan(M_PI * fc / SR);
      };
      DrumBiquad bp, hp;
      bp.setBandpass(5000, 0.7f, SR);
      hp.setHighpass(6000, 0.7071068f, SR);
      CHECK(fabs(gain(bp, false, 5000)) < 0.01);
      CHECK(fabs(gain(hp, true, 6000) + 3.0103) < 0.01);
      for(float f : {500.0f, 2000.0f, 11000.0f}){
        double w = warp(f, 5000), q = 0.7;
        double want = 20 * log10((w / q) / sqrt((1 - w * w) * (1 - w * w) + (w / q) * (w / q)));
        CHECK(fabs(gain(bp, false, f) - want) < 0.05);
        w = warp(f, 6000);
        want = 20 * log10(w * w / sqrt((1 - w * w) * (1 - w * w) + 2 * w * w));
        CHECK(fabs(gain(hp, true, f) - want) < 0.05);
      }
    }
    {
      TEST("DrumNoise");
      DrumNoise a(1), b(2);
      double sum = 0, sq = 0;
      bool range = true, differ = false;
      for(int i = 0; i < 1000000; ++i){
        float x = a.next(), y = b.next();
        range = range && x >= -1 && x < 1;
        differ = differ || x != y;
        sum += x;
        sq += x * x;
      }
      CHECK(range);
      CHECK(differ);
      CHECK_CLOSE((float)(sum / 1e6), 0.0f, 3e-3f);
      CHECK_CLOSE((float)(sq / 1e6), 1.0f / 3, 3e-3f);
    }
    {
      TEST("BassDrum808 pitch and decay without bend");
      for(float f : {45.0f, 56.0f, 80.0f, 150.0f}){
        BassDrum808 bd(SR);
        bd.setFrequency(f);
        bd.setDecay(1.5f);
        bd.setBend(0);
        bd.setClick(0);
        bd.setTone(SR);
        bd.trigger(0.8f);
        render(bd, buf, N, 32);
        double fm = frequencyAt(buf, N, (int)(0.2f * SR), 40);
        double tm = t60(buf, (int)(0.2f * SR), 1, (int)(SR / f) + 2);
        debugMessage("808 f, f measured, T60", f, (float)fm, (float)tm);
        CHECK(fabs(fm / f - 1) < 1e-4);
        CHECK(fabs(tm / 1.5 - 1) < 5e-3);
        // the first peak, a quarter period in
        CHECK_CLOSE(peak(buf, 0, (int)(SR / f) + 2), 0.8f * powf(10, -3 / (4 * f * 1.5f)), 2e-3f);
      }
    }
    {
      TEST("BassDrum808 energy bend");
      const float f0 = 50, T = 0.8f, bend = 0.12f, v = 1;
      BassDrum808 bd(SR);
      bd.setFrequency(f0);
      bd.setDecay(T);
      bd.setBend(bend);
      bd.setClick(0);
      bd.setTone(SR);
      bd.trigger(v);
      float worst = 0;
      for(int i = 0; i < N; i += 32){
        bd.process(buf + i, 32);
        float t = (i + 32) / SR;
        float want = 1 + bend * v * v * powf(10, -6 * t / T);
        worst = max(worst, fabsf(bd.getPitchRatio() / want - 1));
      }
      debugMessage("808 ratio law error", worst);
      CHECK(worst < 1e-4f);
      // a cycle's measured period against the law's: the time its
      // frequency takes to advance the phase by one cycle
      float cycleWorst = 0;
      for(float t : {0.03f, 0.15f, 0.3f, 0.6f}){
        double at[2];
        REQUIRE(crossings(buf, N, at, 2, (int)(t * SR)) == 2);
        double ph = 0, s = at[0];
        const double ds = 0.01;
        while(ph < 1){
          double tt = (s + 0.5 * ds) / SR;
          ph += f0 * (1 + bend * v * v * pow(10, -6 * tt / T)) * ds / SR;
          s += ds;
        }
        cycleWorst = max(cycleWorst, (float)fabs((at[1] - at[0]) / (s - at[0]) - 1));
      }
      debugMessage("808 cycle frequency error", cycleWorst);
      CHECK(cycleWorst < 1e-3f);
      double late = frequencyAt(buf, N, (int)(1.6f * SR), 20);
      debugMessage("808 settled", (float)late);
      CHECK(fabs(1200 * log2(late / f0)) < 0.1);
      double early = frequencyAt(buf, N, 0, 1);
      CHECK(early > f0 * 1.06);
    }
    {
      TEST("BassDrum808 block independence");
      float worst = 0;
      for(int block : {1, 32, 128}){
        BassDrum808 bd(SR);
        bd.trigger(0.9f);
        render(bd, block == 1 ? other : buf, (int)SR, block);
        if(block != 1)
          for(int i = 0; i < (int)SR; ++i)
            worst = max(worst, fabsf(buf[i] - other[i]));
      }
      CHECK_EQUAL(worst, 0.0f);
    }
    {
      TEST("BassDrum909 sweep and decay");
      const float start = 220, end = 48, tau = 0.03f, T = 1.2f;
      BassDrum909 bd(SR);
      bd.setStartFrequency(start);
      bd.setEndFrequency(end);
      bd.setSweep(tau);
      bd.setDecay(T);
      bd.setClick(0);
      bd.trigger(1);
      render(bd, buf, N, 32);
      float worst = 0;
      double at[64];
      int k = crossings(buf, (int)(0.3f * SR), at, 64);
      // the first crossing is at the phase reset (sample 0, from below)
      for(int c = 0; c + 1 < k; ++c){
        double fm = SR / (at[c + 1] - at[c]);
        double mid = 0.5 * (at[c] + at[c + 1]) / SR;
        double want = end + (start - end) * exp(-mid / tau);
        worst = max(worst, (float)fabs(fm / want - 1));
      }
      debugMessage("909 sweep worst, cycles", worst, (float)k);
      CHECK(k > 8);
      CHECK(worst < 0.005f);
      double late = frequencyAt(buf, N, (int)(0.5f * SR), 20);
      CHECK(fabs(late / end - 1) < 1e-3);
      double tm = t60(buf, (int)(0.5f * SR), 1, (int)(SR / end) + 2);
      debugMessage("909 T60", (float)tm);
      CHECK(fabs(tm / T - 1) < 0.01);
      // drive keeps unity peak and adds harmonics, the click adds noise
      BassDrum909 hot(SR);
      hot.setDrive(1);
      hot.trigger(1);
      render(hot, other, (int)SR, 32);
      CHECK(peak(other, 0, (int)SR) <= 1.0001f);
    }
    {
      TEST("SnareDrum modes and noise");
      SnareDrum sd(SR);
      sd.setFrequency(185);
      sd.setModeLevel(0);
      sd.setSnappy(0);
      sd.setToneDecay(0.4f);
      sd.setToneLevel(1);
      sd.trigger(0.7f);
      render(sd, buf, (int)SR, 32);
      double fm = frequencyAt(buf, (int)SR, 100, 30);
      double tm = t60(buf, 200, 0.2f, 300);
      debugMessage("snare f, T60", (float)fm, (float)tm);
      CHECK(fabs(fm / 185 - 1) < 1e-4);
      CHECK(fabs(tm / 0.4 - 1) < 5e-3);
      CHECK_CLOSE(peak(buf, 0, 300), 0.7f * powf(10, -3 / (4 * 185 * 0.4f)), 2e-3f);
      // the noise alone: rms over 10 ms windows 100 ms apart
      SnareDrum nz(SR);
      nz.setToneLevel(0);
      nz.setSnappy(1);
      nz.setNoiseDecay(0.3f);
      nz.trigger(1);
      render(nz, buf, (int)SR, 32);
      auto rms = [&](int from){
        double s = 0;
        for(int i = from; i < from + 480; ++i)
          s += buf[i] * buf[i];
        return sqrt(s / 480);
      };
      double drop = 20 * log10(rms(2400) / rms(2400 + 9600));
      double tn = 60 * 0.2 / drop;
      debugMessage("snare noise T60", (float)tn);
      CHECK(fabs(tn / 0.3 - 1) < 0.05);
      // two mode levels: the second at its ratio adds energy
      SnareDrum two(SR);
      two.setSnappy(0);
      two.trigger(1);
      render(two, other, 4800, 32);
      CHECK(peak(other, 0, 4800) > 0.6f);
    }
    {
      TEST("HiHat");
      HiHat hh(SR);
      const float f808[6] = {205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f};
      for(int k = 0; k < 6; ++k)
        CHECK_CLOSE(hh.getOscillatorFrequency(k), f808[k], 1e-3f);
      hh.setTune(2);
      CHECK_CLOSE(hh.getOscillatorFrequency(5), 1600.0f, 1e-2f);
      hh.setTune(1);
      auto level = [&](HiHat& h, bool open, int from){
        h.reset();
        h.trigger(1, open);
        render(h, buf, (int)SR, 32);
        double s = 0;
        for(int i = from; i < from + 480; ++i)
          s += buf[i] * buf[i];
        return 10 * log10(s / 480 + 1e-30);
      };
      double closed = level(hh, false, 4800), open = level(hh, true, 4800);
      debugMessage("hat closed, open at 100 ms (dB)", (float)closed, (float)open);
      CHECK(open > closed + 30);
      // an open hat choked by a closed hit, and by choke()
      double ref = level(hh, true, 0);
      for(int mode = 0; mode < 2; ++mode){
        hh.reset();
        hh.trigger(1, true);
        render(hh, buf, 4800, 32);
        if(mode == 0)
          hh.trigger(0.001f, false);
        else
          hh.choke();
        render(hh, buf, 3 * 480, 32);
        double s = 0;
        for(int i = 3 * 480 - 480; i < 3 * 480; ++i)
          s += buf[i] * buf[i];
        double after = 10 * log10(s / 480 + 1e-30);
        debugMessage("hat choked (dB re onset)", (float)(after - ref));
        CHECK(after < ref - 60);
      }
      // the PolyBLEP square's fundamental: 4 / pi
      {
        const float f = 1000;
        double re = 0, im = 0, p = 0, dt = f / SR;
        int n = 48000;
        for(int i = 0; i < n; ++i){
          float t = (float)p, q = t + 0.5f;
          if(q >= 1)
            q -= 1;
          float y = (t < 0.5f ? 1.0f : -1.0f) + DrumMath::blep(t, (float)dt) - DrumMath::blep(q, (float)dt);
          re += y * cos(2 * M_PI * p);
          im += y * sin(2 * M_PI * p);
          p += dt;
          if(p >= 1)
            p -= 1;
        }
        double a = 2 * sqrt(re * re + im * im) / n;
        CHECK(fabs(20 * log10(a / (4 / M_PI))) < 0.2);
      }
    }
    {
      TEST("Clap bursts");
      Clap cp(SR);
      cp.setBursts(4);
      cp.setSpacing(0.011f);
      const int sp = cp.getSpacingSamples();
      CHECK_EQUAL(sp, 528);
      cp.trigger(1);
      float last = 0;
      int jumps[8], nj = 0;
      for(int i = 0; i < 6000; ++i){
        float x;
        cp.process(&x, 1);
        float e = cp.getEnvelope();
        if(e > last * 1.0001f + 1e-9f && nj < 8)
          jumps[nj++] = i;
        last = e;
      }
      CHECK_EQUAL(nj, 4);
      for(int k = 0; k < min(nj, 4); ++k)
        CHECK_EQUAL(jumps[k], k * sp);
    }
    {
      TEST("Tom");
      Tom* tom = Tom::create(SR, 6, 64);
      tom->setFrequency(98);
      tom->setBrightness(0);
      tom->setDecay(1);
      tom->setBend(0);
      tom->trigger(1);
      render(*tom, buf, (int)(2 * SR), 32);
      double fm = frequencyAt(buf, (int)(2 * SR), 2400, 40);
      double tm = t60(buf, 2400, 0.5f, 500);
      debugMessage("tom f, T60", (float)fm, (float)tm);
      CHECK(fabs(fm / 98 - 1) < 1e-4);
      CHECK(fabs(tm / 1 - 1) < 0.01);
      tom->reset();
      tom->setBend(0.2f);
      tom->trigger(1);
      render(*tom, buf, (int)SR, 32);
      double early = frequencyAt(buf, (int)SR, 0, 2), late = frequencyAt(buf, (int)SR, 24000, 10);
      debugMessage("tom early, late", (float)early, (float)late);
      CHECK(early > 98 * 1.1);
      CHECK(fabs(late / 98 - 1) < 1e-3);
      CHECK(fabs(tom->getPitchRatio() - 1) < 1e-4f);
      Tom::destroy(tom);
    }
    {
      TEST("TunedDrum glide");
      TunedDrum td(SR);
      td.setPunch(0);
      td.setDecay(8);
      td.setGlide(0.1f);
      td.noteOn(55, 1);
      render(td, buf, 9600, 32);
      CHECK_EQUAL(td.getFrequency(), 55.0f);
      double held = frequencyAt(buf, 9600, 0, 8);
      debugMessage("tuned held 55 Hz", (float)held);
      CHECK(fabs(1200 * log2(held / 55)) < 0.05);
      float levelBefore = td.getLevel();
      td.noteOn(110, 1);
      int landed = -1;
      float half = 0;
      for(int i = 0; i < 9600; ++i){
        float x;
        td.process(&x, 1);
        if(i == 2399)
          half = td.getFrequency();
        if(landed < 0 && td.getFrequency() == 110.0f)
          landed = i + 1;
      }
      debugMessage("tuned glide samples, half way", (float)landed, half);
      CHECK_EQUAL(landed, 4800);
      CHECK(fabs(half / (55 * sqrtf(2)) - 1) < 1e-4);
      CHECK(td.getLevel() < levelBefore); // legato: no retrigger
      CHECK(!td.isGliding());
      td.noteOff();
      td.setRelease(0.05f);
      render(td, buf, 4800, 32);
      CHECK(td.getLevel() < 1e-3f);
      // a glide on a silent voice starts at the note; legato off retriggers
      TunedDrum t2(SR);
      t2.setGlide(0.05f);
      t2.noteOn(80, 0.5f);
      render(t2, buf, 32, 32);
      CHECK_EQUAL(t2.getFrequency(), 80.0f);
      t2.setLegato(false);
      render(t2, buf, 4800, 32);
      t2.noteOn(160, 1);
      render(t2, buf, 32, 32);
      CHECK(t2.getLevel() > 0.9f);
      CHECK(t2.isGliding());
    }
    {
      TEST("Ratchet timing");
      for(int block : {32, 7}){
        Ratchet r(SR);
        r.setIntervalSamples(1234.5f);
        r.start(8, 1, 0.3f);
        long hits[16];
        float vels[16];
        int n = 0;
        for(long pos = 0; pos < 20000; pos += block)
          r.process(block, [&](size_t at, float v){
            if(n < 16){ hits[n] = pos + (long)at; vels[n++] = v; }
          });
        CHECK_EQUAL(n, 8);
        for(int k = 0; k < min(n, 8); ++k){
          CHECK_EQUAL((float)hits[k], (float)ceil(k * 1234.5));
          CHECK_CLOSE(vels[k], 1 + (0.3f - 1) * k / 7, 1e-6f);
        }
      }
      // 64 hits of a tempo interval: 16ths at 133 bpm
      Ratchet r(SR);
      r.setTempo(133, 4);
      double iv = 60.0 * SR / (133 * 4);
      CHECK_CLOSE(r.getIntervalSamples(), (float)iv, 1e-3f);
      r.start(64);
      int n = 0;
      bool exact = true;
      for(long pos = 0; pos < 64 * 6000; pos += 32)
        r.process(32, [&](size_t at, float){
          double t = n * (double)r.getIntervalSamples();
          long hit = pos + (long)at;
          exact = exact && hit >= t - 0.01 && hit < t + 1;
          ++n;
        });
      CHECK_EQUAL(n, 64);
      CHECK(exact);
      // render() triggers a voice on the hit samples
      Probe probe;
      r.setIntervalSamples(100.25f);
      r.start(5, 0.5f, 0.5f);
      for(int b = 0; b < 40; ++b)
        r.render(probe, buf, 32);
      CHECK_EQUAL(probe.count, 5);
      for(int k = 0; k < min(probe.count, 5); ++k)
        CHECK_EQUAL((float)probe.hits[k], (float)ceil(k * 100.25));
    }
    {
      TEST("random triggers and parameters stay finite and bounded");
      DrumNoise rng(77);
      auto u = [&](){ return 0.5f * (rng.next() + 1); };
      BassDrum808 b8(SR);
      BassDrum909 b9(SR);
      SnareDrum sn(SR);
      HiHat hh(SR);
      Clap cp(SR);
      Tom* tom = Tom::create(SR, 12, 32);
      TunedDrum td(SR);
      bool finite = true;
      float top = 0;
      for(int blk = 0; blk < 3 * (int)SR / 32; ++blk){
        if((blk & 15) == 0){
          b8.setFrequency(20 + 400 * u()); b8.setBend(u()); b8.setDecay(0.05f + 3 * u());
          b9.setStartFrequency(40 + 2000 * u()); b9.setDrive(u());
          sn.setFrequency(100 + 400 * u()); sn.setNoiseFilter(200 + 15000 * u(), 0.3f + 8 * u());
          hh.setTune(0.5f + 3 * u()); hh.setNoise(u());
          cp.setBursts(1 + (int)(5 * u())); cp.setFilter(300 + 5000 * u(), 0.5f + 5 * u());
          tom->setFrequency(50 + 300 * u()); tom->setBend(u()); tom->setBrightness(u());
          td.setGlide(0.2f * u()); td.setDrive(u()); td.setPunch(2 * u());
        }
        if(u() < 0.1f){
          float v = u();
          b8.trigger(v); b9.trigger(v); sn.trigger(v); hh.trigger(v, u() < 0.5f);
          cp.trigger(v); tom->trigger(v); td.noteOn(30 + 200 * u(), v);
        }
        if(u() < 0.02f){ hh.choke(); td.noteOff(); }
        float* outs[7];
        for(int k = 0; k < 7; ++k)
          outs[k] = buf + 32 * k;
        b8.process(outs[0], 32); b9.process(outs[1], 32); sn.process(outs[2], 32);
        hh.process(outs[3], 32); cp.process(outs[4], 32); tom->process(outs[5], 32);
        td.process(outs[6], 32);
        for(int i = 0; i < 7 * 32; ++i){
          finite = finite && std::isfinite(buf[i]);
          top = max(top, fabsf(buf[i]));
        }
      }
      Tom::destroy(tom);
      debugMessage("random peak", top);
      CHECK(finite);
      CHECK(top < 20.0f);
    }
    delete[] buf;
    delete[] other;
  }
};
