#include "TestPatch.hpp"
#include "WaveletPacket.h"

/*
 * Unit test for WaveletPacket.h.
 *
 * db4: at depth 1, the analysis of impulses at even and odd positions
 * gives the published db4 scaling filter (Daubechies 1992, Table 6.1,
 * N = 4) on the low band and its quadrature mirror g[k] = (-1)^k h[7 - k]
 * on the high band, both three coefficients late, within 2e-7.
 *
 * Reconstruction: white noise through the transform, coefficients
 * untouched, comes back getLatency() samples late with a worst error under
 * 2e-6 of full scale (-114 dB) at every depth 1 to 10 and at frames from
 * 2^D to 4 2^D; the impulse response is one sample at the latency.
 *
 * Bands: a sine at the centre of band b at depth 5 (32 bands of 750 Hz)
 * has the largest energy in band b, its share there what a direct db4
 * convolution tree in double gives within 0.01 (0.99 in band 0, 0.55 at
 * the middle bands: db4's packets leak into neighbours, the more the
 * deeper and the further from the band edges 0 and fs / 2); white noise
 * gives every band 1/32 of its mean square within 15%, and the bands sum
 * to the mean square within 1%. getBand(), getBandLow() and getBandHigh()
 * map frequencies to bands.
 *
 * Gains: a gain on every band scales the output exactly; band b alone,
 * on a sine at its centre, keeps the band's share s of the sine's energy
 * and band b muted keeps 1 - s, within 0.05 dB (the synthesis is
 * orthonormal).
 *
 * Scrambling: scramble() gives a permutation, the same for the same seed,
 * a different one for another; with a spread, sources stay near; a sine
 * at band 4's centre, with band 20's source set to 4 and band 4 muted,
 * has band 4's share in band 20 within 0.01 and none in band 4, by a
 * second transform's analysis on the same coefficient grid; a permutation
 * keeps white noise's mean square within 3%; unscramble() restores the
 * reconstruction.
 *
 * Noise: at noise 1 the output's band energies follow the input's within
 * 1.5 dB on a sine plus noise; freezeEnergy() keeps them through silence
 * within 1 dB; setEnergy() sets them; noise 0.5 on a sine lies between
 * (-4 to 0 dB). Output does not depend on the block length; reset()
 * returns to the start; in place and per sample work; huge input stays
 * finite.
 */
class WaveletPacketTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  static constexpr double DB4[8] = {
    0.2303778133088964, 0.7148465705529154, 0.6308807679298587, -0.0279837694168599,
    -0.1870348117190931, 0.0308413818355607, 0.0328830116668852, -0.0105974017850690};

  uint32_t seed = 1;
  float noise(){
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return (int32_t)seed * (1.0f / 2147483648.0f);
  }

  // the worst |out[n + latency] - in[n]| of len samples of noise at amp
  float reconstructionError(WaveletPacket* wp, size_t len, float amp = 0.5f){
    size_t lat = wp->getLatency();
    float* in = new float[len + lat];
    float* out = new float[len + lat];
    for(size_t n = 0; n < len + lat; ++n)
      in[n] = n < len ? amp * noise() : 0;
    wp->process(in, out, len + lat);
    float worst = 0;
    for(size_t n = 0; n < len; ++n)
      worst = max(worst, fabsf(out[n + lat] - in[n]));
    delete[] in;
    delete[] out;
    return worst;
  }

  // band energies of a signal from fill(n) after settling, into e[]
  template<class F>
  void bandEnergies(WaveletPacket* wp, F fill, size_t len, float* e){
    float* buf = new float[len];
    for(size_t n = 0; n < len; ++n)
      buf[n] = fill(n);
    wp->process(buf, buf, len);
    for(size_t b = 0; b < wp->getBands(); ++b)
      e[b] = wp->getEnergy(b);
    delete[] buf;
  }

  // Feeds probe, a transform of wp's depth, as many zeros as make wp's
  // latency and them a whole number of coefficient periods: probe's
  // analysis of wp's output then gives wp's modified coefficients back
  // exactly (the transform is orthonormal), not a shifted grid's.
  static void align(WaveletPacket* wp, WaveletPacket* probe){
    size_t b = wp->getBands(), pad = (b - wp->getLatency() % b) % b;
    for(size_t n = 0; n < pad; ++n)
      probe->process(0.0f);
  }

  static float sine(float f, size_t n, float amp = 0.5f){
    return amp * sinf(2 * (float)M_PI * fmodf(f * n / SR, 1.0f));
  }

  static double rms(const float* x, size_t len){
    double acc = 0;
    for(size_t n = 0; n < len; ++n)
      acc += (double)x[n] * x[n];
    return sqrt(acc / len);
  }

  WaveletPacketTestPatch(){
    {
      TEST("db4 coefficients");
      WaveletPacket* wp = WaveletPacket::create(SR, 1, 2);
      float worstH = 0, worstG = 0;
      for(int parity = 0; parity < 2; ++parity){
        wp->reset();
        const size_t pairs = 16, j = 10 + parity;
        float a[pairs], d[pairs];
        for(size_t p = 0; p < pairs; ++p){
          float x[2] = {2 * p == j ? 1.0f : 0.0f, 2 * p + 1 == j ? 1.0f : 0.0f};
          float c[2];
          wp->analyse(x, c);
          a[p] = c[0];
          d[p] = c[1];
        }
        // a[n + 3] = h[j - 2n], d[n + 3] = g[j - 2n]
        for(size_t n = 0; n + 3 < pairs; ++n){
          int k = (int)j - 2 * (int)n;
          double h = k >= 0 && k < 8 ? DB4[k] : 0;
          double g = k >= 0 && k < 8 ? ((k & 1) ? -1 : 1) * DB4[7 - k] : 0;
          worstH = max(worstH, (float)fabs(a[n + 3] - h));
          worstG = max(worstG, (float)fabs(d[n + 3] - g));
        }
        CHECK_EQUAL(a[0], 0.0f);
      }
      debugMessage("db4 worst h error, g error (x1e9)", worstH * 1e9f, worstG * 1e9f);
      CHECK(worstH < 2e-7f);
      CHECK(worstG < 2e-7f);
      WaveletPacket::destroy(wp);
    }
    {
      TEST("perfect reconstruction");
      float worst = 0;
      for(size_t depth = 1; depth <= WaveletPacket::MAX_DEPTH; ++depth){
        for(size_t mult = 1; mult <= 4; mult *= 2){
          WaveletPacket* wp = WaveletPacket::create(SR, depth, mult << depth);
          CHECK_EQUAL(wp->getDepth(), depth);
          CHECK_EQUAL(wp->getBands(), (size_t)1 << depth);
          CHECK_EQUAL(wp->getFrameSize(), mult << depth);
          CHECK_EQUAL(wp->getBandSize(), mult);
          CHECK_EQUAL(wp->getLatency(), (mult << depth) + 6 * ((1 << depth) - 1));
          float e = reconstructionError(wp, depth > 7 ? 30000 : 8000);
          worst = max(worst, e);
          if(e >= 2e-6f)
            debugMessage("reconstruction error at depth, frame (x1e9)", (float)depth, (float)(mult << depth), e * 1e9f);
          WaveletPacket::destroy(wp);
        }
      }
      debugMessage("worst reconstruction error over depths 1 to 10 (x1e9)", worst * 1e9f);
      CHECK(worst < 2e-6f);
      // the impulse response: one sample at the latency
      WaveletPacket* wp = WaveletPacket::create(SR, 4);
      size_t lat = wp->getLatency(), len = lat + 200;
      float* x = new float[len];
      for(size_t n = 0; n < len; ++n)
        x[n] = n == 0 ? 1 : 0;
      wp->process(x, x, len);
      float off = 0;
      for(size_t n = 0; n < len; ++n)
        if(n != lat)
          off = max(off, fabsf(x[n]));
      CHECK_CLOSE(x[lat], 1.0f, 1e-6f);
      CHECK(off < 1e-6f);
      delete[] x;
      WaveletPacket::destroy(wp);
      // defaults and clamps
      wp = WaveletPacket::create(SR, 3);
      CHECK_EQUAL(wp->getFrameSize(), WaveletPacket::DEFAULT_FRAME);
      WaveletPacket::destroy(wp);
      wp = WaveletPacket::create(SR, 3, 20);
      CHECK_EQUAL(wp->getFrameSize(), (size_t)24);
      WaveletPacket::destroy(wp);
      wp = WaveletPacket::create(SR, 0);
      CHECK_EQUAL(wp->getDepth(), (size_t)1);
      WaveletPacket::destroy(wp);
      wp = WaveletPacket::create(SR, 99);
      CHECK_EQUAL(wp->getDepth(), WaveletPacket::MAX_DEPTH);
      CHECK_EQUAL(wp->getFrameSize(), (size_t)1 << WaveletPacket::MAX_DEPTH);
      WaveletPacket::destroy(wp);
    }
    {
      TEST("band mapping");
      WaveletPacket* wp = WaveletPacket::create(SR, 5);
      CHECK_EQUAL(wp->getBand(0), (size_t)0);
      CHECK_EQUAL(wp->getBand(749), (size_t)0);
      CHECK_EQUAL(wp->getBand(751), (size_t)1);
      CHECK_EQUAL(wp->getBand(23999), (size_t)31);
      CHECK_EQUAL(wp->getBand(30000), (size_t)31);
      CHECK_EQUAL(wp->getBand(-5), (size_t)0);
      CHECK_CLOSE(wp->getBandLow(3), 2250.0f, 1e-3f);
      CHECK_CLOSE(wp->getBandHigh(3), 3000.0f, 1e-3f);
      WaveletPacket::destroy(wp);
    }
    {
      TEST("a sine lands in its band");
      float worstShare = 1, worstRef = 0;
      bool argmax = true;
      float e[32];
      // shares from a direct db4 convolution tree in double (owl-fx
      // eval/checks/blk_waveletpacket/waveletpacket.py, reference_shares)
      const size_t refBand[] = {0, 1, 3, 7, 15, 16};
      const float refShare[] = {0.989f, 0.852f, 0.694f, 0.595f, 0.547f, 0.547f};
      for(size_t b = 0; b < 32; ++b){
        WaveletPacket* wp = WaveletPacket::create(SR, 5);
        wp->setEnergyTime(0.05f);
        float f = (b + 0.5f) * 750;
        bandEnergies(wp, [f](size_t n){ return sine(f, n); }, 24000, e);
        float total = 0, peak = 0;
        size_t at = 0;
        for(size_t k = 0; k < 32; ++k){
          total += e[k];
          if(e[k] > peak){
            peak = e[k];
            at = k;
          }
        }
        worstShare = min(worstShare, e[b] / total);
        for(size_t r = 0; r < 6; ++r)
          if(refBand[r] == b)
            worstRef = max(worstRef, fabsf(e[b] / total - refShare[r]));
        argmax = argmax && at == b;
        if(at != b)
          debugMessage("sine band, energy peak at", (int)b, (int)at);
        CHECK_CLOSE(total, 0.125f, 0.0125f);
        WaveletPacket::destroy(wp);
      }
      debugMessage("in-band share of a band-centre sine, depth 5: worst, worst error re reference", worstShare, worstRef);
      CHECK(argmax);
      CHECK(worstShare >= 0.54f);
      CHECK(worstRef < 0.01f);
    }
    {
      TEST("white noise spreads evenly");
      WaveletPacket* wp = WaveletPacket::create(SR, 5);
      wp->setEnergyTime(2);
      float e[32];
      bandEnergies(wp, [this](size_t){ return 0.5f * noise(); }, 480000, e);
      float total = 0, lo = 1e9, hi = 0;
      for(size_t k = 0; k < 32; ++k){
        total += e[k];
        lo = min(lo, e[k] * 32 * 12);
        hi = max(hi, e[k] * 32 * 12);
      }
      // uniform noise of peak 0.5: mean square 1/12
      debugMessage("noise band share x32 / mean square: min, max; total x12", lo, hi, total * 12);
      CHECK(lo > 0.85f && hi < 1.15f);
      CHECK_CLOSE(total * 12, 1.0f, 0.01f);
      WaveletPacket::destroy(wp);
    }
    {
      TEST("gains");
      WaveletPacket* wp = WaveletPacket::create(SR, 5);
      wp->setGains(0.25f);
      size_t len = 4000, lat = wp->getLatency();
      float* in = new float[len + lat];
      float* out = new float[len + lat];
      for(size_t n = 0; n < len + lat; ++n)
        in[n] = n < len ? 0.5f * noise() : 0;
      wp->process(in, out, len + lat);
      float worst = 0;
      for(size_t n = 0; n < len; ++n)
        worst = max(worst, fabsf(out[n + lat] - 0.25f * in[n]));
      CHECK(worst < 1e-6f);
      CHECK_EQUAL(wp->getGain(4), 0.25f);
      CHECK_EQUAL(wp->getGain(99), 0.0f);
      delete[] in;
      delete[] out;
      WaveletPacket::destroy(wp);
      // a band alone and a band muted, on its centre sine: the synthesis is
      // orthonormal, so the output keeps the kept coefficients' energy,
      // the band's share s and 1 - s of the sine's
      float worstAlone = 0, worstMuted = 0;
      for(size_t b = 0; b < 32; b += 3){
        float f = (b + 0.5f) * 750;
        len = 48000;
        float* x = new float[len];
        for(int mode = 0; mode < 2; ++mode){
          WaveletPacket* w = WaveletPacket::create(SR, 5);
          w->setEnergyTime(0.2f);
          w->setGains(mode ? 1 : 0);
          w->setGain(b, mode ? 0 : 1);
          for(size_t n = 0; n < len; ++n)
            x[n] = sine(f, n);
          w->process(x, x, len);
          float total = 0;
          for(size_t k = 0; k < 32; ++k)
            total += w->getEnergy(k);
          float share = w->getEnergy(b) / total;
          float level = 20 * log10f((float)rms(x + len / 2, len / 2) / (0.5f / sqrtf(2)));
          float expected = 10 * log10f(mode ? 1 - share : share);
          if(mode)
            worstMuted = max(worstMuted, fabsf(level - expected));
          else
            worstAlone = max(worstAlone, fabsf(level - expected));
          WaveletPacket::destroy(w);
        }
        delete[] x;
      }
      debugMessage("band alone, band muted: worst level error re the band's share, dB", worstAlone, worstMuted);
      CHECK(worstAlone < 0.05f);
      CHECK(worstMuted < 0.05f);
    }
    {
      TEST("scramble");
      WaveletPacket* wp = WaveletPacket::create(SR, 5);
      wp->scramble(7);
      bool used[32] = {};
      size_t moved = 0;
      for(size_t b = 0; b < 32; ++b){
        used[wp->getSource(b)] = true;
        moved += wp->getSource(b) != b;
      }
      bool all = true;
      for(size_t b = 0; b < 32; ++b)
        all = all && used[b];
      CHECK(all);
      CHECK(moved > 16);
      size_t first[32];
      for(size_t b = 0; b < 32; ++b)
        first[b] = wp->getSource(b);
      wp->scramble(7);
      size_t same = 0;
      for(size_t b = 0; b < 32; ++b)
        same += first[b] == wp->getSource(b);
      CHECK_EQUAL(same, (size_t)32);
      wp->scramble(8);
      same = 0;
      for(size_t b = 0; b < 32; ++b)
        same += first[b] == wp->getSource(b);
      CHECK(same < 32);
      // a spread of 2: band b's source from b - 2 ... b + 2 mostly
      wp->scramble(11, 2);
      size_t far = 0;
      for(size_t b = 0; b < 32; ++b){
        used[b] = false;
        far += abs((int)wp->getSource(b) - (int)b) > 4;
      }
      for(size_t b = 0; b < 32; ++b)
        used[wp->getSource(b)] = true;
      all = true;
      for(size_t b = 0; b < 32; ++b)
        all = all && used[b];
      CHECK(all);
      CHECK(far <= 4);
      // a permutation keeps the mean square of noise
      wp->scramble(5);
      size_t len = 96000;
      float* x = new float[len];
      for(size_t n = 0; n < len; ++n)
        x[n] = 0.5f * noise();
      double before = rms(x + len / 4, len / 2);
      wp->process(x, x, len);
      double after = rms(x + len / 4, len / 2);
      debugMessage("scrambled noise RMS ratio", (float)(after / before));
      CHECK(fabs(after / before - 1) < 0.03);
      // back to the identity: the transform reconstructs again
      wp->unscramble();
      wp->reset();
      CHECK(reconstructionError(wp, 4000) < 2e-6f);
      WaveletPacket::destroy(wp);
      delete[] x;
      // a sine in band 4 sent to band 20
      wp = WaveletPacket::create(SR, 5);
      WaveletPacket* probe = WaveletPacket::create(SR, 5);
      wp->setSource(20, 4);
      wp->setGain(4, 0);
      wp->setSource(99, 4);
      wp->setSource(4, 99);
      CHECK_EQUAL(wp->getSource(4), (size_t)4);
      CHECK_EQUAL(wp->getSource(99), (size_t)0);
      len = 24000;
      x = new float[len];
      for(size_t n = 0; n < len; ++n)
        x[n] = sine(4.5f * 750, n);
      wp->setEnergyTime(0.05f);
      wp->process(x, x, len);
      probe->setEnergyTime(0.05f);
      align(wp, probe);
      probe->process(x, x, len);
      float in = 0, total = 0;
      for(size_t b = 0; b < 32; ++b){
        in += wp->getEnergy(b);
        total += probe->getEnergy(b);
      }
      float share = wp->getEnergy(4) / in;
      debugMessage("moved sine: band 4's share in, band 20's out, band 4's out", share,
                   probe->getEnergy(20) / total, probe->getEnergy(4) / total);
      CHECK_CLOSE(probe->getEnergy(20) / total, share, 0.01f);
      CHECK(probe->getEnergy(4) / total < 0.001f);
      delete[] x;
      WaveletPacket::destroy(wp);
      WaveletPacket::destroy(probe);
    }
    {
      TEST("noise resynthesis");
      WaveletPacket* wp = WaveletPacket::create(SR, 5);
      WaveletPacket* probe = WaveletPacket::create(SR, 5);
      wp->setEnergyTime(0.2f);
      probe->setEnergyTime(0.5f);
      wp->setNoise(1);
      CHECK_EQUAL(wp->getNoise(), 1.0f);
      size_t len = 96000;
      float* x = new float[len];
      for(size_t n = 0; n < len; ++n)
        x[n] = sine(5000, n, 0.4f) + 0.05f * noise();
      wp->process(x, x, len);
      align(wp, probe);
      probe->process(x, x, len);
      float worst = 0;
      for(size_t b = 0; b < 32; ++b){
        float in = wp->getEnergy(b), out = probe->getEnergy(b);
        worst = max(worst, fabsf(10 * log10f(out / in)));
      }
      debugMessage("noise 1: worst band level error dB", worst);
      CHECK(worst < 1.5f);
      // frozen statistics through silence
      wp->freezeEnergy(true);
      CHECK(wp->isEnergyFrozen());
      float held = wp->getEnergy(6);
      for(size_t n = 0; n < len; ++n)
        x[n] = 0;
      wp->process(x, x, len);
      CHECK_EQUAL(wp->getEnergy(6), held);
      probe->process(x, x, len);
      worst = 0;
      for(size_t b = 0; b < 32; ++b)
        worst = max(worst, fabsf(10 * log10f(probe->getEnergy(b) / wp->getEnergy(b))));
      debugMessage("frozen: worst band level error dB", worst);
      CHECK(worst < 1);
      // setEnergy
      wp->setEnergy(3, 0.01f);
      CHECK_CLOSE(wp->getEnergy(3), 0.01f, 1e-9f);
      wp->setEnergy(3, -1);
      CHECK_EQUAL(wp->getEnergy(3), 0.0f);
      CHECK_EQUAL(wp->getEnergy(99), 0.0f);
      wp->setNoise(3);
      CHECK_EQUAL(wp->getNoise(), 1.0f);
      wp->setNoise(-1);
      CHECK_EQUAL(wp->getNoise(), 0.0f);
      // noise 0.5 between: a sine's band keeps about half its amplitude
      wp->freezeEnergy(false);
      wp->reset();
      wp->setNoise(0.5f);
      for(size_t n = 0; n < len; ++n)
        x[n] = sine(5000, n, 0.4f);
      wp->process(x, x, len);
      float level = 20 * log10f((float)rms(x + len / 2, len / 2) / (0.4f / sqrtf(2)));
      debugMessage("noise 0.5 on a sine: level dB", level);
      CHECK(level > -4 && level < 0);
      delete[] x;
      WaveletPacket::destroy(wp);
      WaveletPacket::destroy(probe);
    }
    {
      TEST("block length independence, reset, in place, per sample");
      const size_t len = 3000;
      float* in = new float[len];
      float* ref = new float[len];
      float* out = new float[len];
      for(size_t n = 0; n < len; ++n)
        in[n] = 0.5f * noise();
      WaveletPacket* wp = WaveletPacket::create(SR, 4, 32);
      wp->scramble(3);
      wp->setNoise(0.3f);
      wp->setGain(2, 0.5f);
      wp->setSeed(9);
      wp->process(in, ref, len);
      const size_t blocks[] = {1, 7, 32, 64, 1000};
      bool same = true;
      for(size_t bs : blocks){
        wp->reset();
        wp->setSeed(9);
        for(size_t i = 0; i < len; i += bs)
          wp->process(in + i, out + i, min(bs, len - i));
        for(size_t n = 0; n < len; ++n)
          same = same && out[n] == ref[n];
      }
      CHECK(same);
      // in place, and per sample
      wp->reset();
      wp->setSeed(9);
      memcpy(out, in, len * sizeof(float));
      wp->process(FloatArray(out, len), FloatArray(out, len));
      same = true;
      for(size_t n = 0; n < len; ++n)
        same = same && out[n] == ref[n];
      CHECK(same);
      wp->reset();
      wp->setSeed(9);
      same = true;
      for(size_t n = 0; n < len; ++n)
        same = same && wp->process(in[n]) == ref[n];
      CHECK(same);
      // energy time
      wp->setEnergyTime(0.3f);
      CHECK_CLOSE(wp->getEnergyTime(), 0.3f, 1e-9f);
      delete[] in;
      delete[] ref;
      delete[] out;
      WaveletPacket::destroy(wp);
    }
    {
      TEST("huge input stays finite");
      WaveletPacket* wp = WaveletPacket::create(SR, 6);
      wp->setNoise(1);
      float x[256];
      bool finite = true;
      for(int k = 0; k < 40; ++k){
        for(size_t n = 0; n < 256; ++n)
          x[n] = 1e15f * noise();
        wp->process(x, x, 256);
        for(size_t n = 0; n < 256; ++n)
          finite = finite && isfinite(x[n]);
      }
      CHECK(finite);
      WaveletPacket::destroy(wp);
    }
  }
};
