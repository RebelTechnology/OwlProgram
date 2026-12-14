/*
 * Host-side test of CompositePatch (USE_PATCH_CONTROLS): boxes run in place on the host's buffer, each with
 * its own parameters, buttons and MIDI. Builds the real Source/Patch.cpp and Source/PatchProcessor.cpp; no
 * hardware needed. Run with `make compositepatchtest`.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <string>

#include "heap.h"
// define these before the malloc/free macros
void* pvPortMalloc(size_t size){ return malloc(size); }
void vPortFree(void* ptr){ free(ptr); }

#include "ProgramVector.h"
#include "Patch.h"
#include "PatchProcessor.h"
#include "CompositePatch.h"
#include "message.h"
#include "main.h"

ProgramVector programVector;
static int16_t hardware[MAX_NUMBER_OF_PARAMETERS];
static int hardwareWrites = 0;
static int hardwareMidi = 0;
static int failures = 0;

#define CHECK(cond) do{ if(!(cond)){ printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } }while(0)
#define CHECK_CLOSE(a, b) CHECK(fabsf((a)-(b)) < 0.001f)

static PatchProcessor globalProcessor;
PatchProcessor* getInitialisingPatchProcessor(){ return &globalProcessor; }

void doSetPatchParameter(uint8_t id, int16_t value){ ++hardwareWrites; hardware[id] = value; }
void doSetButton(uint8_t id, uint16_t value, uint16_t samples){
  ++hardwareWrites;
  if(value) programVector.buttons |= (1<<id); else programVector.buttons &= ~(1<<id);
}
void doMidiSend(uint8_t port, uint8_t d0, uint8_t d1, uint8_t d2){ ++hardwareMidi; }
static std::string lastError;
struct ErrorRaised {};
void error(int8_t code, const char* reason){ lastError = reason; throw ErrorRaised(); }
void assert_failed(const char* msg, const char* location, int line){ printf("assert: %s\n", msg); exit(1); }
void debugMessage(const char* msg){ printf("%s\n", msg); }

/* Multiplies by its "gain" parameter, read both directly and through a getParameter() object, and records what it was given. */
class GainBox : public Patch {
public:
  FloatParameter smooth;
  AudioBuffer* seen;
  float gain, smoothGain;
  int buttons, midi;
  GainBox() : seen(NULL), gain(0), smoothGain(0), buttons(0), midi(0) {
    registerParameter(PARAMETER_B, "gain"); // the getParameter() object below is parameter A
    smooth = getFloatParameter("trim", 0.0f, 4.0f, 1.0f);
  }
  void buttonChanged(PatchButtonId bid, uint16_t value, uint16_t samples){ ++buttons; }
  void processMidi(MidiMessage msg){ ++midi; sendMidi(msg); }
  void processAudio(AudioBuffer& audio){
    seen = &audio;
    gain = getParameterValue(PARAMETER_B);
    smoothGain = smooth.getValue();
    audio.getSamples(0).multiply(gain);
    setButton(BUTTON_2, 1);
  }
};

class TwoBoxes : public CompositePatch {
public:
  static const CompositeBinding first[];
  static const CompositeBinding second[];
  TwoBoxes() : CompositePatch(2) {
    addBox<GainBox>("first", first, 2);
    addBox<GainBox>("second", second, 1);
  }
};
const CompositeBinding TwoBoxes::first[] = {
  {"gain", PARAMETER_C, 1.0f, 0.0f},
  {"trim", PARAMETER_D, 0.5f, 0.25f},
};
const CompositeBinding TwoBoxes::second[] = {
  {"gain", MappedPatchControls::NONE, 0.0f, 0.5f},
};

class MissingParameter : public CompositePatch {
public:
  static const CompositeBinding bindings[];
  MissingParameter() : CompositePatch(1) { addBox<GainBox>("lonely", bindings, 1); }
};
const CompositeBinding MissingParameter::bindings[] = { {"volume", PARAMETER_A, 1.0f, 0.0f} };

class TooMany : public CompositePatch {
public:
  static const CompositeBinding bindings[];
  TooMany() : CompositePatch(1) {
    addBox<GainBox>("a", bindings, 1);
    addBox<GainBox>("b", bindings, 1);
  }
};
const CompositeBinding TooMany::bindings[] = { {"gain", PARAMETER_E, 1.0f, 0.0f} };

int main(){
  memset(&programVector, 0, sizeof(programVector));
  programVector.parameters = hardware;
  programVector.parameters_size = 20;
  programVector.hardware_version = OWL_PEDAL_HARDWARE;
  programVector.checksum = PROGRAM_VECTOR_CHECKSUM_V13;

  TwoBoxes* host = new TwoBoxes();
  CHECK(Patch::getInitialControls() == NULL);
  CHECK(hardwareWrites == 0); // the boxes' default values do not reach the hardware

  AudioBuffer* audio = AudioBuffer::create(2, 16);
  audio->getSamples(0).setAll(1.0f);
  hardware[PARAMETER_C] = 4096/4;
  hardware[PARAMETER_D] = 4096/2;
  host->processAudio(*audio);
  /* gain 0.25 then the constant 0.5, in place: one buffer */
  CHECK_CLOSE(audio->getSamples(0).getData()[0], 0.125f);
  CHECK_CLOSE(audio->getSamples(0).getData()[15], 0.125f);

  /* a box's parameters come from its own bindings: trim is 0.5*0.5+0.25 of 0..4 */
  hardware[PARAMETER_C] = 4096/2;
  audio->getSamples(0).setAll(1.0f);
  host->processAudio(*audio);
  CHECK_CLOSE(audio->getSamples(0).getData()[0], 0.25f);
  CHECK(hardwareWrites == 4); // two blocks of two box buttons, forwarded by the host, and nothing else

  /* buttons and MIDI reach every box, what they send goes out through the host */
  hardwareWrites = 0;
  host->buttonChanged(BUTTON_1, 4095, 0);
  MidiMessage msg(0, 0x90, 60, 100);
  host->processMidi(msg);
  CHECK(hardwareMidi == 2);
  CHECK(hardwareWrites == 0);

  /* two instances of one box class keep to their own values */
  AudioBuffer* other = AudioBuffer::create(2, 16);
  other->getSamples(0).setAll(2.0f);
  hardware[PARAMETER_C] = 4096*3/4;
  host->processAudio(*other);
  CHECK_CLOSE(other->getSamples(0).getData()[0], 2.0f*0.75f*0.5f);

  /* mistakes in the host are reported, not ignored */
  lastError.clear();
  try { new MissingParameter(); } catch(ErrorRaised&) {}
  CHECK(lastError == "No parameter volume in lonely");
  lastError.clear();
  try { new TooMany(); } catch(ErrorRaised&) {}
  CHECK(lastError == "Too many boxes");

  AudioBuffer::destroy(audio);
  AudioBuffer::destroy(other);
  delete host;
  printf(failures ? "FAILED\n" : "PASSED\n");
  return failures ? 1 : 0;
}
