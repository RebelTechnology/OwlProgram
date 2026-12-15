#include "TestPatch.hpp"
#include "EksString.h"
#include <complex>

/*
 * Unit test for EksString and EksStringBank (EksString.h).
 *
 * Known answers, measured from plucked renders:
 * - pitch: every key from A0 to C8 within 1 cent of equal temperament,
 *   with and without the loss, brightness, pick and dynamics filters (the
 *   fundamental's frequency from the phase advance of its windowed DFT);
 * - decay: the fundamental's T60 is the set one, and partial k's is
 *   -3 tau(w_k) / (fs log10 |H(w_k)|) for the loop's gain and group delay
 *   (the amplitude drop of its windowed DFT);
 * - excitation: against an identical string with the filter off, partial
 *   k's amplitude is |Hc(w_k)| = 2 |sin(pi k beta)| for the pick position
 *   (notched where k beta is whole), |Hp(w_k)| for the pick direction and
 *   the dynamics' response for the level.
 * The longest decay holds its level, extreme settings under full-scale
 * noise stay finite, the output does not depend on the block length or on
 * in-place processing, and the bank is the sum of its strings, with the
 * string tuned to the input ringing on after it stops.
 */
class EksStringTestPatch : public TestPatch {
public:
  typedef std::complex<double> cd;
  static constexpr float SR = 48000;

  static double noteFrequency(int note){
    return 440.0 * pow(2.0, (note - 69) / 12.0);
  }

  // n samples of the string, in blocks of len, the input in (or none)
  static void render(EksString* s, float* y, size_t n, size_t len = 32, const float* in = nullptr){
    for(size_t i = 0; i < n; i += len){
      size_t k = min(len, n - i);
      s->process(in ? in + i : nullptr, y + i, k);
    }
  }

  // DFT of y[from, from + w) at f Hz, 4-term Blackman-Harris window,
  // normalised so a sinusoid of amplitude a gives |X| = a / 2
  static cd dft(const float* y, size_t from, size_t w, double f){
    cd sum = 0;
    double norm = 0;
    for(size_t i = 0; i < w; ++i){
      double x = 2 * M_PI * i / (w - 1);
      double win = 0.35875 - 0.48829 * cos(x) + 0.14128 * cos(2 * x) - 0.01168 * cos(3 * x);
      double ph = -2 * M_PI * f * (from + i) / SR;
      sum += win * (double)y[from + i] * cd(cos(ph), sin(ph));
      norm += win;
    }
    return sum / norm;
  }

  // Frequency of the component near f from its phase advance over gap samples
  static double phaseFrequency(const float* y, size_t from, size_t w, size_t gap, double f){
    cd a = dft(y, from, w, f), b = dft(y, from + gap, w, f);
    double d = std::arg(b / a);
    return f + d * SR / (2 * M_PI * gap);
  }

  static double cents(double f, double ref){
    return 1200 * log2(f / ref);
  }

  // A window of 16 periods of f0, for partials f0 apart
  static size_t windowFor(double f0){
    return max((size_t)(16 * SR / f0), (size_t)256);
  }

  // The loop's gain and group delay at w (rad/sample), from the design's
  // filters: rho, S, the brightness pole, eta and the integer delay M,
  // which the test recovers from the period and the phase delays at w0
  struct Loop {
    double rho, S, b, eta, M;
    static double argOf(cd z){ return std::arg(z); }
    cd hd(double w) const { return rho * ((1 - S) + S * std::polar(1.0, -w)); }
    cd hb(double w) const { return (1 - b) / (1.0 - b * std::polar(1.0, -w)); }
    cd ha(double w) const { cd z1 = std::polar(1.0, -w); return (eta + z1) / (1.0 + eta * z1); }
    double gain(double w) const { return std::abs(hd(w) * hb(w)); }
    double phase(double w) const { return argOf(hd(w)) + argOf(hb(w)) + argOf(ha(w)) - w * M; }
    double groupDelay(double w) const {
      double h = 1e-6;
      double d = phase(w + h) - phase(w - h);
      // the integer part's phase can wrap; it is exactly -w M
      while(d > M_PI) d -= 2 * M_PI;
      while(d < -M_PI) d += 2 * M_PI;
      return -d / (2 * h);
    }
    static Loop of(EksString* s, double stretch){
      Loop l;
      l.rho = s->getRho();
      l.S = 0.5 * (1 - stretch);
      l.b = s->getBrightnessPole();
      l.eta = s->getEta();
      double P = s->getPeriod();
      double w0 = 2 * M_PI / P;
      double filters = -(argOf(l.hd(w0)) + argOf(l.hb(w0)) + argOf(l.ha(w0))) / w0;
      l.M = floor(P - filters + 0.5);
      return l;
    }
  };

  struct Setting {
    float stretch, brightness, position, direction, level;
  };

  static void apply(EksString* s, const Setting& c){
    s->setDecayStretch(c.stretch);
    s->setBrightness(c.brightness);
    s->setPickPosition(c.position);
    s->setPickDirection(c.direction);
  }

  // |partial k with the filter| / |partial k without|, the two strings the
  // same but for the change make() applies to the first
  template<class F>
  static double partialRatio(double f0, int k, F make, Setting base){
    EksString* a = EksString::create(SR);
    EksString* b = EksString::create(SR);
    a->setFrequency(f0);
    b->setFrequency(f0);
    a->setDecay(3);
    b->setDecay(3);
    apply(a, base);
    apply(b, base);
    make(a);
    a->pluck(base.level);
    b->pluck(1);
    size_t w = windowFor(f0);
    size_t from = (size_t)(0.05f * SR);
    size_t n = from + w;
    float* ya = new float[n];
    float* yb = new float[n];
    render(a, ya, n);
    render(b, yb, n);
    double r = std::abs(dft(ya, from, w, k * f0)) / std::abs(dft(yb, from, w, k * f0));
    delete[] ya;
    delete[] yb;
    EksString::destroy(a);
    EksString::destroy(b);
    return r;
  }

  EksStringTestPatch(){
    {
      TEST("EksString: every key A0 to C8 within 1 cent");
      const Setting settings[] = {
        {0, 1, 0, 0, 1},       // flat loss, no pick filters
        {0, 0.4f, 0.13f, 0.5f, 0.6f}, // Karplus-Strong average, dark, picked
        {1, 1, 0.5f, 0.9f, 1}, // no Hd loss, plucked mid-string, down-pick
        {0.5f, 0, 0.27f, 0, 0.3f}, // half stretch, darkest, soft
      };
      float* y = new float[200000];
      for(const Setting& c : settings){
        double worst = 0;
        int worstNote = 0;
        for(int note = 21; note <= 108; ++note){
          double f0 = noteFrequency(note);
          EksString* s = EksString::create(SR, 25);
          s->setFrequency(f0);
          s->setDecay(6);
          apply(s, c);
          s->pluck(c.level);
          size_t w = windowFor(f0);
          size_t gap = w / 2;
          size_t from = (size_t)(4 * SR / f0);
          size_t n = from + gap + w;
          REQUIRE(n <= 200000);
          render(s, y, n);
          double e = fabs(cents(phaseFrequency(y, from, w, gap, f0), f0));
          if(e > worst){
            worst = e;
            worstNote = note;
          }
          CHECK(e <= 1);
          EksString::destroy(s);
        }
        debugMessage("pitch: worst |cents|, note, stretch", (float)worst, (float)worstNote, c.stretch);
      }
      delete[] y;
    }

    {
      TEST("EksString: fundamental and partial T60 per the loop's design");
      const double notes[] = {110, 440, 1760};
      const Setting settings[] = {
        {0, 1, 0, 0, 1},
        {0.3f, 0.7f, 0, 0, 1},
        {1, 0.2f, 0, 0, 1},
      };
      const float t60 = 1.5f;
      double worstDecay = 0;
      int measuredPartials = 0, cappedStrings = 0;
      size_t n = (size_t)(1.2f * SR);
      float* y = new float[n];
      for(const Setting& c : settings){
        for(double f0 : notes){
          EksString* s = EksString::create(SR);
          s->setFrequency(f0);
          s->setDecay(t60);
          apply(s, c);
          s->pluck();
          render(s, y, n);
          Loop loop = Loop::of(s, c.stretch);
          size_t w = windowFor(f0);
          size_t t1 = (size_t)(4 * SR / f0);
          bool capped = s->getRho() >= EksString::MAX_RHO;
          cappedStrings += capped;
          for(int k : {1, 2, 3, 5}){
            if(k * f0 > 0.4 * SR)
              continue;
            double wk = 2 * M_PI * k * f0 / SR;
            double expected = -3 * loop.groupDelay(wk) / (SR * log10(loop.gain(wk)));
            if(k == 1 && !capped){
              CHECK(fabs(expected / t60 - 1) < 1e-3);
            }
            // measure over a 40 dB drop, from a partial not yet 60 dB down
            size_t gap = max((size_t)(expected * SR * 40 / 60), (size_t)64);
            if(60 * (double)(t1 + w) / SR / expected > 60 || t1 + gap + w > n)
              continue;
            double drop = 20 * log10(std::abs(dft(y, t1, w, k * f0)) / std::abs(dft(y, t1 + gap, w, k * f0)));
            double measured = 60 * gap / SR / drop;
            double err = fabs(measured / expected - 1);
            CHECK(err < 0.02);
            worstDecay = max(worstDecay, err);
            measuredPartials++;
            if(err >= 0.02)
              debugMessage("decay: f0 k, T60 measured, expected", (float)(f0 * 100 + k), (float)measured, (float)expected);
          }
          EksString::destroy(s);
        }
      }
      debugMessage("decay: worst T60 error, partials measured, strings at rho's cap",
                   (float)worstDecay, (float)measuredPartials, (float)cappedStrings);
      delete[] y;
    }

    {
      TEST("EksString: pick position comb notches harmonics k beta whole");
      const Setting base = {0, 1, 0, 0, 1};
      for(double f0 : {220.0, 146.83}){
        for(float beta : {0.25f, 0.2f}){
          for(int k = 1; k <= 10; ++k){
            double r = partialRatio(f0, k, [beta](EksString* s){ s->setPickPosition(beta); }, base);
            double expected = 2 * fabs(sin(M_PI * k * beta));
            if(expected < 1e-6){
              CHECK(20 * log10(r) < -40);
              if(20 * log10(r) >= -40)
                debugMessage("position: notch dB, k, beta", (float)(20 * log10(r)), (float)k, beta);
            }else{
              CHECK(fabs(20 * log10(r / expected)) < 0.2);
              if(fabs(20 * log10(r / expected)) >= 0.2)
                debugMessage("position: dB off, k, beta", (float)(20 * log10(r / expected)), (float)k, beta);
            }
          }
        }
      }
    }

    {
      TEST("EksString: pick direction and dynamics shape the excitation");
      const Setting base = {0.5f, 0.8f, 0, 0, 1};
      double f0 = 196;
      double P = SR / f0;
      for(int k : {1, 2, 4, 8, 16}){
        double w = 2 * M_PI * k * f0 / SR;
        cd z1 = std::polar(1.0, -w);
        float p = 0.7f;
        double r = partialRatio(f0, k, [p](EksString* s){ s->setPickDirection(p); }, base);
        double expected = std::abs((1.0 - p) / (1.0 - (double)p * z1));
        CHECK(fabs(20 * log10(r / expected)) < 0.1);
        Setting soft = base;
        soft.level = 0.3f;
        r = partialRatio(f0, k, [](EksString*){}, soft);
        double lp = exp(-2 * M_PI / P);
        double L = soft.level;
        expected = std::abs(pow(L, 4.0 / 3) + (1 - L) * (1 - lp) / (1.0 - lp * z1));
        CHECK(fabs(20 * log10(r / expected)) < 0.1);
        if(fabs(20 * log10(r / expected)) >= 0.1)
          debugMessage("dynamics: k, ratio, expected", (float)k, (float)r, (float)expected);
      }
    }

    {
      TEST("EksString: the longest decay holds its level for 30 s");
      for(double f0 : {55.0, 440.0, 3520.0}){
        EksString* s = EksString::create(SR);
        s->setFrequency(f0);
        s->setDecay(0);
        s->setDecayStretch(1);
        s->pluck();
        size_t w = windowFor(f0);
        float* y = new float[w];
        float* skip = new float[4800];
        render(s, y, w);
        double a = std::abs(dft(y, 0, w, f0));
        for(int i = 0; i < 300; ++i)
          render(s, skip, 4800);
        render(s, y, w);
        double b = std::abs(dft(y, 0, w, f0));
        double change = 20 * log10(b / a);
        // rho's cap and the filters' loss at w0, once per loop delay
        Loop loop = Loop::of(s, 1);
        double w0 = 2 * M_PI * f0 / SR;
        double expected = 20 * log10(loop.gain(w0)) * SR / loop.groupDelay(w0) * (30 + (double)w / SR);
        CHECK(change <= 0.01);
        CHECK(fabs(change - expected) < 0.05);
        debugMessage("lossless: f0, dB change, expected", (float)f0, (float)change, (float)expected);
        delete[] y;
        delete[] skip;
        EksString::destroy(s);
      }
    }

    {
      TEST("EksString: finite under full-scale noise at extreme settings");
      size_t n = 10 * (size_t)SR;
      float* in = new float[n];
      float* y = new float[n];
      uint32_t seed = 1;
      for(size_t i = 0; i < n; ++i){
        seed = seed * 1664525u + 1013904223u;
        in[i] = (int32_t)seed * (1.0f / 2147483648.0f);
      }
      const float freqs[] = {20, 27.5f, 1000, 12000, 30000};
      for(float f : freqs){
        for(float stretch : {0.0f, 1.0f}){
          for(float bright : {0.0f, 1.0f}){
            EksString* s = EksString::create(SR, 20);
            s->setFrequency(f);
            s->setDecay(10);
            s->setDecayStretch(stretch);
            s->setBrightness(bright);
            s->setPickPosition(0.5f);
            s->setPickDirection(0.95f);
            render(s, y, n, 32, in);
            bool finite = true;
            double peak = 0;
            for(size_t i = 0; i < n; ++i){
              finite = finite && std::isfinite(y[i]);
              peak = max(peak, (double)fabsf(y[i]));
            }
            CHECK(finite);
            if(!finite || peak >= 1e5)
              debugMessage("noise: f, stretch, brightness", f, stretch, bright);
            // the steady resonance gain of a 10 s T60 loop is at most ~1/(1 - g)
            CHECK(peak < 1e5);
            CHECK(s->getFrequency() <= SR / 4);
            EksString::destroy(s);
          }
        }
      }
      delete[] in;
      delete[] y;
    }

    {
      TEST("EksString: block length and in-place processing do not change the output");
      size_t n = 9600;
      float* in = new float[n];
      for(size_t i = 0; i < n; ++i)
        in[i] = i < 300 ? sinf(0.05f * i) : 0;
      float* ref = new float[n];
      float* y = new float[n];
      EksString* s = EksString::create(SR);
      s->setFrequency(311);
      s->setPickPosition(0.21f);
      s->setPickDirection(0.4f);
      s->setBrightness(0.6f);
      s->setDecayStretch(0.3f);
      s->setSeed(7);
      s->pluck(0.8f);
      render(s, ref, n, 32, in);
      for(size_t len : {1, 7, 64, 128}){
        s->reset();
        s->setSeed(7);
        s->pluck(0.8f);
        render(s, y, n, len, in);
        CHECK(memcmp(ref, y, n * sizeof(float)) == 0);
      }
      s->reset();
      s->setSeed(7);
      s->pluck(0.8f);
      memcpy(y, in, n * sizeof(float));
      render(s, y, n, 32, y);
      CHECK(memcmp(ref, y, n * sizeof(float)) == 0);
      delete[] in;
      delete[] ref;
      delete[] y;
      EksString::destroy(s);
    }

    {
      TEST("EksStringBank: the sum of its strings; the tuned string rings on");
      const float freqs[] = {220, 293.66f, 311.13f};
      EksStringBank* bank = EksStringBank::create(SR, 3, 20, 64);
      EksString* single[3];
      for(int k = 0; k < 3; ++k){
        bank->getString(k)->setFrequency(freqs[k]);
        bank->getString(k)->setDecay(2);
        single[k] = EksString::create(SR, 20);
        single[k]->setFrequency(freqs[k]);
        single[k]->setDecay(2);
      }
      bank->setCoupling(0.01f);
      bank->setOutputGain(0.5f);
      size_t on = 24000, n = 72000;
      float* in = new float[n];
      for(size_t i = 0; i < n; ++i)
        in[i] = i < on ? sinf(2 * (float)M_PI * 220 * i / SR) : 0;
      float* y = new float[n];
      // in 100-sample calls: more than maxBlock, so chunked
      for(size_t i = 0; i < n; i += 100)
        bank->process(in + i, y + i, min((size_t)100, n - i));
      float* sum = new float[n];
      float* feed = new float[100];
      float* tmp = new float[100];
      for(size_t i = 0; i < n; i += 64){
        size_t len = min((size_t)64, n - i);
        memset(sum + i, 0, len * sizeof(float));
        for(size_t j = 0; j < len; ++j)
          feed[j] = 0.01f * in[i + j];
        for(int k = 0; k < 3; ++k){
          single[k]->process(feed, tmp, len);
          for(size_t j = 0; j < len; ++j)
            sum[i + j] += 0.5f * tmp[j];
        }
      }
      CHECK(memcmp(sum, y, n * sizeof(float)) == 0);
      size_t w = windowFor(220);
      double a220 = std::abs(dft(y, on + 4800, w, 220));
      double a294 = std::abs(dft(y, on + 4800, w, 293.66));
      double a311 = std::abs(dft(y, on + 4800, w, 311.13));
      CHECK(20 * log10(a220 / a294) > 30);
      CHECK(20 * log10(a220 / a311) > 30);
      debugMessage("bank: 220 over 294 and 311 Hz after the input, dB",
                   (float)(20 * log10(a220 / a294)), (float)(20 * log10(a220 / a311)));
      // in place
      bank->reset();
      memcpy(sum, in, n * sizeof(float));
      for(size_t i = 0; i < n; i += 100)
        bank->process(sum + i, sum + i, min((size_t)100, n - i));
      CHECK(memcmp(sum, y, n * sizeof(float)) == 0);
      delete[] in;
      delete[] y;
      delete[] sum;
      delete[] feed;
      delete[] tmp;
      for(int k = 0; k < 3; ++k)
        EksString::destroy(single[k]);
      EksStringBank::destroy(bank);
    }
  }
};
