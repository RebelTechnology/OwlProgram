// Compiled on its own by `make header-tests`: FmOp.h must include what it uses.
#include "FmOp.h"

void fmOpHeaderTest(float* samples, size_t len, const uint8_t* sysex, size_t sysexLen){
  FmPatch patches[32];
  int n = FmSysex::parse(sysex, sysexLen, patches, 32);
  FmSineTable* table = FmSineTable::create();
  FmVoice* voice = FmVoice::create(48000, len, table);
  if(n > 0)
    voice->setPatch(patches[0]);
  voice->setIndexLimit(20000);
  voice->noteOn(60, 100);
  voice->setPitchBend(0.5f);
  voice->generate(FloatArray(samples, len));
  voice->noteOff();
  voice->generate(FloatArray(samples, len));
  FmVoice::destroy(voice);
  FmSineTable::destroy(table);
}
