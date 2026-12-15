#include "TestPatch.hpp"
#include "EarlyReflections.h"

/*
 * Unit test for EarlyReflections (EarlyReflections.h).
 *
 * Taps: a set table lands on the rounded sample times with its gains,
 * sorted, coincident taps summed, taps past the line dropped, a full table
 * keeping its earliest; setSize() scales the times only. Processing: the
 * impulse response is the table exactly at every block length, noise
 * gives a direct sparse convolution, and FloatArray input and output of
 * unequal lengths process the shorter, reading and writing nothing past it. Room: the six first-order taps match
 * mirror images worked out by hand, the image count of order <= N is the
 * octahedral number, gains are beta^n d0 / d, and the count arriving by t
 * follows 4 pi (c t)^3 / (3 V). Walls: one coefficient on every wall
 * gives the single-coefficient taps to the bit, a wall at 0 removes the
 * images that hit it, and distinct walls match a parity-form reference
 * (Allen and Berkley) in double. Scatter: one tap per cell, unit energy,
 * DECAY / REVERSE / GATE envelopes, seeds. Fades: a change while running
 * is the sin^2 blend of the old and new tables, a change during a fade
 * follows it, and with no fade or before running a change is immediate.
 * Blocked render: the same output to float rounding at every block length,
 * across the line's wrap and through a fade; filtered tables unchanged.
 * Staged update: a change while running takes 2 x outputs calls (a
 * scatter()) or outputs calls (the taps alone), the pattern steps during a
 * fade and the taps after it, then the default's table and fade to the bit
 * when the default makes the change in the last step's call; a change
 * during the steps restarts the taps; before running, clear() and turning
 * it off apply at once.
 */
class EarlyReflectionsTestPatch : public TestPatch {
public:
  static constexpr float SR = 48000;

  static void impulse(EarlyReflections* er, float* h, size_t n, size_t len, size_t output = 0){
    er->clear();
    float* other = new float[n];
    memset(h, 0, n * sizeof(float));
    h[0] = 1;
    for(size_t i = 0; i < n; i += len){
      size_t m = min(len, n - i);
      if(er->getOutputs() > 1){
        if(output == 0)
          er->process(h + i, h + i, other + i, m);
        else
          er->process(h + i, other + i, h + i, m);
      }else{
        er->process(h + i, h + i, m);
      }
    }
    delete[] other;
  }

  void checkImpulse(EarlyReflections* er, size_t n){
    float* h = new float[n];
    float* ref = new float[n];
    const size_t lens[] = {1, 7, 32, 64, 65, 100, 256};
    for(size_t c = 0; c < er->getOutputs(); ++c){
      memset(ref, 0, n * sizeof(float));
      for(size_t m = 0; m < er->getTapCount(c); ++m)
        ref[er->getTapOffset(c, m)] += er->getTapGain(c, m);
      for(size_t len : lens){
        impulse(er, h, n, len, c);
        float worst = 0;
        for(size_t i = 0; i < n; ++i)
          worst = max(worst, fabsf(h[i] - ref[i]));
        CHECK(worst == 0);
        if(worst != 0)
          debugMessage("output, block, worst", (float)c, (float)len, worst);
      }
    }
    delete[] h;
    delete[] ref;
  }

  void testTaps(){
    TEST("EarlyReflections taps: rounded times, gains, order, merging, length, capacity");
    EarlyReflections* er = EarlyReflections::create(SR, 0.05f, 8, 2);
    CHECK_EQUAL((float)er->getTapCount(0), 0.0f);
    const float t[] = {0.010f, 0.0031f, 0.02f, 0.0100104f, 0.06f, 0};
    const float g[] = {0.5f, -0.8f, 0.25f, 0.125f, 1.0f, 0.3f};
    er->setTaps(t, g, 6);
    // 0, 148.8 -> 149, 480 (with 480.5 -> 480 summed), 960; 2880 past 0.05 s
    CHECK_EQUAL((float)er->getPatternCount(0), 6.0f);
    CHECK_EQUAL((float)er->getTapCount(0), 4.0f);
    CHECK_EQUAL((float)er->getTapCount(1), 4.0f);
    const uint32_t offsets[] = {0, 149, 480, 960};
    const float gains[] = {0.3f, -0.8f, 0.625f, 0.25f};
    for(size_t m = 0; m < 4; ++m){
      CHECK_EQUAL((float)er->getTapOffset(0, m), (float)offsets[m]);
      CHECK_CLOSE(er->getTapGain(0, m), gains[m], 1e-7f);
    }
    // one output only
    const float t1[] = {0.001f};
    const float g1[] = {2.0f};
    er->setTaps(1, t1, g1, 1);
    CHECK_EQUAL((float)er->getTapCount(0), 4.0f);
    CHECK_EQUAL((float)er->getTapCount(1), 1.0f);
    CHECK_EQUAL((float)er->getTapOffset(1, 0), 48.0f);
    // a full pattern keeps the earliest
    float many[12], ones[12];
    for(int i = 0; i < 12; ++i){
      many[i] = (12 - i) * 0.001f;
      ones[i] = 1;
    }
    er->setTaps(many, ones, 12);
    CHECK_EQUAL((float)er->getTapCount(0), 8.0f);
    CHECK_EQUAL((float)er->getTapOffset(0, 0), 48.0f);
    CHECK_EQUAL((float)er->getTapOffset(0, 7), 384.0f);

    TEST("EarlyReflections size: times scale, gains kept, taps past the line dropped");
    er->setTaps(t, g, 6);
    er->setSize(2);
    const uint32_t doubled[] = {0, 298, 960, 961, 1920};
    const float kept[] = {0.3f, -0.8f, 0.5f, 0.125f, 0.25f};
    CHECK_EQUAL((float)er->getTapCount(0), 5.0f);
    for(size_t m = 0; m < 5; ++m){
      CHECK_EQUAL((float)er->getTapOffset(0, m), (float)doubled[m]);
      CHECK_CLOSE(er->getTapGain(0, m), kept[m], 1e-7f);
    }
    er->setSize(10);
    CHECK_EQUAL((float)er->getTapCount(0), 2.0f); // 0 and 1488; 0.01 s * 10 is past the line
    er->setSize(0.5f);
    CHECK_EQUAL((float)er->getTapOffset(0, 3), 480.0f);
    CHECK_CLOSE(er->getSize(), 0.5f, 0);
    EarlyReflections::destroy(er);
  }

  void testProcess(){
    TEST("EarlyReflections processing: impulse response is the table at every block length");
    EarlyReflections* er = EarlyReflections::create(SR, 0.1f, 64, 2);
    er->setFadeLength(0);
    er->scatter(40, 0.08f, EarlyReflections::DECAY, 0.3f, 5);
    checkImpulse(er, 6000);
    EarlyReflections::Room room;
    room.direct = true;
    er->setRoom(room);
    checkImpulse(er, 6000);

    TEST("EarlyReflections processing: noise matches a direct sparse convolution");
    const size_t n = 32768;
    float* x = new float[n];
    float* y = new float[n];
    RandomSource rng(3);
    for(size_t i = 0; i < n; ++i)
      x[i] = rng.nextBipolar();
    er->clear();
    for(size_t i = 0; i < n; i += 32)
      er->process(x + i, y + i, 32);
    double worst = 0;
    for(size_t i = 0; i < n; i += 37){
      double acc = 0;
      for(size_t m = 0; m < er->getTapCount(0); ++m){
        size_t k = er->getTapOffset(0, m);
        if(k <= i)
          acc += (double)er->getTapGain(0, m) * x[i - k];
      }
      worst = max(worst, fabs(acc - y[i]));
    }
    CHECK(worst < 1e-5);
    delete[] x;
    delete[] y;
    EarlyReflections::destroy(er);

    TEST("EarlyReflections processing: FloatArray arrays of unequal length process the shorter");
    EarlyReflections* a = EarlyReflections::create(SR, 0.01f, 16);
    EarlyReflections* b = EarlyReflections::create(SR, 0.01f, 16);
    const float t[3] = {0.0f, 0.001f, 0.004f};
    const float g[3] = {1.0f, 0.5f, -0.25f};
    a->setTaps(t, g, 3);
    b->setTaps(t, g, 3);
    float in[64], out[64], ref[64];
    for(size_t i = 0; i < 64; ++i)
      in[i] = rng.nextBipolar();
    for(size_t k = 0; k < 4; ++k){
      // in past 40 is unreadable to process(): any read of it shows as a NaN
      for(size_t i = 40; i < 64; ++i)
        in[i] = NAN;
      for(size_t i = 0; i < 64; ++i)
        out[i] = 7.0f;
      a->process(FloatArray(in, 40), FloatArray(out, 64));
      b->process(in, ref, 40);
      bool same = true;
      for(size_t i = 0; i < 40; ++i)
        same &= out[i] == ref[i];
      CHECK(same);
      bool untouched = true;
      for(size_t i = 40; i < 64; ++i)
        untouched &= out[i] == 7.0f;
      CHECK(untouched);
      for(size_t i = 0; i < 40; ++i)
        in[i] = rng.nextBipolar();
    }
    // a longer input: the output's length
    for(size_t i = 0; i < 64; ++i)
      in[i] = rng.nextBipolar();
    for(size_t i = 0; i < 64; ++i)
      out[i] = 7.0f;
    a->process(FloatArray(in, 64), FloatArray(out, 24));
    b->process(in, ref, 24);
    bool same = true;
    for(size_t i = 0; i < 24; ++i)
      same &= out[i] == ref[i];
    CHECK(same);
    bool untouched = true;
    for(size_t i = 24; i < 64; ++i)
      untouched &= out[i] == 7.0f;
    CHECK(untouched);
    EarlyReflections::destroy(a);
    EarlyReflections::destroy(b);
  }

  static double dist(const double* a, const double* b){
    return sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
  }

  /**
   * setRoom()'s taps with one coefficient for every wall, worked out as the
   * block did before it took a coefficient per wall: beta^n d0 / d.
   */
  static size_t uniformRoom(const EarlyReflections::Room& room, float beta, size_t c, size_t outputs,
                            float maxLength, float* times, float* gains, size_t capacity){
    const float* l = room.size;
    const float* s = room.source;
    const float* r = room.listener;
    const float d0 = sqrtf((s[0] - r[0]) * (s[0] - r[0]) + (s[1] - r[1]) * (s[1] - r[1]) + (s[2] - r[2]) * (s[2] - r[2]));
    float rx = outputs > 1 ? r[0] + ((float)c - 0.5f * (outputs - 1)) * room.spacing : r[0];
    size_t count = 0;
    const int order = room.order;
    for(int i = -order; i <= order; ++i){
      float dx = image(i, l[0], s[0]) - rx;
      for(int j = abs(i) - order; j <= order - abs(i); ++j){
        float dy = image(j, l[1], s[1]) - r[1];
        for(int k = abs(i) + abs(j) - order; k <= order - abs(i) - abs(j); ++k){
          int n = abs(i) + abs(j) + abs(k);
          if(n == 0 && !room.direct)
            continue;
          float dz = image(k, l[2], s[2]) - r[2];
          float d = sqrtf(dx * dx + dy * dy + dz * dz);
          if(d > maxLength * room.c)
            continue;
          float g = (n == 0 ? 1.0f : powf(beta, (float)n)) * d0 / max(d, 0.01f);
          // in time order, after equal times; the earliest `capacity` kept
          float t = d / room.c;
          size_t m = count;
          if(m == capacity){
            if(t >= times[m - 1])
              continue;
            --m;
          }
          size_t q = m;
          while(q > 0 && times[q - 1] > t){
            times[q] = times[q - 1];
            gains[q] = gains[q - 1];
            --q;
          }
          times[q] = t;
          gains[q] = g;
          count = m + 1;
        }
      }
    }
    return count;
  }
  static float image(int i, float l, float s){
    return (i & 1) ? (float)(i + 1) * l - s : (float)i * l + s;
  }

  struct Image {
    double t, g;
  };
  /**
   * Images in Allen and Berkley's parity form, in double: along x, (1 - 2u)
   * xs + 2 q Lx, |q - u| hits on the wall at 0 and |q| on the wall at Lx;
   * gain the product of each wall's coefficient to its hits, times d0 / d.
   * Images of gain 0 left out.
   */
  static size_t wallImages(const EarlyReflections::Room& room, const double* beta, Image* out){
    const double s[3] = {room.source[0], room.source[1], room.source[2]};
    const double r[3] = {room.listener[0], room.listener[1], room.listener[2]};
    const double d0 = dist(s, r);
    const int order = room.order;
    size_t count = 0;
    for(int qx = -order; qx <= order; ++qx) for(int ux = 0; ux < 2; ++ux)
    for(int qy = -order; qy <= order; ++qy) for(int uy = 0; uy < 2; ++uy)
    for(int qz = -order; qz <= order; ++qz) for(int uz = 0; uz < 2; ++uz){
      const int q[3] = {qx, qy, qz}, u[3] = {ux, uy, uz};
      double p[3], g = 1;
      int n = 0;
      for(int a = 0; a < 3; ++a){
        p[a] = (1 - 2 * u[a]) * s[a] + 2 * q[a] * room.size[a];
        const int low = abs(q[a] - u[a]), high = abs(q[a]);
        n += low + high;
        g *= pow(beta[2 * a], low) * pow(beta[2 * a + 1], high);
      }
      if(n > order || (n == 0 && !room.direct) || g == 0)
        continue;
      const double d = dist(p, r);
      out[count].t = d / room.c;
      out[count++].g = g * d0 / d;
    }
    return count;
  }

  /**
   * Output 0's pattern is the n images of ref, each tap matched to one
   * unused image within float rounding (images at the same time, mirrored
   * about the listener, may come in either order)
   */
  static bool matches(EarlyReflections* er, const Image* ref, size_t n){
    if(er->getPatternCount(0) != n)
      return false;
    bool* used = new bool[n];
    memset(used, 0, n * sizeof(bool));
    bool ok = true;
    for(size_t m = 0; m < n && ok; ++m){
      const double t = er->getPatternTime(0, m), g = er->getPatternGain(0, m);
      size_t q = 0;
      while(q < n && (used[q] || fabs(ref[q].t - t) > 1e-7 || fabs(ref[q].g - g) > 1e-6))
        ++q;
      ok = q < n;
      if(ok)
        used[q] = true;
      else
        debugMessage("unmatched tap: t, g", (float)t, (float)g);
    }
    delete[] used;
    return ok;
  }

  void testWalls(){
    TEST("EarlyReflections walls: every wall alike gives the taps of one coefficient exactly");
    const size_t cap = 2048;
    float* t = new float[cap];
    float* g = new float[cap];
    EarlyReflections* st = EarlyReflections::create(SR, 0.15f, cap, 2);
    EarlyReflections* few = EarlyReflections::create(SR, 0.15f, 40, 2);
    const float betas[] = {0.95f, 0.8f, 0.7f, 0.3f};
    bool same = true;
    size_t checked = 0;
    for(float beta : betas){
      for(int order = 0; order <= 6; order += 3){
        for(int direct = 0; direct < 2; ++direct){
          EarlyReflections::Room room;
          room.order = order;
          room.direct = direct;
          room.reflection = beta;
          for(int set = 0; set < 3; ++set){
            // reflection alone; every wall set to it; walls set, reflection else
            if(set > 0)
              for(int w = 0; w < 6; ++w)
                room.walls[w] = beta;
            if(set == 2)
              room.reflection = 0.5f;
            for(EarlyReflections* e : {st, few}){
              e->setRoom(room);
              for(size_t c = 0; c < 2; ++c){
                size_t n = uniformRoom(room, beta, c, 2, 0.15f, t, g, e->getMaxTaps());
                same = same && e->getPatternCount(c) == n;
                for(size_t m = 0; m < n && m < e->getPatternCount(c); ++m)
                  same = same && e->getPatternTime(c, m) == t[m] && e->getPatternGain(c, m) == g[m];
                checked += n;
              }
            }
          }
        }
      }
    }
    CHECK(same);
    CHECK(checked > 1000);
    // the default room's table, as the designs use it
    {
      EarlyReflections::Room room;
      st->setRoom(room);
      size_t n = uniformRoom(room, 0.8f, 0, 2, 0.15f, t, g, cap);
      CHECK_EQUAL((float)st->getPatternCount(0), (float)n);
      bool exact = true;
      for(size_t m = 0; m < n; ++m)
        exact = exact && st->getPatternGain(0, m) == g[m];
      CHECK(exact);
    }

    TEST("EarlyReflections walls: a wall at 0 removes every image that hits it");
    EarlyReflections* er = EarlyReflections::create(SR, 0.2f, cap, 1);
    Image* ref = new Image[cap];
    EarlyReflections::Room room;
    room.size[0] = 5; room.size[1] = 4; room.size[2] = 3;
    room.source[0] = 1; room.source[1] = 1; room.source[2] = 1;
    room.listener[0] = 3; room.listener[1] = 2; room.listener[2] = 1.4f;
    room.order = 4;
    room.direct = true;
    // images of order <= 4 with the direct path: 129
    const size_t all = 129;
    for(int w = 0; w < 6; ++w){
      double beta[6];
      for(int v = 0; v < 6; ++v){
        beta[v] = v == w ? 0.0 : 0.8;
        room.walls[v] = (float)beta[v];
      }
      er->setRoom(room);
      size_t n = wallImages(room, beta, ref);
      // the order-n images hitting a given wall: all but the half-space's
      // images that never reach it
      CHECK(n < all);
      CHECK_EQUAL((float)er->getPatternCount(0), (float)n);
      bool none = true;
      for(size_t m = 0; m < er->getPatternCount(0); ++m)
        none = none && er->getPatternGain(0, m) != 0;
      CHECK(none);
      CHECK(matches(er, ref, n));
    }
    // one first-order image per wall: a wall at 0 removes exactly its own
    room.order = 1;
    room.direct = false;
    for(int w = 0; w < 6; ++w){
      for(int v = 0; v < 6; ++v)
        room.walls[v] = v == w ? 0.0f : 0.8f;
      CHECK_EQUAL((float)er->setRoom(room), 5.0f);
    }

    TEST("EarlyReflections walls: distinct coefficients give each image its walls' product");
    const double mixed[6] = {0.9, 0.6, 0.75, 0.5, 0.95, 0.3};
    room.order = 5;
    room.direct = false;
    for(int v = 0; v < 6; ++v)
      room.walls[v] = (float)mixed[v];
    er->setRoom(room);
    size_t n = wallImages(room, mixed, ref);
    CHECK_EQUAL((float)er->getPatternCount(0), (float)n);
    CHECK(matches(er, ref, n));
    // the first-order image off the x = Lx wall (9, 1, 1) carries 0.6
    const double src[3] = {1, 1, 1}, lis[3] = {3, 2, 1.4}, far[3] = {9, 1, 1};
    room.order = 1;
    er->setRoom(room);
    bool found = false;
    for(size_t m = 0; m < er->getPatternCount(0); ++m)
      if(fabs(er->getPatternTime(0, m) - dist(far, lis) / 343.0) < 1e-7)
        found = fabs(er->getPatternGain(0, m) - 0.6 * dist(src, lis) / dist(far, lis)) < 1e-6;
    CHECK(found);
    // walls out of range are clamped to 0 and 1
    for(int v = 0; v < 6; ++v)
      room.walls[v] = 2.0f;
    room.reflection = 0.1f;
    er->setRoom(room);
    bool unit = true;
    for(size_t m = 0; m < er->getPatternCount(0); ++m)
      unit = unit && er->getPatternGain(0, m) > 0.1f;
    CHECK(unit);
    delete[] ref;
    delete[] t;
    delete[] g;
    EarlyReflections::destroy(er);
    EarlyReflections::destroy(st);
    EarlyReflections::destroy(few);
  }

  void testRoom(){
    TEST("EarlyReflections room: first-order taps against hand-computed mirror images");
    EarlyReflections* er = EarlyReflections::create(SR, 0.2f, 1024, 1);
    EarlyReflections::Room room;
    room.size[0] = 5; room.size[1] = 4; room.size[2] = 3;
    room.source[0] = 1; room.source[1] = 1; room.source[2] = 1;
    room.listener[0] = 3; room.listener[1] = 2; room.listener[2] = 1.4f;
    room.reflection = 0.7f;
    room.order = 1;
    size_t kept = er->setRoom(room);
    CHECK_EQUAL((float)kept, 6.0f);
    // the source mirrored in the walls x = 0, x = 5, y = 0, y = 4, z = 0, z = 3
    const double images[6][3] = {{-1, 1, 1}, {9, 1, 1}, {1, -1, 1}, {1, 7, 1}, {1, 1, -1}, {1, 1, 5}};
    const double src[3] = {1, 1, 1}, lis[3] = {3, 2, 1.4};
    const double d0 = dist(src, lis);
    double d[6];
    for(int i = 0; i < 6; ++i)
      d[i] = dist(images[i], lis);
    for(int i = 0; i < 6; ++i) // sort
      for(int j = i + 1; j < 6; ++j)
        if(d[j] < d[i]){ double s = d[i]; d[i] = d[j]; d[j] = s; }
    for(size_t m = 0; m < 6; ++m){
      CHECK_CLOSE(er->getPatternTime(0, m), (float)(d[m] / 343.0), 1e-6f);
      CHECK_CLOSE(er->getPatternGain(0, m), (float)(0.7 * d0 / d[m]), 1e-6f);
      CHECK_EQUAL((float)er->getTapOffset(0, m), floorf((float)(d[m] / 343.0 * SR) + 0.5f));
    }
    room.direct = true;
    er->setRoom(room);
    CHECK_CLOSE(er->getPatternTime(0, 0), (float)(d0 / 343.0), 1e-6f);
    CHECK_CLOSE(er->getPatternGain(0, 0), 1.0f, 1e-6f);

    TEST("EarlyReflections room: image counts, gains by order, echo density build-up");
    // order N: (2N + 1)(2N^2 + 2N + 3) / 3 images with the direct path
    for(int order = 0; order <= 4; ++order){
      room.order = order;
      er->setRoom(room);
      CHECK_EQUAL((float)er->getPatternCount(0), (float)((2 * order + 1) * (2 * order * order + 2 * order + 3) / 3));
    }
    // gains times distance over d0 are powers of beta
    bool powers = true;
    for(size_t m = 0; m < er->getPatternCount(0); ++m){
      double n = log(er->getPatternGain(0, m) * er->getPatternTime(0, m) * 343.0 / d0) / log(0.7);
      powers = powers && fabs(n - floor(n + 0.5)) < 1e-3;
    }
    CHECK(powers);
    // complete to 30 ms (10.3 m) with N >= 10.3 (1/5 + 1/4 + 1/3) + 3
    room.order = 12;
    er->setRoom(room);
    const double V = 60;
    const float ts[] = {0.015f, 0.02f, 0.03f};
    for(float tt : ts){
      size_t count = 0;
      for(size_t m = 0; m < er->getPatternCount(0); ++m)
        count += er->getPatternTime(0, m) <= tt;
      double model = 4 * M_PI * pow(343.0 * tt, 3) / (3 * V);
      CHECK(fabs(count / model - 1) < 0.15);
      if(fabs(count / model - 1) >= 0.15)
        debugMessage("t, count, model", tt, (float)count, (float)model);
    }

    TEST("EarlyReflections room: two receivers spaced along x");
    EarlyReflections* st = EarlyReflections::create(SR, 0.1f, 256, 2);
    room.order = 0;
    room.spacing = 0.5f;
    st->setRoom(room);
    const double left[3] = {2.75, 2, 1.4}, right[3] = {3.25, 2, 1.4};
    CHECK_CLOSE(st->getPatternTime(0, 0), (float)(dist(src, left) / 343.0), 1e-6f);
    CHECK_CLOSE(st->getPatternTime(1, 0), (float)(dist(src, right) / 343.0), 1e-6f);
    CHECK_CLOSE(st->getPatternGain(1, 0), (float)(d0 / dist(src, right)), 1e-6f);
    EarlyReflections::destroy(st);
    EarlyReflections::destroy(er);
  }

  void testScatter(){
    TEST("EarlyReflections scatter: cells, unit energy, envelopes, seeds");
    EarlyReflections* er = EarlyReflections::create(SR, 0.2f, 128, 2);
    const EarlyReflections::Shape shapes[] = {EarlyReflections::DECAY, EarlyReflections::REVERSE,
                                              EarlyReflections::GATE};
    for(EarlyReflections::Shape shape : shapes){
      er->scatter(100, 0.15f, shape, 0.2f, 9);
      for(size_t c = 0; c < 2; ++c){
        CHECK_EQUAL((float)er->getPatternCount(c), 100.0f);
        bool cells = true;
        double energy = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
        int positive = 0;
        for(size_t m = 0; m < 100; ++m){
          double t = er->getPatternTime(c, m), g = er->getPatternGain(c, m);
          cells = cells && t >= m * 0.0015 - 1e-7 && t < (m + 1) * 0.0015 + 1e-7;
          energy += g * g;
          positive += g > 0;
          double y = log(fabs(g));
          sx += t; sy += y; sxx += t * t; sxy += t * y;
        }
        CHECK(cells);
        CHECK_CLOSE((float)energy, 1.0f, 1e-5f);
        CHECK(positive > 30 && positive < 70);
        double slope = (100 * sxy - sx * sy) / (100 * sxx - sx * sx);
        double expected = shape == EarlyReflections::DECAY ? -log(1000.0) / 0.2 :
          shape == EarlyReflections::REVERSE ? log(1000.0) / 0.2 : 0;
        CHECK(fabs(slope - expected) < 1e-3 * log(1000.0) / 0.2);
      }
    }
    er->scatter(100, 0.15f, EarlyReflections::GATE, 0.2f, 9);
    float t0 = er->getPatternTime(0, 50), t1 = er->getPatternTime(1, 50);
    CHECK(t0 != t1);
    er->scatter(100, 0.15f, EarlyReflections::DECAY, 0.5f, 9);
    CHECK_CLOSE(er->getPatternTime(0, 50), t0, 0);
    er->scatter(100, 0.15f, EarlyReflections::DECAY, 0.5f, 10);
    CHECK(er->getPatternTime(0, 50) != t0);
    er->scatter(500, 0.15f, EarlyReflections::DECAY, 0.5f, 10);
    CHECK_EQUAL((float)er->getPatternCount(0), 128.0f);
    EarlyReflections::destroy(er);
  }

  void testFade(){
    TEST("EarlyReflections fade: a change while running blends old and new tables");
    const size_t F = 300, n = 4096, at = 1024;
    EarlyReflections* er = EarlyReflections::create(SR, 0.05f, 64, 1);
    EarlyReflections* a = EarlyReflections::create(SR, 0.05f, 64, 1);
    EarlyReflections* b = EarlyReflections::create(SR, 0.05f, 64, 1);
    er->setFadeLength(F);
    er->scatter(30, 0.03f, EarlyReflections::DECAY, 0.1f, 2);
    a->scatter(30, 0.03f, EarlyReflections::DECAY, 0.1f, 2);
    b->scatter(30, 0.03f, EarlyReflections::DECAY, 0.1f, 2);
    b->setSize(1.4f);
    CHECK(!er->isFading()); // before running: at once
    float* x = new float[n];
    float* y = new float[n];
    float* ya = new float[n];
    float* yb = new float[n];
    RandomSource rng(4);
    for(size_t i = 0; i < n; ++i)
      x[i] = rng.nextBipolar();
    bool queued = false;
    for(size_t i = 0; i < n; i += 32){
      if(i == at)
        er->setSize(1.4f);
      if(i == at + 64)
        er->setSize(0.8f); // waits for the fade
      er->process(x + i, y + i, 32);
      if(i == (at + F) / 32 * 32 + 32) // in the second fade
        queued = er->isFading();
    }
    a->process(x, ya, n);
    b->process(x, yb, n);
    float worst = 0;
    for(size_t i = 0; i < at + F; ++i){
      float w = 0;
      if(i >= at){
        float s = TimeChange<DELAY_INTEGER>::quarterSine((float)(i - at + 1) / F);
        w = s * s;
      }
      worst = max(worst, fabsf(y[i] - (ya[i] + w * (yb[i] - ya[i]))));
    }
    CHECK(worst < 1e-5f);
    if(worst >= 1e-5f)
      debugMessage("fade worst", worst);
    // the queued change starts as the first ends, and finishes
    CHECK(queued);
    CHECK(!er->isFading());
    CHECK_CLOSE(er->getSize(), 0.8f, 0);
    a->setFadeLength(0);
    a->setSize(0.8f);
    bool same = er->getTapCount(0) == a->getTapCount(0);
    for(size_t m = 0; same && m < a->getTapCount(0); ++m)
      same = er->getTapOffset(0, m) == a->getTapOffset(0, m);
    CHECK(same);

    TEST("EarlyReflections fade: clear() ends a fade, the next change is at once");
    er->setSize(1.0f);
    CHECK(er->isFading());
    er->clear();
    CHECK(!er->isFading());
    er->setSize(1.2f);
    CHECK(!er->isFading());
    delete[] x;
    delete[] y;
    delete[] ya;
    delete[] yb;
    EarlyReflections::destroy(er);
    EarlyReflections::destroy(a);
    EarlyReflections::destroy(b);
  }

  /** Output c's impulse response from the table, each group through its shelf, in double */
  static void groupReference(EarlyReflections* er, size_t c, double* ref, size_t n){
    double* x = new double[n];
    memset(ref, 0, n * sizeof(double));
    for(size_t j = 0; j < EarlyReflections::MAX_GROUPS; ++j){
      memset(x, 0, n * sizeof(double));
      bool any = false;
      for(size_t m = 0; m < er->getTapCount(c); ++m){
        if(er->getTapGroup(c, m) == j){
          x[er->getTapOffset(c, m)] += er->getTapGain(c, m);
          any = true;
        }
      }
      if(!any)
        continue;
      const double low = er->getGroupLow(j), high = er->getGroupHigh(j);
      if(low == 1 && high == 1){
        for(size_t i = 0; i < n; ++i)
          ref[i] += x[i];
        continue;
      }
      const double K = tan(M_PI * er->getGroupFrequency(j) / SR);
      const double b0 = (low * K + high) / (K + 1), b1 = (low * K - high) / (K + 1), a1 = (K - 1) / (K + 1);
      double x1 = 0, y1 = 0;
      for(size_t i = 0; i < n; ++i){
        double y = b0 * x[i] + b1 * x1 - a1 * y1;
        x1 = x[i];
        y1 = y;
        ref[i] += y;
      }
    }
    delete[] x;
  }

  void testGroups(){
    TEST("EarlyReflections groups: taps keep their group, merge only within it");
    EarlyReflections* er = EarlyReflections::create(SR, 0.05f, 16, 2);
    er->setFadeLength(0);
    const float t[] = {0.001f, 0.001f, 0.002f, 0.001f, 0.003f, 0.0040001f, 0.004f};
    const float g[] = {0.5f, 0.25f, -0.5f, 0.125f, 0.3f, 0.2f, 0.1f};
    const uint8_t q[] = {1, 0, 2, 1, 3, 2, 9}; // 9: the last group
    er->setTaps(t, g, 7, q);
    CHECK_EQUAL((float)er->getPatternCount(0), 7.0f);
    CHECK_EQUAL((float)er->getPatternGroup(0, 5), 3.0f); // 0.004 s, sorted before 0.0040001 s
    // 48: group 1 (0.5 + 0.125, around group 0's tap) and group 0; 96, 144;
    // 192: groups 3 and 2, in time order
    CHECK_EQUAL((float)er->getTapCount(0), 6.0f);
    const uint32_t offsets[] = {48, 48, 96, 144, 192, 192};
    const size_t groups[] = {1, 0, 2, 3, 3, 2};
    const float gains[] = {0.625f, 0.25f, -0.5f, 0.3f, 0.1f, 0.2f};
    for(size_t m = 0; m < 6; ++m){
      CHECK_EQUAL((float)er->getTapOffset(0, m), (float)offsets[m]);
      CHECK_EQUAL((float)er->getTapGroup(0, m), (float)groups[m]);
      CHECK_CLOSE(er->getTapGain(0, m), gains[m], 1e-7f);
    }

    TEST("EarlyReflections groups: unfiltered groups render as one group, bit for bit");
    EarlyReflections* plain = EarlyReflections::create(SR, 0.1f, 64, 2);
    EarlyReflections* grouped = EarlyReflections::create(SR, 0.1f, 64, 2);
    plain->scatter(40, 0.08f, EarlyReflections::DECAY, 0.3f, 5);
    float tt[40], gg[40];
    uint8_t qq[40];
    for(size_t c = 0; c < 2; ++c){
      for(size_t m = 0; m < 40; ++m){
        tt[m] = plain->getPatternTime(c, m);
        gg[m] = plain->getPatternGain(c, m);
        qq[m] = m % 4;
      }
      grouped->setTaps(c, tt, gg, 40, qq);
    }
    grouped->setGroupFilter(2, 1, 1, 3000); // still unfiltered
    const size_t n = 8192;
    float* x = new float[n];
    float* y[2] = {new float[n], new float[n]};
    float* z[2] = {new float[n], new float[n]};
    RandomSource rng(11);
    for(size_t i = 0; i < n; ++i)
      x[i] = rng.nextBipolar();
    for(size_t i = 0; i < n; i += 32){
      plain->process(x + i, y[0] + i, y[1] + i, 32);
      grouped->process(x + i, z[0] + i, z[1] + i, 32);
    }
    CHECK(memcmp(y[0], z[0], n * sizeof(float)) == 0 && memcmp(y[1], z[1], n * sizeof(float)) == 0);

    TEST("EarlyReflections groups: shelf coefficients give low at DC and high at Nyquist");
    grouped->setFadeLength(0);
    grouped->setGroupFilter(1, 0.8f, 0.2f, 2000);
    grouped->setGroupFilter(2, 1.0f, 0.0f, 6000);
    grouped->setGroupFilter(3, 0.5f, 0.5f, 500);
    float b0, b1, a1;
    grouped->getGroupCoefficients(1, &b0, &b1, &a1);
    CHECK_CLOSE((b0 + b1) / (1 + a1), 0.8f, 1e-5f);
    CHECK_CLOSE((b0 - b1) / (1 - a1), 0.2f, 1e-5f);
    grouped->getGroupCoefficients(2, &b0, &b1, &a1);
    CHECK_CLOSE((b0 - b1) / (1 - a1), 0.0f, 1e-6f);
    // the one-pole lowpass is 3 dB down at its frequency
    {
      const double w = 2 * M_PI * 6000 / SR;
      double re = b0 + b1 * cos(w), im = -b1 * sin(w), dre = 1 + a1 * cos(w), dim = -a1 * sin(w);
      double mag = sqrt((re * re + im * im) / (dre * dre + dim * dim));
      CHECK_CLOSE((float)mag, (float)M_SQRT1_2, 1e-4f);
    }
    grouped->getGroupCoefficients(3, &b0, &b1, &a1);
    CHECK_CLOSE(b0, 0.5f, 1e-6f);
    CHECK_CLOSE(b1 / a1, 0.5f, 1e-5f);

    TEST("EarlyReflections groups: filtered impulse response at every block length");
    const size_t lens[] = {1, 7, 32, 64, 65, 100, 256};
    const size_t N = 6000;
    float* h = new float[N];
    double* ref = new double[N];
    for(size_t c = 0; c < 2; ++c){
      groupReference(grouped, c, ref, N);
      for(size_t len : lens){
        impulse(grouped, h, N, len, c);
        double worst = 0;
        for(size_t i = 0; i < N; ++i)
          worst = max(worst, fabs(h[i] - ref[i]));
        CHECK(worst < 1e-6);
        if(worst >= 1e-6)
          debugMessage("output, block, worst", (float)c, (float)len, (float)worst);
      }
    }

    TEST("EarlyReflections groups: a filter change while running crossfades, then settles");
    EarlyReflections* after = EarlyReflections::create(SR, 0.1f, 64, 2);
    for(size_t c = 0; c < 2; ++c){
      for(size_t m = 0; m < 40; ++m){
        tt[m] = grouped->getPatternTime(c, m);
        gg[m] = grouped->getPatternGain(c, m);
        qq[m] = grouped->getPatternGroup(c, m);
      }
      after->setTaps(c, tt, gg, 40, qq);
    }
    for(size_t j = 0; j < EarlyReflections::MAX_GROUPS; ++j)
      after->setGroupFilter(j, grouped->getGroupLow(j), grouped->getGroupHigh(j), grouped->getGroupFrequency(j));
    after->setGroupFilter(1, 0.6f, 0.05f, 1500);
    grouped->clear();
    grouped->setFadeLength(512);
    const size_t at = 2048;
    for(size_t i = 0; i < n; i += 32){
      if(i == at){
        grouped->setGroupFilter(1, 0.6f, 0.05f, 1500);
        CHECK(grouped->isFading());
      }
      grouped->process(x + i, z[0] + i, z[1] + i, 32);
      after->process(x + i, y[0] + i, y[1] + i, 32);
    }
    CHECK(!grouped->isFading());
    // the old state carried into the new filter dies out with its pole (1500 Hz: tens of samples)
    float late = 0;
    for(size_t i = at + 1024; i < n; ++i)
      late = max(late, max(fabsf(z[0][i] - y[0][i]), fabsf(z[1][i] - y[1][i])));
    CHECK(late < 1e-5f);
    if(late >= 1e-5f)
      debugMessage("after the fade, worst", late);
    // no step: the largest sample-to-sample change in the fade is the signal's own
    float step = 0, own = 0;
    for(size_t i = at; i < at + 512; ++i)
      step = max(step, fabsf(z[0][i] - z[0][i - 1]));
    for(size_t i = 1; i < at; ++i)
      own = max(own, fabsf(z[0][i] - z[0][i - 1]));
    CHECK(step <= 1.5f * own);

    TEST("EarlyReflections groups: setRoom() puts each reflection order in its group");
    EarlyReflections* room = EarlyReflections::create(SR, 0.2f, 1024, 1);
    EarlyReflections::Room r;
    r.reflection = 0.7f;
    r.order = 4;
    r.direct = true;
    r.groups = 3;
    room->setRoom(r);
    const double s[3] = {r.source[0], r.source[1], r.source[2]};
    const double l[3] = {r.listener[0], r.listener[1], r.listener[2]};
    const double d0 = dist(s, l);
    bool ordered = true;
    size_t counts[3] = {0, 0, 0};
    for(size_t m = 0; m < room->getPatternCount(0); ++m){
      double order = log(room->getPatternGain(0, m) * room->getPatternTime(0, m) * 343.0 / d0) / log(0.7);
      int o = (int)floor(order + 0.5);
      size_t want = (size_t)(min(max(o, 1), 3) - 1);
      ordered = ordered && room->getPatternGroup(0, m) == want;
      counts[room->getPatternGroup(0, m)]++;
    }
    CHECK(ordered);
    // order 0 and 1: 1 + 6; order 2: 18; orders 3 and 4: 38 + 66
    CHECK_EQUAL((float)counts[0], 7.0f);
    CHECK_EQUAL((float)counts[1], 18.0f);
    CHECK_EQUAL((float)counts[2], 104.0f);
    r.groups = 1;
    room->setRoom(r);
    bool zero = true;
    for(size_t m = 0; m < room->getPatternCount(0); ++m)
      zero = zero && room->getPatternGroup(0, m) == 0;
    CHECK(zero);

    delete[] x;
    for(size_t c = 0; c < 2; ++c){
      delete[] y[c];
      delete[] z[c];
    }
    delete[] h;
    delete[] ref;
    EarlyReflections::destroy(er);
    EarlyReflections::destroy(plain);
    EarlyReflections::destroy(grouped);
    EarlyReflections::destroy(after);
    EarlyReflections::destroy(room);
  }

  /** Noise through a and b, n samples in blocks of len: the largest difference of both outputs */
  static float compare(EarlyReflections* a, EarlyReflections* b, size_t n, size_t len, float* peak){
    float* x = new float[n];
    float* y[4];
    for(size_t c = 0; c < 4; ++c)
      y[c] = new float[n];
    RandomSource rng(11);
    for(size_t i = 0; i < n; ++i)
      x[i] = rng.nextBipolar();
    for(size_t i = 0; i < n; i += len){
      size_t m = min(len, n - i);
      a->process(x + i, y[0] + i, y[1] + i, m);
      b->process(x + i, y[2] + i, y[3] + i, m);
    }
    float worst = 0;
    *peak = 0;
    for(size_t i = 0; i < n; ++i){
      worst = max(worst, max(fabsf(y[0][i] - y[2][i]), fabsf(y[1][i] - y[3][i])));
      *peak = max(*peak, fabsf(y[0][i]));
    }
    delete[] x;
    for(size_t c = 0; c < 4; ++c)
      delete[] y[c];
    return worst;
  }

  void testBlocked(){
    TEST("EarlyReflections blocked render: the default's output to float rounding");
    // 0.15 s: an 8192-sample line, so 40000 samples wrap it four times
    EarlyReflections* plain = EarlyReflections::create(SR, 0.15f, 256, 2);
    EarlyReflections* fast = EarlyReflections::create(SR, 0.15f, 256, 2);
    CHECK(!fast->isBlockedRender());
    fast->setBlockedRender(true);
    CHECK(fast->isBlockedRender());
    const size_t counts[] = {1, 3, 4, 5, 203, 256};
    const size_t lens[] = {1, 7, 32, 64, 65, 100, 128};
    for(size_t count : counts){
      for(size_t len : lens){
        EarlyReflections* both[] = {plain, fast};
        for(EarlyReflections* e : both){
          e->clear();
          e->setFadeLength(0);
          e->scatter(count, 0.14f, EarlyReflections::GATE, 0, 7);
        }
        float peak;
        float worst = compare(plain, fast, 40000, len, &peak);
        CHECK(worst < 1e-6f * max(peak, 1.0f));
        if(!(worst < 1e-6f * max(peak, 1.0f)))
          debugMessage("taps, block, worst", (float)count, (float)len, worst);
      }
    }
    // the impulse response is still the table, tap for tap
    fast->setFadeLength(0);
    fast->scatter(203, 0.08f, EarlyReflections::DECAY, 0.3f, 5);
    float* h = new float[6000];
    float* ref = new float[6000];
    memset(ref, 0, 6000 * sizeof(float));
    for(size_t m = 0; m < fast->getTapCount(1); ++m)
      ref[fast->getTapOffset(1, m)] += fast->getTapGain(1, m);
    impulse(fast, h, 6000, 64, 1);
    float worst = 0;
    for(size_t i = 0; i < 6000; ++i)
      worst = max(worst, fabsf(h[i] - ref[i]));
    CHECK(worst < 1e-7f);

    TEST("EarlyReflections blocked render: through a table fade");
    EarlyReflections* both[] = {plain, fast};
    for(EarlyReflections* e : both){
      e->clear();
      e->setFadeLength(0);
      e->scatter(256, 0.14f, EarlyReflections::REVERSE, 0.2f, 3);
      e->setFadeLength(2048);
      float in[128], l[128], r[128];
      memset(in, 0, sizeof(in));
      e->process(in, l, r, 128);
      e->setSize(0.7f);
      CHECK(e->isFading());
    }
    float peak;
    worst = compare(plain, fast, 6000, 128, &peak);
    CHECK(worst < 1e-6f * max(peak, 1.0f));
    CHECK(!fast->isFading());

    TEST("EarlyReflections blocked render: a filtered table renders as without it");
    for(EarlyReflections* e : both){
      e->clear();
      e->setFadeLength(0);
      EarlyReflections::Room room;
      room.groups = 3;
      e->setRoom(room);
      e->setGroupFilter(1, 0.8f, 0.3f, 3000);
    }
    worst = compare(plain, fast, 20000, 64, &peak);
    CHECK(worst == 0);
    delete[] h;
    delete[] ref;
    EarlyReflections::destroy(plain);
    EarlyReflections::destroy(fast);
  }

  /** a and b hold the same table, tap for tap, on every output */
  static bool sameTable(EarlyReflections* a, EarlyReflections* b){
    for(size_t c = 0; c < a->getOutputs(); ++c){
      if(a->getTapCount(c) != b->getTapCount(c))
        return false;
      for(size_t m = 0; m < a->getTapCount(c); ++m)
        if(a->getTapOffset(c, m) != b->getTapOffset(c, m) || a->getTapGain(c, m) != b->getTapGain(c, m) ||
           a->getTapGroup(c, m) != b->getTapGroup(c, m))
          return false;
    }
    return true;
  }

  /**
   * One block of noise through a and b; true if their outputs are the same
   * to the bit. `rng` carries the noise from block to block.
   */
  static bool sameBlock(EarlyReflections* a, EarlyReflections* b, RandomSource& rng, size_t len){
    float x[128], y[4][128];
    for(size_t i = 0; i < len; ++i)
      x[i] = rng.nextBipolar();
    a->process(x, y[0], y[1], len);
    b->process(x, y[2], y[3], len);
    return memcmp(y[0], y[2], len * sizeof(float)) == 0 && memcmp(y[1], y[3], len * sizeof(float)) == 0;
  }

  void testStaged(){
    TEST("EarlyReflections staged update: off by default, a change before running applies at once");
    EarlyReflections* plain = EarlyReflections::create(SR, 0.3f, 256, 2);
    EarlyReflections* staged = EarlyReflections::create(SR, 0.3f, 256, 2);
    CHECK(!staged->isStagedUpdate());
    staged->setStagedUpdate(true);
    CHECK(staged->isStagedUpdate());
    EarlyReflections* both[] = {plain, staged};
    for(EarlyReflections* e : both){
      e->setBlockedRender(true);
      e->setFadeLength(512);
      e->scatter(256, 0.25f, EarlyReflections::GATE, 0, 16);
      e->setSize(0.8f);
    }
    CHECK(!staged->isStaging());
    CHECK(sameTable(plain, staged));

    TEST("EarlyReflections staged update: a scatter() of 256 taps takes six calls, then the same fade");
    RandomSource rng(3);
    const size_t len = 128;
    bool same = true;
    for(int k = 0; k < 4; ++k)
      same &= sameBlock(plain, staged, rng, len);
    // the staged one now, the default five calls later: the fades start together
    staged->scatter(256, 0.25f, EarlyReflections::REVERSE, 0.5f, 16);
    int steps = 0;
    for(int k = 0; k < 5; ++k){
      CHECK(staged->isStaging());
      CHECK(!staged->isFading());
      same &= sameBlock(plain, staged, rng, len);
      ++steps;
    }
    plain->scatter(256, 0.25f, EarlyReflections::REVERSE, 0.5f, 16);
    CHECK(staged->isStaging());
    same &= sameBlock(plain, staged, rng, len);
    ++steps;
    CHECK(steps == 6);
    CHECK(!staged->isStaging());
    CHECK(staged->isFading());
    for(int k = 0; k < 8; ++k)
      same &= sameBlock(plain, staged, rng, len);
    CHECK(!staged->isFading());
    CHECK(same);
    CHECK(sameTable(plain, staged));

    TEST("EarlyReflections staged update: a size change takes two calls");
    staged->setSize(0.6f);
    same = sameBlock(plain, staged, rng, len);
    CHECK(staged->isStaging());
    plain->setSize(0.6f);
    same &= sameBlock(plain, staged, rng, len);
    CHECK(!staged->isStaging());
    CHECK(staged->isFading());
    for(int k = 0; k < 8; ++k)
      same &= sameBlock(plain, staged, rng, len);
    CHECK(same);
    CHECK(sameTable(plain, staged));

    TEST("EarlyReflections staged update: the pattern during a fade, the taps after it");
    staged->setSize(0.9f);
    same = sameBlock(plain, staged, rng, len);
    plain->setSize(0.9f);
    same &= sameBlock(plain, staged, rng, len);
    CHECK(staged->isFading());
    // the fade: 512 samples, that call and the next three; the patterns,
    // two calls each, run through its last three and one call past it
    staged->scatter(200, 0.2f, EarlyReflections::DECAY, 0.3f, 4);
    same &= sameBlock(plain, staged, rng, len);
    same &= sameBlock(plain, staged, rng, len);
    CHECK(staged->getPatternCount(1) != 200);
    CHECK(staged->isFading());
    same &= sameBlock(plain, staged, rng, len);
    CHECK(!staged->isFading());
    same &= sameBlock(plain, staged, rng, len);
    CHECK(staged->getPatternCount(1) == 200);
    CHECK(staged->isStaging());
    same &= sameBlock(plain, staged, rng, len);
    CHECK(staged->isStaging());
    CHECK(staged->isStaging());
    plain->scatter(200, 0.2f, EarlyReflections::DECAY, 0.3f, 4);
    same &= sameBlock(plain, staged, rng, len);
    CHECK(!staged->isStaging());
    CHECK(staged->isFading());
    for(int k = 0; k < 8; ++k)
      same &= sameBlock(plain, staged, rng, len);
    CHECK(same);
    CHECK(sameTable(plain, staged));

    TEST("EarlyReflections staged update: a change during the steps starts the taps again");
    EarlyReflections* ref = EarlyReflections::create(SR, 0.3f, 256, 2);
    ref->scatter(256, 0.25f, EarlyReflections::GATE, 0, 9);
    ref->setSize(1.1f);
    staged->scatter(256, 0.25f, EarlyReflections::GATE, 0, 9);
    plain->scatter(256, 0.25f, EarlyReflections::GATE, 0, 9);
    for(int k = 0; k < 5; ++k) // both patterns, output 0's taps
      sameBlock(plain, staged, rng, len);
    staged->setSize(1.1f);
    plain->setSize(1.1f);
    sameBlock(plain, staged, rng, len);
    CHECK(staged->isStaging());
    CHECK(!staged->isFading());
    sameBlock(plain, staged, rng, len);
    CHECK(!staged->isStaging());
    CHECK(staged->isFading());
    CHECK(staged->getSize() == 1.1f);
    // the default faded twice, the scatter() then the size; staged, once
    for(int k = 0; k < 8; ++k)
      sameBlock(plain, staged, rng, len);
    CHECK(sameTable(ref, staged));
    CHECK(sameTable(plain, staged));
    same = true;
    for(int k = 0; k < 4; ++k)
      same &= sameBlock(plain, staged, rng, len);
    CHECK(same);

    TEST("EarlyReflections staged update: STAGE_TAPS taps a call, the default's patterns to the bit");
    {
      const size_t counts[] = {0, 1, 127, 128, 129, 200, 256};
      for(size_t count : counts){
        staged->scatter(count, 0.2f, EarlyReflections::REVERSE, 0.3f, 21);
        plain->scatter(count, 0.2f, EarlyReflections::REVERSE, 0.3f, 21);
        size_t calls = 0;
        while(staged->isStaging() && calls < 100){
          sameBlock(plain, staged, rng, len);
          ++calls;
        }
        const size_t parts = (count + EarlyReflections::STAGE_TAPS - 1) / EarlyReflections::STAGE_TAPS;
        CHECK(calls == 2 * max(parts, (size_t)1) + 2);
        bool pattern = true;
        for(size_t c = 0; c < 2; ++c){
          pattern &= staged->getPatternCount(c) == plain->getPatternCount(c);
          for(size_t m = 0; m < plain->getPatternCount(c); ++m)
            pattern &= staged->getPatternTime(c, m) == plain->getPatternTime(c, m) &&
              staged->getPatternGain(c, m) == plain->getPatternGain(c, m);
        }
        CHECK(pattern);
        for(int k = 0; k < 12; ++k)
          sameBlock(plain, staged, rng, len);
        CHECK(sameTable(plain, staged));
      }
    }

    TEST("EarlyReflections staged update: a fade length of 0 applies after the last step");
    for(EarlyReflections* e : both)
      e->setFadeLength(0);
    staged->scatter(128, 0.2f, EarlyReflections::DECAY, 0.4f, 2);
    for(int k = 0; k < 3; ++k)
      sameBlock(plain, staged, rng, len);
    CHECK(staged->isStaging());
    plain->scatter(128, 0.2f, EarlyReflections::DECAY, 0.4f, 2);
    same = sameBlock(plain, staged, rng, len);
    CHECK(!staged->isStaging());
    CHECK(!staged->isFading());
    CHECK(sameTable(plain, staged));
    for(int k = 0; k < 4; ++k)
      same &= sameBlock(plain, staged, rng, len);
    CHECK(same);

    TEST("EarlyReflections staged update: setTaps(), setRoom() and filters stage the taps");
    for(EarlyReflections* e : both)
      e->setFadeLength(256);
    staged->scatter(256, 0.25f, EarlyReflections::GATE, 0, 5);
    sameBlock(plain, staged, rng, len); // output 0's pattern
    {
      // one output's taps: the other output's staged pattern is written first
      const float t[] = {0.001f, 0.01f, 0.02f};
      const float g[] = {0.5f, -0.25f, 0.125f};
      staged->setTaps(0, t, g, 3);
      CHECK(staged->getPatternCount(1) == 256);
      plain->scatter(256, 0.25f, EarlyReflections::GATE, 0, 5);
      plain->setTaps(0, t, g, 3);
      CHECK(plain->isFading());
    }
    same = sameBlock(plain, staged, rng, len);
    CHECK(staged->isStaging());
    same &= sameBlock(plain, staged, rng, len);
    CHECK(!staged->isStaging());
    for(int k = 0; k < 4; ++k)
      same &= sameBlock(plain, staged, rng, len);
    CHECK(!same); // the default faded two calls earlier
    CHECK(sameTable(plain, staged));
    EarlyReflections::Room room;
    room.groups = 2;
    ref->setRoom(room);
    ref->setGroupFilter(1, 0.7f, 0.2f, 2000);
    staged->setRoom(room);
    staged->setGroupFilter(1, 0.7f, 0.2f, 2000);
    plain->setRoom(room);
    plain->setGroupFilter(1, 0.7f, 0.2f, 2000);
    sameBlock(plain, staged, rng, len);
    CHECK(staged->isStaging());
    sameBlock(plain, staged, rng, len);
    CHECK(!staged->isStaging());
    CHECK(staged->isFading());
    for(int k = 0; k < 6; ++k)
      sameBlock(plain, staged, rng, len);
    CHECK(sameTable(ref, staged));
    CHECK(sameTable(plain, staged));
    same = true;
    for(int k = 0; k < 4; ++k)
      same &= sameBlock(plain, staged, rng, len);
    CHECK(same);

    TEST("EarlyReflections staged update: clear() and turning it off complete a staged change");
    staged->scatter(100, 0.1f, EarlyReflections::REVERSE, 0.2f, 8);
    CHECK(staged->isStaging());
    staged->clear();
    CHECK(!staged->isStaging());
    plain->clear();
    plain->scatter(100, 0.1f, EarlyReflections::REVERSE, 0.2f, 8);
    CHECK(sameTable(plain, staged));
    // running again: a change stages
    sameBlock(plain, staged, rng, len);
    staged->setSize(1.5f);
    CHECK(staged->isStaging());
    staged->setStagedUpdate(false);
    CHECK(!staged->isStaging());
    CHECK(staged->isFading());
    plain->setSize(1.5f);
    same = true;
    for(int k = 0; k < 4; ++k)
      same &= sameBlock(plain, staged, rng, len);
    CHECK(same);
    CHECK(sameTable(plain, staged));
    EarlyReflections::destroy(ref);
    EarlyReflections::destroy(plain);
    EarlyReflections::destroy(staged);
  }

  EarlyReflectionsTestPatch(){
    testTaps();
    testProcess();
    testRoom();
    testWalls();
    testScatter();
    testFade();
    testGroups();
    testBlocked();
    testStaged();
  }
};
