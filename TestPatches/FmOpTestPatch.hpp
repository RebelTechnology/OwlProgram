#include "TestPatch.hpp"
#include "FmOp.h"

/*
 * Unit test for FmOp.h.
 *
 * Known answers: a two-operator tone's sidebands against the Bessel
 * functions J_k(I), from the operators alone and through a voice whose
 * index comes from the output level curve; the output and envelope level
 * curves against the DX7 tables (an output level step is an eighth of an
 * octave, 0.753 dB, with the table below 20; two envelope level steps are
 * a quarter octave); attack and decay
 * times against msfa's envelope (env.cc built and run at 44.1 kHz with its
 * 64-sample blocks), and the keyboard rate, level and velocity scaling
 * laws; every algorithm's routing and feedback, each of the 64 operator
 * subsets, against a double-precision network built from the DX7's
 * algorithm chart; feedback bounded and steady at every level and pitch;
 * the index limit's Carson reach; the sysex parser against an independent
 * packer. The LFO: its rate per speed and its PMD/PMS pitch depth against
 * figures rendered by msfa, the delay against msfa's two rates,
 * the waves and key sync, and the AMD/AMS depth in dB. The feedback
 * modes: the DX7 and oversampled modes' harmonics against msfa's, feedback
 * 6's aliasing in each mode, and the spectrum limit's index against the
 * Bessel harmonics of self-PM.
 */
class FmOpTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;
  // an output level step: an eighth of an octave
  static constexpr double STEP_DB = 6.0205999 / 8;

  // |sum y[i] e^(-j w i)| 2 / n: a tone's amplitude, exact for whole
  // periods in the window
  static double toneAmp(const float* y, size_t n, double f, double sr){
    double re = 0, im = 0;
    for(size_t i = 0; i < n; ++i){
      double w = 2 * M_PI * f * (double)i / sr;
      re += y[i] * cos(w);
      im -= y[i] * sin(w);
    }
    return 2 * sqrt(re * re + im * im) / n;
  }

  // J_n(x) by its power series, for x <= 10
  static double besselJ(int n, double x){
    if(n < 0)
      return (n & 1 ? -1 : 1) * besselJ(-n, x);
    double term = 1;
    for(int i = 1; i <= n; ++i)
      term *= x / 2 / i;
    double sum = term;
    for(int k = 1; k < 80; ++k){
      term *= -(x / 2) * (x / 2) / (k * (double)(k + n));
      sum += term;
    }
    return sum;
  }

  static double db(double x){
    return 20 * log10(max(x, 1e-30));
  }

  // The DX7 algorithm chart: modulations as <modulator><carrier> pairs,
  // the carriers, and the feedback as <to><from>
  struct Chart {
    const char* edges;
    const char* carriers;
    const char* fb;
  };
  static const Chart& chart(int a){
    static const Chart c[32] = {
      {"21 43 54 65", "13", "66"},          // 1
      {"21 43 54 65", "13", "22"},          // 2
      {"21 32 54 65", "14", "66"},          // 3
      {"21 32 54 65", "14", "64"},          // 4
      {"21 43 65", "135", "66"},            // 5
      {"21 43 65", "135", "65"},            // 6
      {"21 43 53 65", "13", "66"},          // 7
      {"21 43 53 65", "13", "44"},          // 8
      {"21 43 53 65", "13", "22"},          // 9
      {"21 32 54 64", "14", "33"},          // 10
      {"21 32 54 64", "14", "66"},          // 11
      {"21 43 53 63", "13", "22"},          // 12
      {"21 43 53 63", "13", "66"},          // 13
      {"21 43 54 64", "13", "66"},          // 14
      {"21 43 54 64", "13", "22"},          // 15
      {"21 31 51 43 65", "1", "66"},        // 16
      {"21 31 51 43 65", "1", "22"},        // 17
      {"21 31 41 54 65", "1", "33"},        // 18
      {"21 32 64 65", "145", "66"},         // 19
      {"31 32 54 64", "124", "33"},         // 20
      {"31 32 64 65", "1245", "33"},        // 21
      {"21 63 64 65", "1345", "66"},        // 22
      {"32 64 65", "1245", "66"},           // 23
      {"63 64 65", "12345", "66"},          // 24
      {"64 65", "12345", "66"},             // 25
      {"32 54 64", "124", "66"},            // 26
      {"32 54 64", "124", "33"},            // 27
      {"21 43 54", "136", "55"},            // 28
      {"43 65", "1235", "66"},              // 29
      {"43 54", "1236", "55"},              // 30
      {"65", "12345", "66"},                // 31
      {"", "123456", "66"},                 // 32
    };
    return c[a];
  }

  // The chart's network in double precision: operators at gains g (0 for
  // off), the phases the FmOps' own, modulation scale 2 cycles a unit,
  // feedback fbs cycles a unit of the mean of two outputs
  static void reference(int a, const FmOp* ops0, const double* g, double fbs, double* out, size_t n){
    const Chart& c = chart(a);
    bool mod[7][7] = {};
    for(const char* e = c.edges; e[0] && e[1]; e += e[2] ? 3 : 2)
      mod[e[0] - '0'][e[1] - '0'] = true;
    bool car[7] = {};
    for(const char* e = c.carriers; *e; ++e)
      car[*e - '0'] = true;
    int fbTo = c.fb[0] - '0', fbFrom = c.fb[1] - '0';
    uint32_t phase[7];
    for(int k = 1; k <= 6; ++k)
      phase[k] = ops0[k - 1].phase;
    double fb0 = 0, fb1 = 0;
    for(size_t i = 0; i < n; ++i){
      double y[7] = {};
      for(int k = 6; k >= 1; --k){
        if(g[k - 1] > 0){
          double pm = 0;
          for(int m = 1; m <= 6; ++m)
            if(mod[m][k])
              pm += 2 * y[m];
          if(k == fbTo)
            pm += fbs * 0.5 * (fb0 + fb1);
          y[k] = g[k - 1] * sin(2 * M_PI * (phase[k] / 4294967296.0 + pm));
        }
        phase[k] += ops0[k - 1].inc;
      }
      fb0 = fb1;
      fb1 = y[fbFrom];
      out[i] = 0;
      for(int k = 1; k <= 6; ++k)
        if(car[k])
          out[i] += y[k];
    }
  }

  // A patch of algorithm alg (1-32) with every operator at ratio 1, rates
  // and levels 99, the given output levels
  static FmPatch flatPatch(int alg, const uint8_t ol[6]){
    FmPatch p;
    p.init();
    p.algorithm = alg - 1;
    for(int k = 0; k < 6; ++k){
      p.op[k].outputLevel = ol[k];
      p.op[k].level[3] = 0;
    }
    return p;
  }

  // An independent DX7 VMEM packer (the DX7 manual's bulk format)
  static void pack(const uint8_t* v, uint8_t* b){
    for(int s = 0; s < 6; ++s){
      const uint8_t* o = v + 21 * s;
      uint8_t* d = b + 17 * s;
      for(int i = 0; i < 11; ++i)
        d[i] = o[i];
      d[11] = (uint8_t)(o[11] | (o[12] << 2));
      d[12] = (uint8_t)(o[13] | (o[20] << 3));
      d[13] = (uint8_t)(o[14] | (o[15] << 2));
      d[14] = o[16];
      d[15] = (uint8_t)(o[17] | (o[18] << 1));
      d[16] = o[19];
    }
    for(int i = 0; i < 9; ++i)
      b[102 + i] = v[126 + i];
    b[111] = (uint8_t)(v[135] | (v[136] << 3));
    for(int i = 0; i < 4; ++i)
      b[112 + i] = v[137 + i];
    b[116] = (uint8_t)(v[141] | (v[142] << 1) | (v[143] << 4));
    for(int i = 0; i < 11; ++i)
      b[117 + i] = v[144 + i];
  }

  // A VCED voice with every parameter at a distinct in-range value
  static void vcedPattern(uint8_t* v, int seed){
    static const uint8_t range[21] = {99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
                                      3, 3, 7, 3, 7, 99, 1, 31, 99, 14};
    for(int s = 0; s < 6; ++s)
      for(int i = 0; i < 21; ++i)
        v[21 * s + i] = (uint8_t)((seed * 7 + s * 13 + i * 5) % (range[i] + 1));
    static const uint8_t global[19] = {99, 99, 99, 99, 99, 99, 99, 99, 31, 7, 1,
                                       99, 99, 99, 99, 1, 5, 7, 48};
    for(int i = 0; i < 19; ++i)
      v[126 + i] = (uint8_t)((seed * 11 + i * 3) % (global[i] + 1));
    for(int i = 0; i < 10; ++i)
      v[145 + i] = (uint8_t)('A' + (seed + i) % 26);
  }

  static bool sameAsVced(const FmPatch& p, const uint8_t* v){
    for(int s = 0; s < 6; ++s){
      const FmOperatorParams& o = p.op[5 - s];
      const uint8_t* d = v + 21 * s;
      for(int i = 0; i < 4; ++i)
        if(o.rate[i] != d[i] || o.level[i] != d[4 + i])
          return false;
      const uint8_t f[13] = {o.breakPoint, o.leftDepth, o.rightDepth, o.leftCurve, o.rightCurve,
                             o.rateScaling, o.ampModSens, o.velocitySens, o.outputLevel, o.fixed,
                             o.coarse, o.fine, o.detune};
      for(int i = 0; i < 13; ++i)
        if(f[i] != d[8 + i])
          return false;
    }
    for(int i = 0; i < 4; ++i)
      if(p.pitchRate[i] != v[126 + i] || p.pitchLevel[i] != v[130 + i])
        return false;
    const uint8_t g[11] = {p.algorithm, p.feedback, p.oscSync, p.lfoSpeed, p.lfoDelay,
                           p.lfoPitchDepth, p.lfoAmpDepth, p.lfoSync, p.lfoWave,
                           p.pitchModSens, p.transpose};
    for(int i = 0; i < 11; ++i)
      if(g[i] != v[134 + i])
        return false;
    return memcmp(p.name, v + 145, 10) == 0 && p.name[10] == 0;
  }

  // The steady gain of operator 1 of a held voice
  static float heldGain(FmVoice* v, size_t samples){
    float* y = new float[samples];
    v->generate(FloatArray(y, samples));
    delete[] y;
    return v->getOperatorGain(0);
  }

  FmOpTestPatch(){
    FmSineTable* table = FmSineTable::create();
    {
      TEST("FmSineTable: within 4.7e-6 of sin");
      double worst = 0;
      for(uint32_t p = 0; p < (1u << 24); p += 977)
        worst = max(worst, fabs(table->lookup(p) - sin(2 * M_PI * p / 16777216.0)));
      CHECK(worst < 4.8e-6);
      if(worst >= 4.8e-6)
        debugMessage("worst", (float)worst);
    }
    {
      TEST("FmOp: two-operator sidebands within 0.05 dB of J_k(I)");
      // carrier 8 kHz, modulator 400 Hz: every sideband to +-15 inside
      // (0, fs/2), on whole periods of a 1 s window
      const size_t n = 48000;
      float* mod = new float[n];
      float* y = new float[n];
      const float idx[] = {1, 2, 5};
      double worst = 0, worstPower = 0;
      for(float I : idx){
        FmOp m, c;
        m.setFrequency(400, SR);
        c.setFrequency(8000, SR);
        float g = I / (2 * (float)M_PI * FmAlgo::MOD_CYCLES);
        m.render(table, mod, NULL, 0, 0, g, g, n);
        c.render(table, y, mod, FmAlgo::MOD_CYCLES, FmAlgo::MOD_CYCLES, 1, 1, n);
        double power = 0;
        for(int k = -15; k <= 15; ++k){
          double a = toneAmp(y, n, 8000 + 400.0 * k, SR);
          double j = fabs(besselJ(k, I));
          power += a * a;
          if(j > 1e-3){
            worst = max(worst, fabs(db(a) - db(j)));
            if(fabs(db(a) - db(j)) > 0.05)
              debugMessage("I, k, dB error", I, (float)k, (float)(db(a) - db(j)));
          }
        }
        // the sidebands hold all of the tone's power: sum J_k^2 = 1
        worstPower = max(worstPower, fabs(power - 1));
      }
      CHECK(worst < 0.05);
      CHECK(worstPower < 1e-4);
      delete[] mod;
      delete[] y;
    }
    {
      TEST("FmVoice: output levels 75, 83, 91 give indices pi/2, pi, 2 pi");
      // algorithm 1, op 2 (ratio 1) on op 1 (ratio 16) at A4: sidebands
      // at (16 + k) 440 Hz
      const size_t n = 48000, skip = 4800;
      float* y = new float[n + skip];
      const uint8_t levels[] = {75, 83, 91};
      const double idx[] = {M_PI / 2, M_PI, 2 * M_PI};
      double worst = 0;
      for(int t = 0; t < 3; ++t){
        uint8_t ol[6] = {99, levels[t], 0, 0, 0, 0};
        FmPatch p = flatPatch(1, ol);
        p.op[0].coarse = 16;
        FmVoice* v = FmVoice::create(SR, 32, table);
        v->setPatch(p);
        v->noteOn(69, 127);
        v->generate(FloatArray(y, n + skip));
        for(int k = -10; k <= 10; ++k){
          double a = toneAmp(y + skip, n, 440.0 * (16 + k), SR);
          double j = fabs(besselJ(k, idx[t]));
          if(j > 1e-3){
            worst = max(worst, fabs(db(a) - db(j)));
            if(fabs(db(a) - db(j)) > 0.05)
              debugMessage("OL, k, dB error", (float)levels[t], (float)k, (float)(db(a) - db(j)));
          }
        }
        FmVoice::destroy(v);
      }
      CHECK(worst < 0.05);
      delete[] y;
    }
    {
      TEST("FmEnvelope: output level curve, 0.753 dB a step and the DX7 table below 20");
      // the DX7 output level on its internal 0-127 scale
      const int low[20] = {0, 5, 9, 13, 17, 20, 23, 25, 27, 29, 31, 33, 35, 37, 39, 41, 42, 43, 45, 46};
      double worst = 0;
      for(int ol = 0; ol <= 99; ++ol){
        int s = ol < 20 ? low[ol] : ol + 28;
        double want = STEP_DB * (s - 127);
        uint8_t l6[6] = {(uint8_t)ol, 0, 0, 0, 0, 0};
        FmVoice* v = FmVoice::create(SR, 32, table);
        v->setPatch(flatPatch(32, l6));
        v->noteOn(60, 127);
        float g = heldGain(v, 4800);
        // below -89.5 dB the operator is off
        if(want > -89.5)
          worst = max(worst, fabs(db(g) - want));
        else
          CHECK(g < FmAlgo::GAIN_THRESHOLD);
        FmVoice::destroy(v);
      }
      CHECK(worst < 0.001);
      if(worst >= 0.001)
        debugMessage("worst dB", (float)worst);
    }
    {
      TEST("FmEnvelope: envelope levels, 1.505 dB per two steps");
      const int low[20] = {0, 5, 9, 13, 17, 20, 23, 25, 27, 29, 31, 33, 35, 37, 39, 41, 42, 43, 45, 46};
      double worst = 0;
      for(int l = 0; l <= 99; l += 3){
        int s = l < 20 ? low[l] : l + 28;
        double want = 2 * STEP_DB * ((s >> 1) - 63);
        uint8_t ol[6] = {99, 0, 0, 0, 0, 0};
        FmPatch p = flatPatch(32, ol);
        p.op[0].level[2] = (uint8_t)l;
        FmVoice* v = FmVoice::create(SR, 32, table);
        v->setPatch(p);
        v->noteOn(60, 127);
        float g = heldGain(v, 9600);
        if(want > -89.5)
          worst = max(worst, fabs(db(g) - want));
        FmVoice::destroy(v);
      }
      CHECK(worst < 0.001);
    }
    {
      TEST("FmEnvelope: attack and decay times against msfa at 44.1 kHz");
      // blocks of 64 samples from level 0 to 99 (attack) and from 99 to the
      // floor (decay), operator level 127 << 5, no rate scaling: msfa's
      // env.cc
      const int rates[] = {10, 20, 30, 40, 50, 60, 70, 80, 90, 99};
      const int attack[] = {10150, 3806, 1087, 380, 118, 39, 14, 4, 1, 1};
      const int decay[] = {81580, 30593, 8742, 3061, 957, 320, 121, 36, 13, 12};
      int mismatches = 0;
      for(int i = 0; i < 10; ++i){
        for(int mode = 0; mode < 2; ++mode){
          uint8_t r[4] = {(uint8_t)(mode ? 99 : rates[i]), (uint8_t)(mode ? rates[i] : 99), 99, 99};
          uint8_t l[4] = {99, (uint8_t)(mode ? 0 : 99), (uint8_t)(mode ? 0 : 99), 0};
          FmEnvelope e;
          e.setSampleRate(44100);
          e.setup(r, l, 127 << 5, 0);
          e.keyOn();
          int blocks = -1;
          for(int b = 0; b < 200000; ++b){
            float x = e.process(64);
            if((mode == 0 && x >= FmEnvelope::FULL) || (mode == 1 && b > 10 && x <= FmEnvelope::FLOOR)){
              blocks = b + 1;
              break;
            }
          }
          int want = mode ? decay[i] : attack[i];
          if(blocks != want){
            mismatches++;
            debugMessage("mode, rate, blocks", (float)mode, (float)rates[i], (float)blocks);
          }
        }
      }
      CHECK_EQUAL(mismatches, 0);
    }
    {
      TEST("FmEnvelope: decay times at 48 kHz in 32-sample blocks within 0.5%");
      const int rates[] = {20, 40, 60, 80};
      const int decay[] = {30593, 3061, 320, 36};
      double worst = 0;
      for(int i = 0; i < 4; ++i){
        uint8_t r[4] = {99, (uint8_t)rates[i], 99, 99};
        uint8_t l[4] = {99, 0, 0, 0};
        FmEnvelope e;
        e.setSampleRate(SR);
        e.setup(r, l, 127 << 5, 0);
        e.keyOn();
        size_t samples = 0;
        for(int b = 0; b < 400000; ++b){
          float x = e.process(32);
          samples += 32;
          if(b > 10 && x <= FmEnvelope::FLOOR)
            break;
        }
        double t = samples / SR, want = decay[i] * 64 / 44100.0;
        // a stage moves on a block after its target, so allow a block
        worst = max(worst, fabs(t - want) / want - 64 / 44100.0 / want);
      }
      CHECK(worst < 0.005);
    }
    {
      TEST("FmEnvelope: release from the sustain level, key-off and retrigger");
      uint8_t r[4] = {99, 99, 99, 50};
      uint8_t l[4] = {99, 99, 80, 0};
      FmEnvelope e;
      e.setSampleRate(SR);
      e.setup(r, l, 127 << 5, 0);
      e.keyOn();
      for(int b = 0; b < 100; ++b)
        e.process(32);
      CHECK_EQUAL(e.getStage(), 3);
      CHECK_CLOSE(e.getLevel(), FmEnvelope::targetLevel(80, 127 << 5), 0.01f);
      e.keyOff();
      float before = e.getLevel();
      e.process(32);
      CHECK(e.getLevel() < before);
      // a retrigger rises from where the release is, not from 0
      float at = e.getLevel();
      e.keyOn();
      e.process(32);
      CHECK(e.getLevel() > at);
    }
    {
      TEST("FmVoice: keyboard rate scaling, level scaling and velocity");
      // rate scaling: sensitivity 7, key 96: x = 96 / 3 - 7 = 25, qrate + 21
      CHECK_EQUAL(FmVoice::rateScaling(96, 7), 21);
      CHECK_EQUAL(FmVoice::rateScaling(21, 7), 0);
      CHECK_EQUAL(FmVoice::rateScaling(120, 3), 11);
      // four qrate steps double the rate
      CHECK_CLOSE(FmEnvelope::rateIncrement(40, 4) / FmEnvelope::rateIncrement(40, 0), 2.0f, 1e-6f);
      // level scaling: break point 39 (key 56 + 17 = 73 is the first group
      // of the right side), -LIN depth 99: 3 groups right = (3 99 329) >> 12
      FmOperatorParams o = {};
      o.breakPoint = 39;
      o.leftDepth = 50;
      o.rightDepth = 99;
      o.leftCurve = 2;
      o.rightCurve = 0;
      CHECK_EQUAL(FmVoice::levelScaling(39 + 17 + 9, o), -23);
      CHECK_EQUAL(FmVoice::levelScaling(39 + 17, o), 0);
      // +EXP left, 12 groups down: (16 50 329) >> 15 = 8
      CHECK_EQUAL(FmVoice::levelScaling(39 + 17 - 36, o), 8);
      // velocity: sensitivity 0 adds nothing; 7 at 127 (table 254) adds 7
      // steps, at 64 (table 206) takes 14 away
      CHECK_EQUAL(FmVoice::velocityScaling(1, 0), 0);
      CHECK_EQUAL(FmVoice::velocityScaling(127, 7), 7 * 32);
      CHECK_EQUAL(FmVoice::velocityScaling(64, 7), -14 * 32);
      // the voice level follows it: velocity 64 against 127, sensitivity 7
      uint8_t ol[6] = {90, 0, 0, 0, 0, 0};
      FmPatch p = flatPatch(32, ol);
      p.op[0].velocitySens = 7;
      FmVoice* v = FmVoice::create(SR, 32, table);
      v->setPatch(p);
      v->noteOn(60, 127);
      float loud = heldGain(v, 4800);
      v->noteOn(60, 64);
      float soft = heldGain(v, 4800);
      CHECK_CLOSE(db(soft) - db(loud), -21 * STEP_DB, 0.001);
      FmVoice::destroy(v);
    }
    {
      TEST("FmVoice: ratio, fixed and detuned frequencies");
      FmOperatorParams o = {};
      o.coarse = 0;
      o.detune = 7;
      CHECK_CLOSE(FmVoice::operatorFrequency(69, o), 220.0f, 0.001f);
      o.coarse = 3;
      o.fine = 50;
      CHECK_CLOSE(FmVoice::operatorFrequency(57, o), 220 * 3 * 1.5f, 0.01f);
      o.fixed = 1;
      o.coarse = 2;
      o.fine = 0;
      CHECK_CLOSE(FmVoice::operatorFrequency(10, o), 100.0f, 0.001f);
      o.fine = 99;
      CHECK_CLOSE(FmVoice::operatorFrequency(10, o), 100 * powf(10, 0.99f), 0.01f);
      o.fixed = 0;
      o.coarse = 1;
      o.fine = 0;
      o.detune = 14;
      // +7 steps of 12606 / 2^24 octaves: 6.31 cents
      CHECK_CLOSE(1200 * log2(FmVoice::operatorFrequency(69, o) / 440.0), 7 * 12606 * 1200 / 16777216.0, 0.01);
    }
    {
      TEST("FmPitchEnvelope: levels and rates");
      CHECK_EQUAL(FmPitchEnvelope::octaves(50), 0.0f);
      CHECK_CLOSE(FmPitchEnvelope::octaves(0), -4.0f, 1e-6f);
      CHECK_CLOSE(FmPitchEnvelope::octaves(99), 127 / 32.0f, 1e-6f);
      // from level 99 (+3.97 octaves, the start) to 50 at rate 50: 41 / 21.3 octaves a second
      uint8_t r[4] = {50, 99, 99, 99};
      uint8_t l[4] = {50, 50, 50, 99};
      FmPitchEnvelope e;
      e.setSampleRate(SR);
      e.setup(r, l);
      e.keyOn();
      CHECK_CLOSE(e.getLevel(), 127 / 32.0f, 1e-6f);
      e.process(48000);
      CHECK_CLOSE(e.getLevel(), 127 / 32.0f - 41 / 21.3f, 1e-4f);
    }
    {
      TEST("FmAlgo: each algorithm and operator subset against the DX7 chart");
      const size_t n = 256;
      FmAlgo* algo = FmAlgo::create(n);
      float* out = new float[n];
      float* ref = new float[n];
      double* refd = new double[n];
      const float hz[6] = {440, 660, 553, 1210, 377, 880};
      double worst = 0, worstPaths = 0;
      int bad = 0;
      for(int a = 0; a < 32; ++a){
        algo->setAlgorithm(a);
        for(int set = 1; set < 64; ++set){
          FmOp ops[6], ops2[6];
          float g[6], am[6];
          double gd[6];
          for(int k = 0; k < 6; ++k){
            ops[k].setFrequency(hz[k], SR);
            ops[k].phase = (uint32_t)k * 0x12345678u;
            ops2[k] = ops[k];
            g[k] = (set >> k) & 1 ? 0.05f + 0.02f * k : 0;
            gd[k] = g[k];
            am[k] = FmAlgo::MOD_CYCLES;
          }
          reference(a, ops, gd, 0.125, refd, n);
          algo->reset();
          algo->process(ops, table, g, g, am, am, 0.125f, 0.125f, out, n);
          algo->reset();
          algo->processSampleMajor(ops2, table, g, g, am, am, 0.125f, 0.125f, ref, n);
          double e = 0, ep = 0;
          for(size_t i = 0; i < n; ++i){
            e = max(e, fabs(out[i] - refd[i]));
            ep = max(ep, (double)fabs(out[i] - ref[i]));
          }
          if(e > 1e-4){
            bad++;
            if(bad < 5)
              debugMessage("algorithm, subset, error", (float)(a + 1), (float)set, (float)e);
          }
          worst = max(worst, e);
          worstPaths = max(worstPaths, ep);
          for(int k = 0; k < 6; ++k)
            CHECK_EQUAL(ops[k].phase, ops2[k].phase);
        }
      }
      CHECK_EQUAL(bad, 0);
      CHECK(worstPaths < 1e-5);
      if(worstPaths >= 1e-5)
        debugMessage("op-major against sample-major", (float)worstPaths);
      FmAlgo::destroy(algo);
      delete[] out;
      delete[] ref;
      delete[] refd;
    }
    {
      TEST("FmAlgo: the routing table's carriers and feedback match the chart");
      for(int a = 0; a < 32; ++a){
        const FmAlgo::Routing& r = FmAlgo::routing(a);
        const Chart& c = chart(a);
        uint8_t car = 0;
        for(const char* e = c.carriers; *e; ++e)
          car |= 1 << (*e - '1');
        CHECK_EQUAL(r.carriers, car);
        CHECK_EQUAL(r.fbTo, c.fb[0] - '0');
        CHECK_EQUAL(r.fbFrom, c.fb[1] - '0');
        CHECK_EQUAL(FmAlgo::carrierCount(a), (int)strlen(c.carriers));
      }
    }
    {
      TEST("FmAlgo: feedback bounded and steady at every level");
      const size_t n = 48000;
      float* y = new float[n];
      FmAlgo* algo = FmAlgo::create(32);
      algo->setAlgorithm(31);
      // even frequencies: whole periods in each half second
      const float hz[] = {26, 110, 440, 1760, 7040, 15000};
      bool finite = true;
      double peak = 0, drift = 0;
      for(int fb = 0; fb <= 7; ++fb){
        for(float f : hz){
          FmOp ops[6];
          ops[5].setFrequency(f, SR);
          float g[6] = {0, 0, 0, 0, 0, 1}, am[6];
          for(int k = 0; k < 6; ++k)
            am[k] = FmAlgo::MOD_CYCLES;
          float s = FmVoice::feedbackScale(fb);
          algo->reset();
          for(size_t i = 0; i < n; i += 32)
            algo->process(ops, table, g, g, am, am, s, s, y + i, 32);
          double e1 = 0, e2 = 0;
          for(size_t i = 0; i < n; ++i){
            if(!(fabsf(y[i]) <= 1.0f + 1e-6f))
              finite = false;
            peak = max(peak, (double)fabsf(y[i]));
            (i < n / 2 ? e1 : e2) += (double)y[i] * y[i];
          }
          drift = max(drift, fabs(10 * log10(e2 / e1)));
        }
      }
      CHECK(finite);
      CHECK(peak <= 1.0 + 1e-6);
      // the second half's power within 0.1 dB of the first's
      CHECK(drift < 0.1);
      if(drift >= 0.1)
        debugMessage("drift dB", (float)drift);
      FmAlgo::destroy(algo);
      delete[] y;
    }
    {
      TEST("FmAlgo: averaged feedback does not hunt");
      // the power off the harmonics (period-2 hunting, chaos) against the
      // total, f0 dividing the sample rate, after 0.1 s; and the same loop
      // without the two-sample mean
      const size_t n = 4800, warm = 4800;
      float* y = new float[n + warm];
      float* raw = new float[n + warm];
      FmAlgo* algo = FmAlgo::create(32);
      algo->setAlgorithm(31);
      const float hz[] = {100, 1000, 3000, 6000};
      double off[8][4][2];
      for(int fb = 0; fb <= 7; ++fb)
        for(int h = 0; h < 4; ++h){
          float f = hz[h];
          float fs = FmVoice::feedbackScale(fb);
          FmOp ops[6];
          ops[5].setFrequency(f, SR);
          float g[6] = {0, 0, 0, 0, 0, 1}, am[6];
          for(int k = 0; k < 6; ++k)
            am[k] = FmAlgo::MOD_CYCLES;
          algo->reset();
          for(size_t i = 0; i < n + warm; i += 32)
            algo->process(ops, table, g, g, am, am, fs, fs, y + i, 32);
          double prev = 0;
          for(size_t i = 0; i < n + warm; ++i){
            raw[i] = (float)sin(2 * M_PI * (f * (double)i / SR + fs * prev));
            prev = raw[i];
          }
          for(int v = 0; v < 2; ++v){
            const float* x = (v ? raw : y) + warm;
            double total = 0, on = 0;
            for(size_t i = 0; i < n; ++i)
              total += (double)x[i] * x[i];
            total /= n;
            for(int k = 0; k * f <= SR / 2; ++k){
              double a = toneAmp(x, n, f * k, SR);
              on += (k == 0 || 2 * k * f == SR) ? a * a / 4 : a * a / 2;
            }
            off[fb][h][v] = 10 * log10(max(total - on, 1e-30) / total);
          }
        }
      // levels 0-5 periodic everywhere; 6 periodic to 3 kHz, where the
      // loop without the mean hunts at 1 kHz; 7 (2 pi) is noisy, as in msfa
      double worst5 = -300, worst6 = -300;
      for(int fb = 0; fb <= 5; ++fb)
        for(int h = 0; h < 4; ++h)
          worst5 = max(worst5, off[fb][h][0]);
      for(int h = 0; h < 3; ++h)
        worst6 = max(worst6, off[6][h][0]);
      CHECK(worst5 < -95);
      CHECK(worst6 < -80);
      CHECK(off[6][1][1] > -10);
      if(worst5 >= -95 || worst6 >= -80)
        debugMessage("off-harmonic dB, levels 0-5 and 6", (float)worst5, (float)worst6);
      FmAlgo::destroy(algo);
      delete[] y;
      delete[] raw;
    }
    {
      TEST("FmVoice: the index limit keeps Carson's reach at the limit");
      // algorithm 1, op 2 on op 1 at 1:1 and full level (index 4 pi), at
      // C7 (2093 Hz): unlimited, f + (I + 1) f is 30.5 kHz
      uint8_t ol[6] = {99, 99, 0, 0, 0, 0};
      FmVoice* v = FmVoice::create(SR, 32, table);
      v->setPatch(flatPatch(1, ol));
      v->noteOn(96, 127);
      heldGain(v, 960);
      float f = v->getOperatorFrequency(0);
      float s = v->getModulationScale(0) / FmAlgo::MOD_CYCLES;
      float g = v->getOperatorGain(1);
      float reach = f + (4 * (float)M_PI * g * s + 1) * f;
      CHECK_CLOSE(reach, SR / 2, 1.0f);
      CHECK(s < 0.8f);
      // a low note is not limited
      v->noteOn(48, 127);
      heldGain(v, 960);
      CHECK_EQUAL(v->getModulationScale(0), FmAlgo::MOD_CYCLES);
      // nor is anything with the limit off
      v->setIndexLimit(0);
      v->noteOn(108, 127);
      heldGain(v, 960);
      CHECK_EQUAL(v->getModulationScale(0), FmAlgo::MOD_CYCLES);
      // feedback 7 on op 6 alone at 8 kHz: f (2 pi g s + 2) at the limit
      uint8_t ol6[6] = {0, 0, 0, 0, 0, 99};
      FmPatch p = flatPatch(32, ol6);
      p.feedback = 7;
      p.op[5].fixed = 1;
      p.op[5].coarse = 3;
      p.op[5].fine = 90;
      v->setPatch(p);
      v->setIndexLimit(SR / 2);
      v->noteOn(60, 127);
      heldGain(v, 960);
      float f6 = v->getOperatorFrequency(5);
      float s6 = v->getModulationScale(5) / FmAlgo::MOD_CYCLES;
      CHECK_CLOSE(f6 * (2 * (float)M_PI * s6 + 2), SR / 2, 1.0f);
      FmVoice::destroy(v);
    }
    {
      TEST("FmVoice: the index limit keeps feedback 6 periodic at high notes");
      // unlimited, feedback 6 (index pi) is chaotic at 6 kHz; the voice's
      // limit scales it to periodic at 6 and 8 kHz (fs / 8 and fs / 6)
      const size_t n = 4800, warm = 4800;
      float* y = new float[n + warm];
      FmAlgo* algo = FmAlgo::create(32);
      algo->setAlgorithm(31);
      uint8_t ol6[6] = {0, 0, 0, 0, 0, 99};
      FmPatch p = flatPatch(32, ol6);
      p.feedback = 6;
      FmVoice* v = FmVoice::create(SR, 32, table);
      v->setPatch(p);
      const float hz[] = {6000, 8000};
      double worst = -300, unlimited = -300;
      for(float f : hz){
        v->setPitchBend(12 * log2f(f / 440));
        v->noteOn(69, 127);
        heldGain(v, 960);
        float limited = FmVoice::feedbackScale(6) * v->getModulationScale(5) / FmAlgo::MOD_CYCLES;
        for(int u = 0; u < 2; ++u){
          float fs = u ? FmVoice::feedbackScale(6) : limited;
          FmOp ops[6];
          ops[5].setFrequency(f, SR);
          float g[6] = {0, 0, 0, 0, 0, 1}, am[6];
          for(int k = 0; k < 6; ++k)
            am[k] = FmAlgo::MOD_CYCLES;
          algo->reset();
          for(size_t i = 0; i < n + warm; i += 32)
            algo->process(ops, table, g, g, am, am, fs, fs, y + i, 32);
          double total = 0, on = 0;
          for(size_t i = warm; i < n + warm; ++i)
            total += (double)y[i] * y[i];
          total /= n;
          for(int k = 0; k * f <= SR / 2; ++k){
            double a = toneAmp(y + warm, n, f * k, SR);
            on += (k == 0 || 2 * k * f == SR) ? a * a / 4 : a * a / 2;
          }
          double off = 10 * log10(max(total - on, 1e-30) / total);
          if(u)
            unlimited = max(unlimited, off);
          else
            worst = max(worst, off);
        }
      }
      CHECK(worst < -80);
      CHECK(unlimited > -10);
      if(worst >= -80 || unlimited <= -10)
        debugMessage("off-harmonic dB, limited and not", (float)worst, (float)unlimited);
      FmVoice::destroy(v);
      FmAlgo::destroy(algo);
      delete[] y;
    }
    {
      TEST("FmLfo: rate per speed against msfa's figures");
      // msfa's figures (lfo.speed: nominal and measured agree)
      const int speed[7] = {10, 20, 35, 50, 70, 85, 99};
      const float hz[7] = {1.613f, 3.29f, 5.806f, 8.258f, 12.67f, 17.98f, 23.93f};
      for(int i = 0; i < 7; ++i)
        CHECK_CLOSE(FmLfo::rateHz(speed[i]), hz[i], hz[i] * 0.001f);
      // run in 32-sample blocks: the triangle's rising crossings of 1/2
      FmLfo lfo(SR);
      for(int i = 0; i < 7; ++i){
        lfo.setup(speed[i], 0, FmLfo::TRIANGLE, true);
        lfo.keyOn();
        const int blocks = (int)(10 * SR / 32);
        float prev = 1;
        int first = -1, last = -1, count = 0;
        for(int b = 0; b < blocks; ++b){
          lfo.process(32);
          float x = lfo.getValue();
          if(prev < 0.5f && x >= 0.5f){
            if(first < 0)
              first = b;
            else
              ++count;
            last = b;
          }
          prev = x;
        }
        float measured = count * SR / (32.0f * (last - first));
        CHECK_CLOSE(measured, hz[i], hz[i] * 0.01f);
      }
    }
    {
      TEST("FmLfo: waves, key sync and sample and hold");
      FmLfo lfo(SR);
      // key sync starts every wave at the triangle's top
      // (the saws and the square just past their edges)
      const float start[5] = {1, 1, 0, 0, 0.5f};
      for(int w = 0; w < 5; ++w){
        lfo.setup(99, 0, w, true);
        lfo.keyOn();
        lfo.process(1);
        CHECK_CLOSE(lfo.getValue(), start[w], 0.01f);
      }
      // each wave's mean over whole periods, and its range
      const float mean[6] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
      for(int w = 0; w < 6; ++w){
        lfo.setup(50, 0, w, true);
        lfo.keyOn();
        double sum = 0, lo = 1, hi = 0;
        const int n = 480000;
        int levels = 0;
        float prev = -1;
        for(int i = 0; i < n; ++i){
          lfo.process(1);
          float x = lfo.getValue();
          sum += x;
          lo = min(lo, (double)x);
          hi = max(hi, (double)x);
          if(x != prev)
            ++levels;
          prev = x;
        }
        CHECK_CLOSE(sum / n, mean[w], w == 5 ? 0.1 : 0.02);
        CHECK(lo >= 0 && hi <= 1);
        if(w == 5){
          // a new value once a period: 8.258 Hz for 10 s
          CHECK(levels >= 80 && levels <= 84);
        }
      }
      // without key sync, a key-on leaves the phase
      lfo.setup(35, 0, FmLfo::SAW_UP, false);
      lfo.process(1000);
      float x = lfo.getValue();
      lfo.keyOn();
      lfo.process(1);
      CHECK_CLOSE(lfo.getValue(), x, 0.001f);
    }
    {
      TEST("FmLfo: delay, silent for half its span, then a ramp");
      // msfa's rates: delay 99, a = 32 and 128; delay 50, a = 272 and 256
      // (25190424 a / 2^32 spans a second)
      const float unit = 25190424.0f / 4294967296.0f;
      const int d[2] = {99, 50};
      const float a1[2] = {32, 272}, a2[2] = {128, 256};
      FmLfo lfo(SR);
      for(int i = 0; i < 2; ++i){
        float silent = 0.5f / (a1[i] * unit), ramp = 0.5f / (a2[i] * unit);
        CHECK_CLOSE(FmLfo::delaySeconds(d[i]), silent + ramp, 0.001f);
        lfo.setup(35, d[i], FmLfo::TRIANGLE, true);
        lfo.keyOn();
        const int blocks = (int)((silent + ramp + 0.2f) * SR / 32);
        bool ok = true;
        for(int b = 1; b <= blocks; ++b){
          lfo.process(32);
          float t = b * 32 / SR;
          float want = t < silent ? 0 : t < silent + ramp ? (t - silent) / ramp : 1;
          if(fabsf(lfo.getDelayGain() - want) > 32 / SR / ramp + 1e-3f)
            ok = false;
        }
        CHECK(ok);
      }
      // delay 0 is none
      lfo.setup(35, 0, FmLfo::TRIANGLE, true);
      lfo.keyOn();
      lfo.process(32);
      CHECK_EQUAL(lfo.getDelayGain(), 1.0f);
    }
    {
      TEST("FmVoice: LFO pitch depth, PMD and PMS, in cents");
      // msfa figures' nominal depths at PMD 99, PMS 1-7 (lfo.depth)
      const float cents[7] = {46.7f, 93.4f, 154, 257, 430, 714, 1190};
      for(int s = 1; s <= 7; ++s)
        CHECK_CLOSE(FmLfo::pitchDepth(99, s) * 1200, cents[s - 1], cents[s - 1] * 0.003f);
      CHECK_EQUAL(FmLfo::pitchDepth(99, 0), 0.0f);
      // PMD scales it: (50 165) >> 6 = 128 of 255
      CHECK_CLOSE(FmLfo::pitchDepth(50, 7), FmLfo::pitchDepth(99, 7) * 128 / 255, 1e-6f);
      // through the voice: the square wave at PMD 99, PMS 7 moves every
      // operator by +-1190 cents; the delay holds it at the note
      uint8_t ol[6] = {99, 0, 0, 0, 0, 0};
      FmPatch p = flatPatch(1, ol);
      p.lfoPitchDepth = 99;
      p.pitchModSens = 7;
      p.lfoWave = FmLfo::SQUARE;
      p.lfoSpeed = 20;
      FmVoice* v = FmVoice::create(SR, 32, table);
      v->setPatch(p);
      v->noteOn(69, 127);
      float lo = 1e9f, hi = 0;
      float y[32];
      for(int b = 0; b < (int)(SR / 32); ++b){
        v->generate(FloatArray(y, 32));
        float f = v->getOperatorFrequency(0);
        lo = min(lo, f);
        hi = max(hi, f);
      }
      CHECK_CLOSE(1200 * log2f(hi / 440), 1190, 2);
      CHECK_CLOSE(1200 * log2f(lo / 440), -1190, 2);
      p.lfoDelay = 60;
      v->setPatch(p);
      v->noteOn(69, 127);
      bool still = true;
      for(int b = 0; b < (int)(0.1f * SR / 32); ++b){
        v->generate(FloatArray(y, 32));
        if(fabsf(v->getOperatorFrequency(0) - 440) > 0.01f)
          still = false;
      }
      CHECK(still);
      FmVoice::destroy(v);
    }
    {
      TEST("FmVoice: LFO amplitude depth, AMD and AMS, in dB");
      // AMS 0-3 at AMD 99: 0, 12, 24 and 48 dB (AM_FULL, 8 octaves, at AMS 3)
      const float db[4] = {0, 12.041f, 24.082f, 48.165f};
      for(int s = 0; s < 4; ++s)
        CHECK_CLOSE(FmLfo::ampDepth(99, s) * 6.0206f / FmEnvelope::UNITS_PER_OCTAVE, db[s], 0.01f);
      CHECK_CLOSE(FmLfo::ampDepth(50, 3), FmLfo::ampDepth(99, 3) * 128 / 255, 1e-3f);
      // through the voice: the square wave swings each operator's gain by
      // its AMS depth; the LFO's top (key sync) is no attenuation
      uint8_t ol[6] = {99, 99, 99, 99, 0, 0};
      FmPatch p = flatPatch(32, ol);
      p.lfoAmpDepth = 99;
      p.lfoWave = FmLfo::SQUARE;
      p.lfoSpeed = 20;
      for(int k = 0; k < 4; ++k)
        p.op[k].ampModSens = (uint8_t)k;
      FmVoice* v = FmVoice::create(SR, 32, table);
      v->setPatch(p);
      v->noteOn(69, 127);
      float y[32];
      // past the attack
      for(int b = 0; b < (int)(0.05f * SR / 32); ++b)
        v->generate(FloatArray(y, 32));
      float top[4], bottom[4];
      for(int k = 0; k < 4; ++k)
        top[k] = bottom[k] = v->getOperatorGain(k);
      for(int b = 0; b < (int)(SR / 32); ++b){
        v->generate(FloatArray(y, 32));
        for(int k = 0; k < 4; ++k){
          top[k] = max(top[k], v->getOperatorGain(k));
          bottom[k] = min(bottom[k], v->getOperatorGain(k));
        }
      }
      for(int k = 0; k < 4; ++k){
        CHECK_CLOSE(top[k], 1.0f, 1e-4f);
        CHECK_CLOSE(20 * log10f(top[k] / bottom[k]), db[k], 0.05f);
      }
      FmVoice::destroy(v);
    }
    {
      TEST("FmVoice: oversampled feedback keeps msfa's harmonics");
      // msfa's figures (feedback): op 6 alone in algorithm 32,
      // note 57, velocity 100, harmonics 2-8 in dB from the fundamental
      static const float msfa[7][7] = {
        {-120, -120, -120, -120, -120, -120, -120},
        {-26.2f, -48.9f, -70.1f, -90.5f, -110, -120, -120},
        {-20.2f, -37.0f, -52.2f, -66.7f, -80.6f, -94.2f, -108},
        {-14.4f, -25.4f, -34.9f, -43.6f, -51.8f, -59.7f, -67.4f},
        {-9.37f, -15.4f, -20.1f, -24.1f, -27.6f, -30.8f, -33.8f},
        {-6.99f, -11.1f, -14.1f, -16.5f, -18.4f, -20.1f, -21.7f},
        {-4.11f, -9.82f, -12.8f, -14.9f, -16.4f, -17.7f, -19.4f}};
      uint8_t ol6[6] = {0, 0, 0, 0, 0, 99};
      FmVoice* v = FmVoice::create(SR, 32, table);
      const size_t n = 24000;
      float* y = new float[n];
      // worst |dB| from msfa: DX7 mode, oversampled to feedback 5, and 6
      double worst[3] = {0, 0, 0};
      for(int mode = 0; mode < 2; ++mode){
        for(int fb = 0; fb <= 6; ++fb){
          FmPatch p = flatPatch(32, ol6);
          p.feedback = (uint8_t)fb;
          v->reset();
          v->setPatch(p);
          v->setFeedbackMode(mode ? FmVoice::FEEDBACK_OVERSAMPLED : FmVoice::FEEDBACK_DX7);
          v->noteOn(57, 100);
          v->generate(FloatArray(y, n));
          v->generate(FloatArray(y, n));
          // 220 Hz: 110 whole periods in 24000 samples
          double a1 = toneAmp(y, n, 220, SR);
          for(int k = 2; k <= 8; ++k){
            double h = max(db(toneAmp(y, n, 220 * k, SR) / a1), -120.0);
            double want = msfa[fb][k - 2];
            // below -60 dB, the sine table's error and float rounding
            int w = mode == 0 ? 0 : fb <= 5 ? 1 : 2;
            if(want > -60)
              worst[w] = max(worst[w], fabs(h - want));
          }
        }
      }
      // measured 0.05, 0.4 and 2.3 dB (feedback 6's second harmonic, -6.4
      // against msfa's -4.1)
      bool ok = worst[0] < 0.3 && worst[1] < 1 && worst[2] < 3;
      CHECK(ok);
      if(!ok)
        debugMessage("worst dB from msfa: DX7, oversampled to 5, at 6", (float)worst[0], (float)worst[1],
                     (float)worst[2]);
      FmVoice::destroy(v);
      delete[] y;
    }
    {
      TEST("FmVoice: feedback 6's aliasing at 2 kHz in each feedback mode");
      // f0 = 48000 7 / 170 Hz: 7 periods in 170 samples, and fs / f0 not
      // whole, so the aliases fall between the harmonics; the power off
      // them against the total, after 0.1 s
      const float f0 = SR * 7 / 170;
      const size_t n = 170 * 60, warm = 4800;
      float* y = new float[n + warm];
      uint8_t ol6[6] = {0, 0, 0, 0, 0, 99};
      FmPatch p = flatPatch(32, ol6);
      p.feedback = 6;
      FmVoice* v = FmVoice::create(SR, 32, table);
      double off[3];
      for(int mode = 0; mode < 3; ++mode){
        v->reset();
        v->setPatch(p);
        v->setFeedbackMode(mode);
        v->setPitchBend(12 * log2f(f0 / 440));
        v->noteOn(69, 127);
        v->generate(FloatArray(y, n + warm));
        const float* x = y + warm;
        double total = 0, on = 0;
        for(size_t i = 0; i < n; ++i)
          total += (double)x[i] * x[i];
        total /= n;
        for(int k = 0; k * f0 <= SR / 2; ++k){
          double a = toneAmp(x, n, f0 * k, SR);
          on += k == 0 ? a * a / 4 : a * a / 2;
        }
        off[mode] = 10 * log10(max(total - on, 1e-30) / total);
      }
      // oversampling takes 20 dB or more off msfa's, the spectrum limit
      // puts it below -70
      bool ok = off[FmVoice::FEEDBACK_OVERSAMPLED] < off[FmVoice::FEEDBACK_DX7] - 20 &&
        off[FmVoice::FEEDBACK_SPECTRUM_LIMIT] < -70;
      CHECK(ok);
      if(!ok)
        debugMessage("off-harmonic dB: DX7, oversampled, limited", (float)off[0], (float)off[1], (float)off[2]);
      FmVoice::destroy(v);
      delete[] y;
    }
    {
      TEST("FmVoice: the spectrum limit's index against self-PM's harmonics");
      // harmonic k of 2 J_k(k beta) / (k beta) at the limit's beta: below
      // FEEDBACK_HARMONIC_DB, the Debye exponential's bound, by the
      // factors it leaves out; and Debye's exponent matches the bound
      const int ks[5] = {6, 8, 12, 24, 48};
      for(int k : ks){
        float b = FmVoice::feedbackIndexLimit((float)k);
        CHECK(b > 0 && b < 1);
        double u = sqrt(1 - (double)b * b);
        double eta = atanh(u) - u;
        CHECK_CLOSE(-20 * k * eta / log(10), FmVoice::FEEDBACK_HARMONIC_DB, 0.05);
        if(k * b <= 10){
          double h = db(2 * fabs(besselJ(k, k * b)) / (k * b));
          CHECK(h < FmVoice::FEEDBACK_HARMONIC_DB - 10);
        }
      }
      CHECK_EQUAL(FmVoice::feedbackIndexLimit(1), 0.0f);
      CHECK(FmVoice::feedbackIndexLimit(480) > 0.9f);
      // a low note keeps feedback 4 (beta pi / 4) as it is, and caps 6 at
      // the limit's beta; the other modes leave 6 alone
      uint8_t ol6[6] = {0, 0, 0, 0, 0, 99};
      FmPatch p = flatPatch(32, ol6);
      p.feedback = 4;
      FmVoice* v = FmVoice::create(SR, 32, table);
      v->setFeedbackMode(FmVoice::FEEDBACK_SPECTRUM_LIMIT);
      v->setPatch(p);
      v->noteOn(45, 127);
      heldGain(v, 960);
      CHECK_EQUAL(v->getFeedbackScale(), FmVoice::feedbackScale(4));
      p.feedback = 6;
      v->setPatch(p);
      v->noteOn(45, 127);
      heldGain(v, 960);
      float beta = 2 * (float)M_PI * v->getFeedbackScale() * v->getOperatorGain(5);
      CHECK_CLOSE(beta, FmVoice::feedbackIndexLimit(SR / 2 / v->getOperatorFrequency(5)), 1e-4f);
      v->setFeedbackMode(FmVoice::FEEDBACK_OVERSAMPLED);
      heldGain(v, 960);
      CHECK_EQUAL(v->getFeedbackScale(), FmVoice::feedbackScale(6));
      FmVoice::destroy(v);
    }
    {
      TEST("FmVoice: reset() then setPatch() renders the same after any prior patch");
      // a held feedback-7 or feedback-0 voice before reset(), then a
      // feedback-5 patch; and setPatch() before reset() in a third voice
      uint8_t ol6[6] = {0, 0, 0, 0, 0, 99};
      FmPatch p = flatPatch(32, ol6);
      p.feedback = 5;
      const size_t n = 4800;
      float* y[3];
      for(int i = 0; i < 3; ++i){
        FmVoice* v = FmVoice::create(SR, 32, table);
        FmPatch prior = p;
        prior.feedback = i == 0 ? 7 : 0;
        v->setPatch(prior);
        v->noteOn(57, 100);
        y[i] = new float[n];
        v->generate(FloatArray(y[i], n));
        if(i < 2){
          v->reset();
          v->setPatch(p);
        }else{
          v->setPatch(p);
          v->reset();
        }
        CHECK_EQUAL(v->getFeedbackScale(), FmVoice::feedbackScale(5));
        v->noteOn(57, 100);
        v->generate(FloatArray(y[i], n));
        FmVoice::destroy(v);
      }
      CHECK(memcmp(y[0], y[1], n * sizeof(float)) == 0);
      CHECK(memcmp(y[0], y[2], n * sizeof(float)) == 0);
      for(int i = 0; i < 3; ++i)
        delete[] y[i];
    }
    {
      TEST("FmVoice: release, isActive and chunked generate");
      uint8_t ol[6] = {99, 80, 0, 0, 0, 0};
      FmPatch p = flatPatch(1, ol);
      p.op[0].rate[3] = 70;
      p.op[1].rate[3] = 70;
      FmVoice* a = FmVoice::create(SR, 32, table);
      FmVoice* b = FmVoice::create(SR, 32, table);
      CHECK(!a->isActive());
      a->setPatch(p);
      b->setPatch(p);
      a->noteOn(60, 100);
      b->noteOn(60, 100);
      CHECK(a->isActive());
      const size_t n = 4800;
      float* ya = new float[n];
      float* yb = new float[n];
      a->generate(FloatArray(ya, n));
      for(size_t i = 0; i < n; i += 32)
        b->generate(FloatArray(yb + i, 32));
      CHECK(memcmp(ya, yb, n * sizeof(float)) == 0);
      a->noteOff();
      for(int i = 0; i < 40 && a->isActive(); ++i)
        a->generate(FloatArray(ya, n));
      CHECK(!a->isActive());
      a->generate(FloatArray(ya, n));
      double e = 0;
      for(size_t i = 0; i < n; ++i)
        e = max(e, (double)fabsf(ya[i]));
      CHECK_EQUAL(e, 0.0);
      FmVoice::destroy(a);
      FmVoice::destroy(b);
      delete[] ya;
      delete[] yb;
    }
    {
      TEST("FmSysex: 32-voice bank and single voice against an independent packer");
      uint8_t* bank = new uint8_t[FmSysex::BANK_SIZE];
      uint8_t vced[32][155];
      bank[0] = 0xf0;
      bank[1] = 0x43;
      bank[2] = 0x00;
      bank[3] = 0x09;
      bank[4] = 0x20;
      bank[5] = 0x00;
      unsigned sum = 0;
      for(int i = 0; i < 32; ++i){
        vcedPattern(vced[i], i);
        pack(vced[i], bank + 6 + 128 * i);
      }
      for(int i = 0; i < 4096; ++i)
        sum += bank[6 + i];
      bank[4102] = (uint8_t)((-(int)sum) & 127);
      bank[4103] = 0xf7;
      FmPatch* patches = new FmPatch[32];
      CHECK_EQUAL(FmSysex::parse(bank, FmSysex::BANK_SIZE, patches, 32), 32);
      int same = 0;
      for(int i = 0; i < 32; ++i)
        same += sameAsVced(patches[i], vced[i]);
      CHECK_EQUAL(same, 32);
      CHECK_EQUAL(FmSysex::parse(bank, FmSysex::BANK_SIZE, patches, 4), 4);
      // a bad checksum, a short message, a missing F7
      bank[4102] ^= 1;
      CHECK_EQUAL(FmSysex::parse(bank, FmSysex::BANK_SIZE, patches, 32), 0);
      bank[4102] ^= 1;
      CHECK_EQUAL(FmSysex::parse(bank, FmSysex::BANK_SIZE - 1, patches, 32), 0);
      bank[4103] = 0;
      CHECK_EQUAL(FmSysex::parse(bank, FmSysex::BANK_SIZE, patches, 32), 0);
      // a single voice, then one with out-of-range values (clamped)
      uint8_t single[FmSysex::VOICE_SIZE] = {0xf0, 0x43, 0x01, 0x00, 0x01, 0x1b};
      memcpy(single + 6, vced[5], 155);
      sum = 0;
      for(int i = 0; i < 155; ++i)
        sum += single[6 + i];
      single[161] = (uint8_t)((-(int)sum) & 127);
      single[162] = 0xf7;
      FmPatch one;
      CHECK_EQUAL(FmSysex::parse(single, FmSysex::VOICE_SIZE, &one, 1), 1);
      CHECK(sameAsVced(one, vced[5]));
      single[6 + 134] = 40;
      single[6 + 16] = 120;
      single[6 + 145] = 7;
      sum = 0;
      for(int i = 0; i < 155; ++i)
        sum += single[6 + i];
      single[161] = (uint8_t)((-(int)sum) & 127);
      CHECK_EQUAL(FmSysex::parse(single, FmSysex::VOICE_SIZE, &one, 1), 1);
      CHECK_EQUAL(one.algorithm, 31);
      CHECK_EQUAL(one.op[5].outputLevel, 99);
      CHECK_EQUAL(one.name[0], ' ');
      // not a DX7 voice message
      single[1] = 0x41;
      CHECK_EQUAL(FmSysex::parse(single, FmSysex::VOICE_SIZE, &one, 1), 0);
      delete[] bank;
      delete[] patches;
    }
    FmSineTable::destroy(table);
  }
};
