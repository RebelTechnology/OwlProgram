// Compiled on its own by `make header-tests`: DrumVoices.h must include what it uses.
#include "DrumVoices.h"

struct DrumVoicesHeaderTestVoice {
  void trigger(float){}
  void process(float*, size_t){}
};

void drumVoicesHeaderTest(float* out, size_t len){
  BassDrum808* b8 = BassDrum808::create(48000);
  b8->setBend(0.2f);
  b8->trigger(1);
  b8->process(out, len);
  BassDrum808::destroy(b8);
  BassDrum909* b9 = BassDrum909::create(48000);
  b9->setDrive(0.5f);
  b9->trigger(1);
  b9->process(out, len);
  BassDrum909::destroy(b9);
  SnareDrum* sn = SnareDrum::create(48000);
  sn->trigger(1);
  sn->process(out, len);
  SnareDrum::destroy(sn);
  HiHat* hh = HiHat::create(48000);
  hh->trigger(1, true);
  hh->choke();
  hh->process(out, len);
  HiHat::destroy(hh);
  Clap* cp = Clap::create(48000);
  cp->trigger(1);
  cp->process(out, len);
  Clap::destroy(cp);
  Tom* tom = Tom::create(48000, 8, 64);
  tom->trigger(1);
  tom->process(out, len);
  Tom::destroy(tom);
  TunedDrum* td = TunedDrum::create(48000);
  td->setGlide(0.1f);
  td->noteOn(55, 1);
  td->process(out, len);
  td->noteOff();
  TunedDrum::destroy(td);
  Ratchet* r = Ratchet::create(48000);
  r->setTempo(120, 4);
  r->start(4, 1, 0.5f);
  DrumVoicesHeaderTestVoice v;
  r->render(v, out, len);
  Ratchet::destroy(r);
}
