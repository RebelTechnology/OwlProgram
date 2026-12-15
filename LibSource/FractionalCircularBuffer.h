#ifndef _FractionalCircularBuffer_hpp_
#define _FractionalCircularBuffer_hpp_

#include <stdint.h>
#include <stddef.h>
#include "basicmaths.h"

/**
 * Circular buffer that keeps a delta table of differences for faster fractional delay lines.
 * Note that this class requires twice as much buffer space as CircularBuffer.
 */
template<typename T = float>
class FractionalCircularBuffer {
private:
  T* data;
  T* delta;
  const size_t size;
  size_t writepos = 0;
  float readpos = 0;

protected:
  /**
   * Update an entry in the internal data and delta tables
   */
  inline T update(T previous, T current, size_t i){
    delta[i] = previous - current;
    data[i] = current;
    return current;
  }

  /**
   * Convert an interpolated value to T: integer types round to nearest, halves
   * away from zero, rather than truncate towards zero. The remainder is taken
   * after truncating because value + 0.5f can round up in float (0.49999997f)
   */
  static inline T fromFloat(float value){
    T whole = (T)value;
    float rem = value - (float)whole;
    if(rem >= 0.5f)
      return whole + 1;
    if(rem <= -0.5f)
      return whole - 1;
    return whole;
  }
public:
  FractionalCircularBuffer(): data(NULL), delta(NULL), size(0){}
  FractionalCircularBuffer(T* data, T* delta, size_t size) : data(data), delta(delta), size(size){}

  size_t getSize() const {
    return size;
  }

  T* getData() {
    return data;
  }

  T* getDelta() {
    return delta;
  }
  
  bool isEmpty() const {
    return abs(writepos-readpos) < 1;
  }

  void write(T value){
    size_t pos = (writepos-1+size) % size;
    update(data[pos], value, writepos);
    if(++writepos >= size)
      writepos = 0;
  }

  void write(T* src, size_t len){
    T previous = data[(writepos-1+size) % size];
    size_t rem = size-writepos;
    if(len > rem){
      for(size_t i=writepos; i<size; ++i)
	previous = update(previous, *src++, i);
      writepos = len-rem;
      for(size_t i=0; i<writepos; ++i)
	previous = update(previous, *src++, i);
    }else{
      size_t i = writepos;
      writepos += len;
      for(; i<writepos; ++i)
	previous = update(previous, *src++, i);
    }
  }
    
  void writeAt(size_t index, T value){
    size_t pos = (index-1+size) % size;
    update(data[pos], value, index);
  }

  /**
   * Read at the read index, interpolating towards the next sample like readAt(),
   * but exact at whole indices even when the next sample is not written yet
   */
  T read(){
    size_t idx = (size_t)readpos;
    float fraction = readpos-idx;
    T value = fromFloat(data[idx] - fraction*delta[(idx+1) % size]);
    readpos += 1;
    if(readpos >= size)
      readpos -= size;
    return value;
  }

  /**
   * Read @param len samples, at most the buffer size, from the read index
   */
  void read(T* dst, size_t len){
    size_t idx = (size_t)readpos;
    float fraction = readpos-idx;
    readpos += len;
    if(readpos >= size)
      readpos -= size;
    // data and delta are read one slot apart, so they wrap at different samples:
    // runs up to the last slot, which pairs with delta[0]
    while(len){
      size_t run = size-1-idx;
      if(run > len)
	run = len;
      len -= run;
      T* pdata = data+idx;
      T* pdelta = delta+idx+1;
      while(run--)
	*dst++ = fromFloat(*pdata++ - fraction*(*pdelta++));
      if(len){
	*dst++ = fromFloat(data[size-1] - fraction*delta[0]);
	len--;
	idx = 0;
      }
    }
  }

  /**
   * Read at @param index, interpolating towards the next sample; exact at whole
   * indices even when the next sample is not written yet
   */
  T readAt(float index){
    size_t idx = (size_t)index;
    float fraction = index-idx;
    if(idx >= size) // a ramped delay reads up to a block past the end
      idx -= size;
    size_t next = idx+1;
    if(next == size)
      next = 0;
    return fromFloat(data[idx] - fraction*delta[next]);
  }

  size_t getWriteIndex(){
    return writepos;
  }

  void setWriteIndex(size_t pos){
    writepos = pos % size;
  }

  T* getWriteHead(){
    return data+writepos;
  }

  void moveWriteHead(int samples){
    writepos += samples;
    if(writepos >= size)
      writepos -= size;
  }

  float getReadIndex(){
    return readpos;
  }

  void setReadIndex(float pos){
    readpos = fmodf(pos+size, size);
  }

  T* getReadHead(){
    return data+(size_t)readpos;
  }

  void moveReadHead(float samples){
    setReadIndex(readpos+samples);
  }

  /**
   * Set the read index @param samples behind the write index.
   */
  void setDelay(float samples){
    setReadIndex(writepos-samples);
  }
  
  /**
   * Get the read index expressed as delay behind the write index.
   */
  float getDelay(){
    return fmodf(writepos-readpos+size, size);
  }

  /**
   * Write to buffer and read with a delay
   */
  void delay(T* in, T* out, size_t len, float delay){
    setDelay(delay);
    write(in, len);
    read(out, len);
  }
  
  /**
   * Write to buffer and read with a delay that ramps up or down
   * from **beginDelay** to **endDelay**.
   * endDelay is reached at the sample after the last one read, so that
   * the next block can start from it without a jump.
   */
  void delay(T* in, T* out, size_t len, float beginDelay, float endDelay){
    setDelay(beginDelay);
    float pos = readpos;
    float incr = (len-endDelay+beginDelay)/len;
    T previous = data[(writepos-1+size) % size];
    size_t rem = size-writepos;
    if(len > rem){
      for(size_t i=writepos; i<size; ++i){
	previous = update(previous, *in++, i);
	*out++ = readAt(pos);
	pos += incr;
      }
      writepos = len-rem;
      for(size_t i=0; i<writepos; ++i){
	previous = update(previous, *in++, i);
	*out++ = readAt(pos);
	pos += incr;
      }
    }else{
      size_t i = writepos;
      writepos += len;
      for(; i<writepos; ++i){
	previous = update(previous, *in++, i);
	*out++ = readAt(pos);
	pos += incr;
      }
    }
    setDelay(endDelay);
  }

  size_t getReadCapacity(){
    return (writepos + size - (size_t)readpos) % size;
  }

  size_t getWriteCapacity(){
    return size - getReadCapacity();
  }

  size_t getContiguousWriteCapacity(){
    if(writepos < (size_t)readpos)
      return (size_t)readpos - writepos;
    else
      return size - writepos;
  }

  size_t getContiguousReadCapacity(){
    if(writepos < (size_t)readpos)
      return size - (size_t)readpos;
    else
      return writepos - (size_t)readpos;
  }

  void setAll(const T value){
    for(size_t i=0; i<size; ++i){
      data[i] = value;
      delta[i] = value;
    }
  }

  void reset(){
    readpos = writepos = 0;
  }

  void clear(){
    setAll(0);
  }

  static FractionalCircularBuffer<T>* create(size_t len){
    FractionalCircularBuffer<T>* obj = new FractionalCircularBuffer<T>(new T[len], new T[len], len);
    obj->clear();
    return obj;
  }

  static void destroy(FractionalCircularBuffer<T>* obj){
    delete[] obj->data;
    delete[] obj->delta;
    delete obj;
  }
};

template<>
inline float FractionalCircularBuffer<float>::fromFloat(float value){
  return value;
}

typedef FractionalCircularBuffer<float> FractionalCircularFloatBuffer;
typedef FractionalCircularBuffer<int16_t> FractionalCircularShortBuffer;
typedef FractionalCircularBuffer<int32_t> FractionalCircularIntBuffer;

#endif /* _FractionalCircularBuffer_hpp_ */
