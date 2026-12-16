#ifndef __ChordMemory_h__
#define __ChordMemory_h__

#include <cmath>
#include <cstdint>
#include "MidiMessage.h"
#include "OpenWareMidiControl.h"

/**
 * ChordMemory: a chord memory in front of a voice layer (VoiceFramework, or
 * anything with process(MidiMessage)). It captures a chord as intervals
 * above its lowest note and then plays the whole chord from each note
 * received, transposed so that the note is the chord's lowest: the parallel
 * chord of a Prophet or Poly-800 chord memory, Detroit-style chord stabs and
 * a kernel chord for unison oscillators (getRatio()).
 *
 * - capture() takes the notes held now; learn() takes every note pressed
 *   from then until all are released (a single button, pressed before the
 *   chord). While learning, notes play as received.
 * - setChord() sets intervals directly (a preset); clear() sets one note.
 * - setEnabled(false) plays each note as received through the same path,
 *   so a note held across the switch ends with the notes it started.
 * - A note's chord notes start with the note's velocity, in rising order,
 *   and end at its note-off whatever the chord is by then. A chord note that
 *   another held note also plays is restarted by it and ends with the last
 *   of them. Notes out of 0..127 are dropped, and setMaxNotes() (a patch
 *   sets its voice count) keeps the lowest notes of a larger chord.
 * - MPE (setMpe()): a note on a Member Channel plays its chord notes each on
 *   a Member Channel of their own, the one released longest ago, and its
 *   channel's pitch bend, pressure and CCs go to all of them, with the
 *   values sent before the note-on (the initial values) going ahead of each
 *   chord note. So every chord note follows the played note's expression,
 *   and the voice layer's per-channel routing still has one note per
 *   channel. A channel's pressure and CC74 go back to unset at its note-off,
 *   as VoiceFramework's do. Master Channel notes, and every note without
 *   MPE, play their chord on the channel they came on.
 * - All Notes Off (CC 123) and allNotesOff() end every chord note. Other
 *   messages pass through as received.
 *
 * Memory: none allocated but the object (create() or on the stack); process()
 * runs in a few hundred operations at most per message.
 */
template<class Target, int MAX_NOTES = 8>
class ChordMemory {
public:
  static const int HELD = 16; // notes received and held at once; more steal the oldest
  static const uint8_t CHANNELS = 16;
protected:
  struct Held {
    bool active;
    uint8_t channel; // received on, 0-based
    uint8_t note;
    uint8_t count;
    uint32_t order;
    uint8_t outNote[MAX_NOTES];
    uint8_t outChannel[MAX_NOTES];
  };
  Target* target;
  int8_t interval[MAX_NOTES];
  int size = 1;
  int maxNotes = MAX_NOTES;
  bool enabled = true;
  bool learning = false;
  uint8_t learned[MAX_NOTES];
  int learnedSize = 0;
  Held held[HELD];
  uint32_t order = 0;
  bool mpe = false;
  uint8_t masterChannel = 0;
  uint8_t firstMember = 1;
  uint8_t lastMember = 15;
  // per channel received on: the last bend, pressure and CC74, to start chord notes with
  int16_t bend[CHANNELS];
  uint8_t pressure[CHANNELS];
  uint8_t timbre[CHANNELS];
  bool timbreSet[CHANNELS];
  // per output channel: when it was last given to a note
  uint32_t channelUsed[CHANNELS];

  static void sort(int8_t* x, int n){
    for(int i=1; i<n; ++i){
      int8_t v = x[i];
      int j = i;
      for(; j>0 && x[j-1] > v; --j)
        x[j] = x[j-1];
      x[j] = v;
    }
  }
  void send(MidiMessage msg){
    if(target)
      target->process(msg);
  }
  bool isMember(uint8_t ch) const {
    return mpe && ch >= firstMember && ch <= lastMember;
  }
  bool channelInUse(uint8_t ch) const {
    for(int i=0; i<HELD; ++i)
      if(held[i].active)
        for(int k=0; k<held[i].count; ++k)
          if(held[i].outChannel[k] == ch)
            return true;
    return false;
  }
  /** The Member Channel given to a note longest ago, a free one if any */
  uint8_t freeMember(){
    int best = -1;
    bool bestFree = false;
    for(int ch=firstMember; ch<=lastMember; ++ch){
      bool free = !channelInUse(ch);
      if(best < 0 || (free && !bestFree) ||
         (free == bestFree && channelUsed[ch] < channelUsed[best])){
        best = ch;
        bestFree = free;
      }
    }
    channelUsed[best] = ++order;
    return (uint8_t)best;
  }
  bool sounding(uint8_t ch, uint8_t note) const {
    for(int i=0; i<HELD; ++i)
      if(held[i].active)
        for(int k=0; k<held[i].count; ++k)
          if(held[i].outNote[k] == note && held[i].outChannel[k] == ch)
            return true;
    return false;
  }
  /** End entry h's chord notes that no other held note plays */
  void end(Held& h){
    h.active = false;
    for(int k=0; k<h.count; ++k)
      if(!sounding(h.outChannel[k], h.outNote[k]))
        send(MidiMessage::note(h.outChannel[k], h.outNote[k], 0));
  }
  Held* find(uint8_t ch, uint8_t note){
    for(int i=0; i<HELD; ++i)
      if(held[i].active && held[i].channel == ch && held[i].note == note)
        return &held[i];
    return NULL;
  }
  Held* slot(){
    Held* oldest = &held[0];
    for(int i=0; i<HELD; ++i){
      if(!held[i].active)
        return &held[i];
      if(held[i].order < oldest->order)
        oldest = &held[i];
    }
    end(*oldest);
    return oldest;
  }
  void initialValues(uint8_t from, uint8_t to){
    send(MidiMessage::pb(to, bend[from]));
    send(MidiMessage::cp(to, pressure[from]));
    if(timbreSet[from])
      send(MidiMessage::cc(to, MIDI_CC_FREQ_CUTOFF, timbre[from]));
  }
  void noteOn(MidiMessage msg){
    uint8_t ch = msg.getChannel();
    uint8_t note = msg.getNote();
    Held* previous = find(ch, note);
    if(previous)
      end(*previous);
    if(learning)
      learn(note);
    Held& h = *slot();
    h.active = true;
    h.channel = ch;
    h.note = note;
    h.order = ++order;
    h.count = 0;
    bool single = !enabled || learning;
    int n = single ? 1 : size;
    bool member = isMember(ch);
    for(int k=0; k<n && h.count<maxNotes; ++k){
      int out = note + (single ? 0 : interval[k]);
      if(out < 0 || out > 127)
        continue;
      uint8_t oc = ch;
      if(member){
        oc = freeMember();
        initialValues(ch, oc);
      }
      h.outNote[h.count] = (uint8_t)out;
      h.outChannel[h.count] = oc;
      h.count++;
      send(MidiMessage::note(oc, (uint8_t)out, msg.getVelocity()));
    }
  }
  void noteOff(MidiMessage msg){
    uint8_t ch = msg.getChannel();
    Held* h = find(ch, msg.getNote());
    if(h)
      end(*h);
    if(isMember(ch)){
      // as the voice layer does at a Member Channel's note-off (VoiceFramework)
      pressure[ch] = 0;
      timbreSet[ch] = false;
    }
    if(learning && learnedSize > 0 && !anyHeld())
      finishLearning();
  }
  void learn(uint8_t note){
    for(int i=0; i<learnedSize; ++i)
      if(learned[i] == note)
        return;
    if(learnedSize < MAX_NOTES)
      learned[learnedSize++] = note;
  }
  void finishLearning(){
    learning = false;
    setNotes(learned, learnedSize);
    learnedSize = 0;
  }
  /** Forward a Member Channel message to the channels of the notes it started */
  void forward(MidiMessage msg){
    uint8_t ch = msg.getChannel();
    for(int i=0; i<HELD; ++i){
      if(held[i].active && held[i].channel == ch){
        for(int k=0; k<held[i].count; ++k){
          MidiMessage m = msg;
          m.data[1] = (uint8_t)((msg.data[1] & MIDI_STATUS_MASK) | held[i].outChannel[k]);
          send(m);
        }
      }
    }
  }
  bool anyHeld() const {
    for(int i=0; i<HELD; ++i)
      if(held[i].active)
        return true;
    return false;
  }

public:
  ChordMemory(Target* target = NULL) : target(target) {
    for(int i=0; i<MAX_NOTES; ++i)
      interval[i] = 0;
    for(int i=0; i<HELD; ++i){
      held[i].active = false;
      held[i].count = 0;
      held[i].order = 0;
    }
    for(int ch=0; ch<CHANNELS; ++ch){
      bend[ch] = 0;
      pressure[ch] = 0;
      timbre[ch] = 64;
      timbreSet[ch] = false;
      channelUsed[ch] = 0;
    }
  }

  void setTarget(Target* t){
    target = t;
  }
  Target* getTarget() const {
    return target;
  }

  /**
   * The chord: n intervals in semitones (any order, repeats dropped), up to
   * MAX_NOTES, from a played note. They need not include 0. n = 0 clears.
   */
  void setChord(const int8_t* intervals, int n){
    if(n > MAX_NOTES)
      n = MAX_NOTES;
    int8_t x[MAX_NOTES];
    for(int i=0; i<n; ++i)
      x[i] = intervals[i];
    sort(x, n);
    size = 0;
    for(int i=0; i<n; ++i)
      if(size == 0 || x[i] != interval[size-1])
        interval[size++] = x[i];
    if(size == 0){
      interval[0] = 0;
      size = 1;
    }
  }
  /** The chord of n MIDI notes, as intervals above the lowest; false if n is 0 */
  bool setNotes(const uint8_t* notes, int n){
    if(n <= 0)
      return false;
    if(n > MAX_NOTES)
      n = MAX_NOTES;
    int lowest = 127;
    for(int i=0; i<n; ++i)
      if(notes[i] < lowest)
        lowest = notes[i];
    int8_t x[MAX_NOTES];
    for(int i=0; i<n; ++i)
      x[i] = (int8_t)(notes[i] - lowest);
    setChord(x, n);
    return true;
  }
  /** One note: each note plays as received */
  void clear(){
    interval[0] = 0;
    size = 1;
  }
  /**
   * Capture the notes held now (received, not their chords), the lowest
   * MAX_NOTES of them; false, leaving the chord, if none is held.
   */
  bool capture(){
    uint8_t notes[HELD];
    int n = 0;
    for(int i=0; i<HELD; ++i){
      if(held[i].active){
        bool repeat = false;
        for(int j=0; j<n; ++j)
          repeat = repeat || notes[j] == held[i].note;
        if(!repeat)
          notes[n++] = held[i].note;
      }
    }
    // the lowest MAX_NOTES
    for(int i=1; i<n; ++i){
      uint8_t v = notes[i];
      int j = i;
      for(; j>0 && notes[j-1] > v; --j)
        notes[j] = notes[j-1];
      notes[j] = v;
    }
    return setNotes(notes, n);
  }
  /**
   * Take the next chord pressed: every note from now until all are
   * released. Notes play as received while learning.
   */
  void learn(){
    learning = true;
    learnedSize = 0;
  }
  void cancelLearning(){
    learning = false;
    learnedSize = 0;
  }
  bool isLearning() const {
    return learning;
  }
  int getSize() const {
    return size;
  }
  /** The chord's i-th interval in semitones, rising */
  int getInterval(int i) const {
    return i >= 0 && i < size ? interval[i] : 0;
  }
  /** The chord's i-th interval as a frequency ratio, for kernel or unison chords */
  float getRatio(int i) const {
    return exp2f(getInterval(i)*(1/12.0f));
  }
  void setEnabled(bool on){
    enabled = on;
  }
  bool isEnabled() const {
    return enabled;
  }
  /** At most n chord notes per note received (1..MAX_NOTES): the lowest */
  void setMaxNotes(int n){
    maxNotes = n < 1 ? 1 : (n > MAX_NOTES ? MAX_NOTES : n);
  }
  int getMaxNotes() const {
    return maxNotes;
  }
  /**
   * MPE: Member Channels are first..last (0-based); the Lower Zone of 15
   * is master 0, members 1..15, and the Upper Zone master 15, members 0..14.
   */
  void setMpe(bool on, uint8_t master = 0, uint8_t first = 1, uint8_t last = 15){
    mpe = on;
    masterChannel = master & 0x0f;
    firstMember = first & 0x0f;
    lastMember = last & 0x0f;
    if(lastMember < firstMember)
      lastMember = firstMember;
  }
  bool isMpe() const {
    return mpe;
  }
  /** Notes received and held now */
  int getHeld() const {
    int n = 0;
    for(int i=0; i<HELD; ++i)
      n += held[i].active;
    return n;
  }

  void allNotesOff(){
    for(int i=0; i<HELD; ++i)
      if(held[i].active)
        end(held[i]);
  }

  void process(MidiMessage msg){
    uint8_t status = msg.getStatus();
    uint8_t ch = msg.getChannel();
    if(msg.isNoteOn()){
      noteOn(msg);
      return;
    }
    if(msg.isNoteOff()){
      noteOff(msg);
      return;
    }
    if(status == CONTROL_CHANGE && msg.getControllerNumber() == MIDI_ALL_NOTES_OFF){
      for(int i=0; i<HELD; ++i)
        held[i].active = false;
      send(msg);
      return;
    }
    if(isMember(ch) && ch != masterChannel){
      switch(status){
      case PITCH_BEND_CHANGE:
        bend[ch] = msg.getPitchBend();
        forward(msg);
        return;
      case CHANNEL_PRESSURE:
        pressure[ch] = msg.getChannelPressure();
        forward(msg);
        return;
      case CONTROL_CHANGE:
        if(msg.getControllerNumber() == MIDI_CC_FREQ_CUTOFF){
          timbre[ch] = msg.getControllerValue();
          timbreSet[ch] = true;
        }
        forward(msg);
        return;
      }
    }
    send(msg);
  }

  static ChordMemory<Target, MAX_NOTES>* create(Target* target = NULL){
    return new ChordMemory<Target, MAX_NOTES>(target);
  }
  static void destroy(ChordMemory<Target, MAX_NOTES>* obj){
    delete obj;
  }
};

#endif
