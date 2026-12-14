#include "TestPatch.hpp"
#include "FeedbackProcessor.h"

/*
 * Unit test for FeedbackSignalProcessor, StereoFeedbackProcessor and
 * PingPongFeedbackProcessor. Each adds the previous block's output, scaled by
 * the feedback amount, to the current input, so the loop delay is one block.
 * Tests assert:
 *  - feedback is zero after create(), so a feedback amount never set cannot
 *    make the loop run away;
 *  - an impulse returns one block later scaled by the feedback amount, and
 *    decays geometrically after that;
 *  - the stereo processor keeps channels separate, the ping-pong processor
 *    crosses them through its DC blockers.
 * A pass-through processor makes the feedback path the only contribution.
 */

class PassThroughProcessor : public SignalProcessor {
public:
  float process(float x){ return x; }
  void process(FloatArray in, FloatArray out){
    out.copyFrom(in);
  }
  static PassThroughProcessor* create(){ return new PassThroughProcessor(); }
  static void destroy(PassThroughProcessor* p){ delete p; }
};

// Fills freed heap memory of the given size with a large value, so that an
// object allocated right after (likely reusing it) shows an uninitialised
// member instead of reading zero by chance.
static void dirtyHeap(size_t size){
  float* junk = new float[size/sizeof(float) + 1];
  for(size_t i=0; i<size/sizeof(float) + 1; ++i)
    junk[i] = 1000.0f;
  delete[] junk;
}

class FeedbackProcessorTestPatch : public TestPatch {
public:
  FeedbackProcessorTestPatch(){
    const size_t len = 16;
    const float x = 0.5f;
    {
      TEST("mono feedback zero after create");
      FeedbackSignalProcessor<PassThroughProcessor>* fp =
	FeedbackSignalProcessor<PassThroughProcessor>::create(len);
      CHECK_EQUAL(fp->getFeedback(), 0.0f);
      FeedbackSignalProcessor<PassThroughProcessor>::destroy(fp);
    }
    {
      TEST("mono feedback is block delayed");
      FeedbackSignalProcessor<PassThroughProcessor>* fp =
	FeedbackSignalProcessor<PassThroughProcessor>::create(len);
      fp->setFeedback(0.5f);
      CHECK_CLOSE(fp->getFeedback(), 0.5f, 0.0001);
      FloatArray in = FloatArray::create(len);
      FloatArray out = FloatArray::create(len);
      float expected = x;
      for(int block=0; block<4; ++block){
	in.clear();
	if(block == 0)
	  in[0] = x;
	fp->process(in, out);
	CHECK_CLOSE(out[0], expected, 0.0001);
	for(size_t i=1; i<len; ++i)
	  CHECK_EQUAL(out[i], 0.0f);
	expected *= 0.5f;
      }
      FloatArray::destroy(in);
      FloatArray::destroy(out);
      FeedbackSignalProcessor<PassThroughProcessor>::destroy(fp);
    }
    {
      TEST("stereo feedback zero after create");
      dirtyHeap(sizeof(StereoFeedbackProcessor));
      PassThroughProcessor* left = PassThroughProcessor::create();
      PassThroughProcessor* right = PassThroughProcessor::create();
      StereoFeedbackProcessor* fp = StereoFeedbackProcessor::create(left, right, len);
      CHECK_EQUAL(fp->getFeedback(), 0.0f);
      AudioBuffer* in = AudioBuffer::create(2, len);
      AudioBuffer* out = AudioBuffer::create(2, len);
      for(int block=0; block<3; ++block){
	in->clear();
	if(block == 0){
	  in->getSamples(LEFT_CHANNEL)[0] = x;
	  in->getSamples(RIGHT_CHANNEL)[0] = x;
	}
	fp->process(*in, *out);
	float expected = block == 0 ? x : 0.0f;
	CHECK_EQUAL(out->getSamples(LEFT_CHANNEL)[0], expected);
	CHECK_EQUAL(out->getSamples(RIGHT_CHANNEL)[0], expected);
      }
      AudioBuffer::destroy(in);
      AudioBuffer::destroy(out);
      StereoFeedbackProcessor::destroy(fp);
      PassThroughProcessor::destroy(left);
      PassThroughProcessor::destroy(right);
    }
    {
      TEST("stereo feedback is block delayed per channel");
      PassThroughProcessor* left = PassThroughProcessor::create();
      PassThroughProcessor* right = PassThroughProcessor::create();
      StereoFeedbackProcessor* fp = StereoFeedbackProcessor::create(left, right, len);
      fp->setFeedback(0.5f);
      CHECK_CLOSE(fp->getFeedback(), 0.5f, 0.0001);
      AudioBuffer* in = AudioBuffer::create(2, len);
      AudioBuffer* out = AudioBuffer::create(2, len);
      float expected = x;
      for(int block=0; block<4; ++block){
	in->clear();
	if(block == 0)
	  in->getSamples(LEFT_CHANNEL)[0] = x;
	fp->process(*in, *out);
	FloatArray outl = out->getSamples(LEFT_CHANNEL);
	FloatArray outr = out->getSamples(RIGHT_CHANNEL);
	CHECK_CLOSE(outl[0], expected, 0.0001);
	for(size_t i=1; i<len; ++i)
	  CHECK_EQUAL(outl[i], 0.0f);
	for(size_t i=0; i<len; ++i)
	  CHECK_EQUAL(outr[i], 0.0f); // no crosstalk
	expected *= 0.5f;
      }
      AudioBuffer::destroy(in);
      AudioBuffer::destroy(out);
      StereoFeedbackProcessor::destroy(fp);
      PassThroughProcessor::destroy(left);
      PassThroughProcessor::destroy(right);
    }
    {
      TEST("ping pong feedback zero after create");
      dirtyHeap(sizeof(PingPongFeedbackProcessor));
      PassThroughProcessor* left = PassThroughProcessor::create();
      PassThroughProcessor* right = PassThroughProcessor::create();
      PingPongFeedbackProcessor* fp = PingPongFeedbackProcessor::create(left, right, len);
      CHECK_EQUAL(fp->getFeedback(), 0.0f);
      AudioBuffer* in = AudioBuffer::create(2, len);
      AudioBuffer* out = AudioBuffer::create(2, len);
      for(int block=0; block<3; ++block){
	in->clear();
	if(block == 0)
	  in->getSamples(LEFT_CHANNEL)[0] = x;
	fp->process(*in, *out);
	float expected = block == 0 ? x : 0.0f;
	CHECK_EQUAL(out->getSamples(LEFT_CHANNEL)[0], expected);
	for(size_t i=0; i<len; ++i)
	  CHECK_EQUAL(out->getSamples(RIGHT_CHANNEL)[i], 0.0f);
      }
      AudioBuffer::destroy(in);
      AudioBuffer::destroy(out);
      PingPongFeedbackProcessor::destroy(fp);
      PassThroughProcessor::destroy(left);
      PassThroughProcessor::destroy(right);
    }
    {
      TEST("ping pong feedback crosses channels one block later");
      PassThroughProcessor* left = PassThroughProcessor::create();
      PassThroughProcessor* right = PassThroughProcessor::create();
      PingPongFeedbackProcessor* fp = PingPongFeedbackProcessor::create(left, right, len);
      const float fb = 0.5f;
      fp->setFeedback(fb);
      AudioBuffer* in = AudioBuffer::create(2, len);
      AudioBuffer* out = AudioBuffer::create(2, len);
      // Reference model: each channel's feedback is the other channel's
      // previous block, DC blocked.
      DcBlockingFilter dcl, dcr;
      FloatArray prevl = FloatArray::create(len);
      FloatArray prevr = FloatArray::create(len);
      FloatArray fbl = FloatArray::create(len);
      FloatArray fbr = FloatArray::create(len);
      for(int block=0; block<4; ++block){
	in->clear();
	if(block == 0)
	  in->getSamples(LEFT_CHANNEL)[0] = x;
	fbl.copyFrom(prevr);
	dcl.process(fbl);
	fbr.copyFrom(prevl);
	dcr.process(fbr);
	for(size_t i=0; i<len; ++i){
	  prevl[i] = in->getSamples(LEFT_CHANNEL)[i] + fb*fbl[i];
	  prevr[i] = in->getSamples(RIGHT_CHANNEL)[i] + fb*fbr[i];
	}
	fp->process(*in, *out);
	FloatArray outl = out->getSamples(LEFT_CHANNEL);
	FloatArray outr = out->getSamples(RIGHT_CHANNEL);
	for(size_t i=0; i<len; ++i){
	  CHECK_CLOSE(outl[i], prevl[i], 0.00001);
	  CHECK_CLOSE(outr[i], prevr[i], 0.00001);
	}
	// The impulse alternates sides: left in even blocks, right in odd;
	// the other side carries only the DC blocker's small tail.
	if(block % 2 == 0){
	  CHECK(outl[0] > 10*fabsf(outr[0]));
	}else{
	  CHECK(outr[0] > 10*fabsf(outl[0]));
	}
      }
      // Three block delays at about fb each; the DC blockers take a little.
      CHECK_CLOSE(out->getSamples(RIGHT_CHANNEL)[0], x*fb*fb*fb, 0.005);
      FloatArray::destroy(prevl);
      FloatArray::destroy(prevr);
      FloatArray::destroy(fbl);
      FloatArray::destroy(fbr);
      AudioBuffer::destroy(in);
      AudioBuffer::destroy(out);
      PingPongFeedbackProcessor::destroy(fp);
      PassThroughProcessor::destroy(left);
      PassThroughProcessor::destroy(right);
    }
  }
};
