// Compiled on its own by `make header-tests`: T60Filter.h must include what it uses.
#include "T60Filter.h"

void t60FilterHeaderTest(float* buffer, size_t len){
  OnePoleT60Filter* onePole = OnePoleT60Filter::create(48000.0f, 1000.0f, 2.0f, 1.0f);
  onePole->process(buffer, buffer, len);
  OnePoleT60Filter::destroy(onePole);
  ShelfT60Filter* shelf = ShelfT60Filter::create(48000.0f, 1000.0f, 2.0f, 1.0f);
  shelf->setCrossover(2000.0f);
  shelf->process(buffer, buffer, len);
  ShelfT60Filter::destroy(shelf);
  ThreeBandT60Filter* threeBand = ThreeBandT60Filter::create(48000.0f, 1000.0f, 2.0f, 1.5f, 1.0f);
  threeBand->process(buffer, buffer, len);
  ThreeBandT60Filter::destroy(threeBand);
  float bands[TwoStageT60Filter::BANDS];
  for(size_t k = 0; k < TwoStageT60Filter::BANDS; ++k)
    bands[k] = 2.0f;
  TwoStageT60Filter* twoStage = TwoStageT60Filter::create(48000.0f, 1000.0f, bands);
  twoStage->process(buffer, buffer, len);
  TwoStageT60Filter::Design work;
  twoStage->beginT60(bands, 1200.0f, &work);
  while(!twoStage->designStep(64))
    twoStage->process(buffer, buffer, len);
  TwoStageT60Filter::destroy(twoStage);
}
