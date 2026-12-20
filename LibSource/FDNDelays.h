#ifndef __FDNDelays_h__
#define __FDNDelays_h__

#include <stdint.h>
#include <string.h>
#include "basicmaths.h"
#include "DspHelpers.h"

// Code that FDN types share, out of line so that one copy serves them all
// (OWL2's PATCHRAM holds several), and not cloned per call site either
#ifndef FDN_SHARED
#if defined(__clang__)
#define FDN_SHARED __attribute__((noinline)) inline
#else
#define FDN_SHARED __attribute__((noinline, noclone)) inline
#endif
#endif

/**
 * FDN's default delays and their search, which depend on N only: a template
 * of N alone, so that the FDNs of one N, whatever their filter, groups or
 * modulation, link one copy.
 *
 * Default delays are primes (so pairwise co-prime) spread log-uniformly, with
 * a geometric standard deviation of 1.32-1.39 and no dependency of order up
 * to DEPENDENCY_ORDER (Schlecht & Habets 2017; Schlecht's thesis, eq. 5.33):
 * no q1 != q2 counts of line visits with q1.m = q2.m and sum(q1) <= order,
 * whatever sum(q2). Two echo paths then never land on the same sample
 * unless one of them visits more than `order` lines. The thesis asks for
 * order 2 at every N and 4 for N <= 8; 4 is out of reach at N = 8 with this
 * spread, so N = 8 avoids order 3. At 48 kHz they are:
 *
 * | N  | Delays (samples)                                                         | Mean    | Order |
 * |----|--------------------------------------------------------------------------|---------|-------|
 * | 4  | 1231 1627 2243 2909                                                      | 41.7 ms | 4 |
 * | 8  | 1063 1217 1361 1543 1747 1973 2269 2543                                  | 35.7 ms | 3 |
 * | 16 | 757 769 911 1033 1049 1151 1181 1237 1277 1291 1447 1523 1637 1721 1801 1973 | 27.0 ms | 2 |
 *
 * At other sample rates each delay is scaled by sr / 48 kHz and moved to a
 * prime within 5%, the nearest that keeps the set free of those
 * dependencies (getDefaultDelays(sr, out)): the same times in ms, and the
 * same rule, at 44.1-192 kHz. Below 44.1 kHz the shorter delays leave no
 * such set within 5%, and the delays are the nearest primes (co-prime,
 * the order not kept). The search costs nothing at 48 kHz; on the host,
 * 0.1 ms at 96 kHz, up to 17 ms at 44.1 kHz (N = 16) and up to 30 ms where
 * it fails (FDNBench).
 */
template<size_t N>
class FDNDelays {
  static_assert(N == 4 || N == 8 || N == 16, "FDNDelays: N must be 4, 8 or 16");
public:
  /** The highest order of dependency the default delays avoid */
  static constexpr int DEPENDENCY_ORDER = N == 4 ? 4 : N == 8 ? 3 : 2;
  /** The most dependency tests getDefaultDelays(sr) makes before it settles for co-prime */
  static constexpr int SEARCH_LIMIT = 4096;

  /** The default delays at 48 kHz */
  static const int* getDefaultDelays(){
    static const int d4[] = {1231, 1627, 2243, 2909};
    static const int d8[] = {1063, 1217, 1361, 1543, 1747, 1973, 2269, 2543};
    static const int d16[] = {757, 769, 911, 1033, 1049, 1151, 1181, 1237,
                              1277, 1291, 1447, 1523, 1637, 1721, 1801, 1973};
    return N == 4 ? d4 : N == 8 ? d8 : d16;
  }

  /**
   * The default delays at sr, N values: for each line, a prime within 5% of
   * the 48 kHz delay times sr / 48000, nearest first, with the lines free of
   * dependencies of order up to DEPENDENCY_ORDER (a depth-first search over
   * the lines, of at most SEARCH_LIMIT tests); if the search fails, the
   * nearest primes not yet taken. The 48 kHz table at 48 kHz. Other rates
   * allocate (and free) scratch: for create(), not for the audio thread.
   * Out of line, so that create() calls the one copy rather than inlining
   * the search into every FDN instance.
   */
  static FDN_SHARED void getDefaultDelays(float sr, int* out){
    const int* ref = getDefaultDelays();
    if(sr == 48000.0f){
      memcpy(out, ref, N * sizeof(int));
      return;
    }
    const float ratio = sr / 48000.0f;
    // every candidate is below the longest target + 5% + a prime gap
    const size_t size = (size_t)(DEPENDENCY_ORDER * (ref[N - 1] * ratio * 1.05f + 512)) + 1;
    uint16_t* ways = new uint16_t[size];
    memset(ways, 0, size * sizeof(uint16_t));
    ways[0] = 1;
    // rank[i]: which of line i's candidates, nearest first, it tries
    int rank[N] = {};
    size_t i = 0;
    int tests = 0;
    while(i < N && tests < SEARCH_LIMIT){
      const float t = ref[i] * ratio;
      const int p = nearestPrime(t, max(2, (int)(0.05f * t)), rank[i]);
      if(p == 0){
        // line i is out of candidates: the line before takes its next one
        if(i == 0)
          break;
        rank[i] = 0;
        --i;
        removeDelay(ways, size, out[i]);
        continue;
      }
      ++rank[i];
      if(taken(out, i, p))
        continue;
      out[i] = p;
      addDelay(ways, size, p);
      ++tests;
      if(noDependency(out, i + 1, ways)){
        if(++i < N)
          rank[i] = 0;
      }else{
        removeDelay(ways, size, p);
      }
    }
    if(i < N)
      for(size_t j = 0; j < N; ++j){
        int k = 0;
        do
          out[j] = nearestPrime(ref[j] * ratio, INT32_MAX, k++);
        while(taken(out, j, out[j]));
      }
    delete[] ways;
  }

  /**
   * Whether the delays m[0..n) have no dependency of order up to
   * DEPENDENCY_ORDER: no sum of at most that many of them (repeats allowed)
   * is a sum of any other multiset of them. ways: scratch of size values, at
   * least DEPENDENCY_ORDER * max(m) + 1 (false if it is not).
   */
  static bool independent(const int* m, size_t n, uint16_t* ways, size_t size){
    int top = 0;
    for(size_t i = 0; i < n; ++i)
      top = max(top, m[i]);
    if((size_t)DEPENDENCY_ORDER * top >= size)
      return false;
    memset(ways, 0, size * sizeof(uint16_t));
    ways[0] = 1;
    for(size_t i = 0; i < n; ++i)
      addDelay(ways, size, m[i]);
    return noDependency(m, n, ways);
  }

private:
  /** The rank-th prime nearest to t (0 the nearest; ties go down) within span of it, or 0 */
  static int nearestPrime(float t, int span, int rank){
    const int c = (int)(t + 0.5f);
    for(int d = 0; d <= span; ++d){
      int cand[2] = {c - d, c + d};
      if(fabsf(cand[1] - t) < fabsf(cand[0] - t)){
        cand[0] = c + d;
        cand[1] = c - d;
      }
      for(int k = 0; k < (d ? 2 : 1); ++k)
        if(isPrime(cand[k]) && rank-- == 0)
          return cand[k];
    }
    return 0;
  }
  /*
   * ways[s]: how many multisets of the delays added sum to s. Counts wrap
   * at 2^16, but a sum of at most DEPENDENCY_ORDER delays is made of at most
   * DEPENDENCY_ORDER * max / min of them, and with these spreads no count
   * comes near it; the wrap keeps removeDelay() exact anyway.
   */
  static void addDelay(uint16_t* ways, size_t size, int m){
    for(size_t s = m; s < size; ++s)
      ways[s] += ways[s - m];
  }
  static void removeDelay(uint16_t* ways, size_t size, int m){
    for(size_t s = size - 1; s >= (size_t)m; --s)
      ways[s] -= ways[s - m];
  }
  /** No multiset of 1..DEPENDENCY_ORDER of m[0..n) has a sum with another multiset in ways */
  static bool noDependency(const int* m, size_t n, const uint16_t* ways){
    for(int k = 1; k <= DEPENDENCY_ORDER; ++k){
      // non-decreasing indices
      size_t idx[DEPENDENCY_ORDER] = {};
      while(true){
        int sum = 0;
        for(int j = 0; j < k; ++j)
          sum += m[idx[j]];
        if(ways[sum] > 1)
          return false;
        int j = k - 1;
        while(j >= 0 && idx[j] == n - 1)
          --j;
        if(j < 0)
          break;
        ++idx[j];
        for(int l = j + 1; l < k; ++l)
          idx[l] = idx[j];
      }
    }
    return true;
  }
  static bool taken(const int* m, size_t n, int p){
    for(size_t i = 0; i < n; ++i)
      if(m[i] == p)
        return true;
    return false;
  }
};

#endif // __FDNDelays_h__
