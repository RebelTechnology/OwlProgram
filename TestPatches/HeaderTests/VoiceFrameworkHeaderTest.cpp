// Compiled on its own by `make header-tests`: VoiceFramework.h must include what it uses.
#include "VoiceFramework.h"

struct HeaderTestVoice {
  void setFrequency(float){}
  void setGain(float){}
  void setPressure(float){}
  void setModulation(float){}
  void gate(bool){}
  void trigger(){}
  void reset(){}
  void generate(FloatArray out){ out.clear(); }
};

void voiceFrameworkHeaderTest(FloatArray out, MidiMessage msg){
  HeaderTestVoice voice;
  VoiceFramework<HeaderTestVoice, 1>* vf = VoiceFramework<HeaderTestVoice, 1>::create(48000.0f, out.getSize());
  vf->setVoice(0, &voice);
  vf->process(msg);
  vf->generate(out);
  VoiceFramework<HeaderTestVoice, 1>::destroy(vf);
  VoiceMacros<1, 1>* vm = VoiceMacros<1, 1>::create(48000.0f);
  vm->update(out.getSize());
  VoiceMacros<1, 1>::destroy(vm);
}
