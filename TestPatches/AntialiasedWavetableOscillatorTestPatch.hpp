#include "TestPatch.hpp"
#include "WavetableOscillator.h"

/*
 * Unit test for AntialiasedWavetableOscillator, the mip-mapped wavetable
 * oscillator. Renders are N samples long at a frequency of a whole number
 * of bins, so every harmonic and every alias lands on a bin of an N-point
 * DFT: alias power is the power in the bins that are not harmonics.
 */
class AntialiasedWavetableOscillatorTestPatch : public TestPatch {
  static constexpr float SR = 48000;
  static constexpr size_t N = 4096;
  FloatArray cosine = FloatArray::create(N);
  FloatArray render = FloatArray::create(N);

  static float hz(size_t bin){
    return bin * SR / N;
  }
  /** |X_k| / (N / 2): the amplitude of a sinusoid on bin k */
  float amplitude(FloatArray x, size_t k){
    float re = 0, im = 0;
    for(size_t n = 0; n < N; ++n){
      size_t i = (k * n) % N;
      re += x[n] * cosine[i];
      im += x[n] * cosine[(i + 3 * N / 4) % N];
    }
    return 2 * sqrtf(re * re + im * im) / N;
  }
  /** Power in the non-harmonic bins over the power in the harmonics of bin, in dB */
  float aliasDb(FloatArray x, size_t bin){
    double harmonic = 0, alias = 0;
    for(size_t k = 1; k < N / 2; ++k){
      float a = amplitude(x, k);
      if(k % bin == 0)
        harmonic += a * a;
      else
        alias += a * a;
    }
    return 10 * log10(alias / harmonic + 1e-30);
  }
  static FloatArray saw(size_t len){
    FloatArray t = FloatArray::create(len);
    for(size_t i = 0; i < len; ++i)
      t[i] = 2.0f * i / len - 1;
    return t;
  }

public:
  AntialiasedWavetableOscillatorTestPatch(){
    for(size_t i = 0; i < N; ++i)
      cosine[i] = cosf(2 * M_PI * i / N);
    // odd bins: no harmonic coincides with an alias
    const size_t bins[] = {37, 213, 501, 1001};
    {
      TEST("mip levels");
      FloatArray table = saw(512);
      AntialiasedWavetableOscillator osc(SR, table);
      CHECK_EQUAL(osc.getLevels(), (size_t)9);
      CHECK_EQUAL(osc.getHarmonics(0), (size_t)256);
      CHECK_EQUAL(osc.getHarmonics(8), (size_t)1);
      CHECK_EQUAL(osc.getTable(0).getSize(), (size_t)4096);
      CHECK_EQUAL(osc.getTable(8).getSize(), (size_t)256);
      CHECK_EQUAL(osc.getTable(9).getSize(), (size_t)0);
      FloatArray::destroy(table);
    }
    {
      TEST("saw alias at least 60 dB down");
      FloatArray table = saw(512);
      AntialiasedWavetableOscillator osc(SR, table);
      WavetableOscillator naive(SR, table);
      for(size_t bin : bins){
        osc.setFrequency(hz(bin));
        osc.reset();
        osc.generate(render);
        float db = aliasDb(render, bin);
        CHECK(db < -60);
        naive.setFrequency(hz(bin));
        naive.reset();
        naive.generate(render);
        CHECK(aliasDb(render, bin) > -30); // the naive table aliases
      }
      FloatArray::destroy(table);
    }
    {
      TEST("harmonics at source level");
      // a 2048-sample saw at 433 Hz: harmonic k has amplitude 2 / (pi k)
      FloatArray table = saw(2048);
      AntialiasedWavetableOscillator osc(SR, table);
      osc.setFrequency(hz(37));
      osc.reset();
      osc.generate(render);
      for(size_t k = 1; k * 37 < N / 4; ++k){
        float expected = 2 / (M_PI * k);
        CHECK_CLOSE(amplitude(render, k * 37) / expected, 1.0f, 0.002f);
      }
      FloatArray::destroy(table);
    }
    {
      TEST("sine table, no click at the wrap");
      // a sine table plays a unit sine: no step at the cycle boundary
      FloatArray table = FloatArray::create(1024);
      for(size_t i = 0; i < table.getSize(); ++i)
        table[i] = sinf(2 * M_PI * i / table.getSize());
      AntialiasedWavetableOscillator osc(SR, table);
      float freq = 1000;
      osc.setFrequency(freq);
      osc.reset();
      osc.generate(render);
      float step = 2 * M_PI * freq / SR;
      float peak = 0;
      for(size_t i = 1; i < N; ++i){
        CHECK(fabsf(render[i] - render[i - 1]) < step * 1.01f);
        peak = max(peak, fabsf(render[i]));
      }
      CHECK_CLOSE(peak, 1.0f, 0.01f);
      FloatArray::destroy(table);
    }
    {
      TEST("wavetable length not a power of two");
      FloatArray table = saw(1000);
      AntialiasedWavetableOscillator osc(SR, table);
      CHECK_EQUAL(osc.getLevels(), (size_t)10);
      for(size_t bin : bins){
        osc.setFrequency(hz(bin));
        osc.reset();
        osc.generate(render);
        CHECK(aliasDb(render, bin) < -60);
      }
      osc.setFrequency(hz(37));
      osc.reset();
      osc.generate(render);
      for(size_t k = 1; k < 8; ++k)
        CHECK_CLOSE(amplitude(render, k * 37) * M_PI * k / 2, 1.0f, 0.002f);
      FloatArray::destroy(table);
    }
    {
      TEST("negative frequency");
      FloatArray table = saw(256);
      AntialiasedWavetableOscillator osc(SR, table);
      osc.setFrequency(-hz(213));
      osc.reset();
      osc.generate(render);
      CHECK(aliasDb(render, 213) < -60);
      FloatArray::destroy(table);
    }
    {
      TEST("mip follows fm");
      // no carrier, the whole increment from fm: as band limited as without
      FloatArray table = saw(256);
      AntialiasedWavetableOscillator osc(SR, table);
      FloatArray fm = FloatArray::create(N);
      fm.setAll(213.0f / N);
      osc.setFrequency(0);
      osc.reset();
      osc.generate(render, fm);
      CHECK(aliasDb(render, 213) < -60);
      osc.reset();
      for(size_t i = 0; i < N; ++i)
        render[i] = osc.generate(213.0f / N);
      CHECK(aliasDb(render, 213) < -60);
      // deep negative fm keeps the phase in range
      osc.setFrequency(1000);
      for(size_t i = 0; i < N; ++i){
        float s = osc.generate(-0.4f);
        CHECK(s > -1.2f && s < 1.2f);
      }
      FloatArray::destroy(fm);
      FloatArray::destroy(table);
    }
    {
      TEST("silent near half the sample rate");
      FloatArray table = saw(256);
      AntialiasedWavetableOscillator osc(SR, table);
      osc.setFrequency(SR / 2);
      osc.generate(render);
      CHECK(render.getRms() < 1e-6f);
      FloatArray::destroy(table);
    }
    {
      TEST("phase");
      FloatArray table = FloatArray::create(256);
      for(size_t i = 0; i < table.getSize(); ++i)
        table[i] = sinf(2 * M_PI * i / table.getSize());
      AntialiasedWavetableOscillator osc(SR, table);
      osc.setFrequency(100);
      osc.setPhase(M_PI / 2);
      CHECK_CLOSE(osc.generate(), 1.0f, 0.001f);
      osc.setPhase(2 * M_PI); // wraps to 0, no read past the table
      CHECK_CLOSE(osc.generate(), 0.0f, 0.001f);
      osc.setPhase(-M_PI / 2);
      CHECK_CLOSE(osc.generate(), -1.0f, 0.001f);
      // a tiny negative phase wraps to 0, not to 1 past the table's end
      osc.setPhase(-1e-9f);
      CHECK(osc.getPhase() < float(2 * M_PI));
      CHECK_CLOSE(osc.generate(), 0.0f, 0.001f);
      osc.setPhase(0);
      osc.setFrequency(0);
      osc.generate(-1e-9f);
      CHECK(osc.getPhase() < float(2 * M_PI));
      CHECK_CLOSE(osc.generate(), 0.0f, 0.001f);
      FloatArray::destroy(table);
    }
    {
      TEST("maximum table below the minimum level length");
      FloatArray table = saw(64);
      AntialiasedWavetableOscillator osc(SR, table, 128);
      CHECK(osc.getLevels() > 0);
      for(size_t j = 0; j < osc.getLevels(); ++j)
        CHECK(osc.getTable(j).getSize() <= 128);
      osc.setFrequency(hz(5));
      osc.generate(render);
      CHECK(render.getRms() > 0.1f);
      FloatArray::destroy(table);
    }
    {
      TEST("empty and rebuilt");
      AntialiasedWavetableOscillator* osc = AntialiasedWavetableOscillator::create(SR);
      osc->setFrequency(440);
      CHECK_EQUAL(osc->generate(), 0.0f);
      FloatArray tiny = FloatArray::create(1);
      CHECK(!osc->setWavetable(tiny));
      CHECK_EQUAL(osc->generate(), 0.0f);
      FloatArray table = saw(256);
      CHECK(osc->setWavetable(table));
      CHECK_EQUAL(osc->getLevels(), (size_t)8);
      osc->setFrequency(hz(213));
      osc->reset();
      osc->generate(render);
      CHECK(aliasDb(render, 213) < -60);
      FloatArray longer = saw(2048);
      CHECK(osc->setWavetable(longer));
      CHECK_EQUAL(osc->getLevels(), (size_t)11);
      osc->reset();
      osc->generate(render);
      CHECK(aliasDb(render, 213) < -60);
      AntialiasedWavetableOscillator::destroy(osc);
      FloatArray::destroy(longer);
      FloatArray::destroy(table);
      FloatArray::destroy(tiny);
    }
  }
  ~AntialiasedWavetableOscillatorTestPatch(){
    FloatArray::destroy(cosine);
    FloatArray::destroy(render);
  }
};
