#ifndef __TriangleOscillator_h
#define __TriangleOscillator_h

#include "Oscillator.h"

class TriangleOscillator : public OscillatorTemplate<TriangleOscillator> {
public:
  static constexpr float begin_phase = -1;
  static constexpr float end_phase = 1;
  TriangleOscillator(){}
  TriangleOscillator(float sr){
    setSampleRate(sr);
  }  
  float getSample(){
    return -2 * (fabsf(phase) - 0.5f);
  }
};

class AntialiasedTriangleOscillator : public OscillatorTemplate<AntialiasedTriangleOscillator> {
protected:
  float previousSample = 0;
public:
  static constexpr float begin_phase = 0;
  static constexpr float end_phase = 1;
  float getSample(){
    float sample = phase < 0.5f ? 1 : -1; // naive square wave
    sample += polyblep(phase, incr);
    float phase2 = phase + 0.5f; // phase of the falling edge, wrapped to [0, 1)
    if(phase2 >= 1)
      phase2 -= 1;
    sample -= polyblep(phase2, incr); // polyblep square wave
    // Leaky integrator: y[n] = A * x[n] + (1 - A) * y[n-1] = A * (x[n] - y[n-1]) + y[n-1]
    // A above 1 makes the pole (1 - A) negative: the gain rises towards
    // Nyquist, and A > 2 (f > fs/pi) is unstable. Above fs/(2*pi) the output
    // is the polyblep square itself.
    float lambda = min(incr*2*float(M_PI), 1.0f);
    sample = lambda * (sample - previousSample) + previousSample;
    previousSample = sample;
    return sample;
  }
};
  
#endif /* __TriangleOscillator_h */
