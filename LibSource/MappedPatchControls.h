#ifndef __MappedPatchControls_h__
#define __MappedPatchControls_h__

#ifdef USE_PATCH_CONTROLS

#include "PatchControls.h"
#include "PatchProcessor.h"
#include "ProgramVector.h"
#include "device.h"

/**
 * PatchControls that maps the hardware parameters and buttons to those of one box.
 *
 * Each box parameter is assigned a hardware parameter, a scale and an offset:
 * value = hardware * scale + offset, limited to the range 0.0 to 1.0.
 * A parameter without a hardware source has the constant value `offset`.
 * Each box button is assigned a hardware button, or none.
 * Parameters set by the box are ignored.
 */
class MappedPatchControls : public PatchControls {
public:
  static const int8_t NONE = -1;
  MappedPatchControls(){
    for(int i=0; i<MAX_NUMBER_OF_PARAMETERS; ++i)
      assignParameter((PatchParameterId)i, NONE);
    for(int i=0; i<16; ++i)
      buttons[i] = NONE;
    processor.setControls(this);
  }
  void assignParameter(PatchParameterId pid, int8_t source, float scale = 1.0f, float offset = 0.0f){
    if(pid < MAX_NUMBER_OF_PARAMETERS){
      parameters[pid].source = source;
      parameters[pid].scale = scale;
      parameters[pid].offset = offset;
    }
  }
  void assignButton(PatchButtonId bid, int8_t source){
    if(bid < 16)
      buttons[bid] = source;
  }
  float getParameterValue(PatchParameterId pid){
    if(pid >= MAX_NUMBER_OF_PARAMETERS)
      return 0.0f;
    const Assignment& a = parameters[pid];
    float value = a.offset;
    if(a.source != NONE)
      value += readHardware(a.source) * a.scale;
    return value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value;
  }
  bool isButtonPressed(PatchButtonId bid){
    return bid < 16 && buttons[bid] != NONE && (getProgramVector()->buttons & (1<<buttons[bid]));
  }
  /** Deliver a hardware button change to the box buttons assigned to it. */
  void buttonChanged(Patch* box, uint8_t source, uint16_t value, uint16_t samples){
    for(int i=0; i<16; ++i)
      if(buttons[i] == source)
	box->buttonChanged((PatchButtonId)i, value, samples);
  }
  PatchProcessor* getParameterProcessor(){
    return &processor;
  }
  /** Call once per block, before the box processes audio. */
  void update(){
    processor.updateParameterValues();
  }
private:
  struct Assignment {
    int8_t source;
    float scale;
    float offset;
  };
  Assignment parameters[MAX_NUMBER_OF_PARAMETERS];
  int8_t buttons[16];
  PatchProcessor processor;
  static float readHardware(uint8_t source){
    ProgramVector* pv = getProgramVector();
    if(source >= pv->parameters_size)
      return 0.0f;
    if(pv->hardware_version == OWL_MODULAR_HARDWARE && source < 4)
      return (4095 - pv->parameters[source])/4096.0f;
    return pv->parameters[source]/4096.0f;
  }
};

#endif /* USE_PATCH_CONTROLS */

#endif /* __MappedPatchControls_h__ */
