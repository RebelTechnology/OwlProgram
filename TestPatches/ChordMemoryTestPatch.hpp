#include "TestPatch.hpp"
#include "ChordMemory.h"
#include "VoiceFramework.h"

/*
 * Unit test for ChordMemory (ChordMemory.h), with known answers: capture
 * and learn, the transposed chord and its note-offs, notes shared between
 * chords, the range and note limits, bypass, the held-note pool, All Notes
 * Off, MPE channel spreading with expression and initial values, and the
 * chord played through VoiceFramework's note path (its voices, their
 * frequencies, and a Member Channel's bend on every chord note). Channels
 * are 0-based, as the MidiMessage constructors take them.
 */
struct ChordRecorder {
  static const int MAX = 512;
  MidiMessage msg[MAX];
  int n = 0;
  void process(MidiMessage m){
    if(n < MAX)
      msg[n] = m;
    n++;
  }
  void reset(){ n = 0; }
  bool isOn(int i, uint8_t ch, uint8_t note, uint8_t vel){
    return i < n && msg[i].isNoteOn() && msg[i].getChannel() == ch &&
      msg[i].getNote() == note && msg[i].getVelocity() == vel;
  }
  bool isOff(int i, uint8_t ch, uint8_t note){
    return i < n && msg[i].isNoteOff() && msg[i].getChannel() == ch && msg[i].getNote() == note;
  }
  int count(bool on){
    int c = 0;
    for(int i=0; i<n && i<MAX; ++i)
      c += on ? msg[i].isNoteOn() : msg[i].isNoteOff();
    return c;
  }
  bool hasOff(uint8_t ch, uint8_t note){
    for(int i=0; i<n && i<MAX; ++i)
      if(isOff(i, ch, note))
        return true;
    return false;
  }
};

class ChordMockVoice {
public:
  float frequency = 0;
  bool gated = false;
  void setFrequency(float f){ frequency = f; }
  void setGain(float){}
  void setPressure(float){}
  void setModulation(float){}
  void gate(bool on){ gated = on; }
  void trigger(){}
  void reset(){}
  void generate(FloatArray out){ out.clear(); }
};

class ChordMemoryTestPatch : public TestPatch {
public:
  typedef ChordMemory<ChordRecorder> Memory;

  static MidiMessage on(uint8_t note, uint8_t vel = 100, uint8_t ch = 0){
    return MidiMessage::note(ch, note, vel);
  }
  static MidiMessage off(uint8_t note, uint8_t ch = 0){
    return MidiMessage::note(ch, note, 0);
  }
  static float keyHz(float note){
    return 440 * exp2f((note - 69) / 12);
  }

  ChordMemoryTestPatch(){
    testDefault();
    testCapture();
    testTransposed();
    testChordChangeWhileHeld();
    testShared();
    testRange();
    testSetChord();
    testLearn();
    testBypass();
    testPool();
    testAllNotesOff();
    testMpe();
    testMpeChannels();
    testVoiceFramework();
    testVoiceFrameworkMpe();
  }

  void testDefault(){
    TEST("ChordMemory starts as one note: every message passes as received");
    ChordRecorder r;
    Memory cm(&r);
    CHECK_EQUAL(cm.getSize(), 1);
    CHECK_EQUAL(cm.getInterval(0), 0);
    cm.process(on(60, 90, 3));
    cm.process(MidiMessage::cc(3, 7, 100));
    cm.process(MidiMessage::pb(3, 1000));
    cm.process(off(60, 3));
    CHECK_EQUAL(r.n, 4);
    CHECK(r.isOn(0, 3, 60, 90));
    CHECK(r.msg[1].packed == MidiMessage::cc(3, 7, 100).packed);
    CHECK(r.msg[2].packed == MidiMessage::pb(3, 1000).packed);
    CHECK(r.isOff(3, 3, 60));
  }

  void testCapture(){
    TEST("capture() takes the notes held, as intervals above the lowest");
    ChordRecorder r;
    Memory cm(&r);
    CHECK(!cm.capture()); // nothing held: the chord stays
    CHECK_EQUAL(cm.getSize(), 1);
    cm.process(on(67));
    cm.process(on(60));
    cm.process(on(64));
    cm.process(on(70));
    CHECK_EQUAL(cm.getHeld(), 4);
    CHECK(cm.capture());
    CHECK_EQUAL(cm.getSize(), 4);
    CHECK_EQUAL(cm.getInterval(0), 0);
    CHECK_EQUAL(cm.getInterval(1), 4);
    CHECK_EQUAL(cm.getInterval(2), 7);
    CHECK_EQUAL(cm.getInterval(3), 10);
    CHECK_EQUAL(cm.getInterval(4), 0); // out of range
    CHECK_CLOSE(cm.getRatio(2), 1.4983071f, 1e-5f);
    CHECK_CLOSE(cm.getRatio(3), 1.7817974f, 1e-5f);

    TEST("capture() of more than MAX_NOTES keeps the lowest");
    ChordMemory<ChordRecorder, 3> small(&r);
    small.process(on(72));
    small.process(on(48));
    small.process(on(55));
    small.process(on(52));
    CHECK(small.capture());
    CHECK_EQUAL(small.getSize(), 3);
    CHECK_EQUAL(small.getInterval(0), 0);
    CHECK_EQUAL(small.getInterval(1), 4);
    CHECK_EQUAL(small.getInterval(2), 7);
  }

  void testTransposed(){
    TEST("a note plays the chord from it, rising, at its velocity; its note-off ends it");
    ChordRecorder r;
    Memory cm(&r);
    const int8_t minor7[] = {0, 3, 7, 10};
    cm.setChord(minor7, 4);
    cm.process(on(50, 77, 2));
    CHECK_EQUAL(r.n, 4);
    CHECK(r.isOn(0, 2, 50, 77));
    CHECK(r.isOn(1, 2, 53, 77));
    CHECK(r.isOn(2, 2, 57, 77));
    CHECK(r.isOn(3, 2, 60, 77));
    r.reset();
    cm.process(off(50, 2));
    CHECK_EQUAL(r.n, 4);
    CHECK(r.isOff(0, 2, 50));
    CHECK(r.isOff(1, 2, 53));
    CHECK(r.isOff(2, 2, 57));
    CHECK(r.isOff(3, 2, 60));
    CHECK_EQUAL(cm.getHeld(), 0);

    TEST("a note-off on another channel, or of a note not held, sends nothing");
    r.reset();
    cm.process(on(50, 77, 2));
    r.reset();
    cm.process(off(50, 3));
    cm.process(off(51, 2));
    CHECK_EQUAL(r.n, 0);
    TEST("a repeated note-on ends the note's chord before starting it again");
    cm.process(on(50, 60, 2));
    CHECK_EQUAL(r.count(false), 4);
    CHECK_EQUAL(r.count(true), 4);
    CHECK(r.isOff(0, 2, 50));
    CHECK(r.isOn(4, 2, 50, 60));
    CHECK_EQUAL(cm.getHeld(), 1);
  }

  void testChordChangeWhileHeld(){
    TEST("a note ends the notes it started, whatever the chord is now");
    ChordRecorder r;
    Memory cm(&r);
    const int8_t major[] = {0, 4, 7};
    const int8_t fifth[] = {0, 7, 12};
    cm.setChord(major, 3);
    cm.process(on(60));
    cm.setChord(fifth, 3);
    cm.process(on(62));
    r.reset();
    cm.process(off(60));
    CHECK_EQUAL(r.n, 3);
    CHECK(r.isOff(0, 0, 60));
    CHECK(r.isOff(1, 0, 64));
    CHECK(r.isOff(2, 0, 67));
    r.reset();
    cm.process(off(62));
    CHECK_EQUAL(r.n, 3);
    CHECK(r.isOff(0, 0, 62));
    CHECK(r.isOff(1, 0, 69));
    CHECK(r.isOff(2, 0, 74));
  }

  void testShared(){
    TEST("a chord note two held notes play restarts, and ends with the last of them");
    ChordRecorder r;
    Memory cm(&r);
    const int8_t major[] = {0, 4, 7};
    cm.setChord(major, 3);
    cm.process(on(60)); // 60 64 67
    r.reset();
    cm.process(on(64)); // 64 68 71: 64 again
    CHECK_EQUAL(r.n, 3);
    CHECK(r.isOn(0, 0, 64, 100));
    r.reset();
    cm.process(off(60));
    CHECK_EQUAL(r.n, 2);
    CHECK(r.isOff(0, 0, 60));
    CHECK(r.isOff(1, 0, 67));
    CHECK(!r.hasOff(0, 64));
    r.reset();
    cm.process(off(64));
    CHECK_EQUAL(r.n, 3);
    CHECK(r.hasOff(0, 64));
    CHECK(r.hasOff(0, 68));
    CHECK(r.hasOff(0, 71));

    TEST("the same note on two channels is two notes");
    r.reset();
    cm.process(on(60, 100, 0));
    cm.process(on(60, 100, 1));
    r.reset();
    cm.process(off(60, 0));
    CHECK_EQUAL(r.n, 3);
    CHECK(r.isOff(0, 0, 60));
  }

  void testRange(){
    TEST("chord notes out of 0..127 are dropped");
    ChordRecorder r;
    Memory cm(&r);
    const int8_t wide[] = {-12, 0, 4, 7};
    cm.setChord(wide, 4);
    cm.process(on(5));
    CHECK_EQUAL(r.n, 3); // -7 dropped
    CHECK(r.isOn(0, 0, 5, 100));
    CHECK(r.isOn(1, 0, 9, 100));
    CHECK(r.isOn(2, 0, 12, 100));
    r.reset();
    cm.process(on(122));
    CHECK_EQUAL(r.n, 3); // 129 dropped
    CHECK(r.isOn(0, 0, 110, 100));
    CHECK(r.isOn(1, 0, 122, 100));
    CHECK(r.isOn(2, 0, 126, 100));
    r.reset();
    cm.process(off(122));
    CHECK_EQUAL(r.n, 3);

    TEST("setMaxNotes() keeps the lowest chord notes in range");
    cm.setMaxNotes(2);
    CHECK_EQUAL(cm.getMaxNotes(), 2);
    r.reset();
    cm.process(on(5));
    CHECK_EQUAL(r.count(true), 2);
    CHECK(r.isOn(r.n - 2, 0, 5, 100));
    CHECK(r.isOn(r.n - 1, 0, 9, 100));
    cm.setMaxNotes(0);
    CHECK_EQUAL(cm.getMaxNotes(), 1);
    cm.setMaxNotes(100);
    CHECK_EQUAL(cm.getMaxNotes(), 8);
  }

  void testSetChord(){
    TEST("setChord() sorts, drops repeats and clips to MAX_NOTES; 0 notes is one note");
    ChordRecorder r;
    ChordMemory<ChordRecorder, 4> cm(&r);
    const int8_t x[] = {7, 0, 4, 7, 0, 12, 16};
    cm.setChord(x, 7);
    // the first four (7 0 4 7) give 0 4 7
    CHECK_EQUAL(cm.getSize(), 3);
    CHECK_EQUAL(cm.getInterval(0), 0);
    CHECK_EQUAL(cm.getInterval(1), 4);
    CHECK_EQUAL(cm.getInterval(2), 7);
    const int8_t y[] = {-5, 2};
    cm.setChord(y, 2);
    CHECK_EQUAL(cm.getInterval(0), -5);
    CHECK_EQUAL(cm.getInterval(1), 2);
    cm.setChord(y, 0);
    CHECK_EQUAL(cm.getSize(), 1);
    CHECK_EQUAL(cm.getInterval(0), 0);
    const uint8_t notes[] = {64, 57, 60};
    CHECK(cm.setNotes(notes, 3));
    CHECK_EQUAL(cm.getInterval(0), 0);
    CHECK_EQUAL(cm.getInterval(1), 3);
    CHECK_EQUAL(cm.getInterval(2), 7);
    CHECK(!cm.setNotes(notes, 0));
    cm.clear();
    CHECK_EQUAL(cm.getSize(), 1);
  }

  void testLearn(){
    TEST("learn() takes every note pressed until all are released, playing them as received");
    ChordRecorder r;
    Memory cm(&r);
    const int8_t fifth[] = {0, 7};
    cm.setChord(fifth, 2);
    cm.learn();
    CHECK(cm.isLearning());
    cm.process(on(62));
    cm.process(on(65));
    cm.process(off(62)); // still held: 65
    cm.process(on(69));
    cm.process(on(72));
    CHECK_EQUAL(r.count(true), 4); // as received, not as fifths
    CHECK(r.isOn(0, 0, 62, 100));
    cm.process(off(65));
    cm.process(off(72));
    CHECK(cm.isLearning());
    cm.process(off(69));
    CHECK(!cm.isLearning());
    CHECK_EQUAL(r.count(false), 4);
    CHECK_EQUAL(cm.getSize(), 4);
    CHECK_EQUAL(cm.getInterval(0), 0);
    CHECK_EQUAL(cm.getInterval(1), 3);
    CHECK_EQUAL(cm.getInterval(2), 7);
    CHECK_EQUAL(cm.getInterval(3), 10);
    r.reset();
    cm.process(on(60));
    CHECK_EQUAL(r.count(true), 4);

    TEST("cancelLearning() leaves the chord");
    cm.process(off(60));
    cm.learn();
    cm.process(on(40));
    cm.cancelLearning();
    cm.process(off(40));
    CHECK(!cm.isLearning());
    CHECK_EQUAL(cm.getSize(), 4);
  }

  void testBypass(){
    TEST("setEnabled(false) plays notes as received; held chords still end whole");
    ChordRecorder r;
    Memory cm(&r);
    const int8_t major[] = {0, 4, 7};
    cm.setChord(major, 3);
    cm.process(on(60));
    cm.setEnabled(false);
    CHECK(!cm.isEnabled());
    r.reset();
    cm.process(on(62));
    CHECK_EQUAL(r.n, 1);
    CHECK(r.isOn(0, 0, 62, 100));
    r.reset();
    cm.process(off(60));
    CHECK_EQUAL(r.n, 3);
    cm.setEnabled(true);
    r.reset();
    cm.process(off(62));
    CHECK_EQUAL(r.n, 1);
    CHECK(r.isOff(0, 0, 62));
  }

  void testPool(){
    TEST("more than HELD notes held end the oldest's chord first");
    ChordRecorder r;
    Memory cm(&r);
    const int8_t octave[] = {0, 12};
    cm.setChord(octave, 2);
    for(int i=0; i<Memory::HELD; ++i)
      cm.process(on(30 + i));
    CHECK_EQUAL(cm.getHeld(), Memory::HELD);
    r.reset();
    cm.process(on(90));
    CHECK_EQUAL(cm.getHeld(), Memory::HELD);
    // note 30's octave, 42, is note 42's root too: it sounds on
    CHECK_EQUAL(r.n, 3);
    CHECK(r.isOff(0, 0, 30));
    CHECK(r.isOn(1, 0, 90, 100));
    CHECK(r.isOn(2, 0, 102, 100));
  }

  void testAllNotesOff(){
    TEST("CC 123 passes through and forgets held notes; allNotesOff() sends their note-offs");
    ChordRecorder r;
    Memory cm(&r);
    const int8_t major[] = {0, 4, 7};
    cm.setChord(major, 3);
    cm.process(on(60));
    r.reset();
    cm.process(MidiMessage::cc(0, MIDI_ALL_NOTES_OFF, 0));
    CHECK_EQUAL(r.n, 1);
    CHECK(r.msg[0].isControlChange());
    CHECK_EQUAL(cm.getHeld(), 0);
    r.reset();
    cm.process(off(60));
    CHECK_EQUAL(r.n, 0);
    cm.process(on(60));
    cm.process(on(70));
    r.reset();
    cm.allNotesOff();
    CHECK_EQUAL(r.count(false), 6);
    CHECK_EQUAL(cm.getHeld(), 0);
  }

  void testMpe(){
    TEST("MPE: a Member Channel note's chord notes each take a Member Channel, initial values first");
    ChordRecorder r;
    Memory cm(&r);
    cm.setMpe(true);
    CHECK(cm.isMpe());
    const int8_t major[] = {0, 4, 7};
    cm.setChord(major, 3);
    cm.process(MidiMessage::pb(4, 2000));       // initial values on channel 5
    cm.process(MidiMessage::cp(4, 30));
    cm.process(MidiMessage::cc(4, MIDI_CC_FREQ_CUTOFF, 90));
    CHECK_EQUAL(r.n, 0); // no note yet: nothing to send them to
    cm.process(on(60, 100, 4));
    // per chord note: bend, pressure, CC74, note-on
    CHECK_EQUAL(r.n, 12);
    uint8_t ch[3];
    for(int k=0; k<3; ++k){
      ch[k] = r.msg[4*k + 3].getChannel();
      CHECK(r.msg[4*k].isPitchBend());
      CHECK_EQUAL(r.msg[4*k].getPitchBend(), 2000);
      CHECK_EQUAL(r.msg[4*k].getChannel(), ch[k]);
      CHECK(r.msg[4*k + 1].isChannelPressure());
      CHECK_EQUAL(r.msg[4*k + 1].getChannelPressure(), 30);
      CHECK_EQUAL(r.msg[4*k + 2].getControllerNumber(), MIDI_CC_FREQ_CUTOFF);
      CHECK_EQUAL(r.msg[4*k + 2].getControllerValue(), 90);
      CHECK(r.isOn(4*k + 3, ch[k], 60 + major[k], 100));
      CHECK(ch[k] >= 1 && ch[k] <= 15);
    }
    CHECK(ch[0] != ch[1] && ch[1] != ch[2] && ch[0] != ch[2]);

    TEST("MPE: the played channel's bend, pressure and CCs go to every chord note's channel");
    r.reset();
    cm.process(MidiMessage::pb(4, -3000));
    cm.process(MidiMessage::cp(4, 99));
    cm.process(MidiMessage::cc(4, MIDI_CC_FREQ_CUTOFF, 10));
    CHECK_EQUAL(r.n, 9);
    for(int k=0; k<3; ++k){
      CHECK(r.msg[k].isPitchBend());
      CHECK_EQUAL(r.msg[k].getChannel(), ch[k]);
      CHECK_EQUAL(r.msg[k].getPitchBend(), -3000);
      CHECK_EQUAL(r.msg[3 + k].getChannel(), ch[k]);
      CHECK_EQUAL(r.msg[3 + k].getChannelPressure(), 99);
      CHECK_EQUAL(r.msg[6 + k].getChannel(), ch[k]);
      CHECK_EQUAL(r.msg[6 + k].getControllerValue(), 10);
    }

    TEST("MPE: Master Channel messages and notes stay on the Master Channel");
    r.reset();
    cm.process(MidiMessage::pb(0, 500));
    CHECK_EQUAL(r.n, 1);
    CHECK_EQUAL(r.msg[0].getChannel(), 0);
    r.reset();
    cm.process(on(48, 100, 0));
    CHECK_EQUAL(r.n, 3);
    CHECK(r.isOn(0, 0, 48, 100));
    CHECK(r.isOn(2, 0, 55, 100));

    TEST("MPE: the note-off ends each chord note on its channel; pressure and CC74 reset");
    r.reset();
    cm.process(off(60, 4));
    CHECK_EQUAL(r.n, 3);
    for(int k=0; k<3; ++k)
      CHECK(r.isOff(k, ch[k], 60 + major[k]));
    r.reset();
    cm.process(on(62, 100, 4));
    CHECK_EQUAL(r.n, 9); // bend, pressure and note-on each, no CC74
    CHECK_EQUAL(r.msg[0].getPitchBend(), -3000);
    CHECK_EQUAL(r.msg[1].getChannelPressure(), 0);
  }

  void testMpeChannels(){
    TEST("MPE: chord notes take the channels released longest ago, never one in use");
    ChordRecorder r;
    Memory cm(&r);
    cm.setMpe(true, 0, 1, 4); // four Member Channels: 2..5
    const int8_t fifth[] = {0, 7};
    cm.setChord(fifth, 2);
    cm.process(on(60, 100, 1));
    cm.process(on(62, 100, 2));
    // channels 1, 2 then 3, 4, in turn
    uint8_t used[4];
    int k = 0;
    for(int i=0; i<r.n; ++i)
      if(r.msg[i].isNoteOn() && k < 4)
        used[k++] = r.msg[i].getChannel();
    CHECK_EQUAL(k, 4);
    CHECK_EQUAL(used[0], 1);
    CHECK_EQUAL(used[1], 2);
    CHECK_EQUAL(used[2], 3);
    CHECK_EQUAL(used[3], 4);
    cm.process(off(60, 1)); // frees 1 and 2
    r.reset();
    cm.process(on(64, 100, 3));
    int ons = 0;
    for(int i=0; i<r.n; ++i){
      if(r.msg[i].isNoteOn()){
        CHECK(r.msg[i].getChannel() == 1 || r.msg[i].getChannel() == 2);
        ons++;
      }
    }
    CHECK_EQUAL(ons, 2);
    TEST("MPE: with every Member Channel in use, the one given out longest ago");
    r.reset();
    cm.process(on(66, 100, 4));
    for(int i=0; i<r.n; ++i){
      if(r.msg[i].isNoteOn()){
        CHECK(r.msg[i].getChannel() == 3 || r.msg[i].getChannel() == 4);
      }
    }
    TEST("setMpe(false): notes stay on their channel");
    cm.allNotesOff();
    cm.setMpe(false);
    r.reset();
    cm.process(on(60, 100, 5));
    CHECK(r.isOn(0, 5, 60, 100));
    CHECK(r.isOn(1, 5, 67, 100));
  }

  void testVoiceFramework(){
    TEST("through VoiceFramework: a chord takes a voice per note at its key");
    typedef VoiceFramework<ChordMockVoice, 4> Framework;
    Framework* vf = Framework::create(48000, 64);
    ChordMockVoice voice[4];
    for(int i=0; i<4; ++i)
      vf->setVoice(i, &voice[i]);
    FloatArray out = FloatArray::create(64);
    ChordMemory<Framework>* cm = ChordMemory<Framework>::create(vf);
    CHECK(cm->getTarget() == vf);
    const int8_t minor[] = {0, 3, 7};
    cm->setChord(minor, 3);
    cm->setMaxNotes(4);
    cm->process(on(57));
    vf->generate(out);
    float want[3] = {keyHz(57), keyHz(60), keyHz(64)};
    int found = 0;
    for(int k=0; k<3; ++k)
      for(int i=0; i<4; ++i)
        if(vf->isActive(i) && voice[i].gated && fabsf(voice[i].frequency - want[k]) < 0.01f)
          found++;
    CHECK_EQUAL(found, 3);
    int gated = 0;
    for(int i=0; i<4; ++i)
      gated += voice[i].gated;
    CHECK_EQUAL(gated, 3);
    cm->process(off(57));
    vf->generate(out);
    gated = 0;
    for(int i=0; i<4; ++i)
      gated += voice[i].gated;
    CHECK_EQUAL(gated, 0);

    TEST("through VoiceFramework: two chords sharing a note keep it until both end");
    cm->process(on(57)); // 57 60 64
    cm->process(on(60)); // 60 63 67: 4 voices for 57 60 63 64 67, 60 shared
    cm->process(off(57));
    for(int i=0; i<4; ++i) // past the restarted 60's fade
      vf->generate(out);
    bool sixty = false;
    for(int i=0; i<4; ++i)
      sixty = sixty || (voice[i].gated && fabsf(voice[i].frequency - keyHz(60)) < 0.01f);
    CHECK(sixty);
    cm->process(off(60));
    vf->generate(out);
    gated = 0;
    for(int i=0; i<4; ++i)
      gated += voice[i].gated;
    CHECK_EQUAL(gated, 0);
    ChordMemory<Framework>::destroy(cm);
    Framework::destroy(vf);
    FloatArray::destroy(out);
  }

  void testVoiceFrameworkMpe(){
    TEST("through VoiceFramework, MPE: a Member Channel's bend moves every chord note");
    typedef VoiceFramework<ChordMockVoice, 4> Framework;
    Framework* vf = Framework::create(48000, 64);
    ChordMockVoice voice[4];
    for(int i=0; i<4; ++i)
      vf->setVoice(i, &voice[i]);
    vf->setSmoothingTime(0);
    FloatArray out = FloatArray::create(64);
    ChordMemory<Framework> cm(vf);
    cm.setMpe(true);
    const int8_t fifth[] = {0, 7, 12};
    cm.setChord(fifth, 3);
    cm.process(MidiMessage::pb(1, 4096)); // initial bend: half of 48 semitones
    cm.process(on(48, 100, 1));
    vf->generate(out);
    int found = 0;
    for(int k=0; k<3; ++k)
      for(int i=0; i<4; ++i)
        if(voice[i].gated && fabsf(voice[i].frequency / keyHz(48 + fifth[k] + 24) - 1) < 1e-4f)
          found++;
    CHECK_EQUAL(found, 3);
    cm.process(MidiMessage::pb(1, 0));
    vf->generate(out);
    found = 0;
    for(int k=0; k<3; ++k)
      for(int i=0; i<4; ++i)
        if(voice[i].gated && fabsf(voice[i].frequency / keyHz(48 + fifth[k]) - 1) < 1e-4f)
          found++;
    CHECK_EQUAL(found, 3);
    cm.process(off(48, 1));
    vf->generate(out);
    int gated = 0;
    for(int i=0; i<4; ++i)
      gated += voice[i].gated;
    CHECK_EQUAL(gated, 0);
    Framework::destroy(vf);
    FloatArray::destroy(out);
  }
};
