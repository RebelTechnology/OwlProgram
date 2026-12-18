/*
 * Host micro-benchmark: ChordMemory (ChordMemory.h), the MIDI work alone,
 * into a target that only counts what it gets (so the voices' and the voice
 * layer's cost is left out): per message, a 4-note chord's note-on and
 * note-off with 4 and with 16 notes held, and an MPE note's bend, pressure
 * and CC74 copied to its 4 chord notes; and per sample at block size 32,
 * an MPE player bending, pressing and sliding 2 held 4-note chords every
 * block. Prints ns and TSC cycles, for relative comparison on one machine
 * only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -include stddef.h Tools/bench/ChordMemoryBench.cpp \
 *     -o /tmp/ChordMemoryBench && /tmp/ChordMemoryBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#include "ChordMemory.h"

#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
static unsigned long long ticks(){ return __rdtsc(); }
#else
static unsigned long long ticks(){ return 0; }
#endif

struct Counter {
  uint32_t sum = 0;
  void process(MidiMessage msg){ sum += msg.packed; }
};

static volatile uint32_t sink;
static const int BLOCK = 32;

struct Cost { double ns, cycles; };

// best of 5 runs of n calls of f, per unit (each call does `units` units)
template<class F>
static Cost per(long n, double units, F f){
  Cost best = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    unsigned long long t0 = ticks();
    for(long i = 0; i < n; ++i)
      f(i);
    unsigned long long t1 = ticks();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    double ns = dt.count() / (n * units);
    if(ns < best.ns)
      best = {ns, (t1 - t0) / (n * units)};
  }
  return best;
}

int main(){
  const int8_t chord[] = {0, 3, 7, 10};
  Counter c1, c2, c3, c4;
  ChordMemory<Counter> few(&c1), many(&c2), mpe(&c3), load(&c4);
  ChordMemory<Counter>* all[] = {&few, &many, &mpe, &load};
  for(ChordMemory<Counter>* cm : all)
    cm->setChord(chord, 4);
  mpe.setMpe(true);
  load.setMpe(true);
  // 15 notes held besides the one played
  for(int i = 0; i < 15; ++i)
    many.process(MidiMessage::note(0, 20 + 5 * i, 100));
  mpe.process(MidiMessage::note(1, 60, 100));
  load.process(MidiMessage::note(1, 48, 100));
  load.process(MidiMessage::note(2, 55, 100));

  const long N = 2000000;
  struct { const char* name; const char* unit; Cost c; } rows[] = {
    {"4-note chord on+off, 1 held", "message", per(N, 2, [&](long i){
      uint8_t n = 40 + (i & 31);
      few.process(MidiMessage::note(0, n, 100));
      few.process(MidiMessage::note(0, n, 0)); })},
    {"4-note chord on+off, 16 held", "message", per(N, 2, [&](long i){
      uint8_t n = 100 + (i & 15);
      many.process(MidiMessage::note(0, n, 100));
      many.process(MidiMessage::note(0, n, 0)); })},
    {"MPE bend+pressure+CC74 to 4 notes", "message", per(N, 3, [&](long i){
      mpe.process(MidiMessage::pb(1, (int16_t)(i & 4095)));
      mpe.process(MidiMessage::cp(1, i & 127));
      mpe.process(MidiMessage::cc(1, MIDI_CC_FREQ_CUTOFF, (i >> 1) & 127)); })},
    {"MPE 2 chords, expression every block", "sample", per(N, BLOCK, [&](long i){
      for(uint8_t ch = 1; ch <= 2; ++ch){
        load.process(MidiMessage::pb(ch, (int16_t)(i & 4095)));
        load.process(MidiMessage::cp(ch, i & 127));
        load.process(MidiMessage::cc(ch, MIDI_CC_FREQ_CUTOFF, (i >> 1) & 127));
      } })},
  };
  printf("%-40s %8s %10s %10s\n", "", "per", "ns", "cycles");
  for(auto& r : rows)
    printf("%-40s %8s %10.3f %10.2f\n", r.name, r.unit, r.c.ns, r.c.cycles);
  sink = c1.sum + c2.sum + c3.sum + c4.sum;
  return 0;
}
