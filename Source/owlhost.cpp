/* What OwlProgram provides owl-dsp as its host (owlhost.h): messages and errors through the program vector, and the
 * firmware's FFT initialisation, which holds the CMSIS-DSP tables. */
#include "owlhost.h"
#include "message.h"
#include "ProgramVector.h"
#include "ServiceCall.h"

void owl_message(const char* message){
  // the firmware keeps the pointer, and reads the text when asked for it
  getProgramVector()->message = (char*)message;
}

void owl_error(int8_t code, const char* message){
  ProgramVector* vec = getProgramVector();
  if(vec != NULL){
    vec->error = code;
    vec->message = (char*)message;
    if(vec->programStatus != NULL)
      vec->programStatus(AUDIO_ERROR_STATUS);
  }
}

#ifdef ARM_CORTEX
int owl_rfft_fast_init_f32(arm_rfft_fast_instance_f32* instance, size_t len){
  void* args[] = {(void*)instance, (void*)&len};
  return getProgramVector()->serviceCall(OWL_SERVICE_ARM_RFFT_FAST_INIT_F32, args, 2) == OWL_SERVICE_OK ? 0 : -1;
}

int owl_cfft_init_f32(arm_cfft_instance_f32* instance, size_t len){
  int n = len; // the service takes an int
  void* args[] = {(void*)instance, (void*)&n};
  return getProgramVector()->serviceCall(OWL_SERVICE_ARM_CFFT_INIT_F32, args, 2) == OWL_SERVICE_OK ? 0 : -1;
}
#endif

/* the STM32 HAL's assert_param() signature */
void assert_failed(uint8_t* location, uint32_t line){
  assert_failed("Assertion Failed", (const char*)location, line);
}
