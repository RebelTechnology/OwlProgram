#include "TestPatch.hpp"
#include "Mixer.h"
#include "RandomLFO.h"

/*
 * Unit test for Mixer<N> and TVMatrix<N> (Mixer.h): every type at every N is
 * orthogonal and keeps the energy of a frame to float precision, has its
 * documented structure, and maps blocks as it maps frames; a dense matrix
 * maps as loaded (the identity until one is) and, as a TVMatrix base, stays
 * orthogonal; TVMatrix is orthogonal at every sample, equals its base at
 * depth 0, and rotates at the rates and depth it is set to. The AudioBuffer
 * forms give the channel-pointer forms' output bit for bit.
 */
class MixerTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  static constexpr MixerType TYPES[] = {MIXER_IDENTITY, MIXER_HADAMARD, MIXER_HOUSEHOLDER, MIXER_CIRCULANT};

  // m = the matrix of f (row-major N x N), from its action on the unit vectors
  template<size_t N, class F>
  static void matrixOf(F f, float* m){
    float e[N], y[N];
    for(size_t j = 0; j < N; ++j){
      for(size_t i = 0; i < N; ++i)
        e[i] = i == j ? 1.0f : 0.0f;
      f(e, y);
      for(size_t i = 0; i < N; ++i)
        m[i * N + j] = y[i];
    }
  }
  // max |M^T M - I|, in double
  template<size_t N>
  static double orthogonalityError(const float* m){
    double err = 0;
    for(size_t a = 0; a < N; ++a){
      for(size_t b = 0; b < N; ++b){
        double dot = 0;
        for(size_t i = 0; i < N; ++i)
          dot += (double)m[i * N + a] * m[i * N + b];
        err = std::max(err, fabs(dot - (a == b ? 1.0 : 0.0)));
      }
    }
    return err;
  }
  // max over random frames of | |y|^2 / |x|^2 - 1 |, y = f(x) in place
  template<size_t N, class F>
  static double energyError(F f, uint32_t seed){
    RandomSource rng(seed);
    double err = 0;
    for(int t = 0; t < 1000; ++t){
      float x[N];
      double ex = 0, ey = 0;
      for(size_t i = 0; i < N; ++i){
        x[i] = rng.nextBipolar();
        ex += (double)x[i] * x[i];
      }
      f(x, x);
      for(size_t i = 0; i < N; ++i)
        ey += (double)x[i] * x[i];
      err = std::max(err, fabs(ey / ex - 1));
    }
    return err;
  }

  template<size_t N>
  void testMixer(){
    // float rounding: about log2(N) + 1 roundings of each output
    const double tol = 1e-6;
    float m[N * N];
    for(MixerType type : TYPES){
      Mixer<N>* mixer = Mixer<N>::create(type);
      CHECK(mixer->getType() == type);
      matrixOf<N>([&](const float* x, float* y){ mixer->process(x, y); }, m);
      CHECK(orthogonalityError<N>(m) < tol);
      CHECK(energyError<N>([&](const float* x, float* y){ mixer->process(x, y); }, 17 + N) < tol);
      switch(type){
      case MIXER_IDENTITY:
        for(size_t i = 0; i < N * N; ++i)
          CHECK_EQUAL(m[i], (i % (N + 1)) == 0 ? 1.0f : 0.0f);
        break;
      case MIXER_HADAMARD: {
        // Sylvester: H[i][j] = (-1)^popcount(i & j) / sqrt(N)
        float err = 0;
        for(size_t i = 0; i < N; ++i)
          for(size_t j = 0; j < N; ++j)
            err = max(err, fabsf(m[i * N + j] - (__builtin_popcount(i & j) & 1 ? -1.0f : 1.0f) / sqrtf(N)));
        CHECK(err < 1e-7f);
        break;
      }
      case MIXER_HOUSEHOLDER: {
        float err = 0;
        for(size_t i = 0; i < N; ++i)
          for(size_t j = 0; j < N; ++j)
            err = max(err, fabsf(m[i * N + j] - ((i == j ? 1.0f : 0.0f) - 2.0f / N)));
        CHECK(err < 1e-7f);
        break;
      }
      case MIXER_CIRCULANT: {
        const float* row = mixer->getCirculantRow();
        float err = 0, peak = 0;
        for(size_t i = 0; i < N; ++i){
          for(size_t j = 0; j < N; ++j){
            err = max(err, fabsf(m[i * N + j] - row[(j + N - i) % N]));
            peak = max(peak, fabsf(m[i * N + j]));
          }
        }
        CHECK(err == 0.0f);
        if(N >= 4){
          // the default phases spread every input nearly evenly
          CHECK(peak <= 1.25f / sqrtf(N));
        }
        break;
      }
      case MIXER_DENSE:
        // not in TYPES: testDense()
        break;
      }
      // static transforms match the instance
      if(type == MIXER_HADAMARD || type == MIXER_HOUSEHOLDER){
        RandomSource rng(N);
        float x[N], y[N];
        for(size_t i = 0; i < N; ++i)
          x[i] = y[i] = rng.nextBipolar();
        mixer->process(x, x);
        if(type == MIXER_HADAMARD)
          Mixer<N>::hadamard(y);
        else
          Mixer<N>::householder(y);
        bool same = true;
        for(size_t i = 0; i < N; ++i)
          same = same && x[i] == y[i];
        CHECK(same);
      }
      testBlock<N>(*mixer);
      Mixer<N>::destroy(mixer);
    }
    // any phases give an orthogonal circulant
    if(N >= 4){
      float phases[N / 2];
      RandomSource rng(99);
      for(size_t k = 0; k + 1 < N / 2; ++k)
        phases[k] = 3.2f * rng.nextBipolar();
      Mixer<N> mixer(MIXER_CIRCULANT);
      mixer.setCirculantPhases(phases);
      matrixOf<N>([&](const float* x, float* y){ mixer.process(x, y); }, m);
      CHECK(orthogonalityError<N>(m) < tol);
    }
  }

  // block process equals per-frame process, in place and not
  template<size_t N>
  void testBlock(const Mixer<N>& mixer){
    const size_t LEN = 37;
    float in[N][LEN], out[N][LEN], inplace[N][LEN];
    float* ins[N];
    float* outs[N];
    float* inplaces[N];
    RandomSource rng(5);
    for(size_t i = 0; i < N; ++i){
      for(size_t n = 0; n < LEN; ++n)
        in[i][n] = inplace[i][n] = rng.nextBipolar();
      ins[i] = in[i];
      outs[i] = out[i];
      inplaces[i] = inplace[i];
    }
    mixer.process(ins, outs, LEN);
    mixer.process(inplaces, inplaces, LEN);
    bool same = true;
    for(size_t n = 0; n < LEN; ++n){
      float x[N], y[N];
      for(size_t i = 0; i < N; ++i)
        x[i] = in[i][n];
      mixer.process(x, y);
      for(size_t i = 0; i < N; ++i)
        same = same && y[i] == out[i][n] && y[i] == inplace[i][n];
    }
    CHECK(same);
  }

  /*
   * process(AudioBuffer&, AudioBuffer&) gives the float* const* form's
   * output bit for bit, in place and not, over successive blocks; an output
   * wider and longer than the input keeps its extra channel and tail; a
   * buffer of fewer than N channels is not processed.
   */
  template<size_t N, class P, class Make>
  void testAudioBuffer(Make make){
    const size_t LEN = 48;
    const float MARK = 7.0f;
    P* ref = make();
    P* dut = make();
    P* inplace = make();
    float x[N][LEN], y[N][LEN];
    float* xs[N];
    float* ys[N];
    for(size_t i = 0; i < N; ++i){
      xs[i] = x[i];
      ys[i] = y[i];
    }
    AudioBuffer* in = AudioBuffer::create(N + 1, LEN);
    AudioBuffer* out = AudioBuffer::create(N + 1, LEN + 5);
    AudioBuffer* io = AudioBuffer::create(N, LEN);
    RandomSource rng(17);
    size_t differ = 0, touched = 0;
    for(int block = 0; block < 10; ++block){
      for(size_t i = 0; i < N + 1; ++i){
        for(size_t n = 0; n < LEN; ++n){
          float v = rng.nextBipolar();
          in->getSamples(i)[n] = v;
          if(i < N)
            x[i][n] = io->getSamples(i)[n] = v;
        }
        out->getSamples(i).setAll(MARK);
      }
      ref->process(xs, ys, LEN);
      dut->process(*in, *out);
      inplace->process(*io, *io);
      for(size_t i = 0; i < N; ++i)
        for(size_t n = 0; n < LEN; ++n)
          differ += (out->getSamples(i)[n] != y[i][n]) + (io->getSamples(i)[n] != y[i][n]);
      for(size_t i = 0; i < N + 1; ++i)
        for(size_t n = i < N ? LEN : 0; n < LEN + 5; ++n)
          touched += out->getSamples(i)[n] != MARK;
    }
    CHECK_EQUAL(differ, 0);
    CHECK_EQUAL(touched, 0);
#ifdef NDEBUG
    if constexpr(N > 1){
      // with assertions compiled out, too few channels leave the output as it was
      AudioBuffer* narrow = AudioBuffer::create(N - 1, LEN);
      for(size_t i = 0; i < N - 1; ++i)
        narrow->getSamples(i).setAll(MARK);
      for(size_t i = 0; i < N + 1; ++i)
        out->getSamples(i).setAll(MARK);
      dut->process(*in, *narrow);
      dut->process(*narrow, *out);
      touched = 0;
      for(size_t i = 0; i < N - 1; ++i)
        for(size_t n = 0; n < LEN; ++n)
          touched += narrow->getSamples(i)[n] != MARK;
      for(size_t i = 0; i < N + 1; ++i)
        for(size_t n = 0; n < LEN + 5; ++n)
          touched += out->getSamples(i)[n] != MARK;
      CHECK_EQUAL(touched, 0);
      AudioBuffer::destroy(narrow);
    }
#endif
    AudioBuffer::destroy(in);
    AudioBuffer::destroy(out);
    AudioBuffer::destroy(io);
    P::destroy(ref);
    P::destroy(dut);
    P::destroy(inplace);
  }

  template<size_t N>
  void testMixerAudioBuffer(){
    for(MixerType type : TYPES)
      testAudioBuffer<N, Mixer<N>>([=]{ return Mixer<N>::create(type); });
    static float dense[N * N];
    RandomSource rng(23);
    for(size_t i = 0; i < N * N; ++i)
      dense[i] = rng.nextBipolar();
    testAudioBuffer<N, Mixer<N>>([]{
        Mixer<N>* mixer = Mixer<N>::create();
        mixer->setDenseMatrix(dense);
        return mixer;
      });
    if constexpr(N >= 2){
      testAudioBuffer<N, TVMatrix<N>>([]{
          TVMatrix<N>* tv = TVMatrix<N>::create(SR, MIXER_HOUSEHOLDER);
          tv->setRate(3);
          tv->setDepth(2);
          return tv;
        });
    }
  }

  // TVMatrix orthogonal at every one of `samples` samples, for every base type
  template<size_t N>
  void testTVUnitary(long samples){
    float m[N * N];
    for(MixerType type : TYPES){
      TVMatrix<N>* tv = TVMatrix<N>::create(SR, type);
      tv->setRate(4);
      tv->setDepth(M_PI);
      double err = 0, eerr = 0;
      for(long n = 0; n < samples; ++n){
        matrixOf<N>([&](const float* x, float* y){ tv->apply(x, y); }, m);
        err = std::max(err, orthogonalityError<N>(m));
        float x[N];
        double ex = 0, ey = 0;
        for(size_t i = 0; i < N; ++i){
          x[i] = (float)((n * 7 + i * 13) % 17) - 8.0f;
          ex += (double)x[i] * x[i];
        }
        tv->process(x, x);
        for(size_t i = 0; i < N; ++i)
          ey += (double)x[i] * x[i];
        if(ex > 0)
          eerr = std::max(eerr, fabs(ey / ex - 1));
      }
      CHECK(err < 1e-5);
      CHECK(eerr < 1e-5);
      TVMatrix<N>::destroy(tv);
    }
  }

  template<size_t N>
  void testTVDepthZero(){
    float m[N * N], m0[N * N];
    for(MixerType type : TYPES){
      TVMatrix<N> tv(SR, type);
      tv.setRate(3);
      Mixer<N> base(type);
      matrixOf<N>([&](const float* x, float* y){ base.process(x, y); }, m0);
      float err = 0;
      for(int n = 0; n < 1000; ++n){
        matrixOf<N>([&](const float* x, float* y){ tv.apply(x, y); }, m);
        for(size_t i = 0; i < N * N; ++i)
          err = max(err, fabsf(m[i] - m0[i]));
        tv.skip(1);
      }
      CHECK(err < 1e-6f);
    }
  }

  // a random orthogonal matrix, row-major: Givens rotations of every pair, in double
  template<size_t N>
  static void randomOrthogonal(float* m, uint32_t seed){
    double q[N * N];
    for(size_t i = 0; i < N * N; ++i)
      q[i] = i % (N + 1) == 0 ? 1 : 0;
    RandomSource rng(seed);
    for(int sweep = 0; sweep < 3; ++sweep)
      for(size_t a = 0; a < N; ++a)
        for(size_t b = a + 1; b < N; ++b){
          const double t = M_PI * rng.nextBipolar(), c = cos(t), s = sin(t);
          for(size_t j = 0; j < N; ++j){
            const double u = q[a * N + j], v = q[b * N + j];
            q[a * N + j] = c * u - s * v;
            q[b * N + j] = s * u + c * v;
          }
        }
    for(size_t i = 0; i < N * N; ++i)
      m[i] = (float)q[i];
  }

  // a dense matrix maps as loaded, is orthogonal when it is, blocks as frames;
  // loaded with the circulant's matrix it is the circulant to the bit
  template<size_t N>
  void testDense(){
    float a[N * N], m[N * N];
    randomOrthogonal<N>(a, 7 + N);
    Mixer<N> mixer(MIXER_DENSE);
    CHECK(mixer.getDenseMatrix() == NULL);
    matrixOf<N>([&](const float* x, float* y){ mixer.process(x, y); }, m);
    bool identity = true;
    for(size_t i = 0; i < N * N; ++i)
      identity = identity && m[i] == (i % (N + 1) == 0 ? 1.0f : 0.0f);
    CHECK(identity);
    testBlock<N>(mixer);
    mixer.setType(MIXER_HADAMARD);
    mixer.setDenseMatrix(a);
    CHECK(mixer.getType() == MIXER_DENSE);
    CHECK(mixer.getDenseMatrix() == a);
    matrixOf<N>([&](const float* x, float* y){ mixer.process(x, y); }, m);
    bool same = true;
    for(size_t i = 0; i < N * N; ++i)
      same = same && m[i] == a[i];
    CHECK(same);
    CHECK(orthogonalityError<N>(m) < 1e-6);
    CHECK(energyError<N>([&](const float* x, float* y){ mixer.process(x, y); }, 23 + N) < 1e-6);
    testBlock<N>(mixer);
    if(N >= 4){
      Mixer<N> circ(MIXER_CIRCULANT);
      float c[N * N];
      for(size_t i = 0; i < N; ++i)
        for(size_t j = 0; j < N; ++j)
          c[i * N + j] = circ.getCirculantRow()[(j + N - i) % N];
      mixer.setDenseMatrix(c);
      RandomSource rng(31);
      bool equal = true;
      for(int t = 0; t < 100; ++t){
        float x[N], y[N], z[N];
        for(size_t i = 0; i < N; ++i)
          x[i] = rng.nextBipolar();
        mixer.process(x, y);
        circ.process(x, z);
        for(size_t i = 0; i < N; ++i)
          equal = equal && y[i] == z[i];
      }
      CHECK(equal);
    }
    // the base of a TVMatrix: orthogonal at every sample, the base at depth 0
    if constexpr(N >= 2){
      TVMatrix<N> tv(SR, MIXER_HADAMARD);
      tv.getBase().setDenseMatrix(a);
      CHECK(tv.getType() == MIXER_DENSE);
      float err0 = 0;
      for(int n = 0; n < 100; ++n){
        matrixOf<N>([&](const float* x, float* y){ tv.apply(x, y); }, m);
        for(size_t i = 0; i < N * N; ++i)
          err0 = max(err0, fabsf(m[i] - a[i]));
        tv.skip(1);
      }
      CHECK(err0 < 1e-6f);
      tv.setRate(4);
      tv.setDepth(M_PI);
      double err = 0;
      for(int n = 0; n < 4000; ++n){
        matrixOf<N>([&](const float* x, float* y){ tv.apply(x, y); }, m);
        err = std::max(err, orthogonalityError<N>(m));
        tv.skip(1);
      }
      CHECK(err < 1e-5);
    }
  }

  MixerTestPatch(){
    {
      TEST("Mixer dense matrix");
      testDense<1>();
      testDense<2>();
      testDense<4>();
      testDense<8>();
      testDense<16>();
    }
    {
      TEST("Mixer N=1 orthogonal, structure, block");
      testMixer<1>();
    }
    {
      TEST("Mixer N=2 orthogonal, structure, block");
      testMixer<2>();
    }
    {
      TEST("Mixer N=4 orthogonal, structure, block");
      testMixer<4>();
    }
    {
      TEST("Mixer N=8 orthogonal, structure, block");
      testMixer<8>();
    }
    {
      TEST("Mixer N=16 orthogonal, structure, block");
      testMixer<16>();
    }
    {
      TEST("Mixer and TVMatrix AudioBuffer forms");
      testMixerAudioBuffer<1>();
      testMixerAudioBuffer<2>();
      testMixerAudioBuffer<4>();
      testMixerAudioBuffer<8>();
      testMixerAudioBuffer<16>();
    }
    {
      TEST("Mixer setType");
      Mixer<4> mixer;
      CHECK(mixer.getType() == MIXER_HADAMARD);
      mixer.setType(MIXER_HOUSEHOLDER);
      float x[4] = {1, 0, 0, 0};
      mixer.process(x, x);
      CHECK_EQUAL(x[0], 0.5f);
      CHECK_EQUAL(x[1], -0.5f);
    }
    {
      TEST("TVMatrix orthogonal at every sample");
      testTVUnitary<2>(48000);
      testTVUnitary<4>(48000);
      testTVUnitary<8>(12000);
      testTVUnitary<16>(6000);
    }
    {
      TEST("TVMatrix stays orthogonal over 60 s");
      TVMatrix<8> tv(SR);
      tv.setRate(4);
      tv.setDepth(M_PI);
      float m[64];
      double err = 0;
      for(int sec = 0; sec < 60; ++sec){
        tv.skip(48000 - 1);
        matrixOf<8>([&](const float* x, float* y){ tv.apply(x, y); }, m);
        err = std::max(err, orthogonalityError<8>(m));
        tv.skip(1);
      }
      CHECK(err < 1e-5);
    }
    {
      TEST("TVMatrix depth 0 is its base");
      testTVDepthZero<2>();
      testTVDepthZero<8>();
      testTVDepthZero<16>();
    }
    {
      TEST("TVMatrix rotation rates and depth as set");
      const float rate = 2, spread = 0.5f, depth = 1.0f;
      TVMatrix<8> tv(SR, MIXER_IDENTITY);
      tv.setRate(rate);
      tv.setSpread(spread);
      tv.setDepth(depth);
      const size_t P = TVMatrix<8>::PAIRS;
      for(size_t k = 0; k < P; ++k)
        CHECK_CLOSE(tv.getPairRate(k), rate * (1 + spread * (2.0f * k / (P - 1) - 1)), 1e-4f);
      const long len = 8 * 48000;
      float last[P], first[P], latest[P], peak[P], step[P];
      int up[P];
      float m[64], d[64];
      float matrixErr = 0;
      for(size_t k = 0; k < P; ++k){
        last[k] = tv.getAngle(k);
        up[k] = 0;
        first[k] = latest[k] = 0;
        peak[k] = step[k] = 0;
      }
      CHECK_EQUAL(last[0], 0.0f);
      for(long n = 1; n < len; ++n){
        tv.skip(1);
        if(n % 997 == 0){
          // with an identity base A = H D H, so D = H A H: the angle is in the matrix
          matrixOf<8>([&](const float* x, float* y){ tv.apply(x, y); }, m);
          for(size_t j = 0; j < 8; ++j){
            float col[8];
            for(size_t i = 0; i < 8; ++i)
              col[i] = m[i * 8 + j];
            Mixer<8>::hadamard(col);
            for(size_t i = 0; i < 8; ++i)
              d[i * 8 + j] = col[i];
          }
          for(size_t i = 0; i < 8; ++i){
            float row[8];
            for(size_t j = 0; j < 8; ++j)
              row[j] = d[i * 8 + j];
            Mixer<8>::hadamard(row);
            for(size_t j = 0; j < 8; ++j)
              d[i * 8 + j] = row[j];
          }
          for(size_t k = 0; k < P; ++k){
            float th = atan2f(d[(2 * k + 1) * 8 + 2 * k], d[(2 * k) * 8 + 2 * k]);
            matrixErr = max(matrixErr, fabsf(th - tv.getAngle(k)));
          }
        }
        for(size_t k = 0; k < P; ++k){
          float th = tv.getAngle(k);
          peak[k] = max(peak[k], fabsf(th));
          step[k] = max(step[k], fabsf(th - last[k]));
          if(last[k] < 0 && th >= 0){
            float t = (n - 1 + last[k] / (last[k] - th)) / SR;
            if(up[k] == 0)
              first[k] = t;
            latest[k] = t;
            up[k]++;
          }
          last[k] = th;
        }
      }
      CHECK(matrixErr < 1e-5f);
      for(size_t k = 0; k < P; ++k){
        float f = tv.getPairRate(k);
        CHECK(up[k] >= 7);
        float measured = (up[k] - 1) / (latest[k] - first[k]);
        CHECK(fabsf(measured - f) / f < 1e-3f);
        // a peak inside an update is cut by at most 2 depth f UPDATE / fs
        CHECK(peak[k] <= depth + 1e-5f);
        CHECK(peak[k] >= depth * (1 - 2 * f * TVMatrix<8>::UPDATE / SR));
        // the triangle's slope, 4 depth f per second, to the angle's float resolution
        CHECK(step[k] <= 4 * depth * f / SR * 1.01f);
        CHECK(step[k] >= 4 * depth * f / SR * 0.99f);
      }
    }
    {
      TEST("TVMatrix synchronous and rate change");
      TVMatrix<4> tv(SR);
      tv.setSpread(0);
      tv.setRate(1.5f);
      CHECK_EQUAL(tv.getPairRate(0), tv.getPairRate(1));
      CHECK_CLOSE(tv.getPairRate(0), 1.5f, 1e-5f);
      tv.setSpread(2);
      CHECK_EQUAL(tv.getSpread(), 1.0f);
      CHECK_CLOSE(tv.getPairRate(0), 0.0f, 1e-6f);
      CHECK_CLOSE(tv.getPairRate(1), 3.0f, 1e-5f);
      tv.setDepth(10);
      CHECK_CLOSE(tv.getDepth(), M_PI, 1e-6f);
    }
    {
      TEST("TVMatrix depth change ramped over one update");
      TVMatrix<8> tv(SR);
      tv.setRate(0.5f);
      tv.skip(12000); // a quarter period of the slowest pair at depth 0
      tv.setDepth(M_PI);
      float last[4], step = 0;
      for(int k = 0; k < 4; ++k)
        last[k] = tv.getAngle(k);
      for(int n = 0; n < 4800; ++n){
        tv.skip(1);
        for(int k = 0; k < 4; ++k){
          step = max(step, fabsf(tv.getAngle(k) - last[k]));
          last[k] = tv.getAngle(k);
        }
      }
      CHECK(step <= (float)M_PI / TVMatrix<8>::UPDATE * 1.001f);
      CHECK(step > 0.01f);
    }
    {
      TEST("TVMatrix block process equals per-frame process");
      const size_t LEN = 100;
      TVMatrix<8> a(SR, MIXER_HOUSEHOLDER), b(SR, MIXER_HOUSEHOLDER);
      a.setRate(3);
      a.setDepth(2);
      b.setRate(3);
      b.setDepth(2);
      float buf[8][LEN];
      float* ch[8];
      RandomSource rng(3);
      for(size_t i = 0; i < 8; ++i){
        for(size_t n = 0; n < LEN; ++n)
          buf[i][n] = rng.nextBipolar();
        ch[i] = buf[i];
      }
      rng.setSeed(3);
      float frames[LEN][8];
      for(size_t i = 0; i < 8; ++i)
        for(size_t n = 0; n < LEN; ++n)
          frames[n][i] = rng.nextBipolar();
      bool same = true;
      for(int rep = 0; rep < 10; ++rep){
        a.process(ch, ch, LEN);
        for(size_t n = 0; n < LEN; ++n){
          b.process(frames[n], frames[n]);
          for(size_t i = 0; i < 8; ++i)
            same = same && frames[n][i] == buf[i][n];
        }
      }
      CHECK(same);
    }
    {
      TEST("TVMatrix reset");
      TVMatrix<4> tv(SR, MIXER_IDENTITY);
      tv.setRate(2);
      tv.setDepth(1);
      tv.skip(5000);
      CHECK(fabsf(tv.getAngle(0)) > 0.1f);
      tv.reset();
      CHECK_EQUAL(tv.getAngle(0), 0.0f);
      CHECK_EQUAL(tv.getAngle(1), 0.0f);
    }
  }
};

constexpr MixerType MixerTestPatch::TYPES[];
