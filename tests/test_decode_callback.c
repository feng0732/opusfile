/********************************************************************
 *                                                                  *
 * Decode-callback takeover tests, part 1:                          *
 * interleave semantics, output format, sample content and the      *
 * error-meaning equivalence between callback status codes and      *
 * the public op_read()/op_read_float() return codes.               *
 *                                                                  *
 * All expectations come from the documented public contract in     *
 * include/opusfile.h:                                              *
 *  - op_decode_cb_func: 0 on success with exactly                  *
 *    _nsamples*_nchannels written, OP_DEC_USE_DEFAULT to defer,     *
 *    libopus error codes on failure;                               *
 *  - op_read*(): sample count per channel on success, 0 at EOF,    *
 *    OP_EBADPACKET when a packet could not be decoded;             *
 *  - OP_DEC_FORMAT_FLOAT / OP_DEC_FORMAT_SHORT identify the        *
 *    requested sample format.                                      *
 *                                                                  *
 ********************************************************************/
#include "opf_test_callbacks.h"
#include "opf_test_fixtures.h"
#include "opf_test_harness.h"

#include <limits.h>

#include <opus/opus_multistream.h>

#define OPF_TEST_FRAMES 10
#define OPF_TEST_AMPL   0.25f
#define OPF_TEST_FREQ   440.0f

static void opf_default_spec(OpfFixtureSpec *_spec,int _channels){
  memset(_spec,0,sizeof(*_spec));
  _spec->channels=_channels;
  _spec->header_gain_q8=0;
  _spec->track_gain_q8=INT_MIN;
  _spec->album_gain_q8=INT_MIN;
  _spec->nframes=OPF_TEST_FRAMES;
  _spec->amplitude=OPF_TEST_AMPL;
  _spec->frequency_hz=OPF_TEST_FREQ;
  _spec->garbage_packet_index=-1;
}

/*Decode a whole stream through op_read_float(), appending into a grown
   buffer. Returns the total sample count per channel, or a negative opusfile
   error code unchanged.*/
static int opf_drain_float(OggOpusFile *_of,float **_out,int *_cap){
  int total;
  int li;
  int nchannels;
  total=0;
  nchannels=op_channel_count(_of,-1);
  for(;;){
    float chunk[5760];
    int r;
    r=op_read_float(_of,chunk,(int)(sizeof(chunk)/sizeof(*chunk)),&li);
    if(r<0)return r;
    if(r==0)break;
    if((total+r)*nchannels>*_cap){
      int ncap;
      float *grown;
      ncap=*_cap? *_cap:2*5760;
      while(ncap<(total+r)*nchannels)ncap*=2;
      grown=(float *)realloc(*_out,(size_t)ncap*sizeof(float));
      CHECK(grown!=NULL);
      *_out=grown;
      *_cap=ncap;
    }
    memcpy(*_out+total*nchannels,chunk,
     (size_t)r*nchannels*sizeof(float));
    total+=r;
  }
  return total;
}

static int opf_drain_short(OggOpusFile *_of,opus_int16 **_out,int *_cap){
  int total;
  int li;
  int nchannels;
  total=0;
  nchannels=op_channel_count(_of,-1);
  for(;;){
    opus_int16 chunk[5760];
    int r;
    r=op_read(_of,chunk,(int)(sizeof(chunk)/sizeof(*chunk)),&li);
    if(r<0)return r;
    if(r==0)break;
    if((total+r)*nchannels>*_cap){
      int ncap;
      opus_int16 *grown;
      ncap=*_cap? *_cap:2*5760;
      while(ncap<(total+r)*nchannels)ncap*=2;
      grown=(opus_int16 *)realloc(*_out,(size_t)ncap*sizeof(opus_int16));
      CHECK(grown!=NULL);
      *_out=grown;
      *_cap=ncap;
    }
    memcpy(*_out+total*nchannels,chunk,
     (size_t)r*nchannels*sizeof(opus_int16));
    total+=r;
  }
  return total;
}

/*Every playable sample of a fixture: total encoded frames minus pre-skip is
   not used directly (the last packet's trimming differs); instead the test
   derives the expected count from two independent public decodes and only
   asserts they agree and that op_pcm_total() matches.*/

OPF_TEST(mono_interleaved_takeover_matches_default_float){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OggOpusFile *of;
  OpfCallbackCtx ctx;
  float *baseline;
  float *taken;
  int base_cap;
  int take_cap;
  int nbase;
  int ntake;
  base_cap=0;
  take_cap=0;
  baseline=NULL;
  taken=NULL;
  opf_default_spec(&spec,1);
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  /*Reference decode: no callback, pure library path.*/
  of=opf_fixture_open(&fx);
  nbase=opf_drain_float(of,&baseline,&base_cap);
  op_free(of);
  CHECK(nbase>0);

  /*Interleaved decode: even packets taken by the application, odd ones
     handed back to the library.*/
  of=opf_fixture_open(&fx);
  opf_callback_ctx_init(&ctx,OPF_TAKE_EVEN);
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  ntake=opf_drain_float(of,&taken,&take_cap);
  op_free(of);
  CHECK(ntake==nbase);

  /*The callback was offered every packet, and actually took about half.*/
  CHECK_EQ_INT(ctx.calls,OPF_TEST_FRAMES);
  CHECK(ctx.taken>0&&ctx.deferred>0);
  CHECK_EQ_INT(ctx.taken+ctx.deferred,ctx.calls);
  CHECK_EQ_INT(ctx.contract_violation,0);
  /*Float build of libopusfile must request float samples from the
     callback, per OP_DEC_FORMAT_FLOAT.*/
  CHECK_EQ_INT(ctx.saw_float_format,1);
  CHECK_EQ_INT(ctx.saw_short_format,0);
  CHECK_EQ_INT(ctx.last_nchannels,1);

  /*Same playback semantics: identical sample count and matching content.
     Both paths decode the same coded packets with the same configured
     decoder, so the float output must be bit-for-bit identical, not merely
     close.*/
  CHECK_EQ_INT(ntake,nbase);
  CHECK_EQ_INT(memcmp(baseline,taken,(size_t)nbase*sizeof(float)),0);

  free(baseline);
  free(taken);
  opf_fixture_clear(&fx);
}

OPF_TEST(stereo_interleaved_takeover_matches_default_float){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OggOpusFile *of;
  OpfCallbackCtx ctx;
  float *baseline;
  float *taken;
  int base_cap;
  int take_cap;
  int nbase;
  int ntake;
  base_cap=0;
  take_cap=0;
  baseline=NULL;
  taken=NULL;
  opf_default_spec(&spec,2);
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  of=opf_fixture_open(&fx);
  nbase=opf_drain_float(of,&baseline,&base_cap);
  op_free(of);
  CHECK(nbase>0);

  of=opf_fixture_open(&fx);
  opf_callback_ctx_init(&ctx,OPF_TAKE_ODD);
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  ntake=opf_drain_float(of,&taken,&take_cap);
  op_free(of);

  CHECK_EQ_INT(ntake,nbase);
  CHECK_EQ_INT(ctx.last_nchannels,2);
  CHECK_EQ_INT(ctx.contract_violation,0);
  CHECK_EQ_INT(memcmp(baseline,taken,(size_t)nbase*2*sizeof(float)),0);
  /*Both stereo channels carry the same fixture signal, so their energies
     must agree.*/
  CHECK_CLOSE(opf_rms(taken,ntake,2,0),opf_rms(taken,ntake,2,1),1e-6f);

  free(baseline);
  free(taken);
  opf_fixture_clear(&fx);
}

OPF_TEST(all_takeover_and_all_default_reach_same_eof){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OggOpusFile *of;
  OpfCallbackCtx ctx;
  float *all_taken;
  float *all_default;
  int take_cap;
  int def_cap;
  int ntake;
  int ndef;
  take_cap=0;
  def_cap=0;
  all_taken=NULL;
  all_default=NULL;
  opf_default_spec(&spec,1);
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  of=opf_fixture_open(&fx);
  opf_callback_ctx_init(&ctx,OPF_TAKE_ALL);
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  ntake=opf_drain_float(of,&all_taken,&take_cap);
  op_free(of);
  CHECK(ntake>0);
  CHECK_EQ_INT(ctx.deferred,0);
  CHECK_EQ_INT(ctx.taken,OPF_TEST_FRAMES);

  /*The publicly reported total length is determined by the container alone
     and so equals the number of playable samples every decode path yields.*/
  of=opf_fixture_open(&fx);
  CHECK_EQ_INT((int)op_pcm_total(of,-1),ntake);
  op_free(of);

  of=opf_fixture_open(&fx);
  opf_callback_ctx_init(&ctx,OPF_TAKE_NONE);
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  ndef=opf_drain_float(of,&all_default,&def_cap);
  op_free(of);
  CHECK_EQ_INT(ndef,ntake);
  CHECK_EQ_INT(ctx.taken,0);
  CHECK_EQ_INT(ctx.deferred,OPF_TEST_FRAMES);
  CHECK_EQ_INT(memcmp(all_taken,all_default,(size_t)ntake*sizeof(float)),0);

  /*A subsequent read on a fully drained stream reports EOF (0), not an
     error, regardless of which path decoded the last packet.*/
  of=opf_fixture_open(&fx);
  opf_callback_ctx_init(&ctx,OPF_TAKE_EVEN);
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  {
    float tail[16];
    int li;
    int r;
    do{
      r=op_read_float(of,tail,(int)(sizeof(tail)/sizeof(*tail)),&li);
      CHECK(r>=0);
    }while(r>0);
    r=op_read_float(of,tail,(int)(sizeof(tail)/sizeof(*tail)),&li);
    CHECK_EQ_INT(r,0);
  }
  op_free(of);

  free(all_taken);
  free(all_default);
  opf_fixture_clear(&fx);
}

/*The 16-bit API applies the same float->short conversion after either
   decoding path. Dithering is disabled through the public switch so the
   comparison is deterministic.*/
OPF_TEST(interleaved_takeover_matches_default_short){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OggOpusFile *of;
  OpfCallbackCtx ctx;
  opus_int16 *baseline;
  opus_int16 *taken;
  int base_cap;
  int take_cap;
  int nbase;
  int ntake;
  base_cap=0;
  take_cap=0;
  baseline=NULL;
  taken=NULL;
  opf_default_spec(&spec,1);
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  of=opf_fixture_open(&fx);
  op_set_dither_enabled(of,0);
  nbase=opf_drain_short(of,&baseline,&base_cap);
  op_free(of);
  CHECK(nbase>0);

  of=opf_fixture_open(&fx);
  op_set_dither_enabled(of,0);
  opf_callback_ctx_init(&ctx,OPF_TAKE_EVEN);
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  ntake=opf_drain_short(of,&taken,&take_cap);
  op_free(of);

  CHECK_EQ_INT(ntake,nbase);
  CHECK_EQ_INT(memcmp(baseline,taken,(size_t)nbase*sizeof(opus_int16)),0);
  CHECK_EQ_INT(ctx.contract_violation,0);

  free(baseline);
  free(taken);
  opf_fixture_clear(&fx);
}

/*Float and 16-bit reads of the same stream must describe the same audio.
   With dithering off, each short sample is the clamped, rounded value of
   32768 * float sample (documented nominal ranges: floats in [-1,1],
   shorts in [-32768,32767]).*/
OPF_TEST(float_and_short_outputs_share_playback_level){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OggOpusFile *of;
  float *fout;
  opus_int16 *sout;
  int fcap;
  int scap;
  int nf;
  int ns;
  int i;
  fcap=0;
  scap=0;
  fout=NULL;
  sout=NULL;
  opf_default_spec(&spec,1);
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  of=opf_fixture_open(&fx);
  nf=opf_drain_float(of,&fout,&fcap);
  op_free(of);
  of=opf_fixture_open(&fx);
  op_set_dither_enabled(of,0);
  ns=opf_drain_short(of,&sout,&scap);
  op_free(of);
  CHECK_EQ_INT(ns,nf);

  for(i=0;i<nf;i++){
    long scaled;
    long actual;
    scaled=lroundf(32768.0f*fout[i]);
    if(scaled>32767)scaled=32767;
    if(scaled<-32768)scaled=-32768;
    actual=(long)sout[i];
    CHECK(actual==scaled||actual==scaled-1||actual==scaled+1);
  }
  /*Energy correspondence in dB must be tight once both are expressed in
     float units.*/
  {
    double short_rms;
    short_rms=opf_rms_short(sout,ns,1,0)/32768.0;
    CHECK_CLOSE((float)short_rms,(float)opf_rms(fout,nf,1,0),0.005f);
  }

  free(fout);
  free(sout);
  opf_fixture_clear(&fx);
}

/*A libopus error returned by the callback carries the same public meaning
   as a genuine corrupt packet: the next op_read*() fails with
   OP_EBADPACKET, through either the float or the 16-bit read API.*/
OPF_TEST(callback_error_surfaces_as_op_ebadpacket){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OggOpusFile *of;
  OpfCallbackCtx ctx;
  float fchunk[1920];
  opus_int16 schunk[1920];
  int li;
  int r;
  opf_default_spec(&spec,1);
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  of=opf_fixture_open(&fx);
  opf_callback_ctx_init(&ctx,OPF_TAKE_ALL);
  ctx.fail_at_call=1;
  ctx.fail_code=OPUS_INVALID_PACKET;
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  r=op_read_float(of,fchunk,(int)(sizeof(fchunk)/sizeof(*fchunk)),&li);
  CHECK_EQ_INT(r,OP_EBADPACKET);
  op_free(of);

  /*Identical propagation through the 16-bit read entry point.*/
  of=opf_fixture_open(&fx);
  opf_callback_ctx_init(&ctx,OPF_TAKE_ALL);
  ctx.fail_at_call=1;
  ctx.fail_code=OPUS_INVALID_PACKET;
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  r=op_read(of,schunk,(int)(sizeof(schunk)/sizeof(*schunk)),&li);
  CHECK_EQ_INT(r,OP_EBADPACKET);
  op_free(of);

  /*A positive return value outside the documented set is rejected the same
     way; the contract only allows 0 and OP_DEC_USE_DEFAULT as non-negative
     statuses.*/
  of=opf_fixture_open(&fx);
  op_set_decode_callback(of,opf_illegal_positive_cb,NULL);
  r=op_read_float(of,fchunk,(int)(sizeof(fchunk)/sizeof(*fchunk)),&li);
  CHECK_EQ_INT(r,OP_EBADPACKET);
  op_free(of);

  opf_fixture_clear(&fx);
}

/*The default path itself maps a corrupt packet to OP_EBADPACKET, proving
   the callback's propagated error has the *same meaning* as the library's
   own decode failure rather than a distinct callback-only code.
   The fixture synthesizes a packet that libopus rejects with
   OPUS_INVALID_PACKET outright, so concealment cannot mask the failure.*/
OPF_TEST(default_decode_error_is_also_ebadpacket){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OggOpusFile *of;
  OpfCallbackCtx ctx;
  float fchunk[1920];
  opus_int16 schunk[1920];
  int li;
  int r;
  opf_default_spec(&spec,1);
  spec.garbage_packet_index=2;
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  of=opf_fixture_open(&fx);
  opf_callback_ctx_init(&ctx,OPF_TAKE_NONE);
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  /*Drain the valid packets ahead of the corrupt one.*/
  do{
    r=op_read_float(of,fchunk,(int)(sizeof(fchunk)/sizeof(*fchunk)),&li);
    CHECK(r>=0);
  }while(r>0&&ctx.calls<spec.garbage_packet_index);
  /*The next decode attempt is the library rejecting its own packet.*/
  r=op_read_float(of,fchunk,(int)(sizeof(fchunk)/sizeof(*fchunk)),&li);
  CHECK_EQ_INT(r,OP_EBADPACKET);
  op_free(of);

  /*Same packet, same public failure through the 16-bit API.*/
  of=opf_fixture_open(&fx);
  opf_callback_ctx_init(&ctx,OPF_TAKE_NONE);
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  do{
    r=op_read(of,schunk,(int)(sizeof(schunk)/sizeof(*schunk)),&li);
    CHECK(r>=0);
  }while(r>0&&ctx.calls<spec.garbage_packet_index);
  r=op_read(of,schunk,(int)(sizeof(schunk)/sizeof(*schunk)),&li);
  CHECK_EQ_INT(r,OP_EBADPACKET);
  op_free(of);
  opf_fixture_clear(&fx);
}

/*A read buffer smaller than one packet forces opusfile through its
   internal scratch buffer. The interleave path must still produce exactly
   the default-path output.*/
OPF_TEST(tiny_user_buffer_preserves_takeover_equivalence){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OggOpusFile *of;
  OpfCallbackCtx ctx;
  float base_acc[5760*OPF_TEST_FRAMES];
  float take_acc[5760*OPF_TEST_FRAMES];
  int nbase;
  int ntake;
  int li;
  int r;
  opf_default_spec(&spec,1);
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  of=opf_fixture_open(&fx);
  nbase=0;
  do{
    r=op_read_float(of,base_acc+nbase,7,&li);
    CHECK(r>=0);
    nbase+=r;
  }while(r>0);
  op_free(of);

  of=opf_fixture_open(&fx);
  opf_callback_ctx_init(&ctx,OPF_TAKE_EVEN);
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  ntake=0;
  do{
    r=op_read_float(of,take_acc+ntake,7,&li);
    CHECK(r>=0);
    ntake+=r;
  }while(r>0);
  op_free(of);

  CHECK_EQ_INT(ntake,nbase);
  CHECK_EQ_INT(memcmp(base_acc,take_acc,(size_t)nbase*sizeof(float)),0);
  opf_fixture_clear(&fx);
}

/*The link index handed to the callback matches the link reported by the
   public read API.*/
OPF_TEST(callback_link_index_matches_public_link){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OggOpusFile *of;
  OpfCallbackCtx ctx;
  float chunk[5760];
  int public_li;
  int r;
  opf_default_spec(&spec,2);
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);
  of=opf_fixture_open(&fx);
  opf_callback_ctx_init(&ctx,OPF_TAKE_EVEN);
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  public_li=-99;
  do{
    r=op_read_float(of,chunk,(int)(sizeof(chunk)/sizeof(*chunk)),&public_li);
    CHECK(r>=0);
  }while(r>0);
  op_free(of);
  CHECK_EQ_INT(ctx.calls,OPF_TEST_FRAMES);
  CHECK_EQ_INT(ctx.last_link,public_li);
  CHECK_EQ_INT(public_li,0);
  opf_fixture_clear(&fx);
}
