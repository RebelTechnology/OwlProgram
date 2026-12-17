#include "AntialiasedWavetableOscillator.h"

size_t AntialiasedWavetable::nextPowerOfTwo(size_t n){
  size_t p = 1;
  while(p < n)
    p <<= 1;
  return p;
}

void AntialiasedWavetable::deallocate(){
  delete[] tables;
  tables = NULL;
  capacity = fftLength = levels = 0;
  generation++;
}

void AntialiasedWavetable::allocateScratch(){
  work = new float[2 * fftLength];
  twiddle = new float[fftLength];
  spectrum = new float[capacity];
  for(size_t k = 0; k < fftLength / 2; ++k){
    float a = -2 * float(M_PI) * k / fftLength;
    twiddle[2 * k] = cosf(a);
    twiddle[2 * k + 1] = sinf(a);
  }
}

void AntialiasedWavetable::deallocateScratch(){
  delete[] work;
  delete[] twiddle;
  delete[] spectrum;
  work = twiddle = spectrum = NULL;
}

void AntialiasedWavetable::allocate(size_t size){
  deallocate();
  capacity = nextPowerOfTwo(size < 4 ? 4 : size);
  size_t k0 = capacity / 2;
  twoK0 = 2 * k0;
  size_t top = nextPowerOfTwo(maxTable < capacity ? capacity : maxTable);
  fftLength = OVERSAMPLE * k0;
  if(fftLength < MIN_LENGTH)
    fftLength = MIN_LENGTH;
  if(fftLength > top)
    fftLength = top;
  size_t total = 0;
  for(levels = 0; levels < MAX_LEVELS && (k0 >> levels); ++levels){
    size_t j = levels;
    harmonics[j] = k0 >> j;
    size_t len = OVERSAMPLE * harmonics[j];
    if(len < MIN_LENGTH)
      len = MIN_LENGTH;
    if(len > fftLength) // maxTable below MIN_LENGTH
      len = fftLength;
    length[j] = len;
    scale[j] = len;
    offset[j] = total;
    total += length[j] + 1;
  }
  tables = new float[total];
}

void AntialiasedWavetable::fft(float* x, size_t n){
  for(size_t i = 1, j = 0; i < n; ++i){
    size_t bit = n >> 1;
    for(; j & bit; bit >>= 1)
      j ^= bit;
    j ^= bit;
    if(i < j){
      float t = x[2 * i]; x[2 * i] = x[2 * j]; x[2 * j] = t;
      t = x[2 * i + 1]; x[2 * i + 1] = x[2 * j + 1]; x[2 * j + 1] = t;
    }
  }
  for(size_t len = 2; len <= n; len <<= 1){
    size_t half = len >> 1, step = fftLength / len;
    for(size_t i = 0; i < n; i += len){
      for(size_t k = 0; k < half; ++k){
        float wr = twiddle[2 * k * step], wi = twiddle[2 * k * step + 1];
        float* a = x + 2 * (i + k);
        float* b = x + 2 * (i + k + half);
        float tr = b[0] * wr - b[1] * wi;
        float ti = b[0] * wi + b[1] * wr;
        b[0] = a[0] - tr;
        b[1] = a[1] - ti;
        a[0] += tr;
        a[1] += ti;
      }
    }
  }
}

size_t AntialiasedWavetable::analyse(const float* x, size_t n){
  size_t top = (n - 1) / 2;
  float scale = 1.0f / n;
  if((n & (n - 1)) == 0 && n <= fftLength){
    for(size_t i = 0; i < n; ++i){
      work[2 * i] = x[i];
      work[2 * i + 1] = 0;
    }
    fft(work, n);
    for(size_t k = 1; k <= top; ++k){
      spectrum[2 * k] = work[2 * k] * scale;
      spectrum[2 * k + 1] = work[2 * k + 1] * scale;
    }
  }else{
    // direct DFT, the rotation recomputed exactly every 64 samples
    for(size_t k = 1; k <= top; ++k){
      float w = -2 * float(M_PI) * k / n;
      float wr = cosf(w), wi = sinf(w);
      float zr = 1, zi = 0, sr = 0, si = 0;
      for(size_t i = 0; i < n; ++i){
        if((i & 63) == 0){
          float a = -2 * float(M_PI) * ((k * i) % n) / n;
          zr = cosf(a);
          zi = sinf(a);
        }
        sr += x[i] * zr;
        si += x[i] * zi;
        float t = zr * wr - zi * wi;
        zi = zr * wi + zi * wr;
        zr = t;
      }
      spectrum[2 * k] = sr * scale;
      spectrum[2 * k + 1] = si * scale;
    }
  }
  return top;
}

void AntialiasedWavetable::build(size_t top){
  for(size_t j = 0; j < levels; ++j){
    size_t len = length[j];
    size_t kmax = harmonics[j] < top ? harmonics[j] : top;
    for(size_t i = 0; i < 2 * len; ++i)
      work[i] = 0;
    // table[i] = 2 Re sum_k Y_k e^{+2 pi i k i / L}: Y_k goes in bin L - k
    for(size_t k = 1; k <= kmax; ++k){
      float s = float(M_PI) * k / len;
      float g = s / sinf(s);
      g *= 2 * g;
      work[2 * (len - k)] = spectrum[2 * k] * g;
      work[2 * (len - k) + 1] = spectrum[2 * k + 1] * g;
    }
    fft(work, len);
    float* t = tables + offset[j];
    for(size_t i = 0; i < len; ++i)
      t[i] = work[2 * i];
    t[len] = t[0];
  }
  generation++;
}

bool AntialiasedWavetable::setWavetable(FloatArray wavetable){
  size_t n = wavetable.getSize();
  if(n < 2 || wavetable.getData() == NULL){
    deallocate();
    wave = FloatArray();
    return false;
  }
  if(nextPowerOfTwo(n < 4 ? 4 : n) != capacity)
    allocate(n);
  wave = wavetable;
  allocateScratch();
  build(analyse(wavetable.getData(), n));
  deallocateScratch();
  return true;
}

AntialiasedWavetableOscillator::~AntialiasedWavetableOscillator(){
  delete own;
}

void AntialiasedWavetableOscillator::silence(float* out, size_t n, float inc){
  for(size_t i = 0; i < n; ++i){
    out[i] = 0;
    advance(inc);
  }
}

bool AntialiasedWavetableOscillator::setWavetable(FloatArray wavetable){
  if(own == NULL)
    own = new AntialiasedWavetable(maxTable);
  tables = own;
  mipIncrement = -1;
  return own->setWavetable(wavetable);
}

void AntialiasedWavetableOscillator::setTables(const AntialiasedWavetable* shared){
  if(own != shared){
    delete own;
    own = NULL;
  }
  tables = shared;
  mipIncrement = -1;
}

void AntialiasedWavetableOscillator::generate(FloatArray output){
  float* out = output.getData();
  size_t n = output.getSize();
  float inc = incr;
  if(tables == NULL)
    return silence(out, n, inc);
  float m = fabsf(inc);
  checkGeneration();
  if(m != mipIncrement){
    choose(tables, mip, m);
    mipIncrement = m;
  }
  if(mip.a == NULL) // silent: no levels, or |inc| at fs/2 or more
    return silence(out, n, inc);
  // a is set only while |inc| < 1/2, so step() keeps the phase in [0, 1)
  const float* ta = mip.a;
  const float* tb = mip.b;
  float sa = mip.scaleA, sb = mip.scaleB, f = mip.fade;
  float p = phase;
  if(f == 0){
    for(size_t i = 0; i < n; ++i){
      out[i] = lookup(ta, sa, p);
      p = step(p, inc);
    }
  }else if(tb){
    for(size_t i = 0; i < n; ++i){
      float y = lookup(ta, sa, p);
      y += f * (lookup(tb, sb, p) - y);
      out[i] = y;
      p = step(p, inc);
    }
  }else{
    for(size_t i = 0; i < n; ++i){
      float y = lookup(ta, sa, p);
      out[i] = y - f * y;
      p = step(p, inc);
    }
  }
  phase = p;
}

void AntialiasedWavetableOscillator::generate(FloatArray output, FloatArray fm){
  float* out = output.getData();
  const float* mod = fm.getData();
  size_t n = output.getSize();
  if(tables == NULL){
    for(size_t i = 0; i < n; ++i){
      out[i] = 0;
      advance(incr + mod[i]);
    }
    return;
  }
  checkGeneration();
  Mip c = mip;
  float last = mipIncrement;
  float base = incr;
  float p = phase;
  for(size_t i = 0; i < n; ++i){
    float inc = base + mod[i];
    float m = fabsf(inc);
    if(m != last){
      choose(tables, c, m);
      last = m;
    }
    if(c.a){
      out[i] = read(c, p);
      p = step(p, inc);
    }else{
      out[i] = 0;
      p = wrap(p + inc);
    }
  }
  mip = c;
  mipIncrement = last;
  phase = p;
}
