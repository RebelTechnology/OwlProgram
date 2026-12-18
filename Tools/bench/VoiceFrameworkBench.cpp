/*
 * Host micro-benchmark: VoiceFramework and VoiceMacros (VoiceFramework.h),
 * the voice layer's own work at block size 32, with voices that only write
 * their block (so the figure leaves out the voices' DSP): 8 held voices,
 * with and without a pitch bend, pressure and CC74 on every voice's channel
 * every block; 8 voices idle; and a VoiceMacros of 4 macros over 16
 * parameters. Prints ns and TSC cycles per sample, for relative comparison
 * on one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -ILibraries/CMSIS/DSP/Include -include stddef.h Tools/bench/VoiceFrameworkBench.cpp \
 *     LibSource/FloatArray.cpp LibSource/SimpleValue.cpp \
 *     -o /tmp/VoiceFrameworkBench && /tmp/VoiceFrameworkBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#include "VoiceFramework.h"

// FloatArray::noise() links to the device's PRNG; nothing here calls it
extern "C" float randf(){ return 0.5f; }

void assert_failed(const char* msg, const char* location, int line){
  fprintf(stderr, "%s: %s line %d\n", msg, location, line);
  abort();
}
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
static unsigned long long ticks(){ return __rdtsc(); }
#else
static unsigned long long ticks(){ return 0; }
#endif

static const float SR = 48000;
static const int BLOCK = 32;
static const int VOICES = 8;
static const long SAMPLES = 48000L * 200;

static volatile float sink;

struct Cost { double ns, cycles; };

template<class F>
static Cost perSample(F f){
  Cost best = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    unsigned long long t0 = ticks();
    for(long i = 0; i < SAMPLES; i += BLOCK)
      f(i);
    unsigned long long t1 = ticks();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    if(dt.count() / SAMPLES < best.ns)
      best = {dt.count() / SAMPLES, (double)(t1 - t0) / SAMPLES};
  }
  return best;
}

class BenchVoice {
public:
  float frequency = 0, gain = 0, pressure = 0, modulation = 0;
  void setFrequency(float f){ frequency = f; }
  void setGain(float g){ gain = g; }
  void setPressure(float p){ pressure = p; }
  void setModulation(float m){ modulation = m; }
  void gate(bool){}
  void trigger(){}
  void reset(){}
  void generate(FloatArray out){ out.setAll(frequency * 1e-6f); }
};

typedef VoiceFramework<BenchVoice, VOICES> Framework;

static Framework* held(BenchVoice* voices){
  Framework* vf = Framework::create(SR, BLOCK);
  for(int i = 0; i < VOICES; ++i)
    vf->setVoice(i, &voices[i]);
  vf->process(MidiMessage::cc(0, MIDI_CC_RPN_MSB, 0));
  vf->process(MidiMessage::cc(0, MIDI_CC_RPN_LSB, MIDI_RPN_MPE_CONFIGURATION));
  vf->process(MidiMessage::cc(0, MIDI_CC_DATAENTRY_MSB, 15));
  for(int i = 0; i < VOICES; ++i)
    vf->process(MidiMessage::note(1 + i, 48 + 3 * i, 100));
  return vf;
}

int main(){
  FloatArray out = FloatArray::create(BLOCK);
  BenchVoice v1[VOICES], v2[VOICES], v3[VOICES];
  Framework* still = held(v1);
  Framework* expressive = held(v2);
  Framework* idle = Framework::create(SR, BLOCK);
  for(int i = 0; i < VOICES; ++i)
    idle->setVoice(i, &v3[i]);
  const int M = 4, N = 16;
  ParamResponse* params[N];
  VoiceMacros<M, N>* macros = VoiceMacros<M, N>::create(SR);
  for(int i = 0; i < N; ++i){
    params[i] = ParamResponse::create(PARAM_GLIDE, 0, 1, 0.5f, SR);
    macros->add(params[i]);
    macros->setSnapshot(1, i, i / (float)N);
    for(int m = 0; m < M; ++m)
      macros->setDepth(m, i, (m + 1) * 0.05f);
  }

  struct { const char* name; Cost c; } rows[] = {
    {"8 voices held, no expression", perSample([&](long){
      still->generate(out); sink = out[0]; })},
    {"8 voices held, bend+pressure+CC74 each/block", perSample([&](long i){
      int16_t bend = (int16_t)((i >> 5) % 4096);
      for(int k = 0; k < VOICES; ++k){
        expressive->process(MidiMessage::pb(1 + k, bend));
        expressive->process(MidiMessage::cp(1 + k, (i >> 7) & 0x7f));
        expressive->process(MidiMessage::cc(1 + k, MIDI_CC_FREQ_CUTOFF, (i >> 6) & 0x7f));
      }
      expressive->generate(out); sink = out[0]; })},
    {"8 voices idle", perSample([&](long){
      idle->generate(out); sink = out[0]; })},
    {"macros 4 x 16, morph and macro moving", perSample([&](long i){
      float x = (i % 48000) / 48000.0f;
      macros->setMorph(x);
      macros->setMacroControl(0, 1 - x);
      macros->update(BLOCK);
      float s = 0;
      for(int k = 0; k < N; ++k) s += params[k]->next(BLOCK);
      sink = s; })},
  };
  printf("block %d\n%-48s %10s %14s\n", BLOCK, "per block", "ns/sample", "cycles/sample");
  for(auto& r : rows)
    printf("%-48s %10.3f %14.2f\n", r.name, r.c.ns, r.c.cycles);

  Framework::destroy(still);
  Framework::destroy(expressive);
  Framework::destroy(idle);
  VoiceMacros<M, N>::destroy(macros);
  for(int i = 0; i < N; ++i)
    ParamResponse::destroy(params[i]);
  FloatArray::destroy(out);
  return 0;
}
