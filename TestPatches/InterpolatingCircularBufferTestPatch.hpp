#include "TestPatch.hpp"
#include "InterpolatingCircularBuffer.h"
#include <limits.h>


class InterpolatingCircularBufferTestPatch : public TestPatch {
public:
  template<InterpolationMethod im>
  void checkShortDelay(float min){
    auto* buffer = InterpolatingCircularFloatBuffer<im>::create(64);
    FloatArray input = FloatArray::create(16);
    FloatArray output = FloatArray::create(16);
    float v = 0;
    for(int k=0; k<8; ++k){ // fill and wrap the buffer
      for(size_t i=0; i<input.getSize(); ++i)
	input[i] = v++;
      buffer->delay(input, output, input.getSize(), 3);
    }
    for(float rd : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.5f}){
      for(size_t i=0; i<input.getSize(); ++i)
	input[i] = v++;
      buffer->delay(input, output, input.getSize(), rd);
      float d = rd < min ? min : rd;
      for(size_t i=0; i<output.getSize(); ++i)
	CHECK_CLOSE(output[i], input[i] - d, 1e-3);
    }
    InterpolatingCircularFloatBuffer<im>::destroy(buffer);
    FloatArray::destroy(input);
    FloatArray::destroy(output);
  }

  /**
   * readAt() near index 0 of a buffer whose size is not a power of two:
   * the previous sample is the last one in the buffer
   */
  template<InterpolationMethod im>
  void checkReadAtWrap(float (*interpolate)(float, float, float, float, float)){
    const size_t size = 100;
    auto* buffer = InterpolatingCircularFloatBuffer<im>::create(size);
    for(size_t i=0; i<size; ++i)
      buffer->writeAt(i, sinf(i*0.3f));
    for(float index : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f, 1.5f}){
      size_t i = (size_t)index;
      float y0 = sinf(((i+size-1) % size)*0.3f);
      float y1 = sinf(i*0.3f);
      float y2 = sinf((i+1)*0.3f);
      float y3 = sinf((i+2)*0.3f);
      CHECK_CLOSE(buffer->readAt(index), interpolate(y0, y1, y2, y3, index-i), 1e-5);
    }
    InterpolatingCircularFloatBuffer<im>::destroy(buffer);
  }
  static float cubic3p(float y0, float y1, float y2, float, float mu){
    return Interpolator::cubic(y0, y1, y2, mu);
  }
  static float cubic4p(float y0, float y1, float y2, float y3, float mu){
    return Interpolator::cubic(y0, y1, y2, y3, mu);
  }
  static float cubic4pSmooth(float y0, float y1, float y2, float y3, float mu){
    return Interpolator::cubicSmooth(y0, y1, y2, y3, mu);
  }
  static float hermite(float y0, float y1, float y2, float y3, float mu){
    return Interpolator::hermite(y0, y1, y2, y3, mu);
  }

  typedef InterpolatingCircularFloatBuffer<LINEAR_INTERPOLATION> LinearFloatBuffer;
  // typedef InterpolatingCircularFloatBuffer<COSINE_INTERPOLATION> CosineFloatBuffer;
  // typedef InterpolatingCircularFloatBuffer<HERMITE_INTERPOLATION> HermiteFloatBuffer;
  
  InterpolatingCircularBufferTestPatch(){
    {
      TEST("Default ctor");
      LinearFloatBuffer empty;
      CHECK_EQUAL(empty.getSize(), 0);
      CHECK(empty.isEmpty());
      CHECK(!empty.isFull());
      CHECK(empty.getReadHead() == NULL);
      CHECK(empty.getWriteHead() == NULL);
    }
    {
      TEST("ctor");
      const size_t size = 123;
      float data[size];
      LinearFloatBuffer* buffer = new LinearFloatBuffer(data, size);
      CHECK_EQUAL(size, buffer->getSize());
      CHECK(data == buffer->getReadHead());
      CHECK(data == buffer->getWriteHead());
      delete buffer;
    }
    {
      TEST("create");
      LinearFloatBuffer* buffer = LinearFloatBuffer::create(512);
      CHECK_EQUAL(buffer->getSize(), 512);
      REQUIRE(buffer->getReadHead() != NULL);
      for(size_t i=0; i<512; ++i)
	CHECK_EQUAL(buffer->readAt(i), 0);
      LinearFloatBuffer::destroy(buffer);
    }
    {
      TEST("size/capacity/isEmpty/isFull");
      const size_t size = 64;
      float data[size];
      LinearFloatBuffer* buffer = LinearFloatBuffer::create(size);
      CHECK_EQUAL((int)buffer->getSize(), size);
      CHECK_EQUAL((int)buffer->getWriteCapacity(), size);
      CHECK_EQUAL((int)buffer->getReadCapacity(), 0);
      CHECK(buffer->isEmpty());
      CHECK(!buffer->isFull());
      buffer->write(data, size/2);
      CHECK_EQUAL((int)buffer->getWriteCapacity(), size/2);
      CHECK_EQUAL((int)buffer->getReadCapacity(), size/2);
      CHECK(!buffer->isEmpty());
      CHECK(!buffer->isFull());
      buffer->write(data, size/2);
      CHECK_EQUAL((int)buffer->getWriteCapacity(), 0);
      CHECK_EQUAL((int)buffer->getReadCapacity(), size);
      CHECK(!buffer->isEmpty());
      CHECK(buffer->isFull());
      // buffer->read(data, size);
      for(size_t j=0; j<size; ++j)
	buffer->read();
      CHECK_EQUAL((int)buffer->getWriteCapacity(), size);
      CHECK_EQUAL((int)buffer->getReadCapacity(), 0);
      CHECK(buffer->isEmpty());
      CHECK(!buffer->isFull());
      LinearFloatBuffer::destroy(buffer);
    }
    {
      TEST("write/read");
      LinearFloatBuffer* buffer = LinearFloatBuffer::create(10);
      FloatArray input = FloatArray::create(5);
      input.ramp(0, 5);
      buffer->write(input, input.getSize());
      for(size_t j=0; j<5; ++j)
	CHECK_CLOSE(buffer->read(), j, DEFAULT_TOLERANCE);
      CHECK_EQUAL((int)buffer->getWriteCapacity(), 10);
      CHECK_EQUAL((int)buffer->getReadCapacity(), 0);
      CHECK(buffer->isEmpty());
      CHECK(!buffer->isFull());
      LinearFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
    }
    {
      TEST("readAt");
      LinearFloatBuffer* buffer = LinearFloatBuffer::create(7);
      FloatArray input = FloatArray::create(5);
      input.ramp(0, 5);
      buffer->write(input, input.getSize());
      for(size_t j=0; j<5; ++j)
	CHECK_CLOSE(buffer->readAt(j), j, DEFAULT_TOLERANCE);
      LinearFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
    }
    {
      TEST("delay");
      LinearFloatBuffer* buffer = LinearFloatBuffer::create(60);
      FloatArray input = FloatArray::create(25);
      FloatArray delay = FloatArray::create(25);
      input.noise();
      CHECK(!input.equals(delay));
      buffer->delay(input, delay, input.getSize(), 10);
      CHECK(input.subArray(0, 15).equals(delay.subArray(10, 15)));
      LinearFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
      FloatArray::destroy(delay);
    }
    {
      TEST("interpolated delay");
      LinearFloatBuffer* buffer = LinearFloatBuffer::create(20);
      FloatArray input = FloatArray::create(20);
      FloatArray delay = FloatArray::create(20);
      input.ramp(0, 20);
      buffer->delay(input, delay, input.getSize(), 0.5); // delay by half a sample
      for(size_t i=1; i<input.getSize(); ++i){
	CHECK_CLOSE(delay[i], (input[i-1] + input[i])/2, DEFAULT_TOLERANCE);
      }
      LinearFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
      FloatArray::destroy(delay);
    }
    {
      TEST("interpolated readAt");
      LinearFloatBuffer* buffer = LinearFloatBuffer::create(7);
      FloatArray input = FloatArray::create(7);
      input.ramp(0, 7);
      buffer->write(input, input.getSize());
      for(size_t j=0; j<5; ++j)
	CHECK_CLOSE(buffer->readAt(j+0.5f), j+0.5f, DEFAULT_TOLERANCE);
      LinearFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
    }
    {
      TEST("4-point delays shorter than a sample");
      // a ramp through the delay: every output must lie on it, the 4-point
      // methods clip readDelay to 1 instead of reading the unwritten slot
      checkShortDelay<LINEAR_INTERPOLATION>(0);
      checkShortDelay<CUBIC_3P_INTERPOLATION>(0);
      checkShortDelay<CUBIC_4P_INTERPOLATION>(1);
      checkShortDelay<CUBIC_4P_SMOOTH_INTERPOLATION>(1);
      checkShortDelay<HERMITE_INTERPOLATION>(1);
    }
    {
      TEST("cubic and Hermite readAt at the wrap");
      checkReadAtWrap<CUBIC_3P_INTERPOLATION>(cubic3p);
      checkReadAtWrap<CUBIC_4P_INTERPOLATION>(cubic4p);
      checkReadAtWrap<CUBIC_4P_SMOOTH_INTERPOLATION>(cubic4pSmooth);
      checkReadAtWrap<HERMITE_INTERPOLATION>(hermite);
    }
    {
      TEST("ramped delay");
      // on a ramp input, output = input - delay at every sample
      LinearFloatBuffer* buffer = LinearFloatBuffer::create(128);
      FloatArray input = FloatArray::create(32);
      FloatArray output = FloatArray::create(32);
      float v = 0;
      for(int k=0; k<4; ++k){
	for(size_t i=0; i<input.getSize(); ++i)
	  input[i] = v++;
	buffer->delay(input, output, input.getSize(), 10, 10);
      }
      for(size_t i=0; i<input.getSize(); ++i)
	input[i] = v++;
      buffer->delay(input, output, input.getSize(), 10, 20);
      CHECK_CLOSE(output[0], input[0] - 10, 1e-3);
      CHECK_CLOSE(output[31], input[31] - (10 + 31*10/32.0f), 1e-3); // 19.6875
      for(size_t i=0; i<input.getSize(); ++i)
	CHECK_CLOSE(output[i], input[i] - (10 + i*10/32.0f), 1e-3);
      for(size_t i=0; i<input.getSize(); ++i)
	input[i] = v++;
      buffer->delay(input, output, input.getSize(), 20, 20);
      CHECK_CLOSE(output[0], input[0] - 20, 1e-3);
      LinearFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
      FloatArray::destroy(output);
    }
    {
      TEST("fractional rate read");
      LinearFloatBuffer* buffer = LinearFloatBuffer::create(5);
      FloatArray input = FloatArray::create(5);
      FloatArray output = FloatArray::create(10);
      input.ramp(0, 5);
      buffer->write(input, input.getSize());
      buffer->read(output, output.getSize(), 0.0f, 0.5f); // read at half rate from first position
      for(size_t j=0; j<9; ++j) // not checking last value in loop
	CHECK_CLOSE(output[j], j*0.5f, DEFAULT_TOLERANCE);
      CHECK_CLOSE(output[9], 2.0f, DEFAULT_TOLERANCE); // interpolated between 4 and 0 (wrapping)
      CHECK_EQUAL((int)buffer->getWriteCapacity(), 5);
      CHECK_EQUAL((int)buffer->getReadCapacity(), 0);
      CHECK(buffer->isEmpty());
      CHECK(!buffer->isFull());
      LinearFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
      FloatArray::destroy(output);
    }
  }
};

