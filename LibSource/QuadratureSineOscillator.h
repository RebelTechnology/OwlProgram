#ifndef QUADRATURE_SINE_OSCILLATOR_H
#define QUADRATURE_SINE_OSCILLATOR_H

#include "ComplexOscillator.h"

/**
 * Base for the quadrature sine oscillators: keeps the phase in a 64-bit
 * fixed-point accumulator (one full cycle is 2^64) rather than in a float.
 * A float phase in [0, 2*pi) rounds every increment to its ulp, a frequency
 * error of 1e-4 to 2e-3 at LFO rates; integer accumulation is exact, so the
 * frequency is as precise as the float freq/sr and does not depend on
 * compiler float optimisations such as -ffast-math.
 */
template<typename T>
class QuadraturePhaseOscillator : public ComplexOscillatorTemplate<T> {
  typedef ComplexOscillatorTemplate<T> Base;
protected:
  uint64_t acc = 0;  // phase, in 2^-64 cycles
  uint64_t step = 0; // increment per sample, in 2^-64 cycles
  float sr = 0;
  static constexpr float radians_per_lsb = 2 * M_PI / 4294967296.0f; // of the top 32 bits
  /** Phase in radians, in [-pi, pi) */
  float angle() const {
    return (int32_t)(uint32_t)(acc >> 32) * radians_per_lsb;
  }
  /** Cycles to fixed point, wrapped; exact to float precision. Requires |cycles| < 2^31. */
  static uint64_t toFixed(float cycles){
    // Four exact 16-bit pieces: scaling by 2^16 and removing the integer
    // part are exact in float, and each piece fits an int32.
    float f = cycles - (int32_t)cycles;
    uint64_t r = 0;
    for(int i = 0; i < 4; ++i){
      f *= 65536.0f;
      int32_t piece = (int32_t)f;
      f -= piece;
      r = (r << 16) + (uint64_t)(int64_t)piece;
    }
    return r;
  }
  /** Cycles to fixed point with 2^-31 cycle resolution, for per-sample modulation. Requires |cycles| < 2^31. */
  static uint64_t toFixedFast(float cycles){
    float f = cycles - (int32_t)cycles;
    return (uint64_t)((uint32_t)(int32_t)(f * 2147483648.0f) * 2u) << 32;
  }
  float cyclesPerSample() const {
    return this->incr * float(1 / (2 * M_PI));
  }
public:
  void setSampleRate(float value){
    sr = value;
    Base::setSampleRate(value);
  }
  void setFrequency(float freq){
    Base::setFrequency(freq);
    step = toFixed(sr > 0 ? freq / sr : cyclesPerSample());
  }
  /** Set phase in radians; any value, wrapped to [0, 2*pi) */
  void setPhase(float ph){
    acc = toFixed(ph * float(1 / (2 * M_PI)));
  }
  float getPhase(){
    return (uint32_t)(acc >> 32) * radians_per_lsb;
  }
  void reset(){
    acc = 0;
  }
  ComplexFloat generate(){
    ComplexFloat sample = static_cast<T*>(this)->getSample();
    acc += step;
    return sample;
  }
  /** Produce a sample and advance the phase by fm cycles on top of the frequency */
  ComplexFloat generate(float fm){
    ComplexFloat sample = static_cast<T*>(this)->getSample();
    acc += step + toFixedFast(fm);
    return sample;
  }
  using Base::generate;
};

/**
 * Oscillator outputs complex numbers on unit cycle. This means that axis are
 * 90 degrees out of phase at any point of time and oscillator's magnitude is
 * always equal to 1.0
 **/
class QuadratureSineOscillator : public QuadraturePhaseOscillator<QuadratureSineOscillator> {
public:
    static constexpr float begin_phase = 0;
    static constexpr float end_phase = 2 * M_PI;
    ComplexFloat getSample() {
        float ph = angle();
        return ComplexFloat { cosf(ph), sinf(ph) };
    }
    void generate(ComplexFloatArray output) {
        size_t len = output.getSize();
        for (size_t i = 0; i < len; ++i) {
            float ph = angle();
            output[i].re = cosf(ph);
            output[i].im = sinf(ph);
            acc += step;
        }
    }
    void generate(ComplexFloatArray output, FloatArray fm) {
        size_t len = output.getSize();
        float cycles = cyclesPerSample();
        for (size_t i = 0; i < len; ++i) {
            float ph = angle();
            output[i].re = cosf(ph);
            output[i].im = sinf(ph);
            acc += step + toFixedFast(cycles * fm[i]);
        }
    }
    using QuadraturePhaseOscillator<QuadratureSineOscillator>::generate;
};

/**
 * An oscillator similar to QuadratureSineOscillator class that also includes
 * feedback control. Feedback value is a scalar value, meaning that both real and
 * imaginary axis get the same amount of feeback
 **/
class FeedbackQuadratureSineOscillator : public QuadraturePhaseOscillator<FeedbackQuadratureSineOscillator> {
public:
    static constexpr float begin_phase = 0;
    static constexpr float end_phase = 2 * M_PI;
    void setFeedback(float feedback) {
        this->feedback = feedback;
    }
    float getFeedback() const {
        return feedback;
    }
    ComplexFloat getSample() {
        float ph = angle();
        last_sample = ComplexFloat(
            cosf(ph + last_sample.re * feedback), sinf(ph + last_sample.im * feedback));
        return last_sample;
    }
    void generate(ComplexFloatArray output) {
        size_t len = output.getSize();
        for (size_t i = 0; i < len; ++i) {
            float ph = angle();
            output[i].re = cosf(ph + last_sample.re * feedback);
            output[i].im = sinf(ph + last_sample.im * feedback);
            last_sample = output[i];
            acc += step;
        }
    }
    void generate(ComplexFloatArray output, FloatArray fm) {
        size_t len = output.getSize();
        float cycles = cyclesPerSample();
        for (size_t i = 0; i < len; ++i) {
            float ph = angle();
            output[i].re = cosf(ph + last_sample.re * feedback);
            output[i].im = sinf(ph + last_sample.im * feedback);
            last_sample = output[i];
            acc += step + toFixedFast(cycles * fm[i]);
        }
    }
    using QuadraturePhaseOscillator<FeedbackQuadratureSineOscillator>::generate;
protected:
    float feedback = 0;
    ComplexFloat last_sample = 0;
};


/**
 * An oscillator similar to QuadratureSineOscillator class that also includes
 * feedback control. Feedback value is a complex number, this allows controlling
 * feedback direction.
 **/
class ComplexFeedbackQuadratureSineOscillator : public QuadraturePhaseOscillator<ComplexFeedbackQuadratureSineOscillator> {
public:
    static constexpr float begin_phase = 0;
    static constexpr float end_phase = 2 * M_PI;
    void setFeedback(ComplexFloat feedback) {
        this->feedback = feedback;
    }
    ComplexFloat getFeedback() const {
        return feedback;
    }
    ComplexFloat getSample() {
        float ph = angle();
        last_sample = ComplexFloat(
            cosf(ph + last_sample.re * feedback.re), sinf(ph + last_sample.im * feedback.im));
        return last_sample;
    }
    void generate(ComplexFloatArray output) {
        size_t len = output.getSize();
        for (size_t i = 0; i < len; ++i) {
            float ph = angle();
            output[i].re = cosf(ph + last_sample.re * feedback.re);
            output[i].im = sinf(ph + last_sample.im * feedback.im);
            last_sample = output[i];
            acc += step;
        }
    }
    void generate(ComplexFloatArray output, FloatArray fm) {
        size_t len = output.getSize();
        float cycles = cyclesPerSample();
        for (size_t i = 0; i < len; ++i) {
            float ph = angle();
            output[i].re = cosf(ph + last_sample.re * feedback.re);
            output[i].im = sinf(ph + last_sample.im * feedback.im);
            last_sample = output[i];
            acc += step + toFixedFast(cycles * fm[i]);
        }
    }
    using QuadraturePhaseOscillator<ComplexFeedbackQuadratureSineOscillator>::generate;
protected:
    ComplexFloat feedback = 0;
    ComplexFloat last_sample = 0;
};

#endif /* QUADRATURE_SINE_OSCILLATOR_H */
