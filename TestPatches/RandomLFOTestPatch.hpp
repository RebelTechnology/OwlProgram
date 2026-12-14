#include "TestPatch.hpp"
#include "RandomLFO.h"
#include "QuadratureLFO.h"
#include "QuadratureSineOscillator.h"

/*
 * Unit test for RandomSource, RandomLFO, BandLimitedNoise (RandomLFO.h) and
 * QuadratureLFO: the same seed gives the same output, instances are
 * independent of each other and of the global randf(), the spectra stay in
 * their bands, and the quadrature amplitude does not drift.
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
    {
      TEST("QuadratureLFO matches QuadratureSineOscillator");
      QuadratureLFO* lfo = QuadratureLFO::create(SR);
      QuadratureSineOscillator* osc = QuadratureSineOscillator::create(SR);
      lfo->setFrequency(3.5f);
      osc->setFrequency(3.5f);
      ComplexFloatArray block = ComplexFloatArray::create(BLOCK);
      // QuadratureSineOscillator accumulates its phase in float, which drifts
      // by about 1e-4 of a cycle per second, so it is the reference only for
      // the first block; a double-precision phasor is the reference after that.
      float err = 0, oscerr = 0;
      long t = 0;
      for(int i = 0; i < 48000 / BLOCK; ++i){
        lfo->generate(block);
        for(int j = 0; j < BLOCK; ++j, ++t){
          ComplexFloat ref = osc->generate();
          if(i == 0)
            oscerr = max(oscerr, max(fabsf(block[j].re - ref.re), fabsf(block[j].im - ref.im)));
          double ph = 2 * M_PI * 3.5 * t / SR;
          err = max(err, (float)max(fabs(block[j].re - cos(ph)), fabs(block[j].im - sin(ph))));
        }
      }
      CHECK(oscerr < 1e-5f);
      CHECK(err < 1e-5f);
      ComplexFloat a = lfo->generate(); // per-sample path too
      double ph = 2 * M_PI * 3.5 * t / SR;
      CHECK_CLOSE(a.re, cos(ph), 1e-5f);
      CHECK_CLOSE(a.im, sin(ph), 1e-5f);
      ComplexFloatArray::destroy(block);
      QuadratureLFO::destroy(lfo);
      QuadratureSineOscillator::destroy(osc);
    }
    {
      TEST("QuadratureLFO amplitude and phase drift bounded");
      const float freqs[] = {0.05f, 1.0f, 440.0f, 5000.0f};
      ComplexFloatArray block = ComplexFloatArray::create(BLOCK);
      FloatArray co = FloatArray::create(BLOCK);
      FloatArray si = FloatArray::create(BLOCK);
      const long blocks = 60L * (long)SR / BLOCK;
      for(float f : freqs){
        QuadratureLFO lfo(SR);
        lfo.setFrequency(f);
        float dev = 0;
        for(long b = 0; b < blocks; ++b){
          if(b & 1){
            lfo.generate(co, si);
            dev = max(dev, fabsf(co[BLOCK - 1] * co[BLOCK - 1] + si[BLOCK - 1] * si[BLOCK - 1] - 1));
          }else{
            lfo.generate(block);
            dev = max(dev, fabsf(block[BLOCK - 1].getMagnitude() - 1));
          }
        }
        CHECK(dev < 1e-5f);
        double cycles = (double)f * blocks * BLOCK / SR;
        double expect = 2 * M_PI * (cycles - floor(cycles));
        double err = remainder(lfo.getPhase() - expect, 2 * M_PI);
        // relative frequency error under 1e-6 (float rounding of sin(w) at 5 kHz)
        CHECK(fabs(err) < 2 * M_PI * cycles * 1e-6 + 1e-4);
      }
      ComplexFloatArray::destroy(block);
      FloatArray::destroy(co);
      FloatArray::destroy(si);
    }
    {
      TEST("QuadratureLFO odd block lengths");
      QuadratureLFO lfo(SR);
      lfo.setFrequency(1000);
      ComplexFloatArray block = ComplexFloatArray::create(33);
      float err = 0;
      long t = 0;
      for(int b = 0; b < 100; ++b){
        ComplexFloatArray part = block.subArray(0, b % 2 ? 33 : 1);
        lfo.generate(part);
        for(size_t j = 0; j < part.getSize(); ++j, ++t){
          double ph = 2 * M_PI * 1000.0 * t / SR;
          err = max(err, (float)max(fabs(part[j].re - cos(ph)), fabs(part[j].im - sin(ph))));
        }
      }
      CHECK(err < 1e-5f);
      ComplexFloatArray::destroy(block);
    }
    {
      TEST("QuadratureLFO setPhase, frequency change keeps phase");
      QuadratureLFO lfo(SR);
      lfo.setPhase(M_PI / 2);
      CHECK_CLOSE(lfo.getSample().re, 0.0f, 1e-6f);
      CHECK_CLOSE(lfo.getSample().im, 1.0f, 1e-6f);
      lfo.setFrequency(100);
      for(int i = 0; i < 100; ++i)
        lfo.generate();
      float phase = lfo.getPhase();
      lfo.setFrequency(2);
      CHECK_EQUAL(lfo.getPhase(), phase);
      lfo.reset();
      CHECK_EQUAL(lfo.getSample().re, 1.0f);
    }
  }
};
