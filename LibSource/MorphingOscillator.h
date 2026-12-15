#ifndef __MorphingOscillator_h
#define __MorphingOscillator_h

#include "Oscillator.h"

/**
 * The MorphingOscillator wraps a fixed number of Oscillators and crossfades 
 * between their outputs.
 * Only two oscillator outputs are computed at a time. When changing between
 * crossfading oscillators, their phases are synchronised.
 */
class MorphingOscillator : public Oscillator {
protected:
  Oscillator** osc;
  size_t osc_count;
  FloatArray buffer;
  Oscillator* lo = NULL;
  Oscillator* hi = NULL;
  float xf = 0;
public:
  MorphingOscillator(Oscillator** osc, size_t count, FloatArray buffer)
    : osc(osc), osc_count(count), buffer(buffer){}
  // lo and hi are both set or both null, and the same oscillator until two are set
  void setFrequency(float value){
    if(lo){
      lo->setFrequency(value);
      hi->setFrequency(value);
    }
  }
  float getFrequency(){
    return lo ? lo->getFrequency() : 0;
  }
  void setPhase(float value){
    if(lo){
      lo->setPhase(value);
      hi->setPhase(value);
    }
  }
  float getPhase(){
    return lo ? lo->getPhase() : 0;
  }
  void reset(){
    if(lo){
      lo->reset();
      hi->reset();
    }
  }
  float generate(){
    if(!lo)
      return 0;
    if(lo == hi)
      return lo->generate();
    float l = lo->generate();
    float h = hi->generate();
    return l + (h - l) * xf;
  }
  float generate(float fm){
    if(!lo)
      return 0;
    if(lo == hi)
      return lo->generate(fm);
    float l = lo->generate(fm);
    float h = hi->generate(fm);
    return l + (h - l) * xf;
  }
 void generate(FloatArray output){
   if(!lo){
     output.clear();
     return;
   }
   lo->generate(output);
   if(lo == hi)
     return;
   output.multiply(1-xf);
   hi->generate(buffer);
   buffer.multiply(xf);
   output.add(buffer);
 }
 void generate(FloatArray output, FloatArray fm){
   if(!lo){
     output.clear();
     return;
   }
   lo->generate(output, fm);
   if(lo == hi)
     return;
   output.multiply(1-xf);
   hi->generate(buffer, fm);
   buffer.multiply(xf);
   output.add(buffer);
 }
  /**
   * Morph between all configured oscillators.
   * @param value a cross fade index between 0 and 1, clamped to that range.
   * Does nothing while either oscillator of the new pair is unset.
   */
  void morph(float value){
    if(osc_count == 0)
      return;
    value = clamp(value, 0.0f, 1.0f) * (osc_count - 1);
    size_t idx = osc_count > 1 ? min((size_t)value, osc_count - 2) : 0;
    Oscillator* newlo = osc[idx];
    Oscillator* newhi = osc[min(idx + 1, osc_count - 1)];
    if(!newlo || !newhi)
      return;
    xf = value - idx;
    // a new oscillator takes the phase and frequency of the one sounding before the morph
    Oscillator* src = lo;
    float phase = src ? src->getPhase() : 0;
    float frequency = src ? src->getFrequency() : 0;
    if(src && lo != newlo){
      newlo->setPhase(phase);
      newlo->setFrequency(frequency);
    }
    if(src && hi != newhi){
      newhi->setPhase(phase);
      newhi->setFrequency(frequency);
    }
    lo = newlo;
    hi = newhi;
  }
  size_t getNumberOfOscillators(){
    return osc_count;
  }
  Oscillator* getOscillator(size_t index){
    return osc[index];
  }
  void setOscillator(size_t index, Oscillator* oscillator){
    osc[index] = oscillator;
    if(oscillator){
      lo = hi ? hi : oscillator;
      hi = oscillator;
    }
  }
  static MorphingOscillator* create(size_t oscillator_count, size_t blocksize){
    return new MorphingOscillator(new Oscillator*[oscillator_count](), oscillator_count,
				  FloatArray::create(blocksize));
  }  
  static void destroy(MorphingOscillator* obj){
    FloatArray::destroy(obj->buffer);
    delete[] obj->osc;
    delete obj;
  }
};

#endif /* __MorphingOscillator_h */
