// Compiled on its own by `make header-tests`: Folder259.h must include what it uses.
#include "Folder259.h"

void folder259HeaderTest(float* in, float* out, const float* drive, size_t len){
  Folder259* folder = Folder259::create(48000.0f);
  folder->setDrive(4.0f);
  folder->setTone(false);
  folder->setOrder(2);
  folder->process(in, out, len);
  folder->process(in, out, drive, len);
  Folder259::destroy(folder);
}
