/********************************************************************
 *                                                                  *
 * Application-side decode callbacks used by the test suite.        *
 *                                                                  *
 * These stand in for a real application that takes over decoding   *
 * of some Opus packets while letting libopusfile handle the rest.  *
 * Every behavior here is expressed purely through the documented   *
 * op_decode_cb_func contract:                                      *
 *   - return 0 after filling _pcm exactly as requested,            *
 *   - return OP_DEC_USE_DEFAULT to defer to the library,           *
 *   - return a libopus error code to propagate a decode failure.   *
 *                                                                  *
 ********************************************************************/
#if !defined(OPF_TEST_CALLBACKS_H)
#define OPF_TEST_CALLBACKS_H (1)

#include <opus/opus_multistream.h>

#include <opusfile.h>

typedef enum OpfTakeMode{
  /*Always defer to libopusfile (equivalent to no callback for output, but
     still records every invocation).*/
  OPF_TAKE_NONE=0,
  /*Take every packet.*/
  OPF_TAKE_ALL=1,
  /*Take even-numbered packets (0-based), defer the odd ones.*/
  OPF_TAKE_EVEN=2,
  /*Take odd-numbered packets, defer the even ones.*/
  OPF_TAKE_ODD=3
} OpfTakeMode;

typedef struct OpfCallbackCtx{
  OpfTakeMode mode;
  /*When nonzero, the callback with this 1-based call index returns the
     libopus error code below instead of decoding.*/
  int          fail_at_call;
  int          fail_code;
  /*When nonzero, clear the decoder gain around each taken packet, so the
     test can demonstrate that bypassing the configured playback gain
     changes the audible level.*/
  int          bypass_decoder_gain;
  /*Observation counters and contract snapshots.*/
  int          calls;
  int          taken;
  int          deferred;
  int          saw_float_format;
  int          saw_short_format;
  int          last_nsamples;
  int          last_nchannels;
  int          last_link;
  /*Set if any invocation got parameters outside the documented ranges.*/
  int          contract_violation;
} OpfCallbackCtx;

void opf_callback_ctx_init(OpfCallbackCtx *_ctx,OpfTakeMode _mode);

/*The callback itself, matching op_decode_cb_func.*/
int opf_test_decode_cb(void *_ctx,OpusMSDecoder *_decoder,void *_pcm,
 const ogg_packet *_op,int _nsamples,int _nchannels,int _format,int _li);

/*A callback that always reports success without writing the full buffer,
   violating the "exactly _nsamples*_nchannels samples" rule is deliberately
   not needed: instead this one returns an illegal positive status to exercise
   the library's handling of undocumented return values.*/
int opf_illegal_positive_cb(void *_ctx,OpusMSDecoder *_decoder,void *_pcm,
 const ogg_packet *_op,int _nsamples,int _nchannels,int _format,int _li);

#endif
