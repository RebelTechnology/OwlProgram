#include "TestPatch.hpp"
#include "FDN.h"
#include "FDNTestTools.h"

/*
 * Unit test for FDNModulation.h, ModulatedFDN's reads, at N = 4, 8 and 16:
 *
 *   off          at depth 0 a ModulatedFDN renders as the FDN, to the bit,
 *                through a fade
 *   staged       the return to integer reads redesigns inside process(),
 *                staged, and ends at the one-shot design, to the bit
 *   pitch        the offsets keep within the depth; their spread doubles
 *                with the depth, their peak slope (the pitch deviation)
 *                with the depth and with the rate; 0.3 ms at 2.5 Hz stays
 *                under 4 cents; a 1 cent limit holds; lines wander apart;
 *                depth 0 glides back to the integer reads
 *   decay        a 1 and a 4 kHz burst decay at the unmodulated T60
 *                within 2% (Hermite and Lagrange-3); crossfaded moves of
 *                that size cost RandomHall480 22% of its 1 kHz T60
 *   made up      the loss the line filters make up is the measured reads'
 *                mean (Hermite and Lagrange-3; less for a read shallower
 *                than a sample), and each filter gives its band's T60 within
 *                0.3% once it is taken off; a frozen band keeps 0 dB; a
 *                deeper read keeps the design; a 7.2 kHz burst gets back
 *                over half the T60 the loss took (within 2.5% of the FDN's);
 *                compensation off, or depth 0 once the offsets are back,
 *                gives the FDN's design and, from a reset, its render
 *   end bands    three-band (N = 8, 16), one-pole and shelf lines make up
 *                the 8 kHz loss alone: each filter's 8 kHz gain is the
 *                FDN's plus the loss within 0.2%, Nyquist at most 0 dB;
 *                3.6 and 7.2 kHz bursts decay at the FDN's T60 within
 *                2.1%, and at 7.2 kHz closer than with the loss left alone
 *   lossless     a 1 kHz burst's stored energy rises by at most 0.05 dB
 *                (0.2 dB at 1 ms and 8 Hz) and falls by at most 0.5 dB over
 *                2 s; 5-35 sample lines stay within 1 dB above; 40 fades
 *                stay within 5%
 *   frozen       200 s octaves that the made-up loss takes to 0 dB per
 *                pass keep every line filter within 1 + 3e-6; with five
 *                octaves frozen ModulatedFDN<8> decays over 10 minutes
 *   blocks       block size and a fade leave the render unchanged (staging
 *                off); reset renders it again
 */
class FDNModulationTestPatch : public TestPatch, public FDNTestTools {
public:
  // len samples in blocks of 32: a Hann-windowed 20 ms sine burst at hz first, then silence
  template<size_t N, class A, size_t G, bool M>
  static void burst(FDN<N, A, G, M>* f, float hz, size_t len){
    const size_t width = 960;
    float x[32], y[32];
    for(size_t n = 0; n < len; n += 32){
      for(size_t i = 0; i < 32; ++i){
        const size_t t = n + i;
        x[i] = t < width ? sinf(2 * (float)M_PI * hz * t / SR) * 0.5f * (1 - cosf(2 * (float)M_PI * t / width)) : 0;
      }
      f->process(x, y, 32);
    }
  }

  // the T60 of the stored energy after a burst at hz, fitted from 0.1 s to 0.9 s
  template<class F>
  static double burstT60(F* f, float hz){
    burst(f, hz, 4800);
    double e1 = stored(f);
    impulse(f, 38400, NULL, false);
    double e2 = stored(f);
    return 60 / (-10 * log10(e2 / e1) / (38400 / SR));
  }

  // a ModulatedFDN at depth 0 renders as the FDN, to the bit
  template<size_t N>
  void testModulationOff(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    const size_t n = 9600;
    float* x = new float[n];
    float* a = new float[n];
    float* b = new float[n];
    Rng rng(3);
    for(size_t i = 0; i < n; ++i)
      x[i] = i < 2000 ? rng.uniform(-1, 1) : 0;
    FDN<N>* f = FDN<N>::create(SR, t60, 2 * 2909 + 1);
    ModulatedFDN<N>* g = ModulatedFDN<N>::create(SR, t60, 2 * 2909 + 1);
    g->setModulation(0, 2.5f);
    g->setModulationInterpolation(LAGRANGE3_INTERPOLATION);
    CHECK(!g->isModulated());
    int big[N];
    scaled<N>(1.2f, big);
    for(size_t i = 0; i < n; i += 32){
      if(i == 3200){
        f->setDelays(big);
        g->setDelays(big);
      }
      f->process(x + i, a + i, 32);
      g->process(x + i, b + i, 32);
    }
    CHECK(memcmp(a, b, n * sizeof(float)) == 0);
    FDN<N>::destroy(f);
    ModulatedFDN<N>::destroy(g);
    delete[] x;
    delete[] a;
    delete[] b;
  }

  // the offsets stay within the depth; their peak slope, the pitch deviation,
  // scales with depth times rate and keeps to the rate limit; their spread
  // scales with the depth; depth 0 glides back to the integer reads
  template<size_t N>
  void testModulationPitch(){
    struct Run {
      float depth, rate, cents;
      double peak, slope, rms;
    };
    Run runs[] = {
      {14.4f, 2.5f, 100, 0, 0, 0},
      {28.8f, 2.5f, 100, 0, 0, 0},
      {14.4f, 5.0f, 100, 0, 0, 0},
      {28.8f, 5.0f, 1, 0, 0, 0},
    };
    const size_t len = (size_t)(20 * SR);
    for(Run& r : runs){
      ModulatedFDN<N>* f = ModulatedFDN<N>::create(SR);
      f->setModulation(r.depth, r.rate);
      f->setModulationMaxCents(r.cents);
      float x[32] = {}, y[32];
      float last[N] = {};
      double sum = 0;
      size_t count = 0;
      for(size_t n = 0; n < len; n += 32){
        f->process(x, y, 32);
        for(size_t i = 0; i < N; ++i){
          const float o = f->getModulationOffset(i);
          r.peak = max(r.peak, (double)fabsf(o));
          // past the glide from 0 at the start, at the limit
          if(n >= SR)
            r.slope = max(r.slope, (double)fabsf(o - last[i]) / 32);
          sum += (double)o * o;
          last[i] = o;
        }
        ++count;
      }
      r.rms = sqrt(sum / (count * N));
      debugMessage("modulation depth, rate, peak", r.depth, r.rate, (float)r.peak);
      debugMessage("modulation N, rms, cents", (float)N, (float)r.rms, -1200 * log2f(1 - (float)r.slope));
      CHECK(r.peak <= r.depth * 1.0001f);
      if(r.cents > 1){
        CHECK(r.peak > 0.5f * r.depth);
      }
      ModulatedFDN<N>::destroy(f);
    }
    // the same seeds: twice the depth, twice the excursion and slope
    CHECK_CLOSE((float)(runs[1].rms / runs[0].rms), 2.0f, 0.01f);
    CHECK_CLOSE((float)(runs[1].slope / runs[0].slope), 2.0f, 0.02f);
    // twice the rate: twice the slope, about the same excursion
    CHECK_CLOSE((float)(runs[2].slope / runs[0].slope), 2.0f, 0.3f);
    CHECK_CLOSE((float)(runs[2].rms / runs[0].rms), 1.0f, 0.25f);
    // 0.3 ms at 2.5 Hz: under 4 cents, below the limit; held to 1 cent by it
    CHECK(-1200 * log2(1 - runs[0].slope) < 4);
    CHECK(runs[3].slope <= (1 - pow(2, -1 / 1200.0)) * 1.001);
    CHECK(runs[3].slope > 0.9 * (1 - pow(2, -1 / 1200.0)));

    // each line wanders on its own: 200 knots
    ModulatedFDN<N>* f = ModulatedFDN<N>::create(SR);
    f->setModulation(14.4f, 10);
    float x[32] = {}, y[32];
    double c01 = 0, c00 = 0, c11 = 0;
    for(size_t n = 0; n < len; n += 32){
      f->process(x, y, 32);
      const double u = f->getModulationOffset(0), v = f->getModulationOffset(1);
      c01 += u * v;
      c00 += u * u;
      c11 += v * v;
    }
    debugMessage("modulation N, line 0 and 1 correlation", (float)N, (float)(c01 / sqrt(c00 * c11)));
    CHECK(fabs(c01 / sqrt(c00 * c11)) < 0.3);
    f->setModulationRate(2.5f);
    // depth 0: back to 0 at the limit (14.4 samples at 0.056 per sample, 257 samples), then off
    f->setModulationDepth(0);
    CHECK(f->isModulated());
    impulse(f, 320, NULL, false);
    CHECK(!f->isModulated());
    CHECK(f->getModulationOffset(0) == 0);
    // and on again, from 0
    f->setModulationDepth(4);
    CHECK(f->isModulated());
    CHECK(f->getModulationOffset(0) == 0);
    ModulatedFDN<N>::destroy(f);
  }

  // the modulation takes no energy beyond the interpolation's: a burst at 1
  // and 4 kHz decays at the same T60 with and without it; crossfaded moves
  // of the same size lose 22% (docs/randomhall480.md)
  template<size_t N>
  void testModulationDecay(){
    const float bands[] = {1000, 4000};
    for(float hz : bands){
      for(int im = 0; im < 2; ++im){
        FDN<N>* f = FDN<N>::create(SR);
        ModulatedFDN<N>* g = ModulatedFDN<N>::create(SR);
        f->setRampLength(0);
        g->setRampLength(0);
        f->setT60(1.0f);
        g->setT60(1.0f);
        g->setModulation(14.4f, 2.5f);
        g->setModulationInterpolation(im ? LAGRANGE3_INTERPOLATION : HERMITE_INTERPOLATION);
        const double still = burstT60(f, hz);
        const double moving = burstT60(g, hz);
        debugMessage("modulated decay N, Hz, T60 ratio", (float)N, hz, (float)(moving / still));
        CHECK(fabs(moving / still - 1) < 0.02);
        FDN<N>::destroy(f);
        ModulatedFDN<N>::destroy(g);
      }
    }
  }

  // lossless and modulated: the stored energy never grows (the reads are
  // passive), and loses only the interpolation's share; through 40 fades too
  template<size_t N>
  void testModulationLossless(){
    for(int mode = 0; mode < 4; ++mode){
      ModulatedFDN<N>* f = ModulatedFDN<N>::create(SR, NULL, 2 * 2909 + 1);
      f->setLossless(true);
      f->setModulation(mode == 2 ? 48.0f : 14.4f, mode == 2 ? 8.0f : 2.5f);
      if(mode == 1)
        f->setModulationInterpolation(LAGRANGE3_INTERPOLATION);
      if(mode == 3){
        // delays shorter than a chunk: the spans keep to the lines
        int d[N];
        for(size_t i = 0; i < N; ++i)
          d[i] = 5 + 2 * (int)i;
        f->setDelays(d);
      }
      // a burst at 1 kHz, where the interpolation loses next to nothing;
      // an impulse into the short lines, which a burst barely fills
      if(mode == 3)
        impulse(f, 3200);
      else
        burst(f, 1000, 3200);
      double e0 = stored(f), top = 0, bottom = 0;
      for(int k = 0; k < 20; ++k){
        impulse(f, 4800, NULL, false);
        const double db = 10 * log10(stored(f) / e0);
        top = max(top, db);
        bottom = min(bottom, db);
      }
      debugMessage("modulated lossless N, mode, rise dB", (float)N, (float)mode, (float)top);
      debugMessage("modulated lossless N, mode, fall dB", (float)N, (float)mode, (float)bottom);
      CHECK(e0 > 0.01);
      // a faster, deeper read moves more of the stored energy in and out of
      // the lines' last m_i samples, which stored() counts; 5-35 sample lines
      // swing most
      CHECK(top < (mode == 3 ? 1 : mode == 2 ? 0.2 : 0.05));
      if(mode < 3){
        CHECK(bottom > -0.5);
      }
      ModulatedFDN<N>::destroy(f);
    }
    // 40 fades between two sizes, modulated: the energy stays bounded
    int big[N], small[N];
    scaled<N>(1.2f, big);
    scaled<N>(0.9f, small);
    ModulatedFDN<N>* l = ModulatedFDN<N>::create(SR, NULL, 2 * 2909 + 1);
    l->setLossless(true);
    l->setModulation(14.4f, 2.5f);
    impulse(l, 3200);
    double e0 = stored(l);
    double worst = 0;
    for(int k = 0; k < 40; ++k){
      l->setDelays(k & 1 ? small : big);
      impulse(l, 2048, NULL, false);
      worst = max(worst, stored(l) / e0);
    }
    debugMessage("modulated fades N, worst ratio", (float)N, (float)worst);
    CHECK(worst < 1.05);
    ModulatedFDN<N>::destroy(l);
  }

  // block size and a fade leave a modulated render unchanged; reset restarts it
  template<size_t N>
  void testModulationBlocks(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    const size_t n = 8960, change = 4480;
    float* x = new float[n];
    float* a = new float[n];
    float* b = new float[n];
    Rng rng(N + 1);
    for(size_t i = 0; i < n; ++i)
      x[i] = i < 2000 ? rng.uniform(-1, 1) : 0;
    int small[N];
    scaled<N>(0.9f, small);
    ModulatedFDN<N>* p = ModulatedFDN<N>::create(SR, t60, 2 * 2909 + 1);
    ModulatedFDN<N>* q = ModulatedFDN<N>::create(SR, t60, 2 * 2909 + 1);
    // a staged redesign takes a stage per call: off for the block sizes to agree
    p->setStagedUpdate(false);
    q->setStagedUpdate(false);
    p->setModulation(20, 4);
    q->setModulation(20, 4);
    for(size_t i = 0; i < n; i += 32){
      if(i == change)
        p->setDelays(small);
      p->process(x + i, a + i, 32);
    }
    for(size_t i = 0; i < n; i += 7){
      if(i == change)
        q->setDelays(small);
      q->process(x + i, b + i, min((size_t)7, n - i));
    }
    float diff = 0, peak = 0;
    for(size_t i = 0; i < n; ++i){
      diff = max(diff, fabsf(a[i] - b[i]));
      peak = max(peak, fabsf(a[i]));
    }
    CHECK(diff < 1e-6f);
    CHECK(peak > 0.01f);
    // reset: the same render again
    p->reset();
    p->setDelays(FDN<N>::getDefaultDelays());
    q->reset();
    q->setDelays(FDN<N>::getDefaultDelays());
    p->process(x, a, n);
    q->process(x, b, n);
    CHECK(memcmp(a, b, n * sizeof(float)) == 0);
    ModulatedFDN<N>::destroy(p);
    ModulatedFDN<N>::destroy(q);
    delete[] x;
    delete[] a;
    delete[] b;
  }

  // |H| of a read at fraction f, measured: a complex sine at hz through fdnFractionalRead
  static double readMagnitude(float hz, float f, bool lagrange){
    const size_t size = 4096, w = 2048;
    static float c[size], s[size];
    for(size_t t = 0; t < size; ++t){
      const double ph = 2 * M_PI * hz * (double)t / SR;
      c[t] = (float)cos(ph);
      s[t] = (float)sin(ph);
    }
    float rc, rs;
    fdnFractionalRead(c, size - 1, w, &rc, 100, &f, 1, lagrange);
    fdnFractionalRead(s, size - 1, w, &rs, 100, &f, 1, lagrange);
    return sqrt((double)rc * rc + (double)rs * rs);
  }

  // line i's filter gain at band k, as the T60 it gives with the loss l taken off
  template<size_t N>
  static float lineT60(ModulatedFDN<N>* f, size_t i, size_t k, float l){
    const float db = 20 * log10f(f->getFilter(i)->getMagnitude(T60Filter::getBandFrequency(k))) - l;
    return T60Filter::t60(db, (float)f->getDelay(i), SR);
  }

  // the line filters make up the interpolation's mean loss while modulating,
  // and only then: the loss is the measured reads' mean; each filter gives
  // its band's T60 once the loss is taken off; a 7.2 kHz decay keeps over
  // half the T60 the loss took; off, at depth 0, or compensation off, the
  // FDN's design
  template<size_t N>
  void testModulationCompensation(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    for(int im = 0; im < 2; ++im){
      ModulatedFDN<N>* f = ModulatedFDN<N>::create(SR, t60);
      FDN<N>* p = FDN<N>::create(SR, t60);
      f->setRampLength(0);
      p->setRampLength(0);
      f->setModulationInterpolation(im ? LAGRANGE3_INTERPOLATION : HERMITE_INTERPOLATION);
      for(size_t k = 0; k < BANDS; ++k)
        CHECK(f->getModulationLoss(k) == 0);
      f->setModulation(14.4f, 2.5f);
      CHECK(f->isModulationCompensation());
      for(size_t k = 0; k < BANDS; ++k){
        const float hz = T60Filter::getBandFrequency(k) * FDN_LOSS_FREQUENCY;
        double mean = 0;
        const int K = 256;
        for(int j = 0; j < K; ++j)
          mean -= 20 * log10(readMagnitude(hz, (j + 0.5f) / K, im)) / K;
        if(k >= 8)
          debugMessage("compensated loss N, band, dB", (float)N, (float)k, f->getModulationLoss(k));
        CHECK_CLOSE(f->getModulationLoss(k), (float)mean, 0.003f + 0.01f * (float)mean);
        for(size_t i = 0; i < N; ++i)
          CHECK_CLOSE(lineT60(f, i, k, f->getModulationLoss(k)) / t60[k], 1.0f, 0.003f);
      }
      // Hermite: 0.08 and 1.05 dB per pass at 7.2 and 14.4 kHz
      if(!im){
        CHECK_CLOSE(f->getModulationLoss(8), 0.079f, 0.002f);
        CHECK_CLOSE(f->getModulationLoss(9), 1.05f, 0.01f);
      }
      // a deeper read keeps the design; a shallow one, near the samples, loses less
      const float before = f->getFilter(0)->getMagnitude(16000);
      const float deep = f->getModulationLoss(9);
      f->setModulationDepth(20.3f);
      CHECK(f->getFilter(0)->getMagnitude(16000) == before);
      CHECK(f->getModulationLoss(9) == deep);
      f->setModulationDepth(0.25f);
      CHECK(f->getModulationLoss(9) < 0.7f * deep);
      CHECK(f->getFilter(0)->getMagnitude(16000) < before);
      // compensation off, then on again
      f->setModulationCompensation(false);
      for(size_t k = 0; k < BANDS; ++k){
        CHECK(f->getModulationLoss(k) == 0);
        CHECK(f->getFilter(N - 1)->getMagnitude(T60Filter::getBandFrequency(k)) ==
              p->getFilter(N - 1)->getMagnitude(T60Filter::getBandFrequency(k)));
      }
      f->setModulationCompensation(true);
      f->setModulationDepth(14.4f);
      CHECK(f->getModulationLoss(9) == deep);
      // depth 0: the loss stays made up while the offsets glide back, then the FDN's design
      f->setModulationDepth(0);
      CHECK(f->getModulationLoss(9) == deep);
      impulse(f, 960);
      CHECK(!f->isModulated());
      for(size_t k = 0; k < BANDS; ++k)
        CHECK(f->getModulationLoss(k) == 0);
      // and so, from a reset, the FDN's render (once create()'s corrector ramp is over)
      impulse(p, 1024);
      p->reset();
      f->reset();
      const size_t n = 4800;
      float* a = new float[n];
      float* b = new float[n];
      impulse(f, n, a);
      impulse(p, n, b);
      CHECK(memcmp(a, b, n * sizeof(float)) == 0);
      delete[] a;
      delete[] b;
      ModulatedFDN<N>::destroy(f);
      FDN<N>::destroy(p);
    }
    // a frozen band keeps 0 dB: nothing to make up with
    ModulatedFDN<N>* z = ModulatedFDN<N>::create(SR);
    z->setT60(INFINITY);
    z->setModulation(14.4f, 2.5f);
    for(size_t k = 0; k < BANDS; ++k)
      CHECK(z->getFilter(0)->getMagnitude(T60Filter::getBandFrequency(k)) <= 1.0001f);
    ModulatedFDN<N>::destroy(z);
    // 7.2 kHz decays at the FDN's T60, made up; short by the loss, not
    const float hz = 7200;
    double t[3];
    for(int c = 0; c < 3; ++c){
      FDN<N>* f = FDN<N>::create(SR);
      ModulatedFDN<N>* g = ModulatedFDN<N>::create(SR);
      f->setRampLength(0);
      g->setRampLength(0);
      f->setT60(1.0f);
      g->setT60(1.0f);
      g->setModulationCompensation(c == 1);
      g->setModulation(14.4f, 2.5f);
      t[c] = c ? burstT60(g, hz) : burstT60(f, hz);
      FDN<N>::destroy(f);
      ModulatedFDN<N>::destroy(g);
    }
    debugMessage("7.2 kHz T60 ratio N, made up, not", (float)N, (float)(t[1] / t[0]), (float)(t[2] / t[0]));
    // the filters make up the loss at the band centre (from 0.9 times it), less between
    CHECK(t[2] / t[0] < 0.98);
    CHECK(1 - t[1] / t[0] < 0.5 * (1 - t[2] / t[0]));
    CHECK(fabs(t[1] / t[0] - 1) < 0.025);
  }

  // end-band filters make up the 8 kHz octave's loss alone: each line's
  // gain there is the FDN's plus the loss, at most 0 dB at Nyquist; 4 and 8
  // kHz bursts decay at the FDN's T60, made up; 8 kHz short by the loss, not
  template<size_t N, class A>
  void testEndpointCompensation(const char* name){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    const size_t band = ModulatedFDN<N, A>::MAKEUP_BAND;
    const float hz = T60Filter::getBandFrequency(band);
    FDN<N, A>* p = FDN<N, A>::create(SR, t60);
    ModulatedFDN<N, A>* g = ModulatedFDN<N, A>::create(SR, t60);
    g->setModulation(14.4f, 2.5f);
    const float loss = g->getModulationLoss(band);
    CHECK(loss > 0.05f);
    for(size_t i = 0; i < N; ++i){
      const float made = 20 * log10f(g->getFilter(i)->getMagnitude(hz) / p->getFilter(i)->getMagnitude(hz));
      CHECK_CLOSE(made, loss, 0.002f * loss);
      CHECK(g->getFilter(i)->getMagnitude(SR / 2) <= 1.0f);
      CHECK(g->getFilter(i)->getMagnitude(SR / 2) > p->getFilter(i)->getMagnitude(SR / 2));
    }
    FDN<N, A>::destroy(p);
    ModulatedFDN<N, A>::destroy(g);
    // where the loss is taken in the 4 and 8 kHz octaves
    const float bursts[] = {4000 * FDN_LOSS_FREQUENCY, hz * FDN_LOSS_FREQUENCY};
    for(float b : bursts){
      double t[3];
      for(int c = 0; c < 3; ++c){
        FDN<N, A>* f = FDN<N, A>::create(SR, t60);
        ModulatedFDN<N, A>* m = ModulatedFDN<N, A>::create(SR, t60);
        f->setRampLength(0);
        m->setRampLength(0);
        m->setModulationCompensation(c == 1);
        m->setModulation(14.4f, 2.5f);
        t[c] = c ? burstT60(m, b) : burstT60(f, b);
        FDN<N, A>::destroy(f);
        ModulatedFDN<N, A>::destroy(m);
      }
      debugMessage(name, b, (float)(t[1] / t[0]), (float)(t[2] / t[0]));
      CHECK(fabs(t[1] / t[0] - 1) < 0.021);
      if(b == bursts[1]){
        CHECK(t[2] / t[0] < 0.99);
        CHECK(fabs(t[1] / t[0] - 1) < 0.5 * (1 - t[2] / t[0]));
      }
    }
  }

  // a ModulatedFDN's redesigns inside process(): the return to integer
  // reads (controlStep) staged, ending at the one-shot design
  template<size_t N>
  void testStagedModulation(){
    const float t60[BANDS] = {3.0f, 2.8f, 2.6f, 2.5f, 2.2f, 1.8f, 1.4f, 1.0f, 0.7f, 0.5f};
    ModulatedFDN<N>* a = ModulatedFDN<N>::create(SR, t60, 2 * 2909 + 1);
    ModulatedFDN<N>* b = ModulatedFDN<N>::create(SR, t60, 2 * 2909 + 1);
    b->setStagedUpdate(false);
    a->setModulation(14.4f, 2.5f);
    b->setModulation(14.4f, 2.5f);
    CHECK(!a->isStaging());
    impulse(a, 4800);
    impulse(b, 4800);
    CHECK(sameDesign(a, b));
    a->setModulationDepth(0);
    b->setModulationDepth(0);
    CHECK(!a->isStaging());
    while(b->isModulated()){
      impulse(a, 32, NULL, false);
      impulse(b, 32, NULL, false);
    }
    CHECK(!a->isModulated());
    CHECK(a->getModulationLoss(BANDS - 1) == 0);
    CHECK(a->isStaging());
    CHECK(!sameDesign(a, b));
    for(size_t s = 0; s < ModulatedFDN<N>::STAGES && a->isStaging(); ++s)
      impulse(a, 32, NULL, false);
    CHECK(!a->isStaging());
    CHECK(sameDesign(a, b));
    ModulatedFDN<N>::destroy(a);
    ModulatedFDN<N>::destroy(b);
  }

  FDNModulationTestPatch(){
    {
      TEST("modulated reads: staged redesigns end at the one-shot design");
      testStagedModulation<4>();
      testStagedModulation<16>();
    }
    {
      TEST("modulated reads: off renders as before");
      testModulationOff<4>();
      testModulationOff<8>();
      testModulationOff<16>();
    }
    {
      TEST("modulated reads: depth, rate and pitch");
      testModulationPitch<4>();
      testModulationPitch<8>();
      testModulationPitch<16>();
    }
    {
      TEST("modulated reads: no energy loss");
      testModulationDecay<4>();
      testModulationDecay<8>();
      testModulationDecay<16>();
    }
    {
      TEST("modulated reads: interpolation loss made up");
      testModulationCompensation<4>();
      testModulationCompensation<8>();
      testModulationCompensation<16>();
    }
    {
      TEST("modulated reads: end-band filters make up 8 kHz");
      testEndpointCompensation<16, ThreeBandT60Filter>("three-band N 16: Hz, T60 ratio made up, not");
      testEndpointCompensation<8, ThreeBandT60Filter>("three-band N 8: Hz, T60 ratio made up, not");
      testEndpointCompensation<4, OnePoleT60Filter>("one-pole N 4: Hz, T60 ratio made up, not");
      testEndpointCompensation<8, ShelfT60Filter>("shelf N 8: Hz, T60 ratio made up, not");
    }
    {
      TEST("modulated reads: lossless bounded");
      testModulationLossless<4>();
      testModulationLossless<8>();
      testModulationLossless<16>();
    }
    {
      TEST("modulated reads: blocks, fades, reset");
      testModulationBlocks<4>();
      testModulationBlocks<8>();
      testModulationBlocks<16>();
    }
    {
      TEST("modulated reads: near-infinite bands stay bounded over 10 minutes");
      // unlimited, from a unit impulse ModulatedFDN<8> passes 100 by 1
      // minute, the reads losing next to nothing at 31-500 Hz
      float frozen[BANDS], compensated[BANDS];
      for(size_t k = 0; k < BANDS; ++k){
        frozen[k] = k < BANDS / 2 ? INFINITY : 2.0f;
        compensated[k] = k < 8 ? 2.0f : 200.0f;
      }
      ModulatedFDN<8>* m = ModulatedFDN<8>::create(SR, frozen);
      m->setModulation(14.4f, 2.5f);
      CHECK(m->isModulationCompensation());
      // the read loss made up takes 200 s octaves at 8 and 16 kHz to 0 dB per
      // pass, beside 2 s at 4 kHz: unlimited, the line filters reach +0.1 dB
      ModulatedFDN<8>* c = ModulatedFDN<8>::create(SR, compensated);
      c->setRampLength(0);
      c->setModulation(14.4f, 2.5f);
      CHECK(c->getModulationLoss(BANDS - 1) > 1);
      float h = 0;
      for(size_t i = 0; i < 8; ++i)
        for(float hz = 10; hz < SR / 2; hz *= 1.002f)
          h = max(h, c->getFilter(i)->getMagnitude(hz));
      debugMessage("compensated line filters: max |H| - 1", h - 1);
      CHECK(h <= 1 + 3e-6f);
      ModulatedFDN<8>::destroy(c);
      const size_t block = 32, second = (size_t)SR / block;
      float x[block] = {1}, z[block];
      float early = 0, late = 0;
      bool finite = true;
      for(size_t b = 0; b < 600 * second; ++b){
        m->process(x, z, block);
        x[0] = 0;
        float pz = 0;
        for(size_t i = 0; i < block; ++i){
          finite = finite && isfinite(z[i]);
          pz = max(pz, fabsf(z[i]));
        }
        if(b < 10 * second)
          early = max(early, pz);
        else if(b >= 540 * second)
          late = max(late, pz);
      }
      debugMessage("ModulatedFDN peak, first 10 s, last minute", early, late);
      CHECK(finite);
      CHECK(late < early);
      ModulatedFDN<8>::destroy(m);
    }
  }
};
