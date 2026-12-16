#include "TestPatch.hpp"
#include "FastFourierTransform.h"
#include <new>
#include <string.h>

/*
 * Unit test for FastFourierTransform:
 * - default-constructed: getSize() is 0, and it can be destroyed without
 *   init(), also from storage filled with garbage beforehand;
 * - at every supported size, 32 to 4096: getSize() after init(), a cosine
 *   at bin N/8 comes out as N/2 in that bin's real part, and noise comes
 *   back from fft() then ifft() within -120 dB of its RMS (measured -136
 *   to -139 dB on host, KissFFT).
 */
class FastFourierTransformTestPatch : public TestPatch {
public:
  static void noise(FloatArray x){
    uint32_t state = 1;
    for(size_t n = 0; n < x.getSize(); ++n){
      state = state * 1664525u + 1013904223u;
      x[n] = (float)(int32_t)state * (1.0f / 2147483648.0f);
    }
  }

  void roundTrip(FastFourierTransform* fft, size_t size){
    FloatArray x = FloatArray::create(size);
    FloatArray in = FloatArray::create(size);
    FloatArray y = FloatArray::create(size);
    // the host transform is complex: N bins, where the device's packs N/2
    ComplexFloatArray spectrum = ComplexFloatArray::create(size);

    size_t bin = size / 8;
    for(size_t n = 0; n < size; ++n)
      in[n] = cosf(2 * M_PI * (float)(bin * n % size) / size);
    fft->fft(in, spectrum);
    CHECK_CLOSE(spectrum[bin].re, size / 2.0f, size * 1e-5f);
    CHECK_CLOSE(spectrum[bin].im, 0.0f, size * 1e-5f);
    CHECK_CLOSE(spectrum[bin + 1].getMagnitude(), 0.0f, size * 1e-5f);

    noise(x);
    in.copyFrom(x);
    fft->fft(in, spectrum);
    fft->ifft(spectrum, y);
    double err = 0, sig = 0;
    for(size_t n = 0; n < size; ++n){
      err += (double)(y[n] - x[n]) * (y[n] - x[n]);
      sig += (double)x[n] * x[n];
    }
    float db = err > 0 ? 10 * log10(err / sig) : -INFINITY;
    debugMessage("FFT size / round trip dB", (float)size, db);
    CHECK(db < -120);

    FloatArray::destroy(x);
    FloatArray::destroy(in);
    FloatArray::destroy(y);
    ComplexFloatArray::destroy(spectrum);
  }

  FastFourierTransformTestPatch(){
    {
      TEST("DefaultConstructed");
      FastFourierTransform* fft = new FastFourierTransform();
      CHECK_EQUAL(fft->getSize(), 0);
      FastFourierTransform::destroy(fft);

      // members left uninitialised would hold the garbage, and be freed
      alignas(FastFourierTransform) unsigned char storage[sizeof(FastFourierTransform)];
      memset(storage, 0xa5, sizeof(storage));
      FastFourierTransform* placed = new (storage) FastFourierTransform();
      CHECK_EQUAL(placed->getSize(), 0);
      placed->~FastFourierTransform();
    }
    {
      TEST("RoundTrip");
      for(size_t size = 32; size <= 4096; size *= 2){
        FastFourierTransform* fft = FastFourierTransform::create(size);
        CHECK_EQUAL(fft->getSize(), size);
        roundTrip(fft, size);
        FastFourierTransform::destroy(fft);

        FastFourierTransform initialised;
        initialised.init(size);
        CHECK_EQUAL(initialised.getSize(), size);
        roundTrip(&initialised, size);
      }
    }
  }
};
