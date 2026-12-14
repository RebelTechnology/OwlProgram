/*
 * Host-side test of Patch objects with their own controls (USE_PATCH_CONTROLS).
 * Builds the real Source/Patch.cpp and Source/PatchProcessor.cpp; no hardware needed.
 * Run with `make patchcontrolstest`, which also compiles LibSource/{basicmaths,fastlog,fastpow}.c, or directly:
 *
 *   g++ -std=gnu++17 -DUSE_PATCH_CONTROLS -ISource -ILibSource -ILibraries \
 *     -ILibraries/CMSIS/DSP/Include -D__PROGRAM_START=1 -include stddef.h \
 *     Tests/PatchControlsTest.cpp Source/Patch.cpp Source/PatchProcessor.cpp \
 *     LibSource/FloatArray.cpp LibSource/Resource.cpp LibSource/SimpleValue.cpp LibSource/PatchParameter.cpp \
 *     basicmaths.o fastlog.o fastpow.o -lm -o patchcontrolstest
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "heap.h"
// define these before the malloc/free macros
void* pvPortMalloc(size_t size){ return malloc(size); }
void vPortFree(void* ptr){ free(ptr); }

#include "ProgramVector.h"
#include "Patch.h"
#include "PatchProcessor.h"
#include "MappedPatchControls.h"
#include "message.h"
#include "main.h"

ProgramVector programVector;
static int16_t hardware[MAX_NUMBER_OF_PARAMETERS];
static int hardwareWrites = 0;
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
static int hardwareMidi = 0;
void doMidiSend(uint8_t port, uint8_t d0, uint8_t d1, uint8_t d2){ ++hardwareMidi; }
void error(int8_t code, const char* reason){ printf("error: %s\n", reason); exit(1); }
void assert_failed(const char* msg, const char* location, int line){ printf("assert: %s\n", msg); exit(1); }
void debugMessage(const char* msg){ printf("%s\n", msg); }

/* A box that reads parameter A and button 1 directly, and parameter A again through a Patch::getParameter() object (ids are assigned in order). */
class BoxPatch : public Patch {
public:
  FloatParameter smoothed;
  float a, b;
  bool pressed;
  int buttonEvents;
  int midiEvents;
  BoxPatch() : a(0), b(0), pressed(false), buttonEvents(0), midiEvents(0) {
    smoothed = getFloatParameter("B", 0.0f, 10.0f, 0.0f); // assignment registers the parameter for updates
    registerParameter(PARAMETER_B, "B");
  }
  void buttonChanged(PatchButtonId bid, uint16_t value, uint16_t samples){
    if(bid == BUTTON_1)
      ++buttonEvents;
  }
  void processMidi(MidiMessage msg){
    ++midiEvents;
    sendMidi(msg);
  }
  void processAudio(AudioBuffer& audio){
    a = getParameterValue(PARAMETER_A);
    b = smoothed.getValue();
    pressed = isButtonPressed(BUTTON_1);
    setParameterValue(PARAMETER_A, 0.123f); // ignored when hosted
    setButton(BUTTON_2, 1);
  }
};

class RecordingControls : public MappedPatchControls {
public:
  int registered;
  int midiSent;
  int buttonsSet;
  RecordingControls() : registered(0), midiSent(0), buttonsSet(0) {}
  void registerParameter(PatchParameterId pid, const char* name){ ++registered; }
  void setButton(PatchButtonId bid, uint16_t value, uint16_t samples){ ++buttonsSet; }
  void sendMidi(MidiMessage msg){ ++midiSent; }
};

int main(){
  memset(&programVector, 0, sizeof(programVector));
  programVector.parameters = hardware;
  programVector.parameters_size = 20;
  programVector.hardware_version = OWL_PEDAL_HARDWARE;
  programVector.checksum = PROGRAM_VECTOR_CHECKSUM_V13;

  /* two boxes that both use their own parameter A (id 0) */
  RecordingControls c1, c2;
  c1.assignParameter(PARAMETER_A, PARAMETER_C);              // hardware C, as is
  c1.assignParameter(PARAMETER_B, PARAMETER_D);
  c1.assignButton(BUTTON_1, PUSHBUTTON);
  c2.assignParameter(PARAMETER_A, PARAMETER_E, 0.5f, 0.25f); // hardware E, halved and offset
  c2.assignParameter(PARAMETER_B, PARAMETER_D, 1.0f, -0.5f);
  c2.assignButton(BUTTON_1, BUTTON_C);
  Patch::setInitialControls(&c1);
  BoxPatch* b1 = new BoxPatch();
  Patch::setInitialControls(&c2);
  BoxPatch* b2 = new BoxPatch();
  Patch::setInitialControls(NULL);
  BoxPatch* plain = new BoxPatch(); // standalone, hardware controls
  CHECK(b1->getControls() == &c1);
  CHECK(b2->getControls() == &c2);
  CHECK(plain->getControls() == NULL);
  CHECK(c1.registered == 2 && c2.registered == 2);
  CHECK(hardwareWrites == 1); // only the standalone box wrote a default value

  hardware[PARAMETER_A] = 4096*1/10;
  hardware[PARAMETER_C] = 2048;
  hardware[PARAMETER_D] = 1024;
  hardware[PARAMETER_E] = 4096*3/4;
  programVector.buttons = 0;
  hardwareWrites = 0;

  AudioBuffer* audio = AudioBuffer::create(2, 16);
  c1.update(); c2.update();
  b1->processAudio(*audio); b2->processAudio(*audio);
  CHECK_CLOSE(b1->a, 0.5f);                  // hardware C
  CHECK_CLOSE(b2->a, 0.75f*0.5f+0.25f);      // hardware E scaled and offset
  CHECK_CLOSE(b1->b, 5.0f);                  // the box's first getParameter() object follows its parameter 0
  CHECK_CLOSE(b2->b, 6.25f);
  CHECK(hardwareWrites == 0);                // nothing the boxes set reached the hardware
  CHECK(c1.buttonsSet == 1 && c2.buttonsSet == 1);

  /* changing hardware A changes neither box */
  hardware[PARAMETER_A] = 4000;
  c1.update(); c2.update();
  b1->processAudio(*audio); b2->processAudio(*audio);
  CHECK_CLOSE(b1->a, 0.5f);
  CHECK_CLOSE(b2->a, 0.625f);

  /* scale, offset and limits */
  hardware[PARAMETER_E] = 4095;
  c2.assignParameter(PARAMETER_A, PARAMETER_E, 2.0f, 0.25f);
  CHECK_CLOSE(c2.getParameterValue(PARAMETER_A), 1.0f);
  c2.assignParameter(PARAMETER_A, MappedPatchControls::NONE, 1.0f, 0.4f);
  CHECK_CLOSE(c2.getParameterValue(PARAMETER_A), 0.4f);

  /* buttons: each box sees its own assignment */
  programVector.buttons = (1<<PUSHBUTTON);
  b1->processAudio(*audio); b2->processAudio(*audio);
  CHECK(b1->pressed && !b2->pressed);
  programVector.buttons = (1<<BUTTON_C);
  b1->processAudio(*audio); b2->processAudio(*audio);
  CHECK(!b1->pressed && b2->pressed);
  c1.buttonChanged(b1, PUSHBUTTON, 4095, 0);
  CHECK(b1->buttonEvents == 1 && b2->buttonEvents == 0);
  c2.buttonChanged(b2, PUSHBUTTON, 4095, 0); // not the hardware button assigned to this box
  CHECK(b2->buttonEvents == 0);
  c2.buttonChanged(b2, BUTTON_C, 4095, 0);
  CHECK(b1->buttonEvents == 1 && b2->buttonEvents == 1);

  /* MIDI goes to the host, not the hardware */
  MidiMessage msg(0, 0x90, 60, 100);
  b1->processMidi(msg);
  CHECK(c1.midiSent == 1 && c2.midiSent == 0 && hardwareMidi == 0);

  /* a standalone box is unaffected */
  hardwareWrites = 0;
  hardware[PARAMETER_A] = 1024;
  programVector.buttons = (1<<BUTTON_1);
  globalProcessor.setParameterValues(hardware);
  plain->processAudio(*audio);
  CHECK_CLOSE(plain->a, 0.25f);
  CHECK(plain->pressed);
  CHECK(hardwareWrites == 2); // setParameterValue and setButton reached the hardware
  CHECK(hardware[PARAMETER_A] == 503);
  plain->processMidi(msg);
  CHECK(hardwareMidi == 1);

  AudioBuffer::destroy(audio);
  delete b1; delete b2; delete plain;
  printf(failures ? "FAILED\n" : "PASSED\n");
  return failures ? 1 : 0;
}
