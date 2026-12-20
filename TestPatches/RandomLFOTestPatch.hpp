#include "TestPatch.hpp"
#include "RandomLFO.h"

/*
 * Unit test for RandomSource, RandomLFO and BandLimitedNoise (RandomLFO.h):
 * the same seed gives the same output, instances are independent of each
 * other and of the global randf(), and the spectra stay in their bands.
 */
class RandomLFOTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  static constexpr int BLOCK = 64;

  // Fraction of the energy of x (n samples at fs) between lo and hi Hz:
  // Hann-windowed DFT bins in the band over the windowed energy (Parseval).
  static double bandFraction(const float* x, size_t n, double fs, double lo, double hi){
    double* w = new double[n];
    double total = 0;
    for(size_t i = 0; i < n; ++i){
      w[i] = x[i] * (0.5 - 0.5 * cos(2 * M_PI * i / n));
      total += w[i] * w[i];
    }
    total *= n;
    int k0 = (int)ceil(lo * n / fs);
    int k1 = (int)floor(hi * n / fs);
    double band = 0;
    for(int k = k0; k <= k1; ++k){
      double cr = cos(2 * M_PI * k / n), ci = -sin(2 * M_PI * k / n);
      double pr = 1, pi = 0, re = 0, im = 0;
      for(size_t i = 0; i < n; ++i){
        re += w[i] * pr;
        im += w[i] * pi;
        double t = pr * cr - pi * ci;
        pi = pr * ci + pi * cr;
        pr = t;
      }
      band += (k == 0 ? 1 : 2) * (re * re + im * im);
    }
    delete[] w;
    return band / total;
  }

  // Render seconds of g, keeping every decimate'th sample in dst (allocated
  // here, n returned); also its RMS and peak over every sample.
  static size_t render(SignalGenerator& g, float seconds, int decimate, float*& dst,
                       float& rms, float& peak){
    size_t len = (size_t)(seconds * SR);
    size_t n = len / decimate;
    dst = new float[n];
    double ss = 0;
    peak = 0;
    for(size_t i = 0; i < len; ++i){
      float v = g.generate();
      ss += v * v;
      peak = max(peak, fabsf(v));
      if(i % decimate == 0 && i / decimate < n)
        dst[i / decimate] = v;
    }
    rms = sqrt(ss / len);
    return n;
  }

  RandomLFOTestPatch(){
    {
      TEST("RandomSource same seed same sequence");
      RandomSource a(1234), b(1234), c(1235), z(0);
      bool same = true, differs = false;
      for(int i = 0; i < 1000; ++i){
        uint32_t x = a.next();
        same = same && x == b.next();
        differs = differs || x != c.next();
      }
      CHECK(same);
      CHECK(differs);
      CHECK(z.next() != 0); // seed 0 is a valid seed
      a.setSeed(1234);
      b.setSeed(1234);
      CHECK_EQUAL(a.nextFloat(), b.nextFloat());
    }
    {
      TEST("RandomSource ranges and moments");
      RandomSource r(7), s(8);
      const int n = 100000;
      double sum = 0, sq = 0, cross = 0;
      float lo = 1, hi = -1, ulo = 1, uhi = 0;
      for(int i = 0; i < n; ++i){
        float x = r.nextBipolar();
        float y = s.nextBipolar();
        float u = r.nextFloat();
        lo = min(lo, x);
        hi = max(hi, x);
        ulo = min(ulo, u);
        uhi = max(uhi, u);
        sum += x;
        sq += x * x;
        cross += x * y;
      }
      CHECK(lo >= -1.0f && hi < 1.0f);
      CHECK(ulo >= 0.0f && uhi < 1.0f);
      CHECK(lo < -0.999f && hi > 0.999f);
      CHECK_CLOSE(sum / n, 0.0f, 0.01f);
      CHECK_CLOSE(sq / n, 1.0f / 3, 0.01f);
      CHECK_CLOSE(cross / n, 0.0f, 0.01f); // seeds 7 and 8 are uncorrelated
    }
    {
      TEST("RandomLFO same seed same output, block and sample");
      RandomLFO* a = RandomLFO::create(SR, 42);
      RandomLFO* b = RandomLFO::create(SR, 42);
      RandomLFO* c = RandomLFO::create(SR, 43);
      a->setFrequency(5);
      b->setFrequency(5);
      c->setFrequency(5);
      FloatArray block = FloatArray::create(BLOCK);
      bool same = true;
      float diff = 0;
      for(int i = 0; i < 48000 / BLOCK; ++i){
        a->generate(block);
        for(int j = 0; j < BLOCK; ++j){
          same = same && block[j] == b->generate();
          diff = max(diff, fabsf(block[j] - c->generate()));
        }
      }
      CHECK(same);
      CHECK(diff > 0.1f);
      a->setSeed(42);
      b->setSeed(42);
      CHECK_EQUAL(a->generate(), b->generate());
      FloatArray::destroy(block);
      RandomLFO::destroy(a);
      RandomLFO::destroy(b);
      RandomLFO::destroy(c);
    }
    {
      TEST("instances independent of each other and of randf()");
      RandomLFO alone(SR, 9), mixed(SR, 9), other(SR, 9);
      BandLimitedNoise nalone(SR, 9), nmixed(SR, 9), nother(SR, 9);
      alone.setFrequency(20);
      mixed.setFrequency(20);
      other.setFrequency(20);
      bool same = true;
      for(int i = 0; i < 48000; ++i){
        float x = alone.generate();
        float nx = nalone.generate();
        other.generate();
        nother.generate();
        randf();
        same = same && x == mixed.generate() && nx == nmixed.generate();
      }
      CHECK(same);
    }
    {
      TEST("RandomLFO bounded and smooth");
      RandomLFO lfo(SR, 5);
      lfo.setFrequency(10);
      float peak = 0, step = 0, last = lfo.generate();
      for(int i = 0; i < 480000; ++i){
        float x = lfo.generate();
        peak = max(peak, fabsf(x));
        step = max(step, fabsf(x - last));
        last = x;
      }
      CHECK(peak <= 1.0f);
      CHECK(peak > 0.5f);
      // the steepest Catmull-Rom slope through knots in [-0.8, 0.8] is 2.4 per knot interval
      CHECK(step <= 2.4f * 10 / SR + 1e-6f);
    }
    {
      TEST("RandomLFO spectrum below its rate");
      RandomLFO lfo(SR, 11);
      lfo.setFrequency(4);
      float* x;
      float rms, peak;
      size_t n = render(lfo, 16, 32, x, rms, peak);
      CHECK(bandFraction(x, n, SR / 32, 0, 4) > 0.98);
      CHECK(bandFraction(x, n, SR / 32, 0, 2) > 0.85);
      CHECK(rms > 0.3f && rms < 0.55f);
      delete[] x;
    }
    {
      TEST("wow and flutter spectra within band, unit RMS");
      BandLimitedNoise* wow = BandLimitedNoise::createWow(SR, 21);
      BandLimitedNoise* flutter = BandLimitedNoise::createFlutter(SR, 22);
      CHECK_EQUAL(wow->getHigh(), BandLimitedNoise::WOW_HIGH);
      CHECK_EQUAL(flutter->getLow(), BandLimitedNoise::FLUTTER_LOW);
      float* x;
      float rms, peak;
      const float fs = wow->getControlRate();
      size_t n = render(*wow, 16, BandLimitedNoise::DECIMATION, x, rms, peak);
      CHECK(bandFraction(x, n, fs, BandLimitedNoise::WOW_LOW, BandLimitedNoise::WOW_HIGH) > 0.8);
      CHECK(bandFraction(x, n, fs, 6, fs / 2) < 0.03);
      CHECK(rms > 0.8f && rms < 1.2f);
      CHECK(peak < 6.0f);
      delete[] x;
      n = render(*flutter, 16, BandLimitedNoise::DECIMATION, x, rms, peak);
      CHECK(bandFraction(x, n, fs, BandLimitedNoise::FLUTTER_LOW, BandLimitedNoise::FLUTTER_HIGH) > 0.8);
      CHECK(bandFraction(x, n, fs, 0, 3) < 0.03);
      CHECK(rms > 0.8f && rms < 1.2f);
      CHECK(peak < 6.0f);
      delete[] x;
      BandLimitedNoise::destroy(wow);
      BandLimitedNoise::destroy(flutter);
    }
    {
      TEST("BandLimitedNoise lowpass only, setBand clamps");
      BandLimitedNoise noise(SR, 3, 0, 10);
      CHECK_EQUAL(noise.getLow(), 0.0f);
      CHECK_EQUAL(noise.getHigh(), 10.0f);
      noise.setBand(1, 1e6);
      CHECK_EQUAL(noise.getHigh(), 0.25f * noise.getControlRate());
      bool finite = true;
      for(int i = 0; i < 48000; ++i)
        finite = finite && isfinite(noise.generate());
      CHECK(finite);
    }
  }
};
