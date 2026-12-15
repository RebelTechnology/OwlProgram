#include "TestPatch.hpp"
#include "Diffuser.h"
#include "RandomLFO.h"
#include <type_traits>

/*
 * Unit test for DiffuserStage<N>, Diffuser<N> and AllpassFDN<N> (Diffuser.h),
 * N = 2, 4 and 8.
 *
 * Energy: a lossless stage, a cascade and an allpass FDN keep the energy of
 * an impulse on any channel, summed over the outputs, to float rounding;
 * the allpass FDN is paraunitary (the responses from two inputs are
 * orthogonal at every lag, and each is orthogonal to its own shifts).
 * Stage count: k stages turn an impulse into N^k echoes (fewer only where
 * delay sums coincide), within getSpread(). Determinism: the same seed gives
 * bit-identical output, block processing at any length gives the per-frame
 * output exactly, and the AudioBuffer forms give the channel-pointer forms'.
 */
class DiffuserTestPatch : public TestPatch {
public:
  static constexpr double ENERGY = 1e-5;

  // h[i][t]: output i's response to an impulse on channel j, by frames
  template<size_t N, class D>
  static void impulse(D* d, size_t j, float** h, size_t len){
    float frame[N];
    for(size_t t = 0; t < len; ++t){
      for(size_t i = 0; i < N; ++i)
        frame[i] = (t == 0 && i == j) ? 1.0f : 0.0f;
      d->process(frame, frame);
      for(size_t i = 0; i < N; ++i)
        h[i][t] = frame[i];
    }
  }

  template<size_t N>
  static double energy(float** h, size_t len){
    double e = 0;
    for(size_t i = 0; i < N; ++i)
      for(size_t t = 0; t < len; ++t)
        e += (double)h[i][t] * h[i][t];
    return e;
  }

  // sum over outputs of a[i][t] b[i][t + lag]
  template<size_t N>
  static double correlation(float** a, float** b, size_t len, size_t lag){
    double c = 0;
    for(size_t i = 0; i < N; ++i)
      for(size_t t = 0; t + lag < len; ++t)
        c += (double)a[i][t] * b[i][t + lag];
    return c;
  }

  template<size_t N>
  static float** buffers(size_t len){
    float** b = new float*[N];
    for(size_t i = 0; i < N; ++i)
      b[i] = new float[len]();
    return b;
  }
  template<size_t N>
  static void release(float** b){
    for(size_t i = 0; i < N; ++i)
      delete[] b[i];
    delete[] b;
  }

  // a stage's lone pass: the impulse on j comes out at delay j, on every output, at +-1/sqrt(N)
  template<size_t N>
  void testStage(){
    const float length = 480;
    DiffuserStage<N>* s = DiffuserStage<N>::create(length, 7 + N);
    // in a Diffuser of one stage, to use its frame process(in, out)
    Diffuser<N>* d = Diffuser<N>::create(1, length, 2, 7 + N);
    const size_t len = 1024;
    float** h = buffers<N>(len);
    bool seen[N] = {};
    for(size_t i = 0; i < N; ++i){
      size_t p = d->getStage(0)->getPermutation(i);
      CHECK(p < N);
      CHECK(!seen[p]);
      seen[p] = true;
      CHECK(fabsf(d->getStage(0)->getSign(i)) == 1.0f);
      int32_t m = d->getStage(0)->getDelay(i);
      CHECK(m >= (int32_t)(length * i / N));
      CHECK(m < (int32_t)(length * (i + 1) / N));
    }
    for(size_t j = 0; j < N; ++j){
      impulse<N>(d, j, h, len);
      CHECK_CLOSE(energy<N>(h, len), 1.0, ENERGY);
      size_t m = (size_t)d->getStage(0)->getDelay(j);
      size_t nonzero = 0;
      for(size_t i = 0; i < N; ++i){
        for(size_t t = 0; t < len; ++t)
          nonzero += h[i][t] != 0;
        CHECK_CLOSE(fabsf(h[i][m]), 1.0f / sqrtf(N), 1e-6f);
      }
      CHECK_EQUAL(nonzero, N);
      d->clear();
    }
    // the same seed makes the same stage
    for(size_t i = 0; i < N; ++i){
      CHECK_EQUAL(s->getDelay(i), d->getStage(0)->getDelay(i));
      CHECK_EQUAL(s->getPermutation(i), d->getStage(0)->getPermutation(i));
    }
    // setLength rescales within the created length
    s->setLength(length / 2);
    for(size_t i = 0; i < N; ++i)
      CHECK(s->getDelay(i) <= d->getStage(0)->getDelay(i) / 2 + 1);
    s->setLength(10 * length);
    CHECK_EQUAL(s->getLength(), length);
    release<N>(h);
    DiffuserStage<N>::destroy(s);
    Diffuser<N>::destroy(d);
  }

  // k stages: energy kept, N^k echoes within getSpread()
  template<size_t N>
  void testCascade(){
    const size_t stages = N == 8 ? 3 : 4;
    Diffuser<N>* d = Diffuser<N>::create(stages, 96, 2, 3);
    CHECK_EQUAL(d->getMaxStages(), stages);
    const size_t len = 2048;
    float** h = buffers<N>(len);
    size_t echoes = 1;
    for(size_t k = 0; k <= stages; ++k){
      d->setStages(k);
      CHECK_EQUAL(d->getStages(), k);
      d->clear();
      impulse<N>(d, 1, h, len);
      CHECK_CLOSE(energy<N>(h, len), 1.0, ENERGY);
      size_t nonzero = 0, last = 0;
      for(size_t i = 0; i < N; ++i)
        for(size_t t = 0; t < len; ++t)
          if(h[i][t] != 0){
            nonzero++;
            last = max(last, t);
          }
      CHECK(nonzero <= echoes);
      CHECK(nonzero * 10 >= echoes * 9);
      CHECK(last <= (size_t)d->getSpread());
      echoes *= N;
    }
    d->setStages(stages + 3);
    CHECK_EQUAL(d->getStages(), stages);
    release<N>(h);
    Diffuser<N>::destroy(d);
  }

  // the block output equals the frame output, bit for bit, at any block length
  template<size_t N, class D, class Make>
  void testBlocks(Make make){
    const size_t total = 4000;
    static const size_t LENGTHS[] = {1, 7, 32, 33, 64, 100, 256};
    D* ref = make();
    float** x = buffers<N>(total);
    float** y = buffers<N>(total);
    RandomSource rng(5);
    for(size_t t = 0; t < total; ++t){
      float frame[N];
      for(size_t i = 0; i < N; ++i)
        frame[i] = x[i][t] = rng.nextBipolar();
      ref->process(frame, frame);
      for(size_t i = 0; i < N; ++i)
        y[i][t] = frame[i];
    }
    for(size_t len : LENGTHS){
      D* d = make();
      float** z = buffers<N>(total);
      float* in[N];
      float* out[N];
      for(size_t start = 0; start < total; start += len){
        size_t n = min(len, total - start);
        for(size_t i = 0; i < N; ++i){
          in[i] = x[i] + start;
          out[i] = z[i] + start;
        }
        // odd lengths run in place
        if(len & 1){
          for(size_t i = 0; i < N; ++i)
            memcpy(out[i], in[i], n * sizeof(float));
          d->process(out, out, n);
        }else{
          d->process(in, out, n);
        }
      }
      size_t differ = 0;
      for(size_t i = 0; i < N; ++i)
        for(size_t t = 0; t < total; ++t)
          differ += z[i][t] != y[i][t];
      CHECK_EQUAL(differ, 0);
      release<N>(z);
      D::destroy(d);
    }
    release<N>(x);
    release<N>(y);
    D::destroy(ref);
  }

  template<size_t N>
  void testDeterminism(){
    const size_t len = 2000;
    float** a = buffers<N>(len);
    float** b = buffers<N>(len);
    float** c = buffers<N>(len);
    Diffuser<N>* da = Diffuser<N>::create(3, 100, 2, 42);
    Diffuser<N>* db = Diffuser<N>::create(3, 100, 2, 42);
    Diffuser<N>* dc = Diffuser<N>::create(3, 100, 2, 43);
    impulse<N>(da, 0, a, len);
    impulse<N>(db, 0, b, len);
    impulse<N>(dc, 0, c, len);
    size_t same = 0, other = 0;
    for(size_t i = 0; i < N; ++i)
      for(size_t t = 0; t < len; ++t){
        same += a[i][t] != b[i][t];
        other += a[i][t] != c[i][t];
      }
    CHECK_EQUAL(same, 0);
    CHECK(other > 0);
    // clear() restarts: the same response again
    da->clear();
    impulse<N>(da, 0, b, len);
    same = 0;
    for(size_t i = 0; i < N; ++i)
      for(size_t t = 0; t < len; ++t)
        same += a[i][t] != b[i][t];
    CHECK_EQUAL(same, 0);
    Diffuser<N>::destroy(da);
    Diffuser<N>::destroy(db);
    Diffuser<N>::destroy(dc);
    release<N>(a);
    release<N>(b);
    release<N>(c);
  }

  /*
   * The AudioBuffer forms give the float* const* forms' output bit for bit
   * over successive blocks: process(in, out) into a wider output (whose
   * extra channel is untouched) and in place, and DiffuserStage's in-place
   * process(buffer).
   */
  template<size_t N, class P, class Make>
  void testAudioBuffer(Make make){
    const size_t LEN = 64;
    const float MARK = 7.0f;
    P* ref = make();
    P* dut = make();
    P* inplace = make();
    float** x = buffers<N>(LEN);
    float** y = buffers<N>(LEN);
    AudioBuffer* in = AudioBuffer::create(N, LEN);
    AudioBuffer* out = AudioBuffer::create(N + 1, LEN);
    AudioBuffer* io = AudioBuffer::create(N, LEN);
    RandomSource rng(11);
    size_t differ = 0, touched = 0;
    for(int block = 0; block < 40; ++block){
      for(size_t i = 0; i < N; ++i)
        for(size_t n = 0; n < LEN; ++n)
          x[i][n] = in->getSamples(i)[n] = io->getSamples(i)[n] = rng.nextBipolar();
      out->getSamples(N).setAll(MARK);
      if constexpr(std::is_same<P, DiffuserStage<N>>::value){
        for(size_t i = 0; i < N; ++i)
          memcpy(y[i], x[i], LEN * sizeof(float));
        ref->process(y, LEN);
        for(size_t i = 0; i < N; ++i)
          out->getSamples(i).copyFrom(in->getSamples(i));
        dut->process(*out);
        inplace->process(*io);
      }else{
        ref->process(x, y, LEN);
        dut->process(*in, *out);
        inplace->process(*io, *io);
      }
      for(size_t i = 0; i < N; ++i)
        for(size_t n = 0; n < LEN; ++n)
          differ += (out->getSamples(i)[n] != y[i][n]) + (io->getSamples(i)[n] != y[i][n]);
      for(size_t n = 0; n < LEN; ++n)
        touched += out->getSamples(N)[n] != MARK;
    }
    CHECK_EQUAL(differ, 0);
    CHECK_EQUAL(touched, 0);
    AudioBuffer::destroy(in);
    AudioBuffer::destroy(out);
    AudioBuffer::destroy(io);
    release<N>(x);
    release<N>(y);
    P::destroy(ref);
    P::destroy(dut);
    P::destroy(inplace);
  }

  // paraunitary: unit energy from every input, orthogonal at every lag
  template<size_t N>
  void testAllpassFDN(MixerType type, float g){
    AllpassFDN<N>* f = AllpassFDN<N>::create(37, 199, g, type);
    for(size_t i = 0; i < N; ++i){
      CHECK(f->getDelay(i) >= 37);
      if(i > 0){
        CHECK(f->getDelay(i) > f->getDelay(i - 1));
      }
    }
    const size_t len = 1 << 14;
    float** h[N];
    for(size_t j = 0; j < N; ++j){
      h[j] = buffers<N>(len);
      f->clear();
      impulse<N>(f, j, h[j], len);
      CHECK_CLOSE(energy<N>(h[j], len), 1.0, 1e-4);
    }
    const size_t lags[] = {0, 1, 2, (size_t)f->getDelay(0), (size_t)f->getDelay(N - 1), 1000};
    double worst = 0;
    for(size_t j = 0; j < N; ++j)
      for(size_t k = j; k < N; ++k)
        for(size_t lag : lags){
          if(j == k && lag == 0)
            continue;
          worst = max(worst, fabs(correlation<N>(h[j], h[k], len, lag)));
          worst = max(worst, fabs(correlation<N>(h[k], h[j], len, lag)));
        }
    CHECK(worst < 1e-4);
    if(worst >= 1e-4)
      debugMessage("AllpassFDN correlation", (float)worst);
    for(size_t j = 0; j < N; ++j)
      release<N>(h[j]);
    AllpassFDN<N>::destroy(f);
  }

  template<size_t N>
  void testN(){
    testStage<N>();
    testCascade<N>();
    testDeterminism<N>();
    testBlocks<N, Diffuser<N>>([]{ return Diffuser<N>::create(4, 40, 2, 9); });
    // a shortest delay below a block and below the chunk: chunks of 3
    testBlocks<N, AllpassFDN<N>>([]{ return AllpassFDN<N>::create(3, 150, 0.7f); });
    testBlocks<N, AllpassFDN<N>>([]{ return AllpassFDN<N>::create(41, 300, -0.5f, MIXER_HOUSEHOLDER); });
    testAudioBuffer<N, DiffuserStage<N>>([]{ return DiffuserStage<N>::create(150, 3); });
    testAudioBuffer<N, Diffuser<N>>([]{ return Diffuser<N>::create(4, 40, 2, 9); });
    testAudioBuffer<N, AllpassFDN<N>>([]{ return AllpassFDN<N>::create(3, 150, 0.7f); });
    testAudioBuffer<N, AllpassFDN<N>>([]{ return AllpassFDN<N>::create(41, 300, -0.5f, MIXER_HOUSEHOLDER); });
    testAllpassFDN<N>(MIXER_HADAMARD, 0.7f);
    testAllpassFDN<N>(MIXER_HOUSEHOLDER, -0.6f);
    testAllpassFDN<N>(MIXER_CIRCULANT, 0.5f);
    testAllpassFDN<N>(MIXER_HADAMARD, 0.0f);
  }

  DiffuserTestPatch(){
    {
      TEST("Diffuser N = 2");
      testN<2>();
    }
    {
      TEST("Diffuser N = 4");
      testN<4>();
    }
    {
      TEST("Diffuser N = 8");
      testN<8>();
    }
    {
      TEST("AllpassFDN prime delays, clamped");
      AllpassFDN<4>* f = AllpassFDN<4>::create(100, 400);
      for(size_t i = 0; i < 4; ++i){
        int32_t p = f->getDelay(i);
        bool prime = p > 1;
        for(int32_t q = 2; q * q <= p; ++q)
          prime = prime && p % q != 0;
        CHECK(prime);
      }
      const int32_t d[4] = {0, 5, 100000, 7};
      f->setDelays(d);
      CHECK_EQUAL(f->getDelay(0), 1);
      CHECK_EQUAL(f->getDelay(1), 5);
      CHECK(f->getDelay(2) >= 400);
      AllpassFDN<4>::destroy(f);
    }
  }
};
