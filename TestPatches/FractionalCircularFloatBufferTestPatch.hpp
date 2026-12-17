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
      TEST("ramped delay changing by more than a block");
      // the read position runs back past index 0, then forward past the end
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(64);
      float input[8], output[8];
      float v = 0;
      for(int k=0; k<8; ++k){
	for(size_t i=0; i<8; ++i)
	  input[i] = ++v;
	buffer->delay(input, output, 8, 2, 2);
      }
      for(size_t i=0; i<4; ++i)
	input[i] = ++v;
      buffer->write(input, 4);
      for(size_t i=0; i<8; ++i)
	input[i] = ++v;
      buffer->delay(input, output, 8, 2, 26); // read position from 2 down to -12
      for(size_t i=0; i<8; ++i)
	CHECK_EQUAL(output[i], input[i] - (2 + 3*i));
      for(size_t i=0; i<8; ++i)
	input[i] = ++v;
      buffer->delay(input, output, 8, 26, 2); // from 50 up to 70
      for(size_t i=0; i<8; ++i)
	CHECK_EQUAL(output[i], input[i] - (26 - 3*i));
      CHECK_EQUAL(buffer->readAt(-0.5f), buffer->readAt(63.5f));
      CHECK_EQUAL(buffer->readAt(-64.0f), buffer->readAt(0.0f));
      FractionalCircularFloatBuffer::destroy(buffer);
    }
    {
      TEST("ramped delay ending within a sample of index 0");
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(64);
      float input[8], output[8];
      float v = 0;
      for(int k=0; k<8; ++k){
	for(size_t i=0; i<8; ++i)
	  input[i] = ++v;
	buffer->delay(input, output, 8, 2, 2);
      }
      for(size_t i=0; i<4; ++i)
	input[i] = ++v;
      buffer->write(input, 4);
      for(size_t i=0; i<8; ++i)
	input[i] = ++v;
      buffer->delay(input, output, 8, 2, 11.5f); // read position from 2 down to 0.5
      for(size_t i=0; i<8; ++i)
	CHECK_CLOSE(output[i], input[i] - (2 + 1.1875f*i), 1e-3);
      for(size_t i=0; i<8; ++i)
	input[i] = ++v;
      buffer->delay(input, output, 8, 11.5f, 12.0f); // from 0.5 down to 0
      for(size_t i=0; i<8; ++i)
	CHECK_CLOSE(output[i], input[i] - (11.5f + 0.0625f*i), 1e-3);
      FractionalCircularFloatBuffer::destroy(buffer);
    }
    {
      TEST("int16_t ramped delay changing by more than a block");
      FractionalCircularShortBuffer* buffer = FractionalCircularShortBuffer::create(64);
      int16_t input[8], output[8];
      int16_t v = 0;
      for(int k=0; k<8; ++k){
	for(size_t i=0; i<8; ++i)
	  input[i] = ++v;
	buffer->delay(input, output, 8, 2, 2);
      }
      for(size_t i=0; i<4; ++i)
	input[i] = ++v;
      buffer->write(input, 4);
      for(size_t i=0; i<8; ++i)
	input[i] = ++v;
      buffer->delay(input, output, 8, 2, 26); // read position from 2 down to -12
      for(size_t i=0; i<8; ++i)
	CHECK_EQUAL(output[i], input[i] - (2 + 3*(int)i));
      for(size_t i=0; i<8; ++i)
	input[i] = ++v;
      buffer->delay(input, output, 8, 26, 2); // from 50 up to 70
      for(size_t i=0; i<8; ++i)
	CHECK_EQUAL(output[i], input[i] - (26 - 3*(int)i));
      FractionalCircularShortBuffer::destroy(buffer);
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
    {
      TEST("int16_t readAt rounds to nearest");
      FractionalCircularShortBuffer* buffer = FractionalCircularShortBuffer::create(8);
      int16_t input[] = {0, 10, -10, 3};
      buffer->write(input, 4);
      CHECK_EQUAL(buffer->readAt(0.25f), 3); // 2.5
      CHECK_EQUAL(buffer->readAt(0.1f), 1); // 1.0
      CHECK_EQUAL(buffer->readAt(1.25f), 5);
      CHECK_EQUAL(buffer->readAt(1.75f), -5);
      CHECK_EQUAL(buffer->readAt(2.25f), -7); // -6.75
      CHECK_EQUAL(buffer->readAt(2.5f), -4); // -3.5
      CHECK_EQUAL(buffer->readAt(2.9f), 2); // 1.7
      for(size_t j=0; j<4; ++j)
	CHECK_EQUAL(buffer->readAt(j), input[j]);
      FractionalCircularShortBuffer::destroy(buffer);
    }
    {
      TEST("int16_t reads match the float buffer rounded");
      const size_t size = 16;
      FractionalCircularShortBuffer* ibuf = FractionalCircularShortBuffer::create(size);
      FractionalCircularFloatBuffer* fbuf = FractionalCircularFloatBuffer::create(size);
      for(int i=0; i<24; ++i){ // wrap, so the delta at 0 is from a written sample
	int16_t v = (int16_t)((i*i*37) % 2001 - 1000);
	ibuf->write(v);
	fbuf->write(v);
      }
      int16_t output[8];
      for(float pos : {0.25f, 3.5f, 7.3f, 10.75f, 14.6f, 15.5f}){
	int expected = (int)lroundf(fbuf->readAt(pos));
	CHECK_EQUAL(ibuf->readAt(pos), expected);
	ibuf->setReadIndex(pos);
	CHECK_EQUAL(ibuf->read(), expected);
	ibuf->setReadIndex(pos);
	ibuf->read(output, 8); // crosses the wrap from 10.75 on
	for(size_t i=0; i<8; ++i)
	  CHECK_EQUAL(output[i], (int)lroundf(fbuf->readAt(fmodf(pos+i, size))));
      }
      FractionalCircularShortBuffer::destroy(ibuf);
      FractionalCircularFloatBuffer::destroy(fbuf);
    }
    {
      TEST("int16_t interpolates across a full-scale step");
      FractionalCircularShortBuffer* buffer = FractionalCircularShortBuffer::create(8);
      int16_t input[] = {-32768, 32767, -32768, -20000, 20000};
      buffer->write(input, 5);
      CHECK_EQUAL(buffer->readAt(0.25f), -16384); // -16384.25
      CHECK_EQUAL(buffer->readAt(0.5f), -1); // -0.5
      CHECK_EQUAL(buffer->readAt(0.75f), 16383); // 16383.25
      CHECK_EQUAL(buffer->readAt(1.25f), 16383); // 16383.25
      CHECK_EQUAL(buffer->readAt(1.75f), -16384); // -16384.25
      CHECK_EQUAL(buffer->readAt(3.5f), 0);
      CHECK_EQUAL(buffer->readAt(3.75f), 10000);
      buffer->setReadIndex(0.25f);
      CHECK_EQUAL(buffer->read(), -16384);
      int16_t output[4];
      buffer->setReadIndex(0.75f);
      buffer->read(output, 4);
      CHECK_EQUAL(output[0], 16383);
      CHECK_EQUAL(output[1], -16384);
      CHECK_EQUAL(output[2], -23192);
      CHECK_EQUAL(output[3], 10000);
      FractionalCircularShortBuffer::destroy(buffer);
    }
    {
      TEST("int16_t fractional delay across a full-scale step");
      FractionalCircularShortBuffer* buffer = FractionalCircularShortBuffer::create(16);
      int16_t input[8] = {0, 32767, -32768, 32767, -32768, 0, 0, 0};
      int16_t output[8];
      buffer->delay(input, output, 8, 0.5f);
      CHECK_EQUAL(output[1], 16384); // 16383.5
      CHECK_EQUAL(output[2], -1); // -0.5
      CHECK_EQUAL(output[3], -1);
      CHECK_EQUAL(output[4], -1);
      CHECK_EQUAL(output[5], -16384);
      FractionalCircularShortBuffer::destroy(buffer);
    }
    {
      TEST("int16_t read between the newest and oldest samples saturates");
      // the slot after the newest sample holds the oldest one, whose delta is
      // against the previous lap, so the read interpolates past the range
      FractionalCircularShortBuffer* buffer = FractionalCircularShortBuffer::create(4);
      int16_t up[] = {0, -16384, 16383, 0}; // delta -32767 at slot 2
      buffer->write(up, 4);
      int16_t newest[] = {0, 32767};
      buffer->write(newest, 2);
      CHECK_EQUAL(buffer->readAt(1.5f), 32767); // 49150.5
      CHECK_EQUAL(buffer->readAt(1.25f), 32767);
      buffer->setReadIndex(1.5f);
      CHECK_EQUAL(buffer->read(), 32767);
      int16_t output[2];
      buffer->setReadIndex(1.5f);
      buffer->read(output, 2);
      CHECK_EQUAL(output[0], 32767);
      int16_t down[] = {0, 0}; // delta 32767 at slot 2, after 32767 in slot 1
      buffer->write(down, 2);
      int16_t lowest[] = {0, -32768};
      buffer->write(lowest, 2);
      CHECK_EQUAL(buffer->readAt(1.5f), -32768); // -49151.5
      buffer->setReadIndex(1.5f);
      CHECK_EQUAL(buffer->read(), -32768);
      FractionalCircularShortBuffer::destroy(buffer);
    }
    {
      TEST("int32_t interpolates across a full-scale step");
      FractionalCircularIntBuffer* buffer = FractionalCircularIntBuffer::create(8);
      int32_t input[] = {INT32_MIN, INT32_MAX, INT32_MIN};
      buffer->write(input, 3);
      // float holds 24 bits, so the result is within an ulp at 2^31
      CHECK_CLOSE((float)buffer->readAt(0.25f), -1073741824.0f, 256);
      CHECK_CLOSE((float)buffer->readAt(0.75f), 1073741824.0f, 256);
      CHECK_CLOSE((float)buffer->readAt(1.5f), 0.0f, 256);
      CHECK(buffer->readAt(0) == INT32_MIN);
      CHECK(buffer->readAt(1) == INT32_MAX); // saturates, rather than casting 2^31
      FractionalCircularIntBuffer::destroy(buffer);
    }
    {
      TEST("int32_t fractional delay rounds");
      FractionalCircularIntBuffer* buffer = FractionalCircularIntBuffer::create(16);
      int32_t input[8] = {1, 2, 3, 4, 5, 6, 7, 8};
      int32_t output[8];
      buffer->delay(input, output, 8, 0.5f);
      for(size_t i=1; i<8; ++i)
	CHECK_EQUAL(output[i], input[i]); // input[i] - 0.5, halves away from zero
      buffer->delay(input, output, 8, 0.75f);
      for(size_t i=1; i<8; ++i)
	CHECK_EQUAL(output[i], input[i] - 1); // input[i] - 0.75
      FractionalCircularIntBuffer::destroy(buffer);
    }
    {
      TEST("setAll(nonzero) then fractional reads return the value");
      FractionalCircularFloatBuffer* buffer = FractionalCircularFloatBuffer::create(8);
      buffer->setAll(0.5f);
      for(float pos : {0.25f, 2.5f, 7.75f})
	CHECK_EQUAL(buffer->readAt(pos), 0.5f);
      float output[8];
      buffer->setReadIndex(3.5f);
      CHECK_EQUAL(buffer->read(), 0.5f);
      buffer->read(output, 8);
      for(size_t i=0; i<8; ++i)
	CHECK_EQUAL(output[i], 0.5f);
      buffer->setAll(0.25f);
      float input[4] = {0.25f, 0.25f, 0.25f, 0.25f};
      buffer->delay(input, output, 4, 2.5f);
      for(size_t i=0; i<4; ++i)
	CHECK_EQUAL(output[i], 0.25f);
      FractionalCircularFloatBuffer::destroy(buffer);
      FractionalCircularShortBuffer* sbuf = FractionalCircularShortBuffer::create(8);
      sbuf->setAll(-1000);
      CHECK_EQUAL(sbuf->readAt(3.5f), -1000);
      FractionalCircularShortBuffer::destroy(sbuf);
      FractionalCircularIntBuffer* ibuf = FractionalCircularIntBuffer::create(8);
      ibuf->setAll(1000000);
      CHECK(ibuf->readAt(3.5f) == 1000000);
      FractionalCircularIntBuffer::destroy(ibuf);
    }
  }
};

