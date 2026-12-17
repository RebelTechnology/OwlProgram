#ifndef _FractionalCircularBuffer_hpp_
#define _FractionalCircularBuffer_hpp_

#include <stdint.h>
#include <stddef.h>
#include "basicmaths.h"

/**
 * Type of the delta table of a FractionalCircularBuffer<T>: the difference of
 * two samples spans twice the sample range, so int16_t deltas are int32_t.
 * int32_t deltas are float: reads interpolate in float anyway, and a 64-bit
 * delta would need a library call per sample to convert on a Cortex-M
 */
template<typename T>
struct FractionalCircularBufferDelta {
  typedef T type;
};
template<>
struct FractionalCircularBufferDelta<int16_t> {
  typedef int32_t type;
};
template<>
struct FractionalCircularBufferDelta<int32_t> {
  typedef float type;
};

/**
 * Circular buffer that keeps a delta table of differences for faster fractional delay lines.
 * Note that this class requires twice as much buffer space as CircularBuffer,
 * and three times as much for int16_t.
 */
template<typename T = float>
class FractionalCircularBuffer {
public:
  typedef typename FractionalCircularBufferDelta<T>::type DeltaType;
private:
  T* data;
  DeltaType* delta;
  const size_t size;
  size_t writepos = 0;
  float readpos = 0;

protected:
  /**
   * Update an entry in the internal data and delta tables
   */
  inline T update(T previous, T current, size_t i){
    delta[i] = (DeltaType)previous - (DeltaType)current;
    data[i] = current;
    return current;
  }

  /**
   * readAt() for @param index in [0, 2*len), @param len being the size
   */
  inline T readAtUnsigned(float index, const size_t len) const {
    size_t idx = (size_t)index;
    float fraction = index-idx;
    if(idx >= len)
      idx -= len;
    size_t next = idx+1;
    if(next == len)
      next = 0;
    return fromFloat(data[idx] - fraction*delta[next]);
  }

  /**
   * Convert an interpolated value to T
   */
  static inline T fromFloat(float value){
    return roundToNearest(value);
  }

  /**
   * Round to nearest, halves away from zero, rather than truncate towards zero.
   * The remainder is taken after truncating because value + 0.5f can round up
   * in float (0.49999997f)
   */
  static inline T roundToNearest(float value){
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
  FractionalCircularBuffer(T* data, DeltaType* delta, size_t size) : data(data), delta(delta), size(size){}

  size_t getSize() const {
    return size;
  }

  T* getData() {
    return data;
  }

  DeltaType* getDelta() {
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
      DeltaType* pdelta = delta+idx+1;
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
   * indices even when the next sample is not written yet.
   * @param index is wrapped once, so it may lie anywhere in [-size, 2*size):
   * a ramped delay that changes by more than a block per block reads before 0
   * or past the end
   */
  T readAt(float index){
    if(index < 0)
      index += size;
    return readAtUnsigned(index, size);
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
    // A falling read index can only cross 0 when the delay grows by more than
    // a block, so move such a ramp up a lap here rather than test every read.
    // Ending within a sample of 0 counts, for the rounding of pos += incr.
    if(incr < 0 && pos + len*incr < 1)
      pos += size;
    // locals, as int32_t delta stores could alias the members in the loops
    const size_t n = size;
    size_t w = writepos;
    T previous = data[(w-1+n) % n];
    size_t rem = n-w;
    if(len > rem){
      for(size_t i=w; i<n; ++i){
	previous = update(previous, *in++, i);
	*out++ = readAtUnsigned(pos, n);
	pos += incr;
      }
      w = len-rem;
      for(size_t i=0; i<w; ++i){
	previous = update(previous, *in++, i);
	*out++ = readAtUnsigned(pos, n);
	pos += incr;
      }
    }else{
      for(size_t i=w; i<w+len; ++i){
	previous = update(previous, *in++, i);
	*out++ = readAtUnsigned(pos, n);
	pos += incr;
      }
      w += len;
    }
    writepos = w;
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
      delta[i] = 0;
    }
  }

  void reset(){
    readpos = writepos = 0;
  }

  void clear(){
    setAll(0);
  }

  static FractionalCircularBuffer<T>* create(size_t len){
    FractionalCircularBuffer<T>* obj = new FractionalCircularBuffer<T>(new T[len], new DeltaType[len], len);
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

/**
 * Saturate: INT32_MAX is 2^31 in float, and an interpolation between full-scale
 * samples can round past either end, out of range for the cast
 */
template<>
inline int32_t FractionalCircularBuffer<int32_t>::fromFloat(float value){
  if(value >= 2147483648.0f)
    return INT32_MAX;
  if(value <= -2147483648.0f)
    return INT32_MIN;
  return roundToNearest(value);
}

/**
 * Saturate: the slot after the newest sample holds the oldest one, whose delta
 * is against the previous lap, so a read between them can leave the range
 */
template<>
inline int16_t FractionalCircularBuffer<int16_t>::fromFloat(float value){
  // rounded in int32_t, which holds any interpolation of int16_t samples, then
  // clamped in an integer register (one ssat on a Cortex-M) instead of by two
  // float compares, each a branch on the FPSCR flags
  int32_t whole = (int32_t)value;
  float rem = value - (float)whole;
  if(rem >= 0.5f)
    whole++;
  else if(rem <= -0.5f)
    whole--;
#ifdef ARM_CORTEX
  return __SSAT(whole, 16);
#else
  if(whole > INT16_MAX)
    return INT16_MAX;
  if(whole < INT16_MIN)
    return INT16_MIN;
  return whole;
#endif
}

typedef FractionalCircularBuffer<float> FractionalCircularFloatBuffer;
typedef FractionalCircularBuffer<int16_t> FractionalCircularShortBuffer;
typedef FractionalCircularBuffer<int32_t> FractionalCircularIntBuffer;

#endif /* _FractionalCircularBuffer_hpp_ */
