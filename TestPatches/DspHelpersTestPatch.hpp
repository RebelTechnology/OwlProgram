#include "TestPatch.hpp"
#include "DspHelpers.h"
#include <complex>

/*
 * Unit test for DspHelpers.h: the interpolation weights sum to 1, pick the
 * base sample at fraction 0, and reproduce polynomials to their order
 * (Lagrange-3 cubics, Hermite quadratics); the low shelf has its gains at
 * DC and Nyquist and their geometric mean at the crossover; isPrime agrees
 * with a sieve; quarterSine is sin(pi/2 x) to 2e-7, 0 at 0.
 */
class DspHelpersTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  // sum of w[i] p(i - 1): the read at fraction f of samples p(d) at delay d
  template<class P>
  static double interpolate(const float* w, P p){
    double y = 0;
    for(int i = 0; i < 4; ++i)
      y += (double)w[i] * p(i - 1);
    return y;
  }

  // |H| of a {b0, b1, a1} section (a1 with the CMSIS sign) at hz
  static double magnitude(const float* c, double hz){
    std::complex<double> z1 = std::polar(1.0, -2 * M_PI * hz / SR);
    return std::abs(((double)c[0] + (double)c[1] * z1) / (1.0 - (double)c[2] * z1));
  }

  DspHelpersTestPatch(){
    {
      TEST("interpolation weights");
      for(int j = 0; j <= 32; ++j){
        float f = j / 32.0f;
        float h[4], l[4];
        hermiteWeights(f, h);
        lagrange3Weights(f, l);
        CHECK_CLOSE(h[0] + h[1] + h[2] + h[3], 1.0f, 1e-6f);
        CHECK_CLOSE(l[0] + l[1] + l[2] + l[3], 1.0f, 1e-6f);
        auto cubic = [](double d){ return 0.5 - 0.25 * d + 0.75 * d * d - 0.3 * d * d * d; };
        auto quadratic = [](double d){ return 0.5 - 0.25 * d + 0.75 * d * d; };
        CHECK_CLOSE(interpolate(l, cubic), cubic(f), 1e-5);
        CHECK_CLOSE(interpolate(h, quadratic), quadratic(f), 1e-5);
      }
      float h[4], l[4];
      hermiteWeights(0, h);
      lagrange3Weights(0, l);
      for(int i = 0; i < 4; ++i){
        CHECK_EQUAL(h[i], i == 1 ? 1.0f : 0.0f);
        CHECK_EQUAL(l[i], i == 1 ? 1.0f : 0.0f);
      }
    }
    {
      TEST("first-order low shelf");
      const float gains[][2] = {{1, 1}, {0.9f, 0.5f}, {0.5f, 0.9f}, {2, 0.25f}};
      for(auto& g : gains){
        for(float fc : {200.0f, 1000.0f, 8000.0f}){
          float c[3];
          firstOrderLowShelf(c, g[0], g[1], tanf(float(M_PI) * fc / SR));
          CHECK_CLOSE(magnitude(c, 0), g[0], 1e-5);
          CHECK_CLOSE(magnitude(c, SR / 2), g[1], 1e-5);
          CHECK_CLOSE(magnitude(c, fc), sqrt((double)g[0] * g[1]), 1e-5);
          CHECK(fabsf(c[2]) < 1);
        }
      }
    }
    {
      TEST("isPrime");
      bool composite[200] = {};
      for(int i = 2; i < 200; ++i)
        for(int k = 2 * i; k < 200; k += i)
          composite[k] = true;
      for(int i = -3; i < 200; ++i)
        CHECK_EQUAL(isPrime(i), i >= 2 && !composite[i]);
      CHECK(isPrime(65521));
      CHECK(!isPrime(65523));
    }
    {
      TEST("quarterSine");
      CHECK_EQUAL(quarterSine(0), 0.0f);
      CHECK_CLOSE(quarterSine(1), 1.0f, 1.2e-7f);
      for(int j = 0; j <= 256; ++j){
        double x = j / 256.0;
        CHECK_CLOSE(quarterSine((float)x), sin(M_PI / 2 * x), 2e-7);
      }
    }
  }
};
