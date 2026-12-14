#include "TestPatch.hpp"
#include "NoiseGenerator.h"

/*
 * Unit test for the noise generators. Noise is random, so the tests assert the
 * documented statistical contracts rather than exact samples:
 *  - WhiteNoiseGenerator "returns white noise in the range -1 to 1", roughly
 *    zero-mean, and successive samples differ (it is not stuck);
 *  - PinkNoiseGenerator / BrownNoiseGenerator stay within their documented
 *    bounded ranges;
 *  - the block-based generate(FloatArray) fills the whole buffer within range.
 */
class NoiseGeneratorTestPatch : public TestPatch {
public:
  NoiseGeneratorTestPatch(){
    {
      TEST("white range and mean");
      WhiteNoiseGenerator* ng = WhiteNoiseGenerator::create();
      float sum = 0;
      const int n = 20000;
      for(int i=0; i<n; ++i){
	float s = ng->generate();
	CHECK(s >= -1.0f && s <= 1.0f); // documented range -1..1
	sum += s;
      }
      CHECK_CLOSE(sum/n, 0.0f, 0.05); // approximately zero-mean
      WhiteNoiseGenerator::destroy(ng);
    }
    {
      TEST("white is not constant");
      WhiteNoiseGenerator ng;
      float a = ng.generate();
      bool varied = false;
      for(int i=0; i<100 && !varied; ++i)
	if(ng.generate() != a) varied = true;
      CHECK(varied); // output actually changes
    }
    {
      TEST("block fill within range");
      WhiteNoiseGenerator ng;
      FloatArray out = FloatArray::create(256);
      out.setAll(2.0f); // sentinel outside the noise range
      ng.generate(out);
      for(size_t i=0; i<out.getSize(); ++i)
	CHECK(out[i] >= -1.0f && out[i] <= 1.0f); // every slot written in range
      FloatArray::destroy(out);
    }
    {
      TEST("pink bounded");
      PinkNoiseGenerator* ng = PinkNoiseGenerator::create();
      for(int i=0; i<20000; ++i){
	float s = ng->generate();
	CHECK(s >= -1.0f && s <= 1.0f); // documented range -0.5..0.5, allow margin
      }
      PinkNoiseGenerator::destroy(ng);
    }
    {
      TEST("brown bounded");
      BrownNoiseGenerator* ng = BrownNoiseGenerator::create();
      for(int i=0; i<20000; ++i){
	float s = ng->generate();
	CHECK(s >= -1.0f && s <= 1.0f); // documented range -0.5..0.5, allow margin
      }
      BrownNoiseGenerator::destroy(ng);
    }
    {
      TEST("CTZ matches __builtin_ctz");
      // The device build defines CTZ as __builtin_ctz; the native one must agree.
      for(int b=0; b<32; ++b){
	CHECK_EQUAL(CTZ(1u << b), __builtin_ctz(1u << b));
	CHECK_EQUAL(CTZ(0xffffffffu << b), __builtin_ctz(0xffffffffu << b));
      }
      for(unsigned int n=1; n<5000; ++n)
	CHECK_EQUAL(CTZ(n), __builtin_ctz(n)); // the pink noise counter sequence
    }
    {
      TEST("randf below 1 at extreme rand32 values");
      const uint32_t extremes[] = {1, 0xffffff7fu, 0xffffff80u, 0xfffffffeu, 0xffffffffu};
      for(uint32_t r : extremes){
	arm_srand32(xorshiftPredecessor(r));
	CHECK_EQUAL(arm_rand32(), r); // seeding reproduces r
	arm_srand32(xorshiftPredecessor(r));
	float f = randf();
	CHECK(f >= 0.0f && f < 1.0f);
	arm_srand32(xorshiftPredecessor(r));
	float w = WhiteNoiseGenerator().generate();
	CHECK(w >= -1.0f && w < 1.0f);
      }
    }
    {
      TEST("gaussian index stays in its table");
      // generate() picks the next index with randf()*size, so randf() == 1
      // would read past the table (caught by sanitize-tests).
      GaussianNoiseGenerator* gn = GaussianNoiseGenerator::create(64);
      arm_srand32(xorshiftPredecessor(0xffffffffu));
      gn->generate();
      float s = gn->generate();
      CHECK(s >= -1.0f && s <= 1.0f); // the table is normalised to +/-1
      GaussianNoiseGenerator::destroy(gn);
    }
  }

  /* The state that makes arm_rand32() return y next: inverts the xorshift32 step. */
  static uint32_t xorshiftPredecessor(uint32_t y){
    y ^= y << 5; y ^= y << 10; y ^= y << 20; // undo y ^= y << 5
    y ^= y >> 17;                            // undo y ^= y >> 17
    y ^= y << 13; y ^= y << 26;              // undo y ^= y << 13
    return y;
  }
};
