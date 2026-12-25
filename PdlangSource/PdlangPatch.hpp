// Generic OWL host for any pdlang-compiled patch (ctx ABI, pdlang docs/STATE-ABI.md).
// Mirrors hvcc's c2owl wrapper (HeavyOWL.hpp):
//  - [r X @owl A..H/AA..DH]  : parameter in, getParameterValue()*(max-min)+min every block
//  - [r X @owl B1..B8/Push]  : button in, max/min on press/release
//  - [s X @owl A..H/...]     : parameter out (name + ">"), (v-min)/(max-min)
//  - [s X @owl B1..B8/Push]  : button out, on when normalised value > 0.5
//  - [notein], [ctlin], [bendin], [touchin], [polytouchin], [pgmin]: MIDI input, hvcc's values
// The pdlang ABI is pdlang's include/pdlang.h (docs/STATE-ABI.md), ctx ABI 3: messages address an entry by its
// pdlang_param_info index. No generated header is needed.
#ifndef __PdlangPatch_hpp__
#define __PdlangPatch_hpp__

#include "Patch.h"
#include "pdlang.h"

#define PDLANG_MAX_PARAMS 48
#define PDLANG_MAX_BLOCKS 32
#define PDLANG_MAX_LOADS 16  // [soundfiler read -resize] tables
#define PDLANG_MIDI_QUEUE 32 // MIDI input messages queued between blocks (a power of two)

class PdlangPatch : public Patch {
  enum Kind { NONE, PARAM_IN, BUTTON_IN, PARAM_OUT, BUTTON_OUT };
  struct Map { int16_t entry; uint8_t kind; uint8_t id; float min, max; }; // entry: the pdlang_param_info index
  Map map[PDLANG_MAX_PARAMS];
  int nmap;
  char outnames[PDLANG_MAX_PARAMS][24];
  uint8_t* blockmem[PDLANG_MAX_BLOCKS + 1]; // the ctx blocks and the C externals heap as allocated (unaligned)
  int nblocks;
  void* ctx;                            // the hot block, blocks[0]
  float* zeros;                         // the inputs beyond the device's channels
  float* discard;                       // the right output on a mono device
  const float** inputs;                 // pdlang_process_in's channel pointers, one per pdlang_num_inputs()
  int blocksize;
  int nin;
  float* loaded[PDLANG_MAX_LOADS];      // the -resize tables pdlang_host_load allocated
  int nloaded;
  volatile uint32_t buttonsPending; // bit per OWL button id, set in buttonChanged
  enum MidiIn { NOTEIN, CTLIN, BENDIN, TOUCHIN, POLYTOUCHIN, PGMIN, MIDI_INPUTS };
  int16_t midiEntry[MIDI_INPUTS];   // the pdlang_param_info index of __hv_notein .. __hv_pgmin, or -1
  uint32_t midiQueue[PDLANG_MIDI_QUEUE]; // packed MidiMessages, written by processMidi, read by processAudio
  volatile uint32_t midiHead, midiTail;

  void deliverMidi(MidiMessage msg); // to the patch's MIDI input receivers

  void addParameters();
  void allocateContext();

public:
  static PdlangPatch* instance;

  PdlangPatch();
  ~PdlangPatch();
  void buttonChanged(PatchButtonId bid, uint16_t value, uint16_t samples) override;
  void processMidi(MidiMessage msg) override;
  void hostSend(int32_t send, const pdlang_atom* atoms, int32_t n);
  float* allocateTable(uint32_t n);
  void processAudio(AudioBuffer& buffer) override;
};

#endif // __PdlangPatch_hpp__
