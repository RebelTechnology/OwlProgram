/*
 * Host micro-benchmark: FDN<N> at N = 4, 8, 16 with each attenuation design
 * (two-stage, shelf, one-pole), mono and stereo out, block size 32, and the
 * lossless, TVMatrix, static circulant and dense-matrix (N^2 MAC)
 * variants of the two-stage (and lossless dense), the TVMatrix with its
 * band split at 400 Hz (setCrossover; also lossless, and on a circulant,
 * which takes a second Hadamard and the static matrix), and the two-stage while
 * its delays crossfade without a break (setDelays() at every fade's end;
 * the filter redesigns are in it) and fading with the design kept
 * (setDelays(d, false)), every line or half of them moving;
 * ModulatedFDN's reads (0.3 ms at 2.5 Hz, Hermite and Lagrange-3,
 * lossless, and the shelf), and at depth 0; held through
 * processHeld() (hold gains mid-fade, and the shelf), at a decay scale
 * of 0.7 (setDecayScale), and with velvet feedback matrix stages
 * (setVelvetMatrix; K = 1 and 2 at the default density, and lossless at
 * K = 2). Prints ns and timestamp counter cycles
 * (x86 only; the TSC runs at the nominal clock, not the boosted one) per
 * output sample, the cost of one setT60(), of one setDecayScale(), of a ModulatedFDN's depth move
 * (with and without the redesign for the interpolation loss), and of picking the default
 * delays at other sample rates (getDefaultDelays(sr)), and the worst block
 * (setters and process(), ns) while a T60, the delays or a ModulatedFDN's
 * depth move, or a modulated FDN's long T60s move (the interpolation loss
 * made up takes the 16 kHz octave to 0 dB, and each two-stage design then
 * goes through its limit refits), with the redesign staged (the default),
 * staged with its two-stage designs sliced (setSlicedDesign(true)), also
 * with the corrector's T60s in slices of 2 bands (setCorrectorSlice(2);
 * and for the shelf at N = 8 and 16), and in
 * one call (setStagedUpdate(false)), against a plain block's (nothing
 * moving; its mean is the plain block's cost); then GroupedFDN at
 * G = 2 and 4, its groups coupled (the coupling's cost is in the gap to the
 * FDN<N> rows; its lossless rows are mixing and coupling only); last,
 * VelvetMatrix<M>::process() alone at M = 4, 8, 16 and K = 1-3, per
 * frame of M channels. Relative
 * figures for one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with Platforms/host.mk's Release flags:
 *
 *   g++ -std=gnu++17 -Os -ffast-math -include stddef.h -ILibSource -ISource \
 *     Tools/bench/FDNBench.cpp -o /tmp/FDNBench && /tmp/FDNBench
 */
#include <stdio.h>
#include <stdlib.h>
#include <chrono>
#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#define HAVE_TSC 1
#endif
#include "FDN.h"

extern "C" void assert_failed(const char* msg, const char* location, int line){
  printf("assert failed: %s %s %d\n", msg, location, line);
  exit(1);
}

static const float SR = 48000;
static const size_t BLOCK = 32;
static const long SAMPLES = 48000L * 20;
static volatile float sink;

struct Cost {
  double ns, cycles;
};

template<class F>
static Cost best(long count, F f){
  Cost c = {1e30, 1e30};
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
#ifdef HAVE_TSC
    unsigned long long t0 = __rdtsc();
#endif
    f();
#ifdef HAVE_TSC
    double cy = (double)(__rdtsc() - t0) / count;
#else
    double cy = 0;
#endif
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    if(dt.count() / count < c.ns){
      c.ns = dt.count() / count;
      c.cycles = cy;
    }
  }
  return c;
}

static const float T60[T60Filter::BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
static const float T60B[T60Filter::BANDS] = {2.0f, 1.9f, 1.8f, 1.7f, 1.5f, 1.2f, 1.0f, 0.8f, 0.6f, 0.4f};
// T60 and T60B times 12: at 0.3 ms of modulation the 16 kHz loss made up exceeds the band's per-pass loss
static const float T60L[T60Filter::BANDS] = {36.0f, 33.6f, 31.2f, 30.0f, 26.4f, 21.6f, 16.8f, 12.0f, 8.4f, 6.0f};
static const float T60LB[T60Filter::BANDS] = {24.0f, 22.8f, 21.6f, 20.4f, 18.0f, 14.4f, 12.0f, 9.6f, 7.2f, 4.8f};

static void print(const char* name, int n, Cost c){
  printf("%-28s %3d %10.2f %10.1f\n", name, n, c.ns, c.cycles);
}

// mode: 0 mono, 1 stereo, 2 lossless, 3 TVMatrix, 4 fading, 5 dense matrix,
// 6 lossless dense, 7 circulant (static Mixer), 11 fading, the design
// kept; with MOD, a ModulatedFDN: 8 modulated (Hermite), 9 modulated
// (Lagrange-3), 10 lossless modulated, 12 depth 0; 13 held (processHeld,
// hold gains 0.5), 14 decay scale 0.7, 15 velvet K = 1, 16 velvet K = 2,
// 17 lossless velvet K = 2, 18 fading with half the lines moving (the
// longer half; the design kept), 19 TVMatrix split at 400 Hz, 20 lossless
// split, 21 split on a circulant; grouped (G > 1)
// FDNs have their groups coupled, at T60 and T60B
template<size_t N, class A, size_t G = 1, bool MOD = false>
static Cost run(int mode){
  typedef FDN<N, A, G, MOD> F;
  F* f = F::create(SR, T60, 4096);
  if(G > 1){
    f->setGroupT60(1, T60B);
    f->setCoupling(0.1f);
  }
  int sizes[2][N];
  for(size_t i = 0; i < N; ++i){
    sizes[0][i] = FDN<N, A, G>::getDefaultDelays()[i];
    sizes[1][i] = mode == 18 && i < N / 2 ? sizes[0][i] : sizes[0][i] * 5 / 4;
  }
  int size = 0;
  if(mode == 2 || mode == 6)
    f->setLossless(true);
  if(mode == 5 || mode == 6){
    // any values cost the same: the default circulant, as a dense matrix
    constexpr size_t M = FDN<N, A, G>::GROUP_SIZE;
    Mixer<M> c(MIXER_CIRCULANT);
    float m[M * M];
    for(size_t i = 0; i < M; ++i)
      for(size_t j = 0; j < M; ++j)
        m[i * M + j] = c.getCirculantRow()[(j + M - i) % M];
    f->setMatrix(m);
  }
  if(mode == 7 || mode == 21)
    f->setMatrix(MIXER_CIRCULANT);
  if constexpr(MOD){
    if(mode != 12)
      f->setModulation(0.0003f * SR, 2.5f);
    if(mode == 9)
      f->setModulationInterpolation(LAGRANGE3_INTERPOLATION);
  }
  if(mode == 10)
    f->setLossless(true);
  if(mode == 3 || (mode >= 19 && mode <= 21)){
    f->setTimeVarying(true);
    f->getTVMatrix().setRate(1.0f);
    f->getTVMatrix().setDepth(0.5f);
  }
  if(mode >= 19 && mode <= 21)
    f->setCrossover(400);
  if(mode == 20)
    f->setLossless(true);
  if(mode == 14)
    f->setDecayScale(0.7f);
  if(mode == 15)
    f->setVelvetMatrix(1);
  if(mode == 16 || mode == 17)
    f->setVelvetMatrix(2);
  if(mode == 17)
    f->setLossless(true);
  static float in[BLOCK], left[BLOCK], right[BLOCK], hold[BLOCK];
  for(size_t i = 0; i < BLOCK; ++i){
    in[i] = (float)((i * 7919) % 113) / 113.0f - 0.5f;
    hold[i] = 0.5f;
  }
  Cost c = best(SAMPLES, [&]{
    for(long i = 0; i < SAMPLES; i += BLOCK){
      if(mode == 4 && !f->isFading())
        f->setDelays(sizes[size ^= 1]);
      if((mode == 11 || mode == 18) && !f->isFading())
        f->setDelays(sizes[size ^= 1], false);
      if(mode == 1)
        f->process(in, left, right, BLOCK);
      else if(mode == 13)
        f->processHeld(in, left, hold, BLOCK);
      else
        f->process(in, left, BLOCK);
      sink = left[0];
    }
  });
  F::destroy(f);
  return c;
}

template<size_t N, class A>
static Cost design(){
  FDN<N, A>* f = FDN<N, A>::create(SR, T60);
  const long designs = 200;
  Cost c = best(designs, [&]{
    for(long i = 0; i < designs; ++i)
      f->setT60(i & 1 ? T60 : T60B);
  });
  FDN<N, A>::destroy(f);
  return c;
}

template<size_t N>
static Cost decayScale(){
  FDN<N>* f = FDN<N>::create(SR, T60);
  const long changes = 2000;
  Cost c = best(changes, [&]{
    for(long i = 0; i < changes; ++i)
      f->setDecayScale(i & 1 ? 0.7f : 0.5f);
  });
  FDN<N>::destroy(f);
  return c;
}

// a ModulatedFDN's depth moves: past LOSS_TOLERANCE (a redesign of the
// line filters for the interpolation loss), or not (the loss computed only)
template<size_t N>
static Cost depthMove(bool redesign){
  ModulatedFDN<N>* f = ModulatedFDN<N>::create(SR, T60);
  f->setModulation(14.4f, 2.5f);
  const long moves = 200;
  Cost c = best(moves, [&]{
    for(long i = 0; i < moves; ++i)
      f->setModulationDepth(i & 1 ? 14.4f : redesign ? 0.25f : 20.0f);
  });
  ModulatedFDN<N>::destroy(f);
  return c;
}

// the worst block while parameters move, setters and process() together,
// staged (the default) or one-shot: what: 0 a T60 knob, setT60() every 4th
// block; 1 delays set in every block (each fade's end starts the next,
// redesigning inside process()); 2 a ModulatedFDN's depth between 14.4
// and 0 every 400 blocks (the return to integer reads redesigns inside
// process()); 3 a ModulatedFDN at 0.3 ms, setT60() every 4th block
// between T60L and T60LB; -1 nothing moves (a plain block, for the
// ratios). Staged, its two-stage designs are sliced if sliced
// (setSlicedDesign), and the corrector's T60s taken slice bands per call
// (setCorrectorSlice). Every run makes the same calls in the same blocks, so each
// block's time is its best of 5 runs (a preempted block is slow in one
// run only); ns of the worst block, and the mean
template<size_t N, class A, bool MOD>
static void worstBlock(const char* name, int what, bool staged, bool sliced = false,
                       size_t slice = T60Filter::BANDS){
  typedef FDN<N, A, 1, MOD> F;
  static float in[BLOCK], left[BLOCK];
  for(size_t i = 0; i < BLOCK; ++i)
    in[i] = (float)((i * 7919) % 113) / 113.0f - 0.5f;
  const long blocks = 48000L * 4 / BLOCK;
  static double t[48000L * 4 / BLOCK];
  for(long b = 0; b < blocks; ++b)
    t[b] = 1e30;
  for(int rep = 0; rep < 5; ++rep){
    F* f = F::create(SR, what == 3 ? T60L : T60, 4096);
    f->setStagedUpdate(staged);
    f->setSlicedDesign(sliced);
    f->setCorrectorSlice(slice);
    int sizes[2][N];
    for(size_t i = 0; i < N; ++i){
      sizes[0][i] = F::getDefaultDelays()[i];
      sizes[1][i] = sizes[0][i] * 5 / 4;
    }
    if constexpr(MOD)
      f->setModulation(14.4f, 2.5f);
    // running: before the first process() every redesign is at once
    f->process(in, left, BLOCK);
    for(long b = 0; b < blocks; ++b){
      auto start = std::chrono::steady_clock::now();
      if(what == 0 && b % 4 == 0)
        f->setT60(b & 4 ? T60 : T60B);
      if(what == 3 && b % 4 == 0)
        f->setT60(b & 4 ? T60L : T60LB);
      if(what == 1)
        f->setDelays(sizes[b & 1]);
      if constexpr(MOD)
        if(what == 2 && b % 400 == 0)
          f->setModulationDepth(b % 800 ? 0.0f : 14.4f);
      f->process(in, left, BLOCK);
      std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
      sink = left[0];
      t[b] = min(t[b], dt.count());
    }
    F::destroy(f);
  }
  double worst = 0, mean = 0;
  for(long b = 0; b < blocks; ++b){
    worst = max(worst, t[b]);
    mean += t[b] / blocks;
  }
  printf("%-28s %3d %10.0f %10.0f\n", name, (int)N, worst, mean);
}

template<size_t N>
static void worstBlocks(){
  worstBlock<N, TwoStageT60Filter, false>("plain block", -1, true);
  worstBlock<N, TwoStageT60Filter, true>("plain block mod.", -1, true);
  worstBlock<N, TwoStageT60Filter, false>("setT60, one-shot", 0, false);
  worstBlock<N, TwoStageT60Filter, false>("setT60, staged", 0, true);
  worstBlock<N, TwoStageT60Filter, false>("setT60, sliced", 0, true, true);
  worstBlock<N, TwoStageT60Filter, false>("setT60, sliced, corr. 2", 0, true, true, 2);
  worstBlock<N, TwoStageT60Filter, false>("fade ends, one-shot", 1, false);
  worstBlock<N, TwoStageT60Filter, false>("fade ends, staged", 1, true);
  worstBlock<N, TwoStageT60Filter, false>("fade ends, sliced", 1, true, true);
  worstBlock<N, TwoStageT60Filter, true>("depth moves, one-shot", 2, false);
  worstBlock<N, TwoStageT60Filter, true>("depth moves, staged", 2, true);
  worstBlock<N, TwoStageT60Filter, true>("depth moves, sliced", 2, true, true);
  worstBlock<N, TwoStageT60Filter, true>("long T60s mod., one-shot", 3, false);
  worstBlock<N, TwoStageT60Filter, true>("long T60s mod., staged", 3, true);
  worstBlock<N, TwoStageT60Filter, true>("long T60s mod., sliced", 3, true, true);
}

template<size_t N>
static Cost pick(float sr){
  int d[N];
  const long picks = 5;
  return best(picks, [&]{
    for(long i = 0; i < picks; ++i)
      FDN<N>::getDefaultDelays(sr, d);
    sink = (float)d[0];
  });
}

// VelvetMatrix<M>::process() alone on M channel buffers, K stages at the
// default density: the stages' share of the velvet rows above
template<size_t M>
static Cost velvet(size_t stages){
  VelvetMatrix<M>* v = VelvetMatrix<M>::create(stages);
  static float buf[16][BLOCK];
  float* x[M];
  for(size_t c = 0; c < M; ++c){
    x[c] = buf[c];
    for(size_t i = 0; i < BLOCK; ++i)
      buf[c][i] = (float)(((i + c * 31) * 7919) % 113) / 113.0f - 0.5f;
  }
  Cost c = best(SAMPLES, [&]{
    for(long i = 0; i < SAMPLES; i += BLOCK){
      // the Hadamard keeps the level, so the buffers circulate unchanged in scale
      v->process(x, BLOCK);
      sink = buf[0][0];
    }
  });
  VelvetMatrix<M>::destroy(v);
  return c;
}

template<size_t N>
static void rows(){
  print("two-stage, mono", N, run<N, TwoStageT60Filter>(0));
  print("two-stage, stereo", N, run<N, TwoStageT60Filter>(1));
  print("two-stage, TVMatrix", N, run<N, TwoStageT60Filter>(3));
  print("two-stage, TVMatrix split", N, run<N, TwoStageT60Filter>(19));
  print("lossless split", N, run<N, TwoStageT60Filter>(20));
  print("two-stage, circulant split", N, run<N, TwoStageT60Filter>(21));
  print("lossless", N, run<N, TwoStageT60Filter>(2));
  print("two-stage, circulant", N, run<N, TwoStageT60Filter>(7));
  print("two-stage, dense", N, run<N, TwoStageT60Filter>(5));
  print("lossless dense", N, run<N, TwoStageT60Filter>(6));
  print("two-stage, fading", N, run<N, TwoStageT60Filter>(4));
  print("two-stage, fading, kept", N, run<N, TwoStageT60Filter>(11));
  print("two-stage, fading half, kept", N, run<N, TwoStageT60Filter>(18));
  print("two-stage, ModulatedFDN, 0", N, run<N, TwoStageT60Filter, 1, true>(12));
  print("two-stage, modulated", N, run<N, TwoStageT60Filter, 1, true>(8));
  print("two-stage, modulated L3", N, run<N, TwoStageT60Filter, 1, true>(9));
  print("lossless modulated", N, run<N, TwoStageT60Filter, 1, true>(10));
  print("two-stage, held", N, run<N, TwoStageT60Filter>(13));
  print("two-stage, decay scale", N, run<N, TwoStageT60Filter>(14));
  print("two-stage, velvet K 1", N, run<N, TwoStageT60Filter>(15));
  print("two-stage, velvet K 2", N, run<N, TwoStageT60Filter>(16));
  print("lossless velvet K 2", N, run<N, TwoStageT60Filter>(17));
  print("shelf, mono", N, run<N, ShelfT60Filter>(0));
  print("shelf, modulated", N, run<N, ShelfT60Filter, 1, true>(8));
  print("shelf, held", N, run<N, ShelfT60Filter>(13));
  print("one-pole, mono", N, run<N, OnePoleT60Filter>(0));
}

int main(){
  printf("%-28s %3s %10s %10s\n", "FDN (block 32)", "N", "ns/sample", "TSC cyc");
  rows<4>();
  rows<8>();
  rows<16>();
  printf("%-28s %3s %10s %10s\n", "GroupedFDN (block 32)", "N", "ns/sample", "TSC cyc");
  print("G 2, two-stage, mono", 8, run<8, TwoStageT60Filter, 2>(0));
  print("G 2, two-stage, stereo", 8, run<8, TwoStageT60Filter, 2>(1));
  print("G 2, lossless", 8, run<8, TwoStageT60Filter, 2>(2));
  print("G 2, shelf, mono", 8, run<8, ShelfT60Filter, 2>(0));
  print("G 2, two-stage, mono", 16, run<16, TwoStageT60Filter, 2>(0));
  print("G 4, two-stage, mono", 16, run<16, TwoStageT60Filter, 4>(0));
  print("G 4, lossless", 16, run<16, TwoStageT60Filter, 4>(2));
  printf("%-28s %3s %10s %10s\n", "setT60", "N", "ns/design", "TSC cyc");
  print("two-stage", 4, design<4, TwoStageT60Filter>());
  print("two-stage", 8, design<8, TwoStageT60Filter>());
  print("two-stage", 16, design<16, TwoStageT60Filter>());
  print("shelf", 16, design<16, ShelfT60Filter>());
  printf("%-28s %3s %10s %10s\n", "setDecayScale", "N", "ns/call", "TSC cyc");
  print("two-stage", 8, decayScale<8>());
  print("two-stage", 16, decayScale<16>());
  printf("%-28s %3s %10s %10s\n", "setModulationDepth", "N", "ns/move", "TSC cyc");
  print("two-stage, redesign", 4, depthMove<4>(true));
  print("two-stage, redesign", 16, depthMove<16>(true));
  print("two-stage, loss only", 16, depthMove<16>(false));
  printf("%-28s %3s %10s %10s\n", "worst block (32, two-stage)", "N", "ns worst", "ns mean");
  worstBlocks<4>();
  worstBlocks<8>();
  worstBlocks<16>();
  worstBlock<16, ShelfT60Filter, false>("shelf, setT60, one-shot", 0, false);
  worstBlock<16, ShelfT60Filter, false>("shelf, setT60, staged", 0, true);
  worstBlock<16, ShelfT60Filter, false>("shelf, setT60, corr. 2", 0, true, false, 2);
  worstBlock<8, ShelfT60Filter, false>("shelf, plain block", -1, true);
  worstBlock<8, ShelfT60Filter, false>("shelf, setT60, staged", 0, true);
  worstBlock<8, ShelfT60Filter, false>("shelf, setT60, corr. 2", 0, true, false, 2);
  printf("%-28s %3s %10s %10s\n", "getDefaultDelays(sr)", "N", "ns/pick", "TSC cyc");
  const float rates[] = {32000, 44100, 96000};
  for(float sr : rates){
    char name[32];
    snprintf(name, sizeof(name), "%.0f Hz", sr);
    print(name, 4, pick<4>(sr));
    print(name, 8, pick<8>(sr));
    print(name, 16, pick<16>(sr));
  }
  printf("%-28s %3s %10s %10s\n", "VelvetMatrix (block 32)", "M", "ns/frame", "TSC cyc");
  print("K 1", 4, velvet<4>(1));
  print("K 2", 4, velvet<4>(2));
  print("K 1", 8, velvet<8>(1));
  print("K 2", 8, velvet<8>(2));
  print("K 3", 8, velvet<8>(3));
  print("K 2", 16, velvet<16>(2));
  return 0;
}
