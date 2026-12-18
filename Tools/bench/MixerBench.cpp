/*
 * Host micro-benchmark: Mixer<N> of every type and TVMatrix<N> (Hadamard,
 * Householder and dense bases), N = 2 to 16. Prints ns per sample, one sample being a
 * frame of N channels, for two uses:
 *   frame  process(in, out) per frame, its output fed back as the next input
 *          (an FDN whose delays are shorter than a block)
 *   block  process(inputs, outputs, 32) on N channel buffers
 * Relative figures for one machine only: device CPU comes from HIL.
 *
 * Build and run from the OwlProgram directory, with the device build's
 * optimisation (Platforms/arm.mk):
 *
 *   g++ -std=gnu++17 -O3 -ffast-math -fsingle-precision-constant -ILibSource -ISource \
 *     -ILibraries/CMSIS/DSP/Include -include stddef.h Tools/bench/MixerBench.cpp \
 *     -o /tmp/MixerBench && /tmp/MixerBench
 */
#include <stdio.h>
#include <chrono>
#include "Mixer.h"

static const int BLOCK = 32;
static const long SAMPLES = 1L << 22;

static volatile float sink;

template<class F>
static double nsPerSample(F f){
  double best = 1e30;
  for(int rep = 0; rep < 5; ++rep){
    auto start = std::chrono::steady_clock::now();
    for(long i = 0; i < SAMPLES; i += BLOCK)
      f();
    std::chrono::duration<double, std::nano> dt = std::chrono::steady_clock::now() - start;
    best = dt.count() / SAMPLES < best ? dt.count() / SAMPLES : best;
  }
  return best;
}

template<size_t N, class M>
static void row(const char* name, M& m){
  float frame[N];
  float buf[N][BLOCK];
  float* ch[N];
  for(size_t i = 0; i < N; ++i){
    frame[i] = 1.0f / (i + 1);
    for(int n = 0; n < BLOCK; ++n)
      buf[i][n] = (float)((i * 31 + n * 7) % 13) / 13.0f - 0.5f;
    ch[i] = buf[i];
  }
  double perFrame = nsPerSample([&]{
    for(int n = 0; n < BLOCK; ++n)
      m.process(frame, frame);
    sink = frame[0];
  });
  double perBlock = nsPerSample([&]{
    m.process(ch, ch, BLOCK);
    sink = buf[0][0];
  });
  printf("%-24s %3d %10.3f %10.3f\n", name, (int)N, perFrame, perBlock);
}

template<size_t N>
static void rows(){
  static const struct { MixerType type; const char* name; } TYPES[] = {
    {MIXER_IDENTITY, "Mixer identity"},
    {MIXER_HADAMARD, "Mixer hadamard"},
    {MIXER_HOUSEHOLDER, "Mixer householder"},
    {MIXER_CIRCULANT, "Mixer circulant"},
  };
  for(auto& t : TYPES){
    Mixer<N> m(t.type);
    row<N>(t.name, m);
  }
  // any values cost the same: the circulant's, as a dense matrix
  float dense[N * N];
  Mixer<N> circ(MIXER_CIRCULANT);
  for(size_t i = 0; i < N; ++i)
    for(size_t j = 0; j < N; ++j)
      dense[i * N + j] = circ.getCirculantRow()[(j + N - i) % N];
  Mixer<N> d;
  d.setDenseMatrix(dense);
  row<N>("Mixer dense", d);
  TVMatrix<N> tvh(48000, MIXER_HADAMARD);
  tvh.setRate(2);
  tvh.setDepth(1);
  row<N>("TVMatrix hadamard", tvh);
  TVMatrix<N> tvo(48000, MIXER_HOUSEHOLDER);
  tvo.setRate(2);
  tvo.setDepth(1);
  row<N>("TVMatrix householder", tvo);
  TVMatrix<N> tvd(48000, MIXER_HADAMARD);
  tvd.getBase().setDenseMatrix(dense);
  tvd.setRate(2);
  tvd.setDepth(1);
  row<N>("TVMatrix dense", tvd);
}

int main(){
  printf("%-24s %3s %10s %10s\n", "mixer", "N", "frame ns", "block ns");
  rows<2>();
  rows<4>();
  rows<8>();
  rows<16>();
  return 0;
}
