// Compiled on its own by `make header-tests`: ChordMemory.h must include what it uses.
#include "ChordMemory.h"

struct HeaderTestSink {
  MidiMessage last;
  void process(MidiMessage msg){ last = msg; }
};

uint32_t chordMemoryHeaderTest(MidiMessage msg){
  HeaderTestSink sink;
  ChordMemory<HeaderTestSink>* cm = ChordMemory<HeaderTestSink>::create(&sink);
  const int8_t chord[] = {0, 4, 7};
  cm->setChord(chord, 3);
  cm->setMpe(true);
  cm->process(msg);
  cm->capture();
  cm->allNotesOff();
  uint32_t out = sink.last.packed + cm->getSize() + (uint32_t)cm->getRatio(1);
  ChordMemory<HeaderTestSink>::destroy(cm);
  return out;
}
