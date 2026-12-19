#include "TestPatch.hpp"
#include "MipWavetable.h"

/*
 * Unit test for MipWavetable (MipWavetable.h), against known answers:
 *  - a sine source gives, at every level, the sine scaled by the level's
 *    interpolation compensation;
 *  - each level of a saw holds exactly the source's harmonics up to K_j,
 *    compensated, and nothing above (a double-precision FFT of the table);
 *  - played at a pure level, the harmonics come out at the source's
 *    amplitude;
 *  - the alias-to-signal ratio, unweighted, of a 2048-sample saw and of a
 *    256-sample square bank, on every note of the 88-key keyboard and up to
 *    MIDI 120, is under the owl-fx-kb 12 "VA" target of -50 dB. Each note is
 *    rendered with a whole odd number of cycles in 2^16 samples, so with a
 *    rectangular window every harmonic falls on a multiple of that number
 *    and every alias off it: the split is exact;
 *  - the mip rule: monotonic and continuous in frequency, every level it
 *    plays alias free, levels crossfaded over the second half of each
 *    octave, silence past the last;
 *  - scanning: at a frame's position the output is that frame's, between
 *    two frames their linear mix, and a position ramped over blocks equals
 *    the same positions set sample by sample;
 *  - a frame built in steps (beginFrame(), buildStep()) has setFrame()'s
 *    tables to -120 dB at every phase length, the expected step count, and
 *    after every step each level is either its old table or its new one
 *    whole; bad arguments start nothing and setFrame() cancels a build;
 *  - WAV import (16-bit mono WaveEdit layout with an odd-sized chunk before
 *    the data, 24-bit stereo, 32-bit float) builds the same tables as
 *    setFrame() from the decoded samples, and malformed files load nothing;
 *  - the period, through-zero FM, block against per-sample rendering, and
 *    bounded, finite output at the limits.
 */
class MipWavetableTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  static constexpr size_t BLOCK = 32;
  static constexpr size_t N = 65536;

  /** In-place double-precision complex FFT, n a power of two */
  static void dfft(double* re, double* im, size_t n){
    for(size_t i = 1, j = 0; i < n; ++i){
      size_t bit = n >> 1;
      for(; j & bit; bit >>= 1)
        j ^= bit;
      j ^= bit;
      if(i < j){
        double t = re[i]; re[i] = re[j]; re[j] = t;
        t = im[i]; im[i] = im[j]; im[j] = t;
      }
    }
    for(size_t len = 2; len <= n; len <<= 1){
      double a = -2 * M_PI / len;
      for(size_t i = 0; i < n; i += len){
        for(size_t k = 0; k < len / 2; ++k){
          double wr = cos(a * k), wi = sin(a * k);
          double br = re[i + k + len / 2], bi = im[i + k + len / 2];
          double tr = br * wr - bi * wi, ti = br * wi + bi * wr;
          re[i + k + len / 2] = re[i + k] - tr;
          im[i + k + len / 2] = im[i + k] - ti;
          re[i + k] += tr;
          im[i + k] += ti;
        }
      }
    }
  }

  static double comp(size_t k, size_t len){
    double s = M_PI * k / len;
    double g = s / sin(s);
    return g * g;
  }

  static void render(MipWavetable* osc, float* out, size_t n){
    for(size_t i = 0; i < n; i += BLOCK)
      osc->generate(FloatArray(out + i, min(BLOCK, n - i)));
  }

  static double noteFreq(double note){
    return 440.0 * pow(2.0, (note - 69) / 12);
  }

  /** The odd number of cycles in N samples nearest f */
  static size_t cyclesFor(double f){
    size_t c = (size_t)(f * N / SR);
    return c | 1;
  }

  /** Alias over harmonic power (dB) of osc at c cycles in N samples */
  static double aliasRatio(MipWavetable* osc, size_t c, float* buf, double* re, double* im){
    osc->setFrequency(c * SR / N);
    osc->reset();
    render(osc, buf, 4096);
    render(osc, buf, N);
    for(size_t i = 0; i < N; ++i){
      re[i] = buf[i];
      im[i] = 0;
    }
    dfft(re, im, N);
    double sig = 0, alias = 0;
    for(size_t k = 1; k <= N / 2; ++k){
      double p = re[k] * re[k] + im[k] * im[k];
      if(k % c == 0)
        sig += p;
      else
        alias += p;
    }
    return 10 * log10(alias / sig + 1e-30);
  }

  /** A 16-bit mono WAV of n samples, with a LIST chunk of odd size first */
  static size_t wav16(uint8_t* p, const float* x, size_t n){
    size_t pos = 0;
    auto w32 = [&](uint32_t v){ for(int b = 0; b < 4; ++b) p[pos++] = (v >> (8 * b)) & 0xff; };
    auto w16 = [&](uint32_t v){ p[pos++] = v & 0xff; p[pos++] = (v >> 8) & 0xff; };
    memcpy(p, "RIFF", 4); pos = 4;
    w32(4 + 24 + 8 + 4 + 8 + 2 * n);
    memcpy(p + pos, "WAVEfmt ", 8); pos += 8;
    w32(16); w16(1); w16(1); w32(44100); w32(88200); w16(2); w16(16);
    memcpy(p + pos, "LIST", 4); pos += 4;
    w32(3); p[pos++] = 'a'; p[pos++] = 'b'; p[pos++] = 'c'; p[pos++] = 0;
    memcpy(p + pos, "data", 4); pos += 4;
    w32(2 * n);
    for(size_t i = 0; i < n; ++i)
      w16((uint16_t)(int16_t)lrintf(clamp(x[i], -1.0f, 32767.0f / 32768) * 32768));
    return pos;
  }

  MipWavetableTestPatch(){
    float* buf = new float[N];
    double* re = new double[N];
    double* im = new double[N];
    float* src = new float[64 * 256];

    {
      TEST("MipWavetable: levels, harmonics and table lengths");
      MipWavetable* osc = MipWavetable::create(SR, 2, 2048, 4096);
      CHECK_EQUAL(osc->getLevels(), 11);
      CHECK_EQUAL(osc->getHarmonics(0), 1024);
      CHECK_EQUAL(osc->getHarmonics(10), 1);
      CHECK_EQUAL(osc->getTable(0, 0).getSize(), 4096);
      CHECK_EQUAL(osc->getTable(0, 3).getSize(), 2048);
      CHECK_EQUAL(osc->getTable(0, 5).getSize(), 512);
      CHECK_EQUAL(osc->getTable(0, 10).getSize(), 256);
      MipWavetable::destroy(osc);
      osc = MipWavetable::create(SR, 64, 256, 4096);
      CHECK_EQUAL(osc->getLevels(), 8);
      CHECK_EQUAL(osc->getTable(0, 0).getSize(), 2048);
      CHECK_EQUAL(osc->getTable(0, 7).getSize(), 256);
      MipWavetable::destroy(osc);
    }

    {
      TEST("MipWavetable: a sine is the compensated sine at every level");
      MipWavetable* osc = MipWavetable::create(SR, 2, 2048, 4096);
      for(size_t i = 0; i < 2048; ++i)
        src[i] = sinf(2 * float(M_PI) * i / 2048);
      CHECK(osc->setFrame(1, src, 2048));
      double worst = 0;
      for(size_t f = 0; f < 2; ++f)
        for(size_t j = 0; j < osc->getLevels(); ++j){
          FloatArray t = osc->getTable(f, j);
          size_t len = t.getSize();
          for(size_t i = 0; i < len; ++i)
            worst = fmax(worst, fabs(t[i] - comp(1, len) * sin(2 * M_PI * i / len)));
        }
      CHECK(worst < 2e-6);
      MipWavetable::destroy(osc);
    }

    {
      TEST("MipWavetable: each level holds the source harmonics to K_j, compensated, and none above");
      MipWavetable* osc = MipWavetable::create(SR, 1, 2048, 4096);
      for(size_t i = 0; i < 2048; ++i)
        src[i] = 2.0f * i / 2048 - 1;
      osc->setFrame(0, src, 2048);
      for(size_t i = 0; i < 2048; ++i){
        re[i] = src[i];
        im[i] = 0;
      }
      dfft(re, im, 2048);
      double* sre = new double[1024];
      double* sim = new double[1024];
      for(size_t k = 0; k < 1024; ++k){
        sre[k] = re[k] / 2048;
        sim[k] = im[k] / 2048;
      }
      double worstIn = 0, worstOut = 0;
      for(size_t j = 0; j < osc->getLevels(); ++j){
        FloatArray t = osc->getTable(0, j);
        size_t len = t.getSize();
        size_t kmax = min(osc->getHarmonics(j), (size_t)1023);
        for(size_t i = 0; i < len; ++i){
          re[i] = t[i];
          im[i] = 0;
        }
        dfft(re, im, len);
        for(size_t k = 1; k <= len / 2; ++k){
          double hr = re[k] / len, hi = im[k] / len;
          if(k <= kmax){
            double g = comp(k, len);
            double er = hr - sre[k] * g, ei = hi - sim[k] * g;
            double ref = sqrt(sre[k] * sre[k] + sim[k] * sim[k]) * g;
            worstIn = fmax(worstIn, sqrt(er * er + ei * ei) / ref);
          }else{
            // against the fundamental, |X_1| = 1 / pi
            worstOut = fmax(worstOut, sqrt(hr * hr + hi * hi) * M_PI);
          }
        }
        CHECK_EQUAL(t[0], t.getData()[len]); // the guard sample
      }
      CHECK(worstIn < 1e-3);    // relative, on harmonics down to 1/1023
      CHECK(worstOut < 1e-6);   // -120 dB
      delete[] sre;
      delete[] sim;
      MipWavetable::destroy(osc);
    }

    {
      TEST("MipWavetable: at a pure level the harmonics play at the source amplitude");
      MipWavetable* osc = MipWavetable::create(SR, 1, 2048, 4096);
      for(size_t i = 0; i < 2048; ++i)
        src[i] = 2.0f * i / 2048 - 1;
      osc->setFrame(0, src, 2048);
      // c = 1365: 1000 Hz, u = log2(2048 * 1000 / 48000) = 5.42, level 6 alone (K = 16)
      size_t c = 1365;
      CHECK_EQUAL(osc->getMip(c * SR / N), 6.0f);
      aliasRatio(osc, c, buf, re, im);
      double worst = 0;
      for(size_t h = 1; h <= 16; ++h){
        double a = 2 * sqrt(re[h * c] * re[h * c] + im[h * c] * im[h * c]) / N;
        worst = fmax(worst, fabs(20 * log10(a * M_PI * h / 2))); // saw: 2 / (pi h)
      }
      CHECK(worst < 0.01); // dB
      double above = 0;
      for(size_t h = 17; h * c <= N / 2; ++h)
        above += re[h * c] * re[h * c] + im[h * c] * im[h * c];
      CHECK(sqrt(above) / N * M_PI < 1e-4); // against the fundamental
      MipWavetable::destroy(osc);
    }

    {
      TEST("MipWavetable: alias under -50 dB across the keyboard");
      MipWavetable* saw = MipWavetable::create(SR, 1, 2048, 4096);
      for(size_t i = 0; i < 2048; ++i)
        src[i] = 2.0f * i / 2048 - 1;
      saw->setFrame(0, src, 2048);
      MipWavetable* sq = MipWavetable::create(SR, 64, 256, 4096);
      for(size_t f = 0; f < 64; ++f)
        for(size_t i = 0; i < 256; ++i)
          src[f * 256 + i] = i < 128 ? 0.9f : -0.9f;
      CHECK_EQUAL(sq->load(FloatArray(src, 64 * 256), 256), 64);
      double worstSaw = -1000, worstSq = -1000;
      for(int note = 21; note <= 120; ++note){
        size_t c = cyclesFor(noteFreq(note));
        worstSaw = fmax(worstSaw, aliasRatio(saw, c, buf, re, im));
        worstSq = fmax(worstSq, aliasRatio(sq, c, buf, re, im));
      }
      CHECK(worstSaw < -50);
      CHECK(worstSq < -50);
      MipWavetable::destroy(saw);
      MipWavetable::destroy(sq);
    }

    {
      TEST("MipWavetable: the mip rule");
      MipWavetable* osc = MipWavetable::create(SR, 1, 2048, 4096);
      size_t levels = osc->getLevels();
      float last = 0;
      bool monotonic = true, valid = true, continuous = true;
      for(int i = 0; i <= 20000; ++i){
        float f = 5.0f * powf(2.0f, i * 12.3f / 20000); // 5 Hz to 25 kHz
        float m = osc->getMip(f);
        monotonic = monotonic && m >= last;
        continuous = continuous && (i == 0 || m - last < 0.01f);
        last = m;
        float inc = fminf(f / SR, 0.49999f);
        size_t j = (size_t)m;
        float w = m - j;
        if(j < levels && w < 1)
          valid = valid && osc->getHarmonics(j) * inc <= 0.5f * (1 + 1e-5f);
        if(j + 1 < levels && w > 0)
          valid = valid && osc->getHarmonics(j + 1) * inc <= 0.5f * (1 + 1e-5f);
      }
      CHECK(monotonic);
      CHECK(continuous);
      CHECK(valid);
      // level j alone over the first half of the octave where it is the brightest valid one
      float f6 = 0.5f / 32 * SR; // K_5 dt = 1/2: level 6 from here
      CHECK_CLOSE(osc->getMip(f6 * 1.01f), 6.0f, 1e-5f);
      CHECK_CLOSE(osc->getMip(f6 * 1.40f), 6.0f, 1e-5f);
      CHECK_CLOSE(osc->getMip(f6 * 2.0f * 0.999f), 7.0f, 0.01f);
      CHECK_CLOSE(osc->getMip(f6 * powf(2, 0.75f)), 6.5f, 1e-3f);
      CHECK_EQUAL(osc->getMip(0), 0.0f);
      CHECK_EQUAL(osc->getMip(1), 0.0f);
      CHECK(osc->getMip(SR / 2) > levels - 1e-4f);
      // the last level fades out towards fs/2
      for(float f : {0.40f * SR, 0.45f * SR, 0.5f * SR}){
        osc->setFrequency(f);
        osc->reset();
        render(osc, buf, 256);
        float peak = FloatArray(buf, 256).getMaxValue();
        CHECK(peak <= (levels - osc->getMip(f)) * 1.0001f);
      }
      MipWavetable::destroy(osc);
    }

    {
      TEST("MipWavetable: scanning, at and between frames, and ramped");
      const size_t F = 8;
      for(size_t f = 0; f < F; ++f)
        for(size_t i = 0; i < 256; ++i){
          float t = 2 * float(M_PI) * i / 256;
          src[f * 256 + i] = sinf(t) + 0.5f * f / F * sinf(3 * t + f) + 0.1f * cosf((f + 2) * t);
        }
      MipWavetable* bank = MipWavetable::create(FloatArray(src, F * 256), 256, SR);
      CHECK_EQUAL(bank->getFrameCount(), F);
      MipWavetable* one[F];
      for(size_t f = 0; f < F; ++f){
        one[f] = MipWavetable::create(FloatArray(src + f * 256, 256), 256, SR);
        one[f]->setFrequency(331);
        one[f]->reset();
      }
      float* a = new float[4096];
      float* b = new float[4096];
      bank->setFrequency(331);
      double atFrame = 0, between = 0;
      for(size_t f = 0; f < F; ++f){
        bank->setPosition((float)f / (F - 1));
        bank->reset();
        bank->setPhase(0);
        render(bank, buf, 4096);
        one[f]->setPhase(0);
        render(one[f], a, 4096);
        for(size_t i = 0; i < 4096; ++i)
          atFrame = fmax(atFrame, fabs(buf[i] - a[i]));
      }
      for(size_t f = 0; f + 1 < F; ++f){
        float x = 0.3f;
        bank->setPosition((f + x) / (F - 1));
        bank->reset();
        bank->setPhase(0);
        render(bank, buf, 4096);
        one[f]->setPhase(0);
        one[f + 1]->setPhase(0);
        render(one[f], a, 4096);
        render(one[f + 1], b, 4096);
        for(size_t i = 0; i < 4096; ++i)
          between = fmax(between, fabs(buf[i] - (a[i] + x * (b[i] - a[i]))));
      }
      CHECK(atFrame < 1e-6);
      CHECK(between < 1e-5);
      // a ramp across every frame in blocks, against the same positions sample by sample
      MipWavetable* ref = MipWavetable::create(FloatArray(src, F * 256), 256, SR);
      bank->setPosition(0);
      bank->reset();
      bank->setPhase(0);
      ref->setFrequency(331);
      ref->setPosition(0);
      ref->reset();
      ref->setPhase(0);
      size_t blocks = 300;
      double ramped = 0, step = 0, staticStep = 0;
      float prev = 0;
      for(size_t k = 0; k < blocks; ++k){
        float p0 = (float)k / blocks, p1 = (float)(k + 1) / blocks;
        bank->setPosition(p1);
        bank->generate(FloatArray(buf, BLOCK));
        for(size_t i = 0; i < BLOCK; ++i){
          ref->setPosition(p0 + (p1 - p0) * (i + 1) / BLOCK);
          float y = ref->generate();
          ramped = fmax(ramped, fabs(buf[i] - y));
          if(k || i)
            step = fmax(step, fabs(buf[i] - prev));
          prev = buf[i];
        }
      }
      for(size_t f = 0; f < F; ++f){
        one[f]->setPhase(0);
        render(one[f], a, 4096);
        for(size_t i = 1; i < 4096; ++i)
          staticStep = fmax(staticStep, fabs(a[i] - a[i - 1]));
      }
      CHECK(ramped < 1e-5);
      CHECK(step < staticStep * 1.05); // no step larger than the frames' own slopes
      for(size_t f = 0; f < F; ++f)
        MipWavetable::destroy(one[f]);
      MipWavetable::destroy(ref);
      MipWavetable::destroy(bank);
      delete[] a;
      delete[] b;
    }

    {
      TEST("MipWavetable: a frame built in steps is setFrame()'s");
      // a noisy, bright source: every bin up to Nyquist, with DC and Nyquist
      uint32_t seed = 12345;
      for(size_t i = 0; i < 2048; ++i){
        seed = seed * 1664525u + 1013904223u;
        src[i] = (int32_t)seed * (1.0f / 2147483648.0f) + (i & 1 ? 0.25f : -0.25f) + 0.1f;
      }
      struct Case { size_t source, table, n, points, steps; };
      const Case cases[] = {
        {256, 2048, 256, 256, 11}, {256, 2048, 256, 128, 20}, {256, 2048, 256, 64, 39},
        {256, 2048, 256, 100, 39}, {256, 2048, 256, 4096, 0}, {256, 2048, 64, 64, 39},
        {2048, 4096, 2048, 256, 0}, {2048, 4096, 512, 2, 0}, {4, 4, 4, 256, 0}};
      for(const Case& c : cases){
        MipWavetable* ref = MipWavetable::create(SR, 3, c.source, c.table);
        MipWavetable* osc = MipWavetable::create(SR, 3, c.source, c.table);
        CHECK(ref->setFrame(1, src, c.n));
        size_t want = osc->getBuildSteps(c.points);
        if(c.steps)
          CHECK_EQUAL(want, c.steps);
        CHECK(!osc->isBuilding());
        CHECK(!osc->buildStep());
        // after each step every level is the old table or the new one whole
        MipWavetable* old = MipWavetable::create(SR, 3, c.source, c.table);
        CHECK(osc->beginFrame(1, src, c.n, c.points));
        size_t levels = osc->getLevels(), steps = 0;
        bool whole = true, more = true;
        while(more){
          more = osc->buildStep();
          ++steps;
          CHECK_EQUAL(osc->isBuilding(), more);
          for(size_t j = 0; j < levels; ++j){
            FloatArray t = osc->getTable(1, j), r = ref->getTable(1, j), o = old->getTable(1, j);
            float dr = 0, dold = 0, peak = 0;
            for(size_t i = 0; i <= t.getSize(); ++i){
              dr = max(dr, fabsf(t.getData()[i] - r.getData()[i]));
              dold = max(dold, fabsf(t.getData()[i] - o.getData()[i]));
              peak = max(peak, fabsf(r.getData()[i]));
            }
            whole = whole && (dr <= 1e-5f * max(peak, 1.0f) || dold == 0);
          }
        }
        CHECK(whole);
        CHECK_EQUAL(steps, want);
        double worst = -300;
        for(size_t j = 0; j < levels; ++j){
          FloatArray t = osc->getTable(1, j), r = ref->getTable(1, j);
          CHECK_EQUAL(t.getData()[t.getSize()], t[0]); // the guard sample
          double err = 0, sig = 0;
          for(size_t i = 0; i < t.getSize(); ++i){
            err += (double)(t[i] - r[i]) * (t[i] - r[i]);
            sig += (double)r[i] * r[i];
          }
          worst = max(worst, 10 * log10(err / sig + 1e-30));
        }
        CHECK(worst < -120); // dB, float rounding
        // the other frames untouched
        CHECK_EQUAL(osc->getTable(0, 0)[1], old->getTable(0, 0)[1]);
        CHECK_EQUAL(osc->getTable(2, 0)[1], old->getTable(2, 0)[1]);
        MipWavetable::destroy(old);
        MipWavetable::destroy(osc);
        MipWavetable::destroy(ref);
      }
      // bad arguments start nothing; setFrame() cancels a build
      MipWavetable* osc = MipWavetable::create(SR, 2, 256, 2048);
      CHECK(!osc->beginFrame(2, src, 256));
      CHECK(!osc->beginFrame(0, src, 512));
      CHECK(!osc->beginFrame(0, src, 200));
      CHECK(!osc->beginFrame(0, src, 256, 1));
      CHECK(!osc->isBuilding());
      CHECK(osc->beginFrame(0, src, 256));
      CHECK(osc->buildStep());
      CHECK(osc->setFrame(1, src, 256));
      CHECK(!osc->isBuilding());
      CHECK(!osc->buildStep());
      MipWavetable::destroy(osc);
    }

    {
      TEST("MipWavetable: WAV import");
      for(size_t f = 0; f < 64; ++f)
        for(size_t i = 0; i < 256; ++i)
          src[f * 256 + i] = 0.8f * sinf(2 * float(M_PI) * (i * (1 + f % 5)) / 256 + f) * (1 - f / 128.0f);
      size_t bytes = 64 * 256 * 8 + 256;
      uint8_t* file = new uint8_t[bytes];
      size_t len = wav16(file, src, 64 * 256);
      MipWavetable* osc = MipWavetable::create(SR, 64, 256);
      MipWavetable* ref = MipWavetable::create(SR, 64, 256);
      CHECK_EQUAL(osc->loadWav(file, len), 64);
      CHECK_EQUAL(osc->getFrameCount(), 64);
      float frame[256];
      bool same = true;
      for(size_t f = 0; f < 64; ++f){
        for(size_t i = 0; i < 256; ++i)
          frame[i] = (int16_t)lrintf(src[f * 256 + i] * 32768) / 32768.0f;
        ref->setFrame(f, frame, 256);
        for(size_t j = 0; j < osc->getLevels(); ++j){
          FloatArray x = osc->getTable(f, j), y = ref->getTable(f, j);
          for(size_t i = 0; i < x.getSize(); ++i)
            same = same && x[i] == y[i];
        }
      }
      CHECK(same);
      // a truncated file loads the whole frames it holds
      CHECK_EQUAL(osc->loadWav(file, len - 2 * 256 * 10 - 7), 53);
      // malformed files load nothing and leave the bank
      osc->setFrameCount(64);
      CHECK_EQUAL(osc->loadWav(file, 30), 0);
      CHECK_EQUAL(osc->loadWav(file, len, 200), 0);
      CHECK_EQUAL(osc->loadWav(file, len, 512), 0); // longer than the source length
      file[0] = 'X';
      CHECK_EQUAL(osc->loadWav(file, len), 0);
      CHECK_EQUAL(osc->loadWav(NULL, len), 0);
      CHECK_EQUAL(osc->getFrameCount(), 64);
      // 24-bit stereo, channel 1; and 32-bit float
      size_t n = 4 * 256;
      size_t pos = 0;
      auto w32 = [&](uint32_t v){ for(int b = 0; b < 4; ++b) file[pos++] = (v >> (8 * b)) & 0xff; };
      auto w16 = [&](uint32_t v){ file[pos++] = v & 0xff; file[pos++] = (v >> 8) & 0xff; };
      memcpy(file, "RIFF", 4); pos = 4;
      w32(36 + 6 * n);
      memcpy(file + pos, "WAVEfmt ", 8); pos += 8;
      w32(16); w16(1); w16(2); w32(48000); w32(48000 * 6); w16(6); w16(24);
      memcpy(file + pos, "data", 4); pos += 4;
      w32(6 * n);
      for(size_t i = 0; i < n; ++i){
        int32_t l = 0x123456, r = (int32_t)lrintf(src[i] * 8388607);
        for(int b = 0; b < 3; ++b) file[pos++] = (l >> (8 * b)) & 0xff;
        for(int b = 0; b < 3; ++b) file[pos++] = (r >> (8 * b)) & 0xff;
      }
      CHECK_EQUAL(osc->loadWav(file, pos, 256, 1), 4);
      same = true;
      for(size_t f = 0; f < 4; ++f){
        for(size_t i = 0; i < 256; ++i)
          frame[i] = (float)(int32_t)lrintf(src[f * 256 + i] * 8388607) / 8388608.0f;
        ref->setFrame(f, frame, 256);
        FloatArray x = osc->getTable(f, 0), y = ref->getTable(f, 0);
        for(size_t i = 0; i < x.getSize(); ++i)
          same = same && fabsf(x[i] - y[i]) < 1e-6f;
      }
      CHECK(same);
      pos = 4;
      w32(36 + 4 * n);
      memcpy(file + pos, "WAVEfmt ", 8); pos += 8;
      w32(16); w16(3); w16(1); w32(48000); w32(48000 * 4); w16(4); w16(32);
      memcpy(file + pos, "data", 4); pos += 4;
      w32(4 * n);
      memcpy(file + pos, src, 4 * n);
      pos += 4 * n;
      CHECK_EQUAL(osc->loadWav(file, pos, 128), 8);
      same = true;
      for(size_t f = 0; f < 8; ++f){
        ref->setFrame(f, src + f * 128, 128);
        FloatArray x = osc->getTable(f, 2), y = ref->getTable(f, 2);
        for(size_t i = 0; i < x.getSize(); ++i)
          same = same && x[i] == y[i];
      }
      CHECK(same);
      delete[] file;
      MipWavetable::destroy(osc);
      MipWavetable::destroy(ref);
    }

    {
      TEST("MipWavetable: the period is exact across the keyboard");
      MipWavetable* osc = MipWavetable::create(SR, 1, 2048);
      double worst = 0;
      for(int note = 21; note <= 108; note += 3){
        double f = noteFreq(note);
        osc->setFrequency(f);
        osc->reset();
        size_t n = 48000;
        render(osc, buf, n);
        // the default table is a sine: upward zero crossings, interpolated
        double first = -1, last = -1;
        size_t count = 0;
        for(size_t i = 1; i < n; ++i)
          if(buf[i - 1] < 0 && buf[i] >= 0){
            double t = i - 1 + buf[i - 1] / (buf[i - 1] - buf[i]);
            if(first < 0)
              first = t;
            last = t;
            ++count;
          }
        double measured = (count - 1) * SR / (last - first);
        worst = fmax(worst, fabs(1200 * log2(measured / f)));
      }
      CHECK(worst < 0.01); // cents
      MipWavetable::destroy(osc);
    }

    {
      TEST("MipWavetable: through-zero FM, and block against per-sample rendering");
      MipWavetable* a = MipWavetable::create(SR, 1, 2048);
      MipWavetable* b = MipWavetable::create(SR, 1, 2048);
      for(size_t i = 0; i < 2048; ++i)
        src[i] = 2.0f * i / 2048 - 1;
      a->setFrame(0, src, 2048);
      b->setFrame(0, src, 2048);
      a->setFrequency(500);
      a->reset();
      b->setFrequency(-500);
      b->reset();
      float fm[BLOCK], y[BLOCK], z[BLOCK];
      for(size_t i = 0; i < BLOCK; ++i)
        fm[i] = -2;
      double worst = 0;
      for(int k = 0; k < 100; ++k){
        a->generate(FloatArray(y, BLOCK), FloatArray(fm, BLOCK));
        b->generate(FloatArray(z, BLOCK));
        for(size_t i = 0; i < BLOCK; ++i)
          worst = fmax(worst, fabs(y[i] - z[i]));
      }
      CHECK(worst < 1e-6);
      // a sine FM at index 3 in blocks, against generate(fm) a sample at a
      // time: sines, so that the per-sample path's level changes (it picks
      // a level each sample, the block path each chunk) change only the
      // interpolation error, about (pi / L)^2 / 8 of the 256-sample tables
      MipWavetable::destroy(a);
      MipWavetable::destroy(b);
      a = MipWavetable::create(SR, 1, 2048);
      b = MipWavetable::create(SR, 1, 2048);
      a->setFrequency(300);
      a->reset();
      a->setPhase(0);
      b->setFrequency(300);
      b->reset();
      b->setPhase(0);
      worst = 0;
      for(int k = 0; k < 200; ++k){
        for(size_t i = 0; i < BLOCK; ++i)
          fm[i] = 3 * sinf(2 * float(M_PI) * 211 * (k * BLOCK + i) / SR);
        a->generate(FloatArray(y, BLOCK), FloatArray(fm, BLOCK));
        for(size_t i = 0; i < BLOCK; ++i)
          worst = fmax(worst, fabs(y[i] - b->generate(fm[i])));
      }
      CHECK(worst < 5e-5);
      MipWavetable::destroy(a);
      MipWavetable::destroy(b);
    }

    {
      TEST("MipWavetable: bounded and finite at the limits");
      MipWavetable* osc = MipWavetable::create(SR, 4, 2048);
      for(size_t f = 0; f < 4; ++f){
        for(size_t i = 0; i < 2048; ++i)
          src[i] = f == 0 ? 2.0f * i / 2048 - 1 : (i < 1024) == (f & 1) ? 1 : -1;
        osc->setFrame(f, src, 2048);
      }
      osc->setFrameCount(4);
      const float freqs[] = {0, 1, -1, 20, 440, -9000, 23999, -24000, 1e6f, -1e6f};
      bool finite = true;
      for(float f : freqs)
        for(float p : {0.0f, 0.37f, 1.0f, -3.0f, 7.0f}){
          osc->setFrequency(f);
          osc->setPosition(p);
          render(osc, buf, 1024);
          for(size_t i = 0; i < 1024; ++i)
            finite = finite && isfinite(buf[i]) && fabsf(buf[i]) < 1.5f;
        }
      float mod[BLOCK];
      for(size_t i = 0; i < BLOCK; ++i)
        mod[i] = i & 1 ? 1e6f : -1e6f;
      osc->setFrequency(1000);
      for(int k = 0; k < 10; ++k){
        osc->generate(FloatArray(buf, BLOCK), FloatArray(mod, BLOCK));
        for(size_t i = 0; i < BLOCK; ++i)
          finite = finite && isfinite(buf[i]) && fabsf(buf[i]) < 1.5f;
      }
      CHECK(finite);
      osc->setPhase(float(M_PI));
      CHECK_CLOSE(osc->getPhase(), float(M_PI), 1e-6f);
      osc->setPhase(-float(M_PI) / 2);
      CHECK_CLOSE(osc->getPhase(), 1.5f * float(M_PI), 1e-6f);
      osc->reset();
      CHECK_EQUAL(osc->getPhase(), 0.0f);
      CHECK(!osc->setFrame(4, src, 2048));
      CHECK(!osc->setFrame(0, src, 4096));
      CHECK(!osc->setFrame(0, src, 1000));
      MipWavetable::destroy(osc);
    }

    delete[] buf;
    delete[] re;
    delete[] im;
    delete[] src;
  }
};
