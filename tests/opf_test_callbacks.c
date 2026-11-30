/********************************************************************
 *                                                                  *
 * Application-side decode callbacks used by the test suite.        *
 *                                                                  *
 ********************************************************************/
#include "opf_test_callbacks.h"

#include <string.h>

void opf_callback_ctx_init(OpfCallbackCtx *_ctx,OpfTakeMode _mode){
  memset(_ctx,0,sizeof(*_ctx));
  _ctx->mode=_mode;
  _ctx->fail_code=OPUS_INVALID_PACKET;
}

static int opf_should_take(const OpfCallbackCtx *_ctx){
  switch(_ctx->mode){
    case OPF_TAKE_NONE:return 0;
    case OPF_TAKE_ALL:return 1;
    case OPF_TAKE_EVEN:return (_ctx->calls%2)==0;
    case OPF_TAKE_ODD:return (_ctx->calls%2)==1;
  }
  return 0;
}

int opf_test_decode_cb(void *_ctx,OpusMSDecoder *_decoder,void *_pcm,
 const ogg_packet *_op,int _nsamples,int _nchannels,int _format,int _li){
  OpfCallbackCtx *ctx;
  int             rc;
  ctx=(OpfCallbackCtx *)_ctx;
  ctx->calls++;
  /*Record the per-invocation contract. The header promises:
     - format is exactly one of the two documented values,
     - nsamples/nchannels are positive and the buffer is large enough,
     - the packet granule position is valid,
     - _li is the link the packet came from.*/
  if(_format==OP_DEC_FORMAT_FLOAT)ctx->saw_float_format=1;
  else if(_format==OP_DEC_FORMAT_SHORT)ctx->saw_short_format=1;
  else ctx->contract_violation=1;
  if(_nsamples<=0||_nchannels<=0||_pcm==NULL||_decoder==NULL||
   _op==NULL||_op->granulepos<0){
    ctx->contract_violation=1;
  }
  ctx->last_nsamples=_nsamples;
  ctx->last_nchannels=_nchannels;
  ctx->last_link=_li;
  if(ctx->fail_at_call>0&&ctx->calls==ctx->fail_at_call){
    return ctx->fail_code;
  }
  if(!opf_should_take(ctx)){
    ctx->deferred++;
    return OP_DEC_USE_DEFAULT;
  }
  ctx->taken++;
  if(ctx->bypass_decoder_gain){
    opus_multistream_decoder_ctl(_decoder,OPUS_SET_GAIN(0));
  }
  if(_format==OP_DEC_FORMAT_FLOAT){
    rc=opus_multistream_decode_float(_decoder,_op->packet,_op->bytes,
     (float *)_pcm,_nsamples,0);
  }
  else{
    rc=opus_multistream_decode(_decoder,_op->packet,_op->bytes,
     (opus_int16 *)_pcm,_nsamples,0);
  }
  if(ctx->bypass_decoder_gain){
    /*Restore neutral gain on the same decoder so any later packet the
       library decodes itself does not inherit an undocumented state.*/
    opus_multistream_decoder_ctl(_decoder,OPUS_SET_GAIN(0));
  }
  /*libopus returns the sample count on success; the opusfile callback
     contract requires 0 on success.*/
  if(rc==_nsamples)return 0;
  return rc<0?rc:OPUS_INVALID_PACKET;
}

int opf_illegal_positive_cb(void *_ctx,OpusMSDecoder *_decoder,void *_pcm,
 const ogg_packet *_op,int _nsamples,int _nchannels,int _format,int _li){
  (void)_ctx;(void)_decoder;(void)_pcm;(void)_op;(void)_nsamples;
  (void)_nchannels;(void)_format;(void)_li;
  /*The only documented success value is 0, and OP_DEC_USE_DEFAULT is the
     other documented non-negative value. A stray positive value is outside
     the contract and must be rejected by the library as a bad packet.*/
  return 1;
}
