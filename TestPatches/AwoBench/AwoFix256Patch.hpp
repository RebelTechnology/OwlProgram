#include "AwoBenchPatch.h"

class AwoFix256Patch : public AwoBenchPatch {
public:
  AwoFix256Patch(): AwoBenchPatch(256, AwoBench::FIX) {}
};
