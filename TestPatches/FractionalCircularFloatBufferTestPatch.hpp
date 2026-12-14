#include "TestPatch.hpp"
#include "FractionalCircularBuffer.h"
#include <limits.h>

class FractionalCircularFloatBufferTestPatch : public TestPatch {
public:
  FractionalCircularFloatBufferTestPatch(){
    {
      TEST("Default ctor");
      FractionalCircularFloatBuffer empty;
      CHECK_EQUAL(empty.getSize(), 0);
      CHECK(empty.isEmpty());
      CHECK(empty.getReadHead() == NULL);
      CHECK(empty.getWriteHead() == NULL);
    }
    {
      TEST("ctor");
      const size_t size = 13;
      float data[size];
      float delta[size];
      FractionalCircularFloatBuffer* buffer = new FractionalCircularFloatBuffer(data, delta, size);
      CHECK_EQUAL(size, buffer->getSize());
      CHECK(data == buffer->getData());
      CHECK(delta == buffer->getDelta());
      delete buffer;
    }
    {
      TEST("create");
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(27);
      CHECK_EQUAL((int)buffer->getSize(), 27);
      REQUIRE(buffer->getReadHead() != NULL);
      for(size_t i=0; i<27; ++i)
	CHECK_EQUAL(buffer->readAt(i), 0);
      FractionalCircularFloatBuffer::destroy(buffer);
    }
    {
      TEST("write/read");
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(10);
      FloatArray input = FloatArray::create(5);
      input.ramp(0, 5);
      buffer->write(input, input.getSize());
      for(size_t j=0; j<5; ++j)
	CHECK_CLOSE(buffer->read(), j, DEFAULT_TOLERANCE);
      FractionalCircularFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
    }
    {
      TEST("readAt");
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(7);
      FloatArray input = FloatArray::create(6);
      input.ramp(0, 6);
      buffer->write(input, input.getSize());
      for(size_t j=0; j<5; ++j)
	CHECK_CLOSE(buffer->readAt(j+0.25), j+0.25, DEFAULT_TOLERANCE);
      FractionalCircularFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
    }
    {
      TEST("fractional delay");
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(20);
      FloatArray input = FloatArray::create(20);
      FloatArray delay = FloatArray::create(20);
      input.ramp(0, 20);
      buffer->delay(input, delay, input.getSize(), 0.5); // delay by half a sample
      for(int i=1; i<input.getSize(); ++i){
	CHECK_CLOSE(delay[i], (input[i-1] + input[i])/2, DEFAULT_TOLERANCE);
      }
      FractionalCircularFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
      FloatArray::destroy(delay);
    }
    {
      TEST("read at fractional positions");
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(16);
      for(size_t i=0; i<24; ++i) // wrap, so the delta at 0 is from a written sample
	buffer->write(i*i*0.1f);
      for(float pos : {0.0f, 0.25f, 3.5f, 10.25f, 14.75f, 15.5f}){
	buffer->setReadIndex(pos);
	CHECK_CLOSE(buffer->read(), buffer->readAt(pos), DEFAULT_TOLERANCE);
	CHECK_CLOSE(buffer->getReadIndex(), fmodf(pos+1, 16), DEFAULT_TOLERANCE);
      }
      FractionalCircularFloatBuffer::destroy(buffer);
    }
    {
      TEST("block read across the wrap");
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(16);
      for(size_t i=0; i<24; ++i) // wrap, so the delta at 0 is from a written sample
	buffer->write(i*i*0.1f);
      float output[9];
      for(float pos : {12.25f, 15.0f, 15.5f}){
	for(size_t i=0; i<9; ++i)
	  output[i] = -1000;
	buffer->setReadIndex(pos);
	buffer->read(output, 8);
	for(size_t i=0; i<8; ++i)
	  CHECK_CLOSE(output[i], buffer->readAt(pos+i), DEFAULT_TOLERANCE);
	CHECK_EQUAL(output[8], -1000);
	CHECK_CLOSE(buffer->getReadIndex(), fmodf(pos+8, 16), DEFAULT_TOLERANCE);
      }
      FractionalCircularFloatBuffer::destroy(buffer);
    }
    {
      TEST("ramped delay");
      // on a ramp input, output = input - delay at every sample
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(128);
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
      FractionalCircularFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
      FloatArray::destroy(output);
    }
    {
      TEST("zero delay returns the input");
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(16);
      FloatArray input = FloatArray::create(8);
      FloatArray output = FloatArray::create(8);
      float v = 1;
      for(int k=0; k<5; ++k){ // wraps, and the slot after the newest sample holds an older lap
	for(size_t i=0; i<input.getSize(); ++i)
	  input[i] = v++ * 0.37f;
	buffer->delay(input, output, input.getSize(), 0);
	for(size_t i=0; i<input.getSize(); ++i)
	  CHECK_CLOSE(output[i], input[i], DEFAULT_TOLERANCE);
      }
      FractionalCircularFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
      FloatArray::destroy(output);
    }
    {
      TEST("readAt the newest sample");
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(16);
      for(size_t i=0; i<40; ++i){
	buffer->write(i*i*0.1f + 1);
	size_t newest = (buffer->getWriteIndex()+15) % 16;
	CHECK_CLOSE(buffer->readAt(newest), i*i*0.1f + 1, DEFAULT_TOLERANCE);
      }
      FractionalCircularFloatBuffer::destroy(buffer);
    }
    {
      TEST("readAt whole and fractional positions");
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(16);
      for(size_t i=0; i<24; ++i)
	buffer->write(i*i*0.1f);
      float* data = buffer->getData();
      for(size_t j=0; j<16; ++j){
	CHECK_CLOSE(buffer->readAt(j), data[j], DEFAULT_TOLERANCE);
	if(j == 7) // newest sample: the next slot holds the oldest, its delta is from the previous lap
	  continue;
	float expected = data[j] + 0.25f*(data[(j+1)%16] - data[j]);
	CHECK_CLOSE(buffer->readAt(j+0.25f), expected, 1e-4);
	CHECK_CLOSE(buffer->readAt(j+16.25f), expected, 1e-4); // past the end wraps
      }
      FractionalCircularFloatBuffer::destroy(buffer);
    }
    {
      TEST("fractional readAt");
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(7);
      FloatArray input = FloatArray::create(7);
      input.ramp(0, 7);
      buffer->write(input, input.getSize());
      for(size_t j=0; j<5; ++j)
	CHECK_CLOSE(buffer->readAt(j+0.5f), j+0.5f, DEFAULT_TOLERANCE);
      FractionalCircularFloatBuffer::destroy(buffer);
      FloatArray::destroy(input);
    }
  }
};

