#include "PdlangPatch.hpp"
#include "Resource.h"
#include "WavFile.h"
#include <string.h>
#include "pdlang.h" // pdlang's ctx ABI, from the pdlang checkout's include/ (docs/STATE-ABI.md)
#if PDLANG_CTX_ABI != 3
#error "PdlangPatch is written for pdlang ctx ABI 3"
#endif

// Every pdlang object defines every entry point of pdlang.h, a stub for the ones its patch does not use
// (docs/STATE-ABI.md "Entry points"), so the declarations in pdlang.h are all the wrapper needs.
extern "C" {
  // pdlang's ARM object carries .ARM.exidx entries referencing the EHABI personality routines.
  // OWL patches never unwind (-fno-exceptions), so satisfy them here instead of pulling libgcc's
  // unwinder (and abort/_exit/_kill) into the patch.
#ifdef __arm__
  void __aeabi_unwind_cpp_pr0(void){}
  void __aeabi_unwind_cpp_pr1(void){}
#endif
}

// Host maths for -fmath=host (pdlang.mk's default): the object calls pdlang_<libm name> for every transcendental
// function it uses, float and double, and leaves the call undefined. On the device, the functions OWL has kernels
// for go to them: OWL's table-based fast_* (tables installed by the firmware at patch start) and CMSIS's
// arm_sin_f32 / arm_cos_f32, the double versions through float. Everything else, and every native and web build
// (which have no OWL tables), is libm. --gc-sections drops the ones a patch doesn't use.
#undef exp
#undef expf
#undef exp2
#undef exp2f
#undef log
#undef logf
#undef log2
#undef log2f
#undef log10
#undef log10f
#undef pow
#undef powf
#undef sin
#undef sinf
#undef cos
#undef cosf
#define PDLANG_LIBM1(n) \
  float pdlang_##n##f(float x){ return ::n##f(x); } \
  double pdlang_##n(double x){ return ::n(x); }
#define PDLANG_LIBM2(n) \
  float pdlang_##n##f(float x, float y){ return ::n##f(x, y); } \
  double pdlang_##n(double x, double y){ return ::n(x, y); }
#ifdef ARM_CORTEX
#define PDLANG_OWL1(n, k) \
  float pdlang_##n##f(float x){ return k(x); } \
  double pdlang_##n(double x){ return k((float)x); }
#define PDLANG_OWL2(n, k) \
  float pdlang_##n##f(float x, float y){ return k(x, y); } \
  double pdlang_##n(double x, double y){ return k((float)x, (float)y); }
#else
#define PDLANG_OWL1(n, k) PDLANG_LIBM1(n)
#define PDLANG_OWL2(n, k) PDLANG_LIBM2(n)
#endif
extern "C" {
  PDLANG_OWL1(exp, fast_expf) PDLANG_OWL1(exp2, fast_exp2f)
  PDLANG_OWL1(log, fast_logf) PDLANG_OWL1(log2, fast_log2f) PDLANG_OWL1(log10, fast_log10f)
  PDLANG_OWL2(pow, fast_powf)
  PDLANG_OWL1(sin, arm_sin_f32) PDLANG_OWL1(cos, arm_cos_f32)
  PDLANG_LIBM1(expm1) PDLANG_LIBM1(log1p) PDLANG_LIBM1(tan)
  PDLANG_LIBM1(asin) PDLANG_LIBM1(acos) PDLANG_LIBM1(atan) PDLANG_LIBM2(atan2)
  PDLANG_LIBM1(sinh) PDLANG_LIBM1(cosh) PDLANG_LIBM1(tanh)
  PDLANG_LIBM1(asinh) PDLANG_LIBM1(acosh) PDLANG_LIBM1(atanh)
  PDLANG_LIBM1(cbrt) PDLANG_LIBM1(erf) PDLANG_LIBM1(erfc)
}

static bool parseParam(const char* r, uint8_t* id){
  // A..H, AA..DH
  size_t len = strlen(r);
  if(len == 1 && r[0] >= 'A' && r[0] <= 'H'){ *id = PARAMETER_A + (r[0] - 'A'); return true; }
  if(len == 2 && r[0] >= 'A' && r[0] <= 'D' && r[1] >= 'A' && r[1] <= 'H'){
    *id = PARAMETER_AA + (r[0] - 'A') * 8 + (r[1] - 'A'); return true;
  }
  return false;
}

static bool parseButton(const char* r, uint8_t* id){
  if(strcmp(r, "Push") == 0){ *id = PUSHBUTTON; return true; }
  if(strcmp(r, "Green") == 0){ *id = GREEN_BUTTON; return true; }
  if(strcmp(r, "Red") == 0){ *id = RED_BUTTON; return true; }
  if(r[0] == 'B' && r[1] >= '1' && r[1] <= '8' && r[2] == 0){ *id = BUTTON_1 + (r[1] - '1'); return true; }
  return false;
}

PdlangPatch* PdlangPatch::instance = NULL;

PdlangPatch::PdlangPatch() : nmap(0), zeros(NULL), discard(NULL), inputs(NULL), nloaded(0), buttonsPending(0), midiHead(0), midiTail(0) {
  instance = this;
  for(int i = 0; i < MIDI_INPUTS; ++i)
    midiEntry[i] = -1;
  addParameters();
  blocksize = getBlockSize();
  nin = pdlang_num_inputs();
  // pdlang reads and writes the AudioBuffer's channels in place. For the channels the device does not have, the
  // inputs read zeros and the right output goes to a discarded buffer. Allocated before the ctx's large blocks.
  int channels = getNumberOfChannels();
  if(nin > channels)
    zeros = new float[blocksize]();
  if(channels < 2)
    discard = new float[blocksize];
  if(nin > 0)
    inputs = new const float*[nin];
  allocateContext();
}

PdlangPatch::~PdlangPatch() {
  instance = NULL;
  delete[] inputs;
  delete[] discard;
  delete[] zeros;
  for(int i = 0; i < nblocks; ++i)
    delete[] blockmem[i];
  for(int i = 0; i < nloaded; ++i)
    delete[] loaded[i];
}

float* PdlangPatch::allocateTable(uint32_t n){
  if(nloaded >= PDLANG_MAX_LOADS)
    return NULL;
  float* data = new float[n ? n : 1];
  loaded[nloaded++] = data;
  return data;
}

static void* align16(uint8_t* p){
  return (void*)(((uintptr_t)p + 15) & ~(uintptr_t)15);
}

// Allocate the ctx and initialise it. The OWL heap is first fit, fastest memory first (on the Genius: ITCM, DTCM,
// D1, then SDRAM), so allocating in STATE-ABI's order puts the hot state in fast memory and lets only large,
// rarely touched buffers spill to SDRAM: the hot block first, then the control blocks, then the per-sample blocks
// smallest first, then the C externals heap (pdlang_heap_size() bytes, none for a patch without C externals).
// -DPDLANG_FLAT_CTX, or a block count out of range, gets one flat allocation of pdlang_ctx_size() bytes (the blocks
// and the heap after them).
void PdlangPatch::allocateContext(){
#ifdef PDLANG_FLAT_CTX
  int n = 0; // -DPDLANG_FLAT_CTX: one allocation, for comparison
#else
  int n = pdlang_block_info(0, NULL);
#endif
  if(n < 1 || n > PDLANG_MAX_BLOCKS){
    nblocks = 1;
    blockmem[0] = new uint8_t[(size_t)pdlang_ctx_size() + 15];
    ctx = align16(blockmem[0]);
    pdlang_init(ctx, getSampleRate());
    return;
  }
  pdlang_block_info_t info[PDLANG_MAX_BLOCKS];
  int order[PDLANG_MAX_BLOCKS];
  for(int i = 0; i < n; ++i){
    pdlang_block_info(i, &info[i]);
    order[i] = i;
  }
  // block 0 first; then CONTROL before SAMPLE, each smallest first (insertion sort over blocks 1..n-1)
  for(int i = 2; i < n; ++i){
    int b = order[i], j = i;
    while(j > 1){
      int a = order[j - 1];
      bool before = info[b].access != info[a].access ? info[b].access == PDLANG_ACCESS_CONTROL
                                                     : info[b].size < info[a].size;
      if(!before)
        break;
      order[j] = a;
      --j;
    }
    order[j] = b;
  }
  void* bases[PDLANG_MAX_BLOCKS];
  for(int k = 0; k < n; ++k){
    int i = order[k];
    blockmem[k] = new uint8_t[info[i].size + 15];
    bases[i] = align16(blockmem[k]);
  }
  nblocks = n;
  uint32_t heapBytes = pdlang_heap_size();
  void* heap = NULL;
  if(heapBytes > 0){
    blockmem[nblocks++] = new uint8_t[heapBytes + 15];
    heap = align16(blockmem[nblocks - 1]);
  }
  ctx = bases[0];
  pdlang_init_blocks(bases, getSampleRate(), heap, heapBytes);
}

// the @owl parameters and buttons the patch declares, and its Channel-* host receives (pdlang_param_info)
void PdlangPatch::addParameters(){
  int count = pdlang_param_info(0, NULL);
  for(int i = 0; i < count && nmap < PDLANG_MAX_PARAMS; ++i){
    pdlang_param_info_t info;
    pdlang_param_info(i, &info);
    const char* raw = info.raw;
    Map m = {(int16_t)i, NONE, 0, info.min, info.max};
    bool isIn = info.type == 0 || info.type == 2;
    if(info.type == 4 && info.name && strncmp(info.name, "__hv_", 5) == 0){
      // the MIDI input receives of [notein] .. [pgmin]
      static const char* const names[MIDI_INPUTS] = {"notein", "ctlin", "bendin", "touchin", "polytouchin", "pgmin"};
      for(int k = 0; k < MIDI_INPUTS; ++k)
        if(strcmp(info.name + 5, names[k]) == 0)
          midiEntry[k] = i;
      continue;
    }
    if(info.type == 4){
      // a plain receive exposed with --host-receive (pdlang.mk): the OWL names [r Channel-A..E], [r Channel-Push], 0..1
      if(strncmp(info.name, "Channel-", 8) != 0)
        continue;
      raw = info.name + 8;
      m.min = 0.0f;
      m.max = 1.0f;
      isIn = true;
    }
    if(!raw || !raw[0])
      continue;
    if(parseButton(raw, &m.id))
      m.kind = isIn ? BUTTON_IN : BUTTON_OUT;
    else if(parseParam(raw, &m.id))
      m.kind = isIn ? PARAM_IN : PARAM_OUT;
    else
      continue;
    if(m.kind == PARAM_IN){
      registerParameter((PatchParameterId)m.id, info.name);
      if(info.type != 4 && m.max != m.min)
        setParameterValue((PatchParameterId)m.id, (info.def - m.min) / (m.max - m.min));
    }else if(m.kind == PARAM_OUT){
      char* nm = outnames[nmap];
      strncpy(nm, info.name, sizeof(outnames[0]) - 2);
      nm[sizeof(outnames[0]) - 2] = 0;
      strcat(nm, ">");
      registerParameter((PatchParameterId)m.id, nm);
    }
    map[nmap++] = m;
  }
}

void PdlangPatch::buttonChanged(PatchButtonId bid, uint16_t value, uint16_t samples){
  // deferred to processAudio: pdlang_send must not run concurrently with process
  if(bid < 32)
    buttonsPending |= 1u << bid;
}

// send: the entry's pdlang_param_info index; only the @owl outputs are mapped (MIDI output, type 5, is not)
void PdlangPatch::hostSend(int32_t send, const pdlang_atom* atoms, int32_t n){
  if(n < 1 || atoms[0].type != 1)
    return;
  for(int i = 0; i < nmap; ++i){
    Map& m = map[i];
    if(m.entry != send || m.max == m.min)
      continue;
    float v = (atoms[0].f - m.min) / (m.max - m.min);
    if(m.kind == PARAM_OUT)
      setParameterValue((PatchParameterId)m.id, v);
    else if(m.kind == BUTTON_OUT)
      setButton((PatchButtonId)m.id, v > 0.5f ? 4095 : 0);
    return;
  }
}

// queued, and sent at the start of the next block: pdlang_send must not run concurrently with process
void PdlangPatch::processMidi(MidiMessage msg){
  uint32_t head = midiHead;
  if(head - midiTail >= PDLANG_MIDI_QUEUE)
    return; // full: dropped
  midiQueue[head & (PDLANG_MIDI_QUEUE - 1)] = msg.packed;
  midiHead = head + 1;
}

// the values hvcc's OWL wrapper (c2owl) sends
void PdlangPatch::deliverMidi(MidiMessage msg){
  float v[3];
  int n = 2, k;
  float ch = msg.getChannel();
  switch(msg.getStatus()){
  case NOTE_ON:
    k = NOTEIN; v[0] = msg.getNote(); v[1] = msg.getVelocity(); v[2] = ch; n = 3; break;
  case NOTE_OFF:
    k = NOTEIN; v[0] = msg.getNote(); v[1] = 0; v[2] = ch; n = 3; break;
  case CONTROL_CHANGE:
    k = CTLIN; v[0] = msg.getControllerValue(); v[1] = msg.getControllerNumber(); v[2] = ch; n = 3; break;
  case PITCH_BEND_CHANGE:
    k = BENDIN; v[0] = msg.getPitchBend(); v[1] = ch; break;
  case CHANNEL_PRESSURE:
    k = TOUCHIN; v[0] = msg.getChannelPressure(); v[1] = ch; break;
  case POLY_KEY_PRESSURE:
    k = POLYTOUCHIN; v[0] = msg.getPolyKeyPressure(); v[1] = msg.getNote(); v[2] = ch; n = 3; break;
  case PROGRAM_CHANGE:
    k = PGMIN; v[0] = msg.getProgramChange(); v[1] = ch; break;
  default:
    return;
  }
  if(midiEntry[k] < 0)
    return;
  pdlang_atom a[3];
  for(int i = 0; i < n; ++i){
    a[i].type = 1;
    a[i].f = v[i];
    a[i].s = NULL;
  }
  pdlang_send(ctx, midiEntry[k], 0.0, a, n);
}

void PdlangPatch::processAudio(AudioBuffer& buffer){
  for(uint32_t tail = midiTail; tail != midiHead; midiTail = ++tail)
    deliverMidi(MidiMessage(midiQueue[tail & (PDLANG_MIDI_QUEUE - 1)]));
  uint32_t pending = buttonsPending;
  buttonsPending &= ~pending;
  pdlang_atom a = {1, 0.0f, NULL};
  for(int i = 0; i < nmap; ++i){
    Map& m = map[i];
    if(m.kind == PARAM_IN){
      a.f = getParameterValue((PatchParameterId)m.id) * (m.max - m.min) + m.min;
      pdlang_send(ctx, m.entry, 0.0, &a, 1);
    }else if(m.kind == BUTTON_IN && (pending & (1u << m.id))){
      a.f = isButtonPressed((PatchButtonId)m.id) ? m.max : m.min;
      pdlang_send(ctx, m.entry, 0.0, &a, 1);
    }
  }
  int n = buffer.getSize();
  if(n > blocksize)
    n = blocksize;
  int channels = buffer.getChannels();
  float* out[2] = {buffer.getSamples(0), channels > 1 ? buffer.getSamples(1) : discard};
  if(nin > 0){
    for(int c = 0; c < nin; ++c)
      inputs[c] = c < channels ? (const float*)buffer.getSamples(c) : zeros;
    pdlang_process_in(ctx, inputs, out, n);
  }else{
    pdlang_process(ctx, out, n);
  }
}

// [print] and [print~], and the C externals shim's post / pd_error (STATE-ABI: host-defined, imported only by patches
// that use them): to the OWL debug message
extern "C" {
  void pdlang_host_print(void* ctx, const char* label, uint32_t ts, const pdlang_atom* atoms, int32_t n){
    if(n > 0 && atoms[0].type == 1)
      debugMessage(label, atoms[0].f);
    else
      debugMessage(n > 0 && atoms[0].type == 2 && atoms[0].s ? atoms[0].s : label);
  }
  void pdlang_host_print_str(void* ctx, uint32_t ts, const char* s){
    debugMessage(s);
  }
}

extern "C" void pdlang_host_send(void* ctx, int32_t send, uint32_t ts, const pdlang_atom* atoms, int32_t n){
  if(PdlangPatch::instance)
    PdlangPatch::instance->hostSend(send, atoms, n);
}

// [soundfiler read] at load (libpd / pdlang mode; STATE-ABI "Sound files"), called during pdlang_init: the file is the
// OWL resource of that name, a WAV file (PCM 8 or 16 bit, or float 32). Channel i goes to table i: without -resize
// into the table's own block (the rest zeroed), with -resize into a buffer the patch owns.
static float wavSample(const uint8_t* p, uint16_t format, uint16_t bps){
  if(format == 3 && bps == 32){
    float f;
    memcpy(&f, p, 4);
    return f;
  }
  if(format == 1 && bps == 16)
    return (int16_t)(p[0] | (p[1] << 8)) / 32768.0f;
  if(format == 1 && bps == 8)
    return (p[0] - 128) / 128.0f; // 8-bit WAV is unsigned
  return 0.0f;
}

static void loadError(const char* name, const char* reason){
  static char msg[64];
  strncpy(msg, name, 40);
  msg[40] = 0;
  strcat(msg, ": ");
  strncat(msg, reason, sizeof(msg) - strlen(msg) - 1);
  debugMessage(msg);
}

extern "C" int32_t pdlang_host_load(void* ctx, const char* dir, const char* name, uint32_t skip, uint32_t max_frames,
                                    int32_t ntables, pdlang_table_buf* tables, pdlang_load_result* result){
  memset(result, 0, sizeof(*result));
  Resource* resource = Resource::load(name);
  if(resource == NULL || !resource->hasData()){
    if(resource)
      Resource::destroy(resource);
    loadError(name, "no such resource");
    return 1;
  }
  const uint8_t* data = (const uint8_t*)resource->getData();
  size_t size = resource->getSize();
  WavFile wav(resource->getData(), size);
  WavHeader* header = wav.getHeader();
  if(size < sizeof(WavHeader) + sizeof(WavDataChunk) || !wav.isValid()){
    Resource::destroy(resource);
    loadError(name, "not a WAV file of 8 / 16 bit PCM or 32 bit float");
    return 1;
  }
  uint32_t channels = wav.getNumberOfChannels();
  uint32_t bytes = header->bps / 8;
  uint32_t frames = wav.getNumberOfSamples();
  uint32_t avail = frames > skip ? frames - skip : 0;
  const uint8_t* samples = (const uint8_t*)wav.getData();
  if(samples + (size_t)frames * channels * bytes > data + size) // a data chunk longer than the file
    avail = 0;
  uint32_t read = avail;
  for(int32_t t = 0; t < ntables; ++t){
    pdlang_table_buf& table = tables[t];
    if(table.data == NULL){ // -resize: allocate the table
      uint32_t n = avail < max_frames ? avail : max_frames;
      table.data = PdlangPatch::instance ? PdlangPatch::instance->allocateTable(n) : NULL;
      if(table.data == NULL){
        Resource::destroy(resource);
        loadError(name, "resize failed");
        return 1;
      }
      table.capacity = n;
    }
    uint32_t n = avail < table.capacity ? avail : table.capacity;
    if(n < read)
      read = n;
    if((uint32_t)t < channels){
      const uint8_t* p = samples + ((size_t)skip * channels + t) * bytes;
      for(uint32_t i = 0; i < n; ++i, p += channels * bytes)
        table.data[i] = wavSample(p, header->audio_format, header->bps);
    }else{
      n = 0; // a table past the file's channels is zeroed
    }
    memset(table.data + n, 0, (table.capacity - n) * sizeof(float));
  }
  result->frames = read;
  result->sample_rate = header->sample_rate;
  result->header_size = samples - data;
  result->channels = channels;
  result->bytes_per_sample = bytes;
  result->big_endian = 0;
  Resource::destroy(resource);
  return 0;
}
