#include "TestPatch.hpp"
#include "AntialiasedWavetableOscillator.h"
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
      TEST("output at a fixed frequency as before the shared tables");
      // every 509th sample of a 4096-sample render, from afc6df5 (the
      // tables private to each oscillator, the mip level chosen each sample)
      struct Case { size_t len; float hz; bool fm; float y[9]; } cases[] = {
        {256, 110, false, {-0.996440113f, -0.670849025f, -0.331714362f, 0.00611318741f, 0.338362426f, 0.663220048f, -0.422599196f, -0.668780327f, -0.33702895f}},
        {256, 160, false, {-0.74969244f, 0.402500033f, -0.213977262f, -0.808590174f, 0.577138245f, -0.0289317425f, -0.635470033f, 0.758975506f, 0.151631191f}},
        {2048, 433, false, {-0.0313906521f, 0.18460612f, -0.615769744f, 0.555452943f, -0.257569611f, 0.955436885f, 0.106400967f, -0.736216962f, 0.472061396f}},
        {256, 15000, false, {-0.00781286322f, -0.250841916f, -0.455682635f, -0.591149807f, -0.636619747f, -0.58517015f, -0.444633603f, -0.23640582f, 0.00781286322f}},
        {2048, 1000, true, {-0.015698541f, 0.349583298f, -0.187172607f, -0.740382016f, 0.606403232f, -0.363325715f, 0.552474022f, -0.483920515f, 0.707238019f}},
      };
      FloatArray fm = FloatArray::create(N);
      for(size_t i = 0; i < N; ++i)
        fm[i] = 0.002f * sinf(2 * M_PI * 7 * i / N);
      FloatArray single = FloatArray::create(N);
      for(const Case& c : cases){
        FloatArray table = saw(c.len);
        AntialiasedWavetableOscillator osc(SR, table);
        osc.setFrequency(c.hz);
        if(c.fm)
          osc.generate(render, fm);
        else
          osc.generate(render);
        for(size_t k = 0; k < 9; ++k)
          CHECK_CLOSE(render[509 * k], c.y[k], 1e-6f);
        // a sample at a time plays the same as a block
        osc.reset();
        for(size_t i = 0; i < N; ++i)
          single[i] = c.fm ? osc.generate(fm[i]) : osc.generate();
        float diff = 0;
        for(size_t i = 0; i < N; ++i)
          diff = max(diff, fabsf(single[i] - render[i]));
        CHECK_EQUAL(diff, 0.0f);
        FloatArray::destroy(table);
      }
      FloatArray::destroy(single);
      FloatArray::destroy(fm);
    }
    {
      TEST("fm through every level and past fs/2, a block as single samples");
      // the increment sweeps exponentially from 1e-5 to 0.7 cycles a sample
      // and back, then negative: every level, the last one's fade to
      // silence, the silent band above fs/2, and the way back
      FloatArray fm = FloatArray::create(N);
      for(size_t i = 0; i < N; ++i){
        float x = i < N / 2 ? float(i) / (N / 2) : float(N - i) / (N / 2);
        fm[i] = 1e-5f * powf(0.7f / 1e-5f, x) * (i % 1024 < 900 ? 1 : -1);
      }
      FloatArray single = FloatArray::create(N);
      const size_t lens[] = {256, 2048};
      for(size_t len : lens){
        FloatArray table = saw(len);
        AntialiasedWavetableOscillator osc(SR, table);
        osc.setFrequency(0);
        for(size_t k = 0; k < N; k += 32){
          FloatArray block(render.getData() + k, 32);
          osc.generate(block, FloatArray(fm.getData() + k, 32));
        }
        osc.reset();
        for(size_t i = 0; i < N; ++i)
          single[i] = osc.generate(fm[i]);
        float diff = 0;
        for(size_t i = 0; i < N; ++i)
          diff = max(diff, fabsf(single[i] - render[i]));
        CHECK_EQUAL(diff, 0.0f);
        // silent above fs/2, and heard again below it
        size_t silent = 0, heard = 0;
        for(size_t i = 0; i < N; ++i){
          if(fabsf(fm[i]) >= 0.5f)
            silent += render[i] == 0;
          else if(render[i] != 0)
            heard++;
        }
        CHECK(silent > 100);
        CHECK(heard > N / 2);
        FloatArray::destroy(table);
      }
      FloatArray::destroy(single);
      FloatArray::destroy(fm);
    }
    {
      TEST("voices share one table set");
      FloatArray table = saw(2048);
      AntialiasedWavetable* tables = AntialiasedWavetable::create(table);
      CHECK_EQUAL(tables->getLevels(), (size_t)11);
      const size_t VOICES = 4;
      AntialiasedWavetableOscillator* voice[VOICES];
      for(size_t v = 0; v < VOICES; ++v){
        voice[v] = AntialiasedWavetableOscillator::create(SR, tables);
        CHECK(voice[v]->getTables() == tables);
        CHECK(voice[v]->getTable(0).getData() == tables->getTable(0).getData());
        CHECK_EQUAL(voice[v]->getLevels(), (size_t)11);
      }
      // a shared voice plays as an oscillator with its own tables
      AntialiasedWavetableOscillator own(SR, table);
      CHECK(own.getTables() != tables);
      FloatArray expected = FloatArray::create(N);
      for(size_t v = 0; v < VOICES; ++v){
        float f = hz(37) * (v + 1);
        voice[v]->setFrequency(f);
        voice[v]->generate(render);
        own.setFrequency(f);
        own.reset();
        own.generate(expected);
        float diff = 0;
        for(size_t i = 0; i < N; ++i)
          diff = max(diff, fabsf(render[i] - expected[i]));
        CHECK_EQUAL(diff, 0.0f);
      }
      // the oscillator's own tables go when it shares a set
      own.setTables(tables);
      CHECK(own.getTables() == tables);
      own.setTables(NULL);
      CHECK_EQUAL(own.getLevels(), (size_t)0);
      CHECK_EQUAL(own.generate(), 0.0f);
      for(size_t v = 0; v < VOICES; ++v)
        AntialiasedWavetableOscillator::destroy(voice[v]);
      AntialiasedWavetable::destroy(tables);
      FloatArray::destroy(expected);
      FloatArray::destroy(table);
    }
    {
      TEST("rebuild is heard by every voice");
      // a saw rewritten in place as a sine: not heard until rebuild()
      FloatArray table = saw(256);
      AntialiasedWavetable tables(table);
      AntialiasedWavetableOscillator a(SR, &tables), b(SR, &tables);
      a.setFrequency(hz(37));
      b.setFrequency(hz(74));
      a.generate(render);
      CHECK_CLOSE(amplitude(render, 2 * 37), 1 / float(M_PI), 0.002f);
      for(size_t i = 0; i < table.getSize(); ++i)
        table[i] = sinf(2 * M_PI * i / table.getSize());
      a.reset();
      a.generate(render);
      CHECK_CLOSE(amplitude(render, 2 * 37), 1 / float(M_PI), 0.002f);
      CHECK(tables.rebuild());
      a.reset();
      a.generate(render);
      CHECK_CLOSE(amplitude(render, 37), 1.0f, 0.002f);
      CHECK(amplitude(render, 2 * 37) < 1e-4f);
      b.reset();
      b.generate(render);
      CHECK_CLOSE(amplitude(render, 74), 1.0f, 0.002f);
      CHECK(amplitude(render, 2 * 74) < 1e-4f);
      FloatArray::destroy(table);
    }
    {
      TEST("shared set rebuilt to a new length while voices play");
      FloatArray table = saw(256);
      AntialiasedWavetable tables(table);
      AntialiasedWavetableOscillator osc(SR, &tables);
      osc.setFrequency(hz(213));
      osc.generate(render);
      CHECK(aliasDb(render, 213) < -60);
      // the same increment, new levels: the mip choice is made again
      FloatArray longer = saw(2048);
      CHECK(tables.setWavetable(longer));
      CHECK_EQUAL(osc.getLevels(), (size_t)11);
      osc.reset();
      osc.generate(render);
      CHECK(aliasDb(render, 213) < -60);
      AntialiasedWavetableOscillator fresh(SR, longer);
      fresh.setFrequency(hz(213));
      FloatArray expected = FloatArray::create(N);
      fresh.generate(expected);
      float diff = 0;
      for(size_t i = 0; i < N; ++i)
        diff = max(diff, fabsf(render[i] - expected[i]));
      CHECK_EQUAL(diff, 0.0f);
      // emptied: silence, then playing again once rebuilt
      FloatArray tiny = FloatArray::create(1);
      CHECK(!tables.setWavetable(tiny));
      osc.generate(render);
      CHECK_EQUAL(render.getRms(), 0.0f);
      CHECK(tables.setWavetable(table));
      osc.generate(render);
      CHECK(render.getRms() > 0.1f);
      FloatArray::destroy(tiny);
      FloatArray::destroy(expected);
      FloatArray::destroy(longer);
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
