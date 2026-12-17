#include "AwoBenchPatch.h"

class AwoFm2048Patch : public AwoBenchPatch {
public:
  AwoFm2048Patch(): AwoBenchPatch(2048, AwoBench::FM) {}
};
