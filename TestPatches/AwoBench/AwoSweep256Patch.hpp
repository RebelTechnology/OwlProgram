#include "AwoBenchPatch.h"

class AwoSweep256Patch : public AwoBenchPatch {
public:
  AwoSweep256Patch(): AwoBenchPatch(256, AwoBench::SWEEP) {}
};
