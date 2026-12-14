#ifndef __PatchControls_h__
#define __PatchControls_h__

#ifdef USE_PATCH_CONTROLS

#include <stdint.h>
#include "OpenWareMidiControl.h"
#ifdef USE_MIDI_CALLBACK
#include "MidiMessage.h"
#endif /* USE_MIDI_CALLBACK */

class PatchProcessor;

/**
 * Source of parameters, buttons and MIDI for a single Patch object.
 *
 * A patch normally reads the hardware controls from the program vector. When a
 * patch is given a PatchControls object it reads from that instead, and what it
 * writes goes to the object (or nowhere) rather than to the hardware. This lets
 * a host patch contain several patch objects ("boxes") that each see their own
 * parameters, buttons and MIDI, mapped from the hardware by the host.
 *
 * Only available when compiled with USE_PATCH_CONTROLS. Without it the Patch
 * class reads the program vector directly, with no added code or data.
 *
 * Incoming button changes and MIDI messages are delivered by the host calling
 * the box's buttonChanged() and processMidi().
 */
class PatchControls {
public:
  virtual ~PatchControls(){}
  /** Value of the box's parameter, 0.0 to 1.0. */
  virtual float getParameterValue(PatchParameterId pid) = 0;
  virtual bool isButtonPressed(PatchButtonId bid) = 0;
  /** Called when the box registers a parameter name. */
  virtual void registerParameter(PatchParameterId pid, const char* name){}
  /** Called when the box sets a button. Parameters set by the box are not passed on at all. */
  virtual void setButton(PatchButtonId bid, uint16_t value, uint16_t samples){}
#ifdef USE_MIDI_CALLBACK
  virtual void sendMidi(MidiMessage msg){}
#endif /* USE_MIDI_CALLBACK */
  /**
   * The processor that holds the box's Patch::getParameter() parameters.
   * Its values are updated by the host with PatchProcessor::updateParameterValues().
   */
  virtual PatchProcessor* getParameterProcessor() = 0;
};

#endif /* USE_PATCH_CONTROLS */

#endif /* __PatchControls_h__ */
