#include "TestPatch.hpp"
#include "FDN.h"
#include "FDNTestTools.h"

/*
 * Unit test for FDNDelays.h, FDN's default delays, at N = 4, 8 and 16:
 *
 *   defaults     at 44.1-192 kHz, the delays are primes within 5% of the
 *                48 kHz ones scaled, with no dependency of order up to
 *                DEPENDENCY_ORDER; the 48 kHz table at 48 kHz; co-prime at
 *                any rate
 *   dependency   the order rule (Schlecht's thesis, eq. 5.33) flags
 *                Schlecht's degenerate set at order 3
 */
class FDNDelaysTestPatch : public TestPatch, public FDNTestTools {
public:
  static int gcd(int a, int b){
    while(b){
      int t = a % b;
      a = b;
      b = t;
    }
    return a;
  }

  // a dependency of order <= order (Schlecht's thesis, eq. 5.33): counts q1 of
  // at most `order` delays and q2 of any number, on disjoint lines (shared
  // lines cancel to a lower order), with q1.m = q2.m. For each q1, whether
  // its sum is reachable with the lines it leaves out.
  static bool dependent(const int* m, size_t n, int order){
    int top = 0;
    for(size_t i = 0; i < n; ++i)
      top = max(top, m[i]);
    const int maxSum = order * top;
    bool* reach = new bool[maxSum + 1];
    bool found = false;
    for(int k = 1; k <= order && !found; ++k){
      int idx[4] = {0, 0, 0, 0};
      while(!found){
        int sum = 0;
        bool in[16] = {};
        for(int j = 0; j < k; ++j){
          sum += m[idx[j]];
          in[idx[j]] = true;
        }
        memset(reach, 0, maxSum + 1);
        reach[0] = true;
        for(size_t i = 0; i < n; ++i)
          if(!in[i])
            for(int s = m[i]; s <= sum; ++s)
              reach[s] = reach[s] || reach[s - m[i]];
        found = reach[sum];
        int j = k - 1;
        while(j >= 0 && idx[j] == (int)n - 1)
          --j;
        if(j < 0)
          break;
        idx[j]++;
        for(int l = j + 1; l < k; ++l)
          idx[l] = idx[j];
      }
    }
    delete[] reach;
    return found;
  }

  static bool isPrime(int p){
    if(p < 2)
      return false;
    for(int d = 2; d * d <= p; ++d)
      if(p % d == 0)
        return false;
    return true;
  }

  template<size_t N>
  void testDefaults(){
    const int order = FDN<N>::DEPENDENCY_ORDER;
    const int* ref = FDN<N>::getDefaultDelays();
    const float rates[] = {44100, 48000, 88200, 96000, 176400, 192000};
    for(float sr : rates){
      int m[N];
      FDN<N>::getDefaultDelays(sr, m);
      bool primes = true, near = true, coprime = true;
      for(size_t i = 0; i < N; ++i){
        primes = primes && isPrime(m[i]);
        near = near && fabsf(m[i] / (ref[i] * sr / 48000) - 1) <= 0.05f;
        for(size_t j = i + 1; j < N; ++j)
          coprime = coprime && gcd(m[i], m[j]) == 1;
      }
      CHECK(primes);
      CHECK(coprime);
      CHECK(near);
      CHECK(!dependent(m, N, order));
      if(sr == 48000){
        CHECK(memcmp(m, ref, sizeof(m)) == 0);
      }
      // the two-stage filter's 16 kHz band needs more than 32 kHz
      FDN<N, ShelfT60Filter>* f = FDN<N, ShelfT60Filter>::create(sr);
      CHECK_EQUAL(f->getDelay(N - 1), m[N - 1]);
      FDN<N, ShelfT60Filter>::destroy(f);
    }
    // co-prime at any rate, the order kept or not
    const float odd[] = {8000, 11025, 16000, 22050, 24000, 32000, 50000, 64000};
    for(float sr : odd){
      int m[N];
      FDN<N>::getDefaultDelays(sr, m);
      bool coprime = true;
      for(size_t i = 0; i < N; ++i)
        for(size_t j = i + 1; j < N; ++j)
          coprime = coprime && isPrime(m[i]) && gcd(m[i], m[j]) == 1;
      CHECK(coprime);
    }
    // the library's own test agrees with this one
    uint16_t ways[4 * 2909 + 1];
    CHECK(FDN<N>::independent(ref, N, ways, sizeof(ways) / sizeof(ways[0])));
  }

  void testDependencies(){
    // Schlecht's degenerate set: 4 * 307 + 907 = 2 * 557 + 1021, order 3
    const int bad[] = {307, 557, 907, 1021};
    CHECK(dependent(bad, 4, 3));
    CHECK(!dependent(bad, 4, 2));
    uint16_t ways[4 * 1021 + 1];
    CHECK(!FDN<4>::independent(bad, 4, ways, sizeof(ways) / sizeof(ways[0])));
    // order 2 with both sides of two: 307 + 1021 = 557 + 771
    const int pair[] = {307, 557, 771, 1021};
    CHECK(dependent(pair, 4, 2));
    // order 1: 49 + 51 = 100
    const int one[] = {49, 51, 100};
    CHECK(dependent(one, 3, 1));
    // order 3 at N = 8 and order 2 at N = 16, neither with both sides that short
    const int d8[] = {1031, 1097, 1307, 1483, 1733, 1933, 2081, 2591};
    const int d16[] = {727, 761, 797, 829, 971, 997, 1061, 1187,
                       1231, 1307, 1429, 1511, 1583, 1801, 1987, 2027};
    CHECK(dependent(d8, 8, 3));
    CHECK(!dependent(d8, 8, 2));
    CHECK(dependent(d16, 16, 2));
  }

  FDNDelaysTestPatch(){
    {
      TEST("default delays");
      testDefaults<4>();
      testDefaults<8>();
      testDefaults<16>();
    }
    {
      TEST("dependency check");
      testDependencies();
    }
  }
};
