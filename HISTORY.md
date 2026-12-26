Unreleased
----------

* Pure Data patches compile with pdlang: make PDLANG=<patch>, with the cyclone and ELSE externals (LIBS="... cyclone else")
* The Docker image carries pdlang and the cyclone and ELSE externals, built for every platform: make PDLANG=<patch> owl3
* make TEST=<name> builds for an OWL are Release, so owl-dsp's unit tests fit in patch RAM; host test builds stay Debug
* Fixed IntArray::setAll() and IntArray::shift() failing to link on an OWL
* make OWL_DSP=<dir> builds with another owl-dsp checkout than the Libraries/owl-dsp submodule

v25.0
-----

* DSP library in LibSource moved to new owl-dsp repo, included as a submodule
* Patches are rebuilt when they change (a stale patch.bin after an edit or a PATCHNAME switch)
* Debug libraries are built in Libraries/lib/<platform>-debug/; fixed DaisySP RAND_MAX on the host
* make tests runs every test patch (the host harness ran the first one over and over)
* AntialiasedWavetableOscillator is a band-limited mipmap built by FFT from any wavetable
* Fixed FractionalCircularBuffer ramped reads below index 0, VoiceAllocator signal wrappers writing past their scratch buffer, and destroying a default-constructed FastFourierTransform
* OWL1 patches get 80K of RAM, as the OWL1 firmware gives (was 64K)
* Platforms are make goals: make -j owl2 owl3 web cli
* Fixed PolyBlepOscillator getPhase(), setPhase() and reset(), AdsrEnvelope exponential attack time, VosimOscillator block output, MorphingOscillator, SampleOscillator reverse play and FractionalCircularBuffer integer deltas
* Fixed MPE and polyphonic voice allocation; VoiceAllocator processors output the sum of the voices, without the dry input

v24.2
-----

* Every LibSource header compiles as a first include; added make header-check, run by make check
* Fixed ramped fractional delays (InterpolatingCircularFloatBuffer, FractionalCircularBuffer) moving away from the end delay, a click on every delay change
* Fixed FractionalCircularBuffer read() interpolating towards the past, readAt() and block reads at whole positions and across the end of the buffer, and integer buffers truncating instead of rounding
* Fixed InterpolatingCircularFloatBuffer cubic and Hermite readAt() at index 0 on buffers whose size is not a power of two
* DelayProcessors clear their delay lines in create(); FractionalDelayProcessor::process(float) reads at the fractional delay
* Fixed BiquadFilter::setAllPass() (unstable) and StateVariableFilter::setAllPass() (+9.5 dB peak); fixed native and web multi-stage BiquadFilter stages filtering the input instead of the previous stage's output
* randf() returns values in [0, 1), fixing a GaussianNoiseGenerator table overread
* AntialiasedTriangleOscillator stays stable up to fs/2 and wraps in float; native PinkNoiseGenerator uses all 16 octave bins
* QuadratureSineOscillator, FeedbackQuadratureSineOscillator and ComplexFeedbackQuadratureSineOscillator accumulate phase in 64-bit fixed point, fixing a frequency error at LFO rates; setPhase() wraps any angle
* StereoFeedbackProcessor and PingPongFeedbackProcessor start with zero feedback
* Fixed native builds on glibc before 2.38 (debugMessage uses strncpy instead of strlcpy)
* make load and make store match any OWL-prefixed MIDI device (OWLDEVICE defaults to OWL*)
* make tests and make sanitize-tests build in Debug; make sanitize-tests passes (leaks fixed in test patches, native ComplexFourierTransform and genlib data)
* Added make cppcheck and make cppcheck-libs (optional static analysis)
* Fixed heap region list terminator in main.cpp and ComplexFloatArray::getMaxMagnitudeValue() on an empty array
* LibSource/owlmath.c: on the device, the C library's sinf, cosf, sincosf, expf, exp2f, exp10f, powf, logf, log2f, log10f and rand/srand are OWL's fast versions for every caller (patch, DaisySP, Faust, Heavy, newlib), with or without -ffast-math; make OWLMATH=no keeps the C library's
* Patches use about 3 KB more RAM (up to 4.6 KB for Faust and Heavy) for owlmath.c and its tables
* rand() returns 0 to RAND_MAX (2^31-1), the C library's, instead of 0 to UINT32_MAX
* Libraries are described by one makefile each, Libraries/<name>.mk, and chosen with LIBS (default: owl-dsp daisysp); removed sources.mk, libs.mk and daisysp.mk; libowlprg.a holds only Source/
* Libraries are built per platform in Libraries/lib/<PLATFORM>/ (was Libraries/libowlprg.a and libdaisysp.a), by the patch build when needed; make clean keeps them, make realclean removes them
* Docker: one image for OWL1, OWL2 and OWL3, tagged latest, owl1, owl2 and owl3; choose with make PLATFORM=... (default OWL2)
* Added TOOLCHAIN=llvm: patch builds with clang and ld.lld, needs LLVM 23 or later (GCC stays the default)
* Patches built without -mno-unaligned-access: unaligned loads and stores, such as a small memcpy(), use word instructions
* Added make lint, make lint-libs, make sanitize and make sanitize-tests
* Native runner implements the rest of the Patch API; fixed WavFile chunk parsing reading past its id fields; native ShortArray::shift() saturates
* Fixed MultiStateVariableFilter and StereoStateVariableFilter writing past their state from the second channel on
* Fixed integer divisions in Window::welch(), Window::applyTriangularWindow() and MovingAverage::setModifiedMovingAverage(); PatchParameter initialises its value
* web: the button state is updated before buttonChanged() is called
* Fixed implicit double promotions in LibSource; ComplexShort::getPhase() uses atan2f
* Heavy patches are built with hvcc -p
* Fixed InterpolatingCircularFloatBuffer cubic and Hermite delays shorter than one sample reading the oldest sample in the buffer
* Fixed gen~ cubic, spline and spline6 delay reads using stale samples at delays shorter than 3 (spline6: 5) samples
* gen~ noise uses Max 9's xoshiro128+ generator instead of a 32-bit LCG
* Added gen~ fastertanh, fasteratan2, fasterlog2 and fasterpow2 (Max 9)
* gen~ cubic interpolation is the 4-point Lagrange cubic of Max 9; added fastcubic (the previous cubic) and spline6 delay interpolation
* Fixed gen~ wrap returning the upper bound for inputs just below the lower bound (from Max 9)

v24.1
-----

* CMSIS-DSP built with ARM_MATH_LOOPUNROLL: biquad and vector functions up to 30% faster
* Added AdsrEnvelope block generate() and process(), up to 33% faster than per-sample
* Faster block processing (state kept in registers) in StateVariableFilter, SmoothingFilter, DcBlockingFilter, EnvelopeFollower, InterpolatingSignalGenerator and Sine, AntialiasedRamp, AntialiasedSquareWave and Vosim oscillators
* Patches built without -fno-builtin and -mtune=cortex-m4: fminf, fmaxf, fabsf, sqrtf and friends compile to FPU instructions
* Faust floorf, ceilf, sqrtf, rintf and roundf use FPU instructions on Cortex-M7
* Fixed web build fast pow/exp/log lookup tables left empty
* Added unit tests for TapTempo and WavetableOscillator, and for SmoothValue::normalForSampleRate()
* Added SmoothValue::normalForSampleRate() to rescale lambda between sample rates
* Fixed TapTempo per-sample clock, WavetableOscillator out-of-bounds read and negative-FM phase wrap

v24.0
-----

* Updated CMSIS-Core to v6.4.0 (CMSIS 6)
* Updated CMSIS-DSP to v1.18.0
* PatchMetadata holds up to 40 parameters (was 20)
* Added Gen output map (GEN_OUTPUT_MAP in GenParameterMap.h) with optional bipolar outputs
* Added genlib spline6_interp
* Faust patches map up to 48 widgets (was 20)
* Added Gen stepped parameters (GEN_SCALE_INT in GenParameterMap.h)
* Added exponential parameters: Faust [scale:log] widgets and GEN_SCALE_LOG in GenParameterMap.h
* Fixed Gen parameter defaults set in gen~ units instead of 0..1
* Added GenParameterMap.h: optional map of gen~ parameter names to OWL parameters
* Fixed native, web and test builds on macOS
* Added LibSource unit tests for DcBlockingFilter, ExponentialDecayEnvelope, IntArray, basic oscillators, NoiseGenerator, VelocityCurve, EnvelopeFollower, SmoothingFilter, DryWetProcessor, StateVariableFilter, VoltsPerOctave, AdsrEnvelope, SimpleValue and TakeoverValue
* Heavy patches are built with mainline hvcc 0.17.3 (hvcc -g owl), replacing the Python 2.7 fork
* Updated toolchain to Arm GNU 13.3.rel1, emscripten 7.0.1 and FAUST 2.88.0 (Docker image and CI)

v23.1
-----

* Added MidiMessage::at() for polyphonic aftertouch
* Fixed missing SmoothValue and StiffValue::normal definitions
* Fixed SmoothValue<int> to use float lambda
* Fixed Dockerfile hvcc build

v23.0
-----

* Added Welch and Sine window types
* Added WavetableOscillator NO_INTERPOLATION option
* Added ScreenPatch::getScreenWidth() and getScreenHeight()
* Fixed Up/Downsampler
* Updated to CMSIS V5
* Added InterpolatingWavetableOscillator
* Added MovingAverage::process(FloatArray) and ::getAverage()
* Added TakeoverValue
* Added EnvelopeFollower
* Added ExponentialMovingAverage and SimpleMovingAverage
* Added KaiserWindow (from the Loris C++ Class Library)
* Added LinearValue, ExponentialValue and LogarithmicValue
* Refactored Smooth and StiffValue
* Added InterpolatingSignalGenerator

v22.2
-----

* Added PLATFORM=OWL1/2/3 build option
* Added NoiseOscillator (whitenoise s+h)
* Added PhaseShiftOscillator template
* Added Biquad allpass filter configuration
* Fixed Antialiased oscillators (Triangle, SquareWave, Ramp)
* Added MorphingOscillator
* AdjustableTapTempo interface changes
* CircularBuffer improvements, added isFull()
* Added InvertedRampOscillator
* Added StateVariableFilter::setAllpass() and processLowMidHighBand()
* Improved realloc implementation
* Block based SineOscillator::generate() with FM
* Added test patches for automatic CI builds
* Automatically add '>' to end of gen~ output parameters
* Updated to use C++17
* Use std::min/max/abs/clamp instead of macros for C++
* Refactored AdsrEnvelope to Linear and Exponential versions
* Updated CMSIS libraries

v21.2
-----

* Added FloatArray::softclip()
* Added clamp(x, lo, hi) macro
* Added TapTempo
* Added DryWetProcessors
* Added FeedbackProcessors
* Added CrossFadingDelayProcessor
* Added AudioBuffer::copyFrom(), copyTo(), multiply() and add()
* Added Sample oscillator
* Added Agnesi curve oscillator
* Added MPE processor
* Added VOSIM oscillator
* Added methods for sample-rate cutoff frequency modulation in StateVariableFilter and BiquadFilter
* Added VelocityCurve, MidiProcessor, Synth and AbstractSynth
* New templates for MIDI voicing: PolyphonicProcessor and MonophonicProcessor
* Added WavFile for reading wav resources and converting to FloatArray
* Changed enum for BUTTON_A, B, C to BUTTON_1, 2, 3 et c.
* Fix FloatMatrix compilation
* FAUST Checkbutton support
* FAUST Soundfile support
* Added CircularBuffer and DelayProcessor classes
* Added SmoothingFilter and DcBlockingFilter classes
* Improved BiquadFilter and StateVariableFilter
* SimpleArray templated base class
* Updated unit tests
* Improvements to ComplexFloat/ComplexShort classes
* Envelope implements SignalProcessor and SignalGenerator
* NoiseOscillator renamed NoiseGenerator
* Oscillator inherits SignalGenerator
* Window inherits SignalProcessor
* Resampler split into Upsampler and Downsampler SignalProcessors
* ShortArray and IntArray conversion methods renamed toFloat() and fromFloat()
* New SignalGenerator and SignalProcessor abstract base classes
* Refactored makefiles
* Fixed 'test' make target
* Allow patches to be compiled and run natively

v21.1
-----

* SOUL integration
* Maximilian integration
* DaisySP integration
* Added FAUST 'key' MIDI parameter (complements 'freq', 'gain', 'gate' and 'bend')
* Added StateVariableFilter DSP class
* Fixed Bus Error regression on legacy hardware
* Automatically zero-initialise all heap allocations

v21.0
-----

* Matches release v21.0 of OpenWare
* Add support for patch resources

v12.0
-----

* extended parameters: up to 24 parameters controlled by MIDI
* incoming events: handle button presses and MIDI note on/off messages in the patch
* outgoing events: send parameter and button changes as MIDI CC and note on/off messages
* parameter defaults, ranges, smoothing, hysteresis, and non-linearity (exponential and logarithmic curves)

v11.0
-----

* new library classes: AdsrEnvelope, VoltsPerOctave
* updates to web audio processing
* sample accurate button states
* full compatibility with OWL v11 firmware
* improvements to FAUST build

v10.0
-----

OwlProgram release, including OWL Library, to coincide with release v10 of the OWL Firmware.


Prehistory
-----------

A wise old OWL sat in an oak.
