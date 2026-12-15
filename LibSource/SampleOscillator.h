#ifndef __SampleOscillator_h
#define __SampleOscillator_h

#include "Oscillator.h"
#include "Interpolator.h"

template<InterpolationMethod im>
class SampleOscillator : public Oscillator {
public:
  enum RepeatMode {
	REPEAT_REVERSE = -1,
	REPEAT_NONE    = 0,
	REPEAT_FORWARD = 1
  };
private:
  const float sr;
  FloatArray buffer;
  float pos = 0.0f;
  size_t size;
  float rate = 1.0f;
  RepeatMode repeat_mode = REPEAT_NONE;
  static constexpr float MIDDLE_C = 261.6;
  /**
   * Applies the repeat mode once pos has left [0, size].
   * @return false when play has ended (REPEAT_NONE)
   */
  bool wrap(){
    if(pos < 0){
      if(repeat_mode == REPEAT_REVERSE){
        rate = fabsf(rate);
        pos = 0;
      }else if(repeat_mode == REPEAT_FORWARD){
        pos += size;
        if(pos < 0)
          pos = size;
      }else{
        return false;
      }
    }else if(pos > size){
      if(repeat_mode == REPEAT_FORWARD){
        pos -= size;
        if(pos > size)
          pos = 0;
      }else if(repeat_mode == REPEAT_REVERSE){
        rate = -fabsf(rate);
        pos = size;
      }else{
        return false;
      }
    }
    return true;
  }
public:

 SampleOscillator(float sr, FloatArray sample)
    : sr(sr)
    , buffer(sample), pos(0), size(sample.getSize() - 1) {}
  void setFrequency(float freq) {
    rate = copysignf(freq / MIDDLE_C, rate); // preserve sign
  }
  float getFrequency(){
    return rate*MIDDLE_C;
  }
  void setSample(FloatArray sample){
    buffer = sample;
    size = sample.getSize() -1;
    pos = 0;
  }
  FloatArray getSample(){
    return buffer;
  }
  void setRepeatMode(RepeatMode mode){
    repeat_mode = mode;
  }
  void reset() {
    pos = 0;
  }
  float interpolate(float index, FloatArray data);
  void setPhase(float phase){
    pos = size*phase/(2*float(M_PI));
  }
  float getPhase(){
    return pos*2*float(M_PI)/size;
  }
  float generate(float fm) {
    return generate();
  }
  float generate() {
    if(!wrap())
      return 0;
    float sample = interpolate(pos, buffer);
    pos += rate;
    return sample;
  }
  void generate(FloatArray output){
    const size_t len = output.getSize();
    float* dest = output;
    size_t done = 0;
    while(done < len){
      if(!wrap()){
        output.subArray(done, len - done).clear();
        return;
      }
      // Run without boundary checks while pos stays a whole step inside
      // [0, size], so rounding can't take a read past where generate() wraps.
      size_t steps = len - done;
      float room = rate > 0 ? (size - pos) / rate : rate < 0 ? pos / -rate : steps;
      if(room < steps)
        steps = max((size_t)room, (size_t)1);
      float p = pos;
      const float r = rate;
      for(size_t i=0; i<steps; ++i){
        *dest++ = interpolate(p, buffer);
        p += r;
      }
      pos = p;
      done += steps;
    }
  }
  void generate(FloatArray output, FloatArray fm){
    return generate(output);
  }
  size_t findZeroCrossing(size_t index) {
    size_t len = buffer.getSize()-1;
    size_t i = min(index, len);
    if (buffer[i] > 0)
      while (i < len && buffer[i] > 0)
	i++;
    else
      while (i < len && buffer[i] < 0)
	i++;
    return i;
  }
  void setDuration(float duration) {
    size_t samples = duration * getSampleLength()+sr*0.025f; // min 25 mS
    size = findZeroCrossing(samples);
  }
  /* @return the audio length in samples */
  size_t getSampleLength() {
    return buffer.getSize();
  }
  static SampleOscillator* create(float sr, FloatArray buf) {
    return new SampleOscillator(sr, buf);
  }
  static void destroy(SampleOscillator* obj) {
    delete obj;
  }
};

// index is in [0, data.getSize() - 1]; at the last sample the next one is the last again
template<>
inline float SampleOscillator<LINEAR_INTERPOLATION>::interpolate(float index, FloatArray data) {
  size_t last = data.getSize() - 1;
  size_t idx = min((size_t)index, last);
  float low = data[idx];
  float high = data[min(idx + 1, last)];
  float frac = index - idx;
  return Interpolator::linear(low, high, frac);
}

template<>
inline float SampleOscillator<COSINE_INTERPOLATION>::interpolate(float index, FloatArray data) {
  size_t last = data.getSize() - 1;
  size_t idx = min((size_t)index, last);
  return Interpolator::cosine(data[idx], data[min(idx + 1, last)], index - idx);
}

typedef SampleOscillator<LINEAR_INTERPOLATION> LinearSampleOscillator;
typedef SampleOscillator<COSINE_INTERPOLATION> CosineSampleOscillator;

#endif /* __SampleOscillator_h */
