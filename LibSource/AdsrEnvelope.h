#ifndef __ADSR_ENVELOPE_H
#define __ADSR_ENVELOPE_H

#include "Envelope.h"

/**
 * ADSR Envelope, either linear or exponential
 */
template<bool linear>
class AdsrEnvelope : public Envelope {
protected:
  static constexpr float MINLEVEL = linear ? 0.0f : 0.00001f; // exponential: -100dB
  // the exponential attack is a one-pole towards ATTACKTARGET, which it crosses at 1.0
  static constexpr float ATTACKTARGET = 1.01f;
  enum EnvelopeStage { kAttack, kDecay, kSustain, kRelease, kIdle };
  enum EnvelopeTrigger { kGate, kTrigger };
  float calculateIncrement(float startValue, float endValue, float time);
  float calculateAttackIncrement(float time);
  float increment(float level, float amount);
  float decrement(float level, float amount);
public:
  AdsrEnvelope(float sampleRate) :
    sampleRate(sampleRate),
    stage(kIdle),
    trig(kGate),
    level(MINLEVEL),
    gateState(false),
    regate(false),
    gateTime(-1) {
    setAttack(1/sampleRate);
    setDecay(1/sampleRate);
    setSustain(1.0);
    setRelease(1/sampleRate);
    setRetrigger(false);
  }

  using Envelope::process;
  using Envelope::trigger;
  using SignalGenerator::generate;
  void setSampleRate(float value){
    sampleRate = value;
    setAttack(attackTime);
    setDecay(decayTime);
    setRelease(releaseTime);
  }
  /**
   * Time in seconds from the minimum level to 1.
   */
  void setAttack(float value){
    attackTime = value;
    attackIncrement = calculateAttackIncrement(value);
  }
  /**
   * Time in seconds from 1 to the minimum level; the decay stops at the sustain level.
   */
  void setDecay(float value){
    decayTime = value;
    decayIncrement = calculateIncrement(1, MINLEVEL, value);
  }
  /**
   * Time in seconds from 1 to the minimum level, so shorter from a sustain level below 1.
   */
  void setRelease(float value){
    releaseTime = value;
    releaseIncrement = calculateIncrement(1, MINLEVEL, value);
  }
  void setSustain(float newSustain){
    sustain = newSustain;
  }
  void trigger(bool state, int delay){
    gate(state, delay);
    trig = kTrigger;
  }
  /**
   * Restart the envelope at the end of the release (looping).
   */
  void setRetrigger(bool state){
    retrigger = state;
  }
  /**
   * If set, gate(true) while the gate is already on restarts the attack from
   * the current level, as for a note re-played or stolen under a sustain pedal.
   * Otherwise a gate that is already on is ignored.
   */
  void setRegate(bool state){
    regate = state;
  }
  void gate(bool state){
    gate(state, 0);
  }
  void gate(bool state, int delay){
    if(gateState != state || (state && regate)){
      gateTime = delay;
      gateState = state;
    }
    trig = kGate;
  }
  float getLevel(){
    return level;
  }
  void setLevel(float newLevel){
    level = newLevel;
  }
  /**
   * Produce the next envelope sample.
   */
  float generate(){
    if(gateTime == 0){
      stage = kAttack;
      if(trig == kTrigger){
	gateState = false;
      }
    }
    if(gateTime >= 0){
      gateTime--; // this will stop at -1
    }
    switch (stage) {
    case kAttack:
      // attack ramp
      level = increment(level, attackIncrement);
      if(level >= 1.0f){
	level = 1.0;
	stage = kDecay;
      }else if(gateState == false && trig == kGate){
	stage = kRelease;
      }
      break;
    case kDecay:
      // decay ramp
      level = decrement(level, decayIncrement);
      if(level <= sustain){
	level = sustain;
	if(trig == kGate){
	  stage = kSustain;
	} else { // (trig == kTrigger)
	  stage = kRelease;
	}
      } else if(gateState == false && trig == kGate){
	stage = kRelease;
      }
      break;
    case kSustain:
      level = sustain;
      if(gateState == false){
	stage = kRelease;
      }
      break;
    case kRelease:
      // release ramp
      level = decrement(level, releaseIncrement);
      if(level <= MINLEVEL){
	level = MINLEVEL;
	if (retrigger == true)
	  trigger();
	else // (retrigger == false)
	  stage = kIdle;
      }else if(gateState == true ){ // if during release the gate is on again, start over from the current level
	stage = kAttack;
      }
      break;
    case kIdle:
      level = MINLEVEL;
      if(gateState == true)
	stage = kAttack;
      break;
    }
    return level;
  }
  void generate(FloatArray output){
    float* out = output.getData();
    run(output.getSize(), [out](size_t i, float value){ out[i] = value; });
  }
  void process(FloatArray input, FloatArray output){
    const float* in = input.getData();
    float* out = output.getData();
    run(output.getSize(), [in, out](size_t i, float value){ out[i] = in[i]*value; });
  }
  [[deprecated("use generate() instead.")]]
  float getNextSample(){
    return generate(); // increments envelope one step
  }  
  [[deprecated("use generate() instead.")]]
  void getEnvelope(FloatArray output){
    generate(output); // increments envelope by output buffer length
  }
  [[deprecated("use process() instead.")]]
  void attenuate(FloatArray buf){
    process(buf, buf); // increments envelope by buffer length
  }
  static AdsrEnvelope<linear>* create(float sampleRate){
    return new AdsrEnvelope<linear>(sampleRate);
  }
  static void destroy(AdsrEnvelope<linear>* env){
    delete env;
  }
protected:
  // generate() on locals; generate() itself stays on the members so callers still inline it
  inline void step(EnvelopeStage& stage, EnvelopeTrigger& trig, bool& gateState, int& gateTime, float& level,
                   const float& attackIncrement, const float& decayIncrement, const float& releaseIncrement,
                   const float& sustain, const bool& retrigger){
    if(gateTime == 0){
      stage = kAttack;
      if(trig == kTrigger){
        gateState = false;
      }
    }
    if(gateTime >= 0){
      gateTime--; // this will stop at -1
    }
    switch (stage) {
    case kAttack:
      // attack ramp
      level = increment(level, attackIncrement);
      if(level >= 1.0f){
        level = 1.0;
        stage = kDecay;
      }else if(gateState == false && trig == kGate){
        stage = kRelease;
      }
      break;
    case kDecay:
      // decay ramp
      level = decrement(level, decayIncrement);
      if(level <= sustain){
        level = sustain;
        if(trig == kGate){
          stage = kSustain;
        } else { // (trig == kTrigger)
          stage = kRelease;
        }
      } else if(gateState == false && trig == kGate){
        stage = kRelease;
      }
      break;
    case kSustain:
      level = sustain;
      if(gateState == false){
        stage = kRelease;
      }
      break;
    case kRelease:
      // release ramp
      level = decrement(level, releaseIncrement);
      if(level <= MINLEVEL){
        level = MINLEVEL;
        if (retrigger == true){
          this->stage = stage; this->trig = trig; this->gateState = gateState; this->gateTime = gateTime; this->level = level;
          trigger();
          stage = this->stage; trig = this->trig; gateState = this->gateState; gateTime = this->gateTime;
        }
        else // (retrigger == false)
          stage = kIdle;
      }else if(gateState == true ){ // if during release the gate is on again, start over from the current level
        stage = kAttack;
      }
      break;
    case kIdle:
      level = MINLEVEL;
      if(gateState == true)
        stage = kAttack;
      break;
    }
  }
  template<typename Emit>
  void run(size_t n, Emit emit){
    EnvelopeStage stage = this->stage;
    EnvelopeTrigger trig = this->trig;
    bool gateState = this->gateState;
    int gateTime = this->gateTime;
    float level = this->level;
    const float attackIncrement = this->attackIncrement;
    const float decayIncrement = this->decayIncrement;
    const float releaseIncrement = this->releaseIncrement;
    const float sustain = this->sustain;
    const bool retrigger = this->retrigger;
    for(size_t i = 0; i < n; ++i){
      step(stage, trig, gateState, gateTime, level,
           attackIncrement, decayIncrement, releaseIncrement, sustain, retrigger);
      emit(i, level);
    }
    this->stage = stage;
    this->trig = trig;
    this->gateState = gateState;
    this->gateTime = gateTime;
    this->level = level;
  }
protected:
  float sampleRate;
  float attackTime;
  float decayTime;
  float releaseTime;
  EnvelopeStage stage;
  EnvelopeTrigger trig;
  bool retrigger;
  float level;
  float attackIncrement;
  float decayIncrement;
  float releaseIncrement;
  float sustain;
  bool gateState;
  bool regate;
  int gateTime;
};

template<>
inline float AdsrEnvelope<true>::increment(float level, float amount){
  return level + amount;
}

template<>
inline float AdsrEnvelope<true>::decrement(float level, float amount){
  return level + amount;
}

template<>
inline float AdsrEnvelope<false>::increment(float level, float amount){
  return level + (ATTACKTARGET-level)*amount;
}

template<>
inline float AdsrEnvelope<false>::decrement(float level, float amount){
  return level + level * amount;
}

template<>
inline float AdsrEnvelope<true>::calculateIncrement(float startValue, float endValue, float time){
  return (endValue-startValue)/(sampleRate*time+1);
}

template<>
inline float AdsrEnvelope<false>::calculateIncrement(float startValue, float endValue, float time) {
  // Ref: Christian Schoenebeck http://www.musicdsp.org/showone.php?id=189
  return (logf(endValue) - logf(startValue)) / (time*sampleRate+10);
}

template<>
inline float AdsrEnvelope<true>::calculateAttackIncrement(float time){
  return calculateIncrement(MINLEVEL, 1, time);
}

template<>
inline float AdsrEnvelope<false>::calculateAttackIncrement(float time){
  // distance to the target shrinks by (1-a) per sample: reach 1 from MINLEVEL
  // after time*sampleRate+1 samples, as the linear attack does
  float ratio = (ATTACKTARGET-1)/(ATTACKTARGET-MINLEVEL);
  return 1 - expf(logf(ratio)/(time*sampleRate+1));
}

typedef AdsrEnvelope<true> LinearAdsrEnvelope;
typedef AdsrEnvelope<false> ExponentialAdsrEnvelope;

#endif /* __ADSR_ENVELOPE_H */
