// Compiled on its own by `make header-tests`: ModalBank.h must include what it uses.
#include "ModalBank.h"

void modalBankHeaderTest(float* samples, float* right, size_t len){
  ModalBank* bank = ModalBank::create(48000, 16);
  bank->setMode(0, 440, 1, 1, 1, 1);
  PlateModel plate;
  bank->setPlate(plate, 8);
  bank->process(samples, samples, right, len);
  ModalBank::destroy(bank);
}
