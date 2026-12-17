#include "AwoBenchPatch.h"

class AwoFm256Patch : public AwoBenchPatch {
public:
  AwoFm256Patch(): AwoBenchPatch(256, AwoBench::FM) {}
};
