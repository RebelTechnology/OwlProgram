// Compiled on its own by `make header-tests`: VoiceAllocator.h must include what it uses.
#include "VoiceAllocator.h"

class VoiceAllocatorHeaderTestVoice;
typedef VoiceAllocator<VoiceAllocatorHeaderTestVoice, 2> HeaderTestAllocator;

void voiceAllocatorHeaderTest(VoiceAllocatorSignalProcessor<HeaderTestAllocator, VoiceAllocatorHeaderTestVoice, 2>* p,
			      VoiceAllocatorMultiSignalProcessor<HeaderTestAllocator, VoiceAllocatorHeaderTestVoice, 2>* m,
			      VoiceAllocatorSignalGenerator<HeaderTestAllocator, VoiceAllocatorHeaderTestVoice, 2>* g,
			      VoiceAllocatorMultiSignalGenerator<HeaderTestAllocator, VoiceAllocatorHeaderTestVoice, 2>* mg){
  MidiMessage msg = MidiMessage::note(0, 60, 100);
  MidiProcessor* processors[] = {p, m, g, mg};
  for(MidiProcessor* mp : processors)
    mp->process(msg);
}
