#ifndef __AwoPartsPatch_hpp__
#define __AwoPartsPatch_hpp__

#include "Patch.h"
#include "message.h"
#include "WavetableOscillator.h"
#include "AwoBench.h"

/**
 * Where AntialiasedWavetableOscillator's cycles go, one part at a time: each
 * block renders the parts below, one voice and blockSize samples each, and
 * times each with the DWT cycle counter. The debug message shows one line a
 * second, in turn:
 *
 *   <k>/<N> <part> <mean> <min>   cycles per block over the last second
 *   <N-1>/<N> tab256 <address> tab2048 <address>
 *   <N>/<N> bs <block>
 *
 * The 256-sample saw's tables (19 kB) are built first, the 2048-sample
 * saw's (67 kB) after them; each level is its own allocation, the shortest
 * first, so on an OWL1 the levels played here land in internal RAM and only
 * the longest levels of the 2048-sample set may go to the external SRAM
 * (the addresses, of the level played at 110 Hz, show it). At 110 Hz both
 * play a level with harmonics 1 to 128 in a 2048-sample table, and at 160 Hz
 * both crossfade that level into the next (1024 samples), so a part costs
 * the same in both sets but for the RAM it reads.
 *
 * - one256, one2048: one level, 110 Hz
 * - fade256, fade2048: a crossfade, 160 Hz
 * - newinc256: one level, the increment changed every sample (as audio-rate
 *   FM does), so the mip level is chosen every sample
 * - naive256: WavetableOscillator on the same 256-sample saw, a table read
 *   without interpolation, for the cost of the loop itself
 */
class AwoPartsPatch : public Patch {
  struct Text { // msg_itoa() returns a static buffer: copy each number out
    char buf[64];
    char* p = buf;
    Text(){ *p = '\0'; }
    void add(const char* s){
      while(*s && p < buf + sizeof(buf) - 1)
        *p++ = *s++;
      *p = '\0';
    }
  };
  struct Stat {
    uint32_t min = 0xffffffff;
    uint64_t sum = 0;
    uint32_t n = 0;
    void add(uint32_t v){
      if(v < min) min = v;
      sum += v;
      n++;
    }
  };
  enum { ONE256, ONE2048, FADE256, FADE2048, NEWINC256, NAIVE256, PARTS };
  const char* names[PARTS] = {"one256", "one2048", "fade256", "fade2048", "newinc256", "naive256"};
  static constexpr int LINES = PARTS + 2;
  FloatArray saw256, saw2048;
  AntialiasedWavetable* tab256;
  AntialiasedWavetable* tab2048;
  AntialiasedWavetableOscillator* osc[PARTS - 1];
  WavetableOscillator* naive;
  FloatArray out, fm;
  Stat stat[PARTS], last[PARTS];
  int blocks = 0, blocksPerSecond = 1, line = -1;

  static FloatArray saw(size_t n){
    FloatArray t = FloatArray::create(n);
    for(size_t i = 0; i < n; ++i)
      t[i] = 2.0f * i / n - 1;
    return t;
  }

  void show(int k){
    Text t;
    t.add(msg_itoa(k + 1, 10)); t.add("/"); t.add(msg_itoa(LINES, 10)); t.add(" ");
    if(k < PARTS){
      t.add(names[k]); t.add(" ");
      if(last[k].n == 0){
        t.add("-");
      }else{
        t.add(msg_itoa((int)(last[k].sum / last[k].n), 10)); t.add(" ");
        t.add(msg_itoa((int)last[k].min, 10));
      }
    }else if(k == PARTS){
      t.add("tab256 "); t.add(msg_itoa((int)(uintptr_t)AwoBench::playedTable(tab256, 110, getSampleRate()), 16));
      t.add(" tab2048 "); t.add(msg_itoa((int)(uintptr_t)AwoBench::playedTable(tab2048, 110, getSampleRate()), 16));
    }else{
      t.add("bs "); t.add(msg_itoa(getBlockSize(), 10));
    }
    debugMessage(t.buf);
  }

public:
  AwoPartsPatch(){
    float sr = getSampleRate();
    saw256 = saw(256);
    tab256 = AntialiasedWavetable::create(saw256);
    saw2048 = saw(2048);
    tab2048 = AntialiasedWavetable::create(saw2048);
    const AntialiasedWavetable* set[PARTS - 1] = {tab256, tab2048, tab256, tab2048, tab256};
    const float hz[PARTS - 1] = {110, 110, 160, 160, 110};
    for(int k = 0; k < PARTS - 1; ++k){
      osc[k] = AntialiasedWavetableOscillator::create(sr, set[k]);
      osc[k]->setFrequency(hz[k]);
    }
    naive = new WavetableOscillator(sr, saw256);
    naive->setFrequency(110);
    out = FloatArray::create(getBlockSize());
    fm = FloatArray::create(getBlockSize());
    for(size_t i = 0; i < fm.getSize(); ++i) // a few cents either way
      fm[i] = (i & 1 ? 1e-6f : -1e-6f) * (1 + i);
    blocksPerSecond = (int)(sr / getBlockSize());
    if(blocksPerSecond < 1)
      blocksPerSecond = 1;
  }
  ~AwoPartsPatch(){
    for(int k = 0; k < PARTS - 1; ++k)
      AntialiasedWavetableOscillator::destroy(osc[k]);
    delete naive;
    AntialiasedWavetable::destroy(tab256);
    AntialiasedWavetable::destroy(tab2048);
    FloatArray::destroy(saw256);
    FloatArray::destroy(saw2048);
    FloatArray::destroy(out);
    FloatArray::destroy(fm);
  }
  void processAudio(AudioBuffer& audio){
    FloatArray left = audio.getSamples(LEFT_CHANNEL);
    left.clear();
    for(int k = 0; k < PARTS; ++k){
      uint32_t t0 = (uint32_t)getElapsedCycles();
      if(k == NAIVE256)
        naive->generate(out);
      else if(k == NEWINC256)
        osc[k]->generate(out, fm);
      else
        osc[k]->generate(out);
      stat[k].add((uint32_t)getElapsedCycles() - t0);
      left.add(out);
    }
    left.multiply(1.0f / PARTS);
    audio.getSamples(RIGHT_CHANNEL).copyFrom(left);
    if(++blocks >= blocksPerSecond){
      blocks = 0;
      for(int k = 0; k < PARTS; ++k){
        last[k] = stat[k];
        stat[k] = Stat();
      }
      line = (line + 1) % LINES;
      show(line);
    }
  }
};

#endif // __AwoPartsPatch_hpp__
