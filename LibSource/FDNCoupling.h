#ifndef __FDNCoupling_h__
#define __FDNCoupling_h__

#include <stddef.h>
#include <string.h>
#include "basicmaths.h"

/*
 * The coupling of a grouped FDN (G > 1, GroupedFDN; Das & Abel 2021, Das,
 * Schlecht & De Sena 2023): the lines split into G groups of M = N / G
 * consecutive lines, each a room with its own octave T60s (setGroupT60), so
 * the response of coupled rooms decays with G slopes ("chamber into hall").
 * The matrix is
 *
 *   A = (Phi (x) I_M) diag(M_1 .. M_G)
 *
 * each group mixed by its own M x M Mixer (or TVMatrix), then line j of
 * every group mixed with line j of the others by the G x G coupling matrix
 * Phi: A is orthogonal when Phi is, so lossless mode stays lossless.
 * setCoupling(angle) builds Phi as a cascade of rotations by angle between
 * neighbouring groups (0, the default, leaves the rooms apart; pi/4 at
 * G = 2 mixes them evenly); setCouplingMatrix() takes any Phi. A per-group
 * input gain and output gain scale the b and c of that group's lines:
 * input into the chamber only, say, and a listener position that moves
 * through the group output gains. Each line's filter is designed from its
 * group's T60s; the corrector sums every line's energy at its group's
 * T60s, which holds for equally fed, uncoupled groups and is an estimate
 * otherwise. The default delays are FDN<N>'s, so group 0 has the shortest
 * lines (the small room). The coupling costs G multiplies per line per
 * sample.
 */

/**
 * (Phi (x) I_M) in place on G * M lines' chunks of len <= CHUNK samples:
 * line j of every group through Phi, G x G row-major
 */
template<size_t G, size_t M, size_t CHUNK>
void fdnCouple(float* const* bufs, const float* phi, size_t len){
  float m[G * G];
  memcpy(m, phi, sizeof(m));
  for(size_t j = 0; j < M; ++j){
    float* p[G];
    for(size_t h = 0; h < G; ++h)
      p[h] = bufs[h * M + j];
    if constexpr(G == 2){
      float* __restrict a = p[0];
      float* __restrict b = p[1];
      for(size_t n = 0; n < len; ++n){
        const float x = a[n], y = b[n];
        a[n] = m[0] * x + m[1] * y;
        b[n] = m[2] * x + m[3] * y;
      }
      continue;
    }
    float y[G][CHUNK];
    for(size_t g = 0; g < G; ++g){
      float* __restrict out = y[g];
      const float* __restrict in = p[0];
      const float k = m[g * G];
      for(size_t n = 0; n < len; ++n)
        out[n] = k * in[n];
      for(size_t h = 1; h < G; ++h){
        const float* __restrict x = p[h];
        const float kh = m[g * G + h];
        for(size_t n = 0; n < len; ++n)
          out[n] += kh * x[n];
      }
    }
    for(size_t g = 0; g < G; ++g)
      memcpy(p[g], y[g], len * sizeof(float));
  }
}

/**
 * Phi, G x G row-major into m, as rotations by angle radians of groups
 * (0, 1), then (1, 2), ..., (G - 2, G - 1): 0 decouples, and at G = 2 a
 * pass moves sin^2(angle) of a line's energy into the other group
 */
template<size_t G>
void fdnCouplingRotations(float angle, float* m){
  for(size_t g = 0; g < G; ++g)
    for(size_t h = 0; h < G; ++h)
      m[g * G + h] = g == h ? 1 : 0;
  const float c = cosf(angle), s = sinf(angle);
  for(size_t g = 0; g + 1 < G; ++g)
    for(size_t h = 0; h < G; ++h){
      // rows g and g + 1 of R m
      const float u = m[g * G + h], v = m[(g + 1) * G + h];
      m[g * G + h] = c * u + s * v;
      m[(g + 1) * G + h] = c * v - s * u;
    }
}

#endif // __FDNCoupling_h__
