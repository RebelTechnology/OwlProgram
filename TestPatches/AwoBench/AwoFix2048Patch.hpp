#include "AwoBenchPatch.h"

class AwoFix2048Patch : public AwoBenchPatch {
public:
  AwoFix2048Patch(): AwoBenchPatch(2048, AwoBench::FIX) {}
};
