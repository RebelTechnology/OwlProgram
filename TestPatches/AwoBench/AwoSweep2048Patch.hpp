#include "AwoBenchPatch.h"

class AwoSweep2048Patch : public AwoBenchPatch {
public:
  AwoSweep2048Patch(): AwoBenchPatch(2048, AwoBench::SWEEP) {}
};
