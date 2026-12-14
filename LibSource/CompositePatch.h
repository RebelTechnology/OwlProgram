#ifndef __CompositePatch_h__
#define __CompositePatch_h__

#ifdef USE_PATCH_CONTROLS

#include <string.h>
#include "Patch.h"
#include "MappedPatchControls.h"
#include "message.h"

/**
 * A host patch that runs other patches ("boxes") one after the other on the same audio buffer.
 *
 * Every box processes the buffer the host was given, in place: the host converts nothing and copies
 * nothing between the boxes. Each box has its own controls (see MappedPatchControls), so it sees its
 * own parameters, buttons and MIDI. The host forwards buttons and MIDI to every box and what a box
 * sends goes out through the host.
 *
 * A box is constructed with addBox(), and its parameters are bound by the name the box registers them
 * under: a CompositeBinding says which hardware parameter drives the parameter (scale and offset apply
 * to the hardware value, 0.0 to 1.0, giving the box parameter's normalised value) or, with no hardware
 * source, the constant value `offset`. Boxes must be added in the host's constructor.
 *
 * Only available when compiled with USE_PATCH_CONTROLS.
 */
struct CompositeBinding {
  const char* name;
  int8_t source;   // hardware parameter, or MappedPatchControls::NONE
  float scale;
  float offset;
};

class CompositeControls : public MappedPatchControls {
public:
  CompositeControls(Patch* host, const CompositeBinding* bindings, size_t count)
    : host(host), bindings(bindings), count(count), bound(new bool[count]) {
    for(size_t i=0; i<count; ++i)
      bound[i] = false;
    // a box's button n is the hardware button n
    for(int i=0; i<16; ++i)
      assignButton((PatchButtonId)i, i);
  }
  ~CompositeControls(){
    delete[] bound;
  }
  void registerParameter(PatchParameterId pid, const char* name){
    for(size_t i=0; i<count; ++i){
      if(strcmp(bindings[i].name, name) == 0){
	assignParameter(pid, bindings[i].source, bindings[i].scale, bindings[i].offset);
	bound[i] = true;
      }
    }
  }
  void setButton(PatchButtonId bid, uint16_t value, uint16_t samples){
    host->setButton(bid, value, samples);
  }
#ifdef USE_MIDI_CALLBACK
  void sendMidi(MidiMessage msg){
    host->sendMidi(msg);
  }
#endif /* USE_MIDI_CALLBACK */
  /** The name of the first binding the box did not register a parameter for, or NULL. */
  const char* unboundName(){
    for(size_t i=0; i<count; ++i)
      if(!bound[i])
	return bindings[i].name;
    return NULL;
  }
private:
  Patch* host;
  const CompositeBinding* bindings;
  size_t count;
  bool* bound;
};

class CompositePatch : public Patch {
public:
  CompositePatch(size_t capacity)
    : capacity(capacity), size(0), boxes(new Patch*[capacity]), controls(new CompositeControls*[capacity]) {
    for(size_t i=0; i<capacity; ++i){
      boxes[i] = NULL;
      controls[i] = NULL;
    }
  }
  ~CompositePatch(){
    for(size_t i=0; i<size; ++i){
      delete boxes[i];
      delete controls[i];
    }
    delete[] boxes;
    delete[] controls;
  }
  void processAudio(AudioBuffer& audio){
    for(size_t i=0; i<size; ++i){
      controls[i]->update();
      boxes[i]->processAudio(audio);
    }
  }
  void buttonChanged(PatchButtonId bid, uint16_t value, uint16_t samples){
    for(size_t i=0; i<size; ++i)
      controls[i]->buttonChanged(boxes[i], bid, value, samples);
  }
#ifdef USE_MIDI_CALLBACK
  void processMidi(MidiMessage msg){
    for(size_t i=0; i<size; ++i)
      boxes[i]->processMidi(msg);
  }
#endif /* USE_MIDI_CALLBACK */
protected:
  /**
   * Construct a box of class T. `name` is only used to report a binding the box does not have a parameter for.
   */
  template<typename T>
  void addBox(const char* name, const CompositeBinding* bindings, size_t count){
    if(size >= capacity)
      error(CONFIGURATION_ERROR_STATUS, "Too many boxes");
    CompositeControls* c = new CompositeControls(this, bindings, count);
    Patch::setInitialControls(c);
    Patch* box = new T();
    Patch::setInitialControls(NULL);
    if(c == NULL || box == NULL)
      error(OUT_OF_MEMORY_ERROR_STATUS, "Out of memory");
    const char* missing = c->unboundName();
    if(missing != NULL){
      static char message[64];
      message[0] = '\0';
      strncat(message, "No parameter ", sizeof(message)-1);
      strncat(message, missing, sizeof(message)-strlen(message)-1);
      strncat(message, " in ", sizeof(message)-strlen(message)-1);
      strncat(message, name, sizeof(message)-strlen(message)-1);
      error(CONFIGURATION_ERROR_STATUS, message);
    }
    boxes[size] = box;
    controls[size] = c;
    ++size;
  }
private:
  size_t capacity;
  size_t size;
  Patch** boxes;
  CompositeControls** controls;
};

#endif /* USE_PATCH_CONTROLS */

#endif /* __CompositePatch_h__ */
