#ifndef __AwoBench_h__
#define __AwoBench_h__

#include <type_traits>
#include <utility>
#include "FloatArray.h"
#include "WavetableOscillator.h"

/**
 * The AntialiasedWavetableOscillator bench load: VOICES oscillators playing
 * one saw wavetable of a given length, summed into a mono block.
 *
 * - FIX: fixed frequencies, 110 Hz times 1, 5/4, 3/2 and 2.
 * - FM: the same carriers, each modulated at audio rate by a triangle at
 *   twice its frequency, the increment swinging by +-50%.
 * - SWEEP: the frequencies set once a block, a 2 s exponential sweep from
 *   30 Hz to 8 kHz (times the voice ratios), repeating.
 *
 * Where the oscillator can share one table set (getTables()), the voices
 * share it; otherwise each voice is built from the wavetable as the class
 * allows (a private copy each, or a reference to the wavetable).
 */
class AwoBench {
public:
  enum Mode { FIX, FM, SWEEP };
  static constexpr size_t VOICES = 4;
private:
  typedef AntialiasedWavetableOscillator Osc;
  float sr;
  Mode mode;
  FloatArray table;
  FloatArray voice;
  FloatArray fm;
  Osc* osc[VOICES];
  void* shared = nullptr;
  void (*destroyShared)(void*) = nullptr;
  float base[VOICES];
  float modPhase[VOICES];
  float sweep = 0;

  template<class O>
  static auto build(AwoBench& b, int) -> decltype(std::declval<O&>().getTables(), void()) {
    typedef typename std::remove_const<typename std::remove_pointer<
      decltype(std::declval<O&>().getTables())>::type>::type Tables;
    Tables* t = Tables::create(b.table);
    b.shared = t;
    b.destroyShared = [](void* p){ Tables::destroy(static_cast<Tables*>(p)); };
    for(size_t v = 0; v < VOICES; ++v)
      b.osc[v] = new O(b.sr, t);
  }
  template<class O>
  static void build(AwoBench& b, long){
    for(size_t v = 0; v < VOICES; ++v)
      b.osc[v] = new O(b.sr, b.table);
  }

  template<class O>
  auto tableData(O* o, int) -> decltype(o->getTable(0).getData(), o->getHarmonics(0), o->getLevels(), (const void*)0) {
    return playedTable(o, base[0], sr);
  }
  template<class O>
  const void* tableData(O*, long){
    return table.getData();
  }

public:
  /** The table a mipmapped oscillator plays at hz with no crossfade, or the
   * first of the two it crossfades: level j holds v = 2 K_0 hz / sr from
   * 2^(j-1) to 2^j (level 0 from 0) */
  template<class O>
  static const void* playedTable(O* o, float hz, float sr){
    float v = 2.0f * o->getHarmonics(0) * fabsf(hz) / sr;
    size_t j = 0;
    while(v >= 1 && j + 1 < o->getLevels()){
      v *= 0.5f;
      ++j;
    }
    return o->getTable(j).getData();
  }
  AwoBench(float sr, size_t tableSize, Mode mode, size_t blockSize)
    : sr(sr), mode(mode) {
    table = FloatArray::create(tableSize);
    for(size_t i = 0; i < tableSize; ++i)
      table[i] = 2.0f * i / tableSize - 1;
    voice = FloatArray::create(blockSize);
    fm = FloatArray::create(blockSize);
    build<Osc>(*this, 0);
    const float ratio[VOICES] = {1.0f, 1.25f, 1.5f, 2.0f};
    for(size_t v = 0; v < VOICES; ++v){
      base[v] = 110 * ratio[v];
      osc[v]->setFrequency(base[v]);
      modPhase[v] = 0;
    }
  }
  ~AwoBench(){
    for(size_t v = 0; v < VOICES; ++v)
      delete osc[v];
    if(destroyShared)
      destroyShared(shared);
    FloatArray::destroy(table);
    FloatArray::destroy(voice);
    FloatArray::destroy(fm);
  }
  /** The table the first voice reads at its base frequency: its mip level,
   * or the wavetable itself for an oscillator that reads it */
  const void* getTableData(){
    return tableData<Osc>(osc[0], 0);
  }
  /** Renders the sum of the voices into out, at most blockSize samples */
  void process(FloatArray out){
    size_t n = out.getSize();
    FloatArray v(voice.getData(), n);
    FloatArray m(fm.getData(), n);
    out.clear();
    if(mode == SWEEP){
      // 2 s from 30 Hz to 8 kHz, log2(8000 / 30) = 8.06 octaves
      sweep += n / (2 * sr);
      if(sweep >= 1)
        sweep -= 1;
      float f = 30 * exp2f(8.06f * sweep) / 110;
      for(size_t k = 0; k < VOICES; ++k)
        osc[k]->setFrequency(base[k] * f);
    }
    for(size_t k = 0; k < VOICES; ++k){
      if(mode == FM){
        // triangle at twice the carrier, +-50% of its increment
        float inc = 2 * base[k] / sr;
        float depth = 0.5f * base[k] / sr;
        float p = modPhase[k];
        for(size_t i = 0; i < n; ++i){
          m[i] = depth * (4 * fabsf(p - 0.5f) - 1);
          p += inc;
          if(p >= 1)
            p -= 1;
        }
        modPhase[k] = p;
        osc[k]->generate(v, m);
      }else{
        osc[k]->generate(v);
      }
      out.add(v);
    }
  }
};

#endif // __AwoBench_h__
