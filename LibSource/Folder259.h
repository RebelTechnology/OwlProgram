#ifndef __Folder259_h__
#define __Folder259_h__

#include "basicmaths.h"
#include "SignalProcessor.h"
#include "Adaa.h"

/**
 * The Buchla 259 wavefolder after Esqueda, Pontynen, Valimaki & Parker
 * (DAFx-17): five folding cells in parallel with a direct path, then a
 * one-pole lowpass at 1.33 kHz, the circuit's fixed tone control.
 *
 * The paper's static map, in volts, with s = sgn(Vin) and each cell 0
 * under its threshold:
 *
 *   V1 = 0.8333 Vin - 0.5    s  for |Vin| > 0.6
 *   V2 = 0.3768 Vin - 1.1281 s  for |Vin| > 2.994
 *   V3 = 0.2829 Vin - 1.5446 s  for |Vin| > 5.46
 *   V4 = 0.5743 Vin - 1.0338 s  for |Vin| > 1.8
 *   V5 = 0.2673 Vin - 1.0907 s  for |Vin| > 4.08
 *   Vout' = -12.000 V1 - 27.777 V2 - 21.428 V3 + 17.647 V4 + 36.363 V5 + 5.000 Vin
 *
 * Each cell is taken as slope (Vin - threshold s), the printed slope and
 * threshold, so it is continuous at its threshold (the printed offsets are
 * that product rounded: Vout' differs from them by under 7e-3 V). A cell is
 * then slope (Vin - t clip(Vin / t)), a dead zone, and
 *
 *   Vout' = SLOPE Vin - sum_k w_k t_k clip(Vin / t_k)
 *
 * with w_k the cell's mix gain times its slope and SLOPE = 5 + sum_k w_k,
 * the slope past the last threshold (-1.673). The map is odd, piecewise
 * linear, 5 V/V at zero, with folds at 0.6, 1.8, 2.994, 4.08 and 5.46 V
 * and peaks of 3.0, -3.0, 3.13, -2.66 and 3.40 V there.
 *
 * Antialiasing is ADAA, exact for this map, of order 1 (the default) or
 * 2 (setOrder). Order 1 (Adaa.h): the mean of Vout' over the segment from
 * Vin[n-1] to Vin[n] is SLOPE times the segment's midpoint less, for each
 * cell, w_k t_k times the hard clip's mean over the segment scaled by
 * 1 / t_k (Adaa::meanClip, which integrates piece by piece: no
 * ill-conditioning at short steps); half a sample of delay and the
 * |cos(pi f / fs)| lowpass. Order 2 (Bilbao, Esqueda, Parker & Valimaki
 * 2017): twice the second divided difference of the second antiderivative
 * over Vin[n], Vin[n-1], Vin[n-2], which is Vout' averaged under the
 * triangular density from the least of the three to the greatest, peaked
 * at the middle one. With each cell written w_k ((Vin - t_k)+ - (-Vin -
 * t_k)+) and the direct path 5 Vin, that is 5 times the three's mean plus
 * each cell's truncated mean under the triangle, in closed form, as ratios
 * within [0, 1]: exact for any spacing, coincident points included, with
 * no fallback. Its kernel, a triangle, falls as sinc^2 where order 1's
 * box falls as sinc: 6 dB an octave more over the band the aliases land
 * in. It adds a sample of delay and the (1 + 2 cos(2 pi f / fs)) / 3
 * lowpass (-1.3 dB at fs / 9.6, so best at twice the rate or more).
 * setAntialiasing(false) gives the plain map.
 *
 * Input and output: Vin = drive x, so drive is the volts a unit input
 * reaches (from 0.6, the first fold, to about 10 for the deepest folding);
 * the output is Vout' / 5, unity gain at zero, and within +-1 for |Vin| up
 * to 10.4. The previous Vin is kept, not the previous x, so a drive change
 * is part of the next segment and needs no smoothing for ADAA's sake.
 * setTone(false) bypasses the 1.33 kHz pole (a TPT one-pole, unity at
 * DC).
 *
 * Cost per sample: order 1, a multiply-add and five hard-clip means (a
 * few compares each, and a division for each threshold the step crosses);
 * order 2, a sort of three, a compare for each threshold under the
 * greatest |Vin| of the three, and two divisions for each the three
 * straddle; plus the pole. On the host (Tools/bench/Folder259Bench.cpp,
 * block 32, a 1 kHz sine at drives 0.5, 3 and 10 V): order 2 6 to 12 ns a
 * sample, order 1 14 to 21, the plain fold 7 to 11, the tone pole within
 * the noise. Single channel; nothing is allocated outside create(); any
 * memory placement.
 */
class Folder259 : public SignalProcessor {
public:
  static constexpr int CELLS = 5;
  static constexpr float TONE_HZ = 1330.0f;
  static constexpr float OUTPUT_GAIN = 0.2f;

  Folder259(float sampleRate = 48000.0f){
    setSampleRate(sampleRate);
  }

  void setSampleRate(float sr){
    float g = tanf((float)M_PI * TONE_HZ / sr);
    toneG = g / (1.0f + g);
  }

  /** Volts per unit input */
  void setDrive(float d){
    drive = d;
  }
  float getDrive() const {
    return drive;
  }

  /** The 1.33 kHz output pole on (default) or bypassed */
  void setTone(bool on){
    tone = on;
  }
  bool getTone() const {
    return tone;
  }

  /** ADAA on (default) or off (the plain map at Vin[n]) */
  void setAntialiasing(bool on){
    adaa = on;
  }
  bool getAntialiasing() const {
    return adaa;
  }

  /** ADAA order, 1 (default) or 2 */
  void setOrder(int n){
    order = n == 2 ? 2 : 1;
  }
  int getOrder() const {
    return order;
  }

  void reset(){
    v1 = v2 = 0.0f;
    toneState = 0.0f;
  }

  /** The paper's map Vout'(Vin), volts */
  static float fold(float v){
    float y = SLOPE * v;
    for(int k = 0; k < CELLS; ++k)
      y -= W[k] * T[k] * Adaa::clip(v * INV_T[k]);
    return y;
  }

  /** The mean of Vout' over the segment from b to a, volts */
  static float foldMean(float a, float b){
    float y = SLOPE * 0.5f * (a + b);
    for(int k = 0; k < CELLS; ++k)
      y -= W[k] * T[k] * Adaa::meanClip(a * INV_T[k], b * INV_T[k]);
    return y;
  }

  /** E[(T - k)+] for T triangular on a <= m <= c with mean mu, k within
   *  (a, c) */
  static float tail(float a, float m, float c, float mu, float k){
    // each ratio is within [0, 1], so a vanishing width costs no precision
    if(k >= m){
      float r = c - k;
      return r * (r / (c - m)) * (r / (c - a)) * (1.0f / 3.0f);
    }
    float r = k - a;
    return mu - k + r * (r / (m - a)) * (r / (c - a)) * (1.0f / 3.0f);
  }

  /** sum_k w_k E[(T - t_k)+], T triangular on a <= m <= c with mean mu:
   *  the cells' positive side under the hat density */
  static float cellsAbove(float a, float m, float c, float mu){
    // thresholds at or under a are linear there, those at or over c are 0
    int j = 0;
    while(j < CELLS && TS[j] <= a)
      ++j;
    float y = mu * WS_SUM[j] - WTS_SUM[j];
    for(; j < CELLS && TS[j] < c; ++j)
      y += WS[j] * tail(a, m, c, mu, TS[j]);
    return y;
  }

  /** The second-order ADAA value for the inputs a, b, c (newest first),
   *  volts: Vout' averaged under the hat density on the three points */
  static float foldMean2(float a, float b, float c){
    float lo = a, mid = b, hi = c;
    if(lo > mid){ float t = lo; lo = mid; mid = t; }
    if(mid > hi){ float t = mid; mid = hi; hi = t; }
    if(lo > mid){ float t = lo; lo = mid; mid = t; }
    // summed so that negating the inputs negates it exactly
    float mu = ((lo + hi) + mid) * (1.0f / 3.0f);
    float up = hi > TS[0] ? cellsAbove(lo, mid, hi, mu) : 0.0f;
    float down = lo < -TS[0] ? cellsAbove(-hi, -mid, -lo, -mu) : 0.0f;
    return DIRECT * mu + (up - down);
  }

  /** The static curve at the current drive, before the tone pole */
  float shape(float x) const {
    return OUTPUT_GAIN * fold(drive * x);
  }

  float process(float x){
    return processVolts(drive * x);
  }

  void process(FloatArray input, FloatArray output){
    process(input.getData(), output.getData(), min(input.getSize(), output.getSize()));
  }

  void process(const float* input, float* output, size_t len){
    for(size_t i = 0; i < len; ++i)
      output[i] = processVolts(drive * input[i]);
  }

  /** With the drive given per sample (the stored drive is left as it is) */
  void process(const float* input, float* output, const float* driveIn, size_t len){
    for(size_t i = 0; i < len; ++i)
      output[i] = processVolts(driveIn[i] * input[i]);
  }

  static Folder259* create(float sampleRate = 48000.0f){
    return new Folder259(sampleRate);
  }

  static void destroy(Folder259* obj){
    delete obj;
  }

  // the cells' thresholds (V), slopes, and mix gains, as printed
  static constexpr float T[CELLS] = {0.6f, 2.994f, 5.46f, 1.8f, 4.08f};
  static constexpr float A[CELLS] = {0.8333f, 0.3768f, 0.2829f, 0.5743f, 0.2673f};
  static constexpr float C[CELLS] = {-12.000f, -27.777f, -21.428f, 17.647f, 36.363f};
  static constexpr float DIRECT = 5.000f;
  static constexpr float W[CELLS] = {C[0] * A[0], C[1] * A[1], C[2] * A[2], C[3] * A[3], C[4] * A[4]};
  static constexpr float SLOPE = DIRECT + W[0] + W[1] + W[2] + W[3] + W[4];
  static constexpr float INV_T[CELLS] = {1.0f / T[0], 1.0f / T[1], 1.0f / T[2], 1.0f / T[3], 1.0f / T[4]};
  // the cells in ascending threshold order, and the sums of w and w t over
  // the first j of them
  static constexpr float TS[CELLS] = {T[0], T[3], T[1], T[4], T[2]};
  static constexpr float WS[CELLS] = {W[0], W[3], W[1], W[4], W[2]};
  static constexpr float WS_SUM[CELLS + 1] = {
    0.0f, WS[0], WS[0] + WS[1], WS[0] + WS[1] + WS[2], WS[0] + WS[1] + WS[2] + WS[3],
    WS[0] + WS[1] + WS[2] + WS[3] + WS[4]};
  static constexpr float WTS_SUM[CELLS + 1] = {
    0.0f, WS[0] * TS[0], WS[0] * TS[0] + WS[1] * TS[1],
    WS[0] * TS[0] + WS[1] * TS[1] + WS[2] * TS[2],
    WS[0] * TS[0] + WS[1] * TS[1] + WS[2] * TS[2] + WS[3] * TS[3],
    WS[0] * TS[0] + WS[1] * TS[1] + WS[2] * TS[2] + WS[3] * TS[3] + WS[4] * TS[4]};

private:
  float drive = 1.0f;
  bool adaa = true;
  bool tone = true;
  int order = 1;
  float v1 = 0.0f, v2 = 0.0f;
  float toneG = 0.0f;
  float toneState = 0.0f;

  float processVolts(float v){
    float y = OUTPUT_GAIN * (!adaa ? fold(v) : order == 2 ? foldMean2(v, v1, v2) : foldMean(v, v1));
    v2 = v1;
    v1 = v;
    if(tone){
      float u = toneG * (y - toneState);
      y = u + toneState;
      toneState = y + u;
    }
    return y;
  }
};

#endif // __Folder259_h__
