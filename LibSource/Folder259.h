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
 * Antialiasing is first-order ADAA (Adaa.h), exact for this map: the
 * mean of Vout' over the segment from Vin[n-1] to Vin[n] is SLOPE times
 * the segment's midpoint less, for each cell, w_k t_k times the hard
 * clip's mean over the segment scaled by 1 / t_k (Adaa::meanClip, which
 * integrates piece by piece: no ill-conditioning at short steps). Like
 * any first-order ADAA it adds half a sample of delay and the
 * |cos(pi f / fs)| lowpass. setAntialiasing(false) gives the plain map.
 *
 * Input and output: Vin = drive x, so drive is the volts a unit input
 * reaches (from 0.6, the first fold, to about 10 for the deepest folding);
 * the output is Vout' / 5, unity gain at zero, and within +-1 for |Vin| up
 * to 10.4. The previous Vin is kept, not the previous x, so a drive change
 * is part of the next segment and needs no smoothing for ADAA's sake.
 * setTone(false) bypasses the 1.33 kHz pole (a TPT one-pole, unity at
 * DC).
 *
 * Cost per sample: a multiply-add and five hard-clip means (a few compares
 * each, and a division for each threshold the step crosses), plus the
 * pole. On the host (Tools/bench/Folder259Bench.cpp, block 32, a 1 kHz
 * sine at drives 0.5, 3 and 10 V): ADAA 21 to 25 ns a sample, the plain
 * fold 10 to 13, the tone pole within the noise. Single channel; nothing is allocated outside create(); any memory
 * placement.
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

  void reset(){
    v1 = 0.0f;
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

private:
  float drive = 1.0f;
  bool adaa = true;
  bool tone = true;
  float v1 = 0.0f;
  float toneG = 0.0f;
  float toneState = 0.0f;

  float processVolts(float v){
    float y = OUTPUT_GAIN * (adaa ? foldMean(v, v1) : fold(v));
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
