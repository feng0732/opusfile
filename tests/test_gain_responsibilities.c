/********************************************************************
 *                                                                  *
 * Decode-callback takeover tests, part 2: gain responsibilities.   *
 *                                                                  *
 * The public header assigns three distinct responsibilities:       *
 *  - header gain:   OpusHead.output_gain, applied by default,       *
 *                   scale = 10^(g/(20*256));                       *
 *  - tag gains:     R128_ALBUM_GAIN / R128_TRACK_GAIN, added to    *
 *                   the header gain when the matching gain type    *
 *                   is selected;                                    *
 *  - application:   op_set_gain_offset() offset, with one of        *
 *                   OP_HEADER_GAIN / OP_ALBUM_GAIN / OP_TRACK_GAIN *
 *                   / OP_ABSOLUTE_GAIN selecting what the offset is *
 *                   relative to; the total is clamped to            *
 *                   [-32768,32767]/256 dB before application.      *
 *                                                                  *
 * The expectations below use only that published formula and the   *
 * nominal output ranges of the read APIs. They never compare        *
 * against libopusfile's internal gain variables, and the takeover  *
 * and default paths are always checked against each other so that   *
 * sharing an internal numeric path is never treated as proof of    *
 * correctness: both paths must independently match the external    *
 * acoustic prediction.                                             *
 *                                                                  *
 ********************************************************************/
#include "opf_test_callbacks.h"
#include "opf_test_fixtures.h"
#include "opf_test_harness.h"

#include <limits.h>

#include <opus/opus_multistream.h>

#define OPF_G_FRAMES 12
#define OPF_G_AMPL   0.20f
#define OPF_G_FREQ   330.0f
/*Q8 dB units for ~6 dB and ~12 dB steps. Q8 cannot represent these
   exactly (6.0206 dB -> 1541.27/256), so the tests always compare against
   the same pow(10, g/(20*256)) formula the public header publishes, rather
   than against hard-coded factors of two.*/
#define OPF_GAIN_6DB_Q8 (1541)
#define OPF_GAIN_12DB_Q8 (3083)
#define OPF_GAIN_NEG_6DB_Q8 (-1541)

static void opf_gain_spec(OpfFixtureSpec *_spec,int _channels,
 int _header_q8,int _track_q8,int _album_q8){
  memset(_spec,0,sizeof(*_spec));
  _spec->channels=_channels;
  _spec->header_gain_q8=_header_q8;
  _spec->track_gain_q8=_track_q8;
  _spec->album_gain_q8=_album_q8;
  _spec->nframes=OPF_G_FRAMES;
  _spec->amplitude=OPF_G_AMPL;
  _spec->frequency_hz=OPF_G_FREQ;
  _spec->garbage_packet_index=-1;
}

/*Predicted linear scale for a Q8 dB gain, taken straight from the public
   header documentation: pow(10, g/(20*256)).*/
static float opf_predicted_scale(int _gain_q8){
  return powf(10.0f,(float)_gain_q8/(20.0f*256.0f));
}

typedef struct OpfDecoded{
  float      *f;
  int         nf;
  opus_int16 *s;
  int         ns;
  int         nchannels;
} OpfDecoded;

static void opf_decode_both_formats(const OpfFixture *_fx,
 int _use_callback,OpfTakeMode _mode,int _gain_type,int _gain_offset,
 OpfDecoded *_out){
  OggOpusFile *of;
  OpfCallbackCtx ctx;
  int cap;
  int li;
  int r;
  cap=0;
  _out->f=NULL;
  _out->s=NULL;
  _out->nf=0;
  _out->ns=0;
  {
    OggOpusFile *probe;
    probe=opf_fixture_open(_fx);
    _out->nchannels=op_channel_count(probe,-1);
    op_free(probe);
  }

  of=opf_fixture_open(_fx);
  if(_gain_type>=0)CHECK_EQ_INT(op_set_gain_offset(of,_gain_type,_gain_offset),0);
  if(_use_callback){
    opf_callback_ctx_init(&ctx,_mode);
    op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  }
  for(;;){
    float chunk[5760];
    r=op_read_float(of,chunk,(int)(sizeof(chunk)/sizeof(*chunk)),&li);
    if(r<0){
      fprintf(stderr,"unexpected float read error %d\n",r);
      abort();
    }
    if(r==0)break;
    if((_out->nf+r)*_out->nchannels>cap){
      int ncap;
      float *grown;
      ncap=cap?cap:2*5760;
      while(ncap<(_out->nf+r)*_out->nchannels)ncap*=2;
      grown=(float *)realloc(_out->f,(size_t)ncap*sizeof(float));
      CHECK(grown!=NULL);
      _out->f=grown;
      cap=ncap;
    }
    memcpy(_out->f+_out->nf*_out->nchannels,chunk,
     (size_t)r*_out->nchannels*sizeof(float));
    _out->nf+=r;
  }
  op_free(of);

  of=opf_fixture_open(_fx);
  op_set_dither_enabled(of,0);
  if(_gain_type>=0)CHECK_EQ_INT(op_set_gain_offset(of,_gain_type,_gain_offset),0);
  if(_use_callback){
    opf_callback_ctx_init(&ctx,_mode);
    op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  }
  cap=0;
  for(;;){
    opus_int16 chunk[5760];
    r=op_read(of,chunk,(int)(sizeof(chunk)/sizeof(*chunk)),&li);
    if(r<0){
      fprintf(stderr,"unexpected short read error %d\n",r);
      abort();
    }
    if(r==0)break;
    if((_out->ns+r)*_out->nchannels>cap){
      int ncap;
      opus_int16 *grown;
      ncap=cap?cap:2*5760;
      while(ncap<(_out->ns+r)*_out->nchannels)ncap*=2;
      grown=(opus_int16 *)realloc(_out->s,(size_t)ncap*sizeof(opus_int16));
      CHECK(grown!=NULL);
      _out->s=grown;
      cap=ncap;
    }
    memcpy(_out->s+_out->ns*_out->nchannels,chunk,
     (size_t)r*_out->nchannels*sizeof(opus_int16));
    _out->ns+=r;
  }
  op_free(of);
  CHECK_EQ_INT(_out->nf,_out->ns);
}

static void opf_decoded_clear(OpfDecoded *_d){
  free(_d->f);
  free(_d->s);
  _d->f=NULL;
  _d->s=NULL;
}

/*Header gain responsibility: with no tag and no application offset, the
  output level of both paths follows the header's published dB value.*/
OPF_TEST(header_gain_sets_baseline_level_in_both_paths){
  OpfFixture fx0;
  OpfFixture fx6;
  OpfFixtureSpec spec;
  OpfDecoded d0_default;
  OpfDecoded d0_take;
  OpfDecoded d6_default;
  OpfDecoded d6_take;
  double rms0;
  double rms6d;
  double rms6t;
  float predicted;

  opf_gain_spec(&spec,1,0,INT_MIN,INT_MIN);
  CHECK_EQ_INT(opf_fixture_build(&fx0,&spec),0);
  opf_gain_spec(&spec,1,OPF_GAIN_6DB_Q8,INT_MIN,INT_MIN);
  CHECK_EQ_INT(opf_fixture_build(&fx6,&spec),0);

  opf_decode_both_formats(&fx0,0,OPF_TAKE_NONE,-1,0,&d0_default);
  opf_decode_both_formats(&fx0,1,OPF_TAKE_EVEN,-1,0,&d0_take);
  opf_decode_both_formats(&fx6,0,OPF_TAKE_NONE,-1,0,&d6_default);
  opf_decode_both_formats(&fx6,1,OPF_TAKE_EVEN,-1,0,&d6_take);

  CHECK_EQ_INT(d0_default.nf,d0_take.nf);
  CHECK_EQ_INT(d6_default.nf,d6_take.nf);

  /*Takeover and default agree exactly for each fixture.*/
  CHECK_EQ_INT(memcmp(d0_default.f,d0_take.f,
   (size_t)d0_default.nf*sizeof(float)),0);
  CHECK_EQ_INT(memcmp(d6_default.f,d6_take.f,
   (size_t)d6_default.nf*sizeof(float)),0);
  CHECK_EQ_INT(memcmp(d0_default.s,d0_take.s,
   (size_t)d0_default.ns*sizeof(opus_int16)),0);
  CHECK_EQ_INT(memcmp(d6_default.s,d6_take.s,
   (size_t)d6_default.ns*sizeof(opus_int16)),0);

  /*The externally predicted ratio (the header's pow(10,...) formula, which
     is ~2 for a 6 dB Q8 step) explains the level change in both paths and
     both sample formats.*/
  predicted=opf_predicted_scale(OPF_GAIN_6DB_Q8);
  CHECK_CLOSE(predicted,2.0f,0.001f);
  rms0=opf_rms(d0_default.f,d0_default.nf,1,0);
  rms6d=opf_rms(d6_default.f,d6_default.nf,1,0);
  rms6t=opf_rms(d6_take.f,d6_take.nf,1,0);
  CHECK(rms0>0.0);
  CHECK_CLOSE((float)(rms6d/rms0),predicted,OPF_ENERGY_TOL);
  CHECK_CLOSE((float)(rms6t/rms0),predicted,OPF_ENERGY_TOL);
  {
    double s0;
    double s6;
    s0=opf_rms_short(d0_default.s,d0_default.ns,1,0);
    s6=opf_rms_short(d6_default.s,d6_default.ns,1,0);
    CHECK_CLOSE((float)(s6/s0),predicted,OPF_ENERGY_TOL);
  }
  /*The public header reports exactly the gain that was written.*/
  {
    OggOpusFile *of;
    of=opf_fixture_open(&fx6);
    CHECK_EQ_INT(op_head(of,-1)->output_gain,OPF_GAIN_6DB_Q8);
    op_free(of);
  }

  opf_decoded_clear(&d0_default);
  opf_decoded_clear(&d0_take);
  opf_decoded_clear(&d6_default);
  opf_decoded_clear(&d6_take);
  opf_fixture_clear(&fx0);
  opf_fixture_clear(&fx6);
}

/*Tag gain responsibility: R128_TRACK_GAIN is ignored under the default
  header-gain mode, and added to the header gain under OP_TRACK_GAIN.*/
OPF_TEST(track_tag_gain_is_added_under_track_mode_only){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OpfDecoded header_mode;
  OpfDecoded track_mode;
  OpfDecoded track_mode_take;
  OggOpusFile *of;
  int tag_q8;
  double rms_header;
  double rms_track;
  float predicted_delta;

  /*header +6 dB, tag adds another +6 dB.*/
  opf_gain_spec(&spec,1,OPF_GAIN_6DB_Q8,OPF_GAIN_6DB_Q8,INT_MIN);
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  of=opf_fixture_open(&fx);
  CHECK_EQ_INT(opus_tags_get_track_gain(op_tags(of,-1),&tag_q8),0);
  CHECK_EQ_INT(tag_q8,OPF_GAIN_6DB_Q8);
  op_free(of);

  /*Default mode: only the header gain applies.*/
  opf_decode_both_formats(&fx,0,OPF_TAKE_NONE,OP_HEADER_GAIN,0,&header_mode);
  /*Track mode: header + tag.*/
  opf_decode_both_formats(&fx,0,OPF_TAKE_NONE,OP_TRACK_GAIN,0,&track_mode);
  /*Same track mode but with interleaved takeover.*/
  opf_decode_both_formats(&fx,1,OPF_TAKE_ODD,OP_TRACK_GAIN,0,
   &track_mode_take);

  rms_header=opf_rms(header_mode.f,header_mode.nf,1,0);
  rms_track=opf_rms(track_mode.f,track_mode.nf,1,0);
  /*The tag contributes a further factor of two on top of the header gain.*/
  predicted_delta=opf_predicted_scale(OPF_GAIN_6DB_Q8);
  CHECK_CLOSE((float)(rms_track/rms_header),predicted_delta,OPF_ENERGY_TOL);

  /*Takeover under track mode matches the library-only track-mode decode,
     proving the tag-derived gain reaches the packets the app decodes.*/
  CHECK_EQ_INT(memcmp(track_mode.f,track_mode_take.f,
   (size_t)track_mode.nf*sizeof(float)),0);
  CHECK_EQ_INT(memcmp(track_mode.s,track_mode_take.s,
   (size_t)track_mode.ns*sizeof(opus_int16)),0);

  opf_decoded_clear(&header_mode);
  opf_decoded_clear(&track_mode);
  opf_decoded_clear(&track_mode_take);
  opf_fixture_clear(&fx);
}

/*Album gain follows the same add-on rule under OP_ALBUM_GAIN.*/
OPF_TEST(album_tag_gain_is_added_under_album_mode){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OpfDecoded header_mode;
  OpfDecoded album_mode;
  OggOpusFile *of;
  int album_q8;
  double rms_header;
  double rms_album;

  opf_gain_spec(&spec,1,0,INT_MIN,OPF_GAIN_6DB_Q8);
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);
  of=opf_fixture_open(&fx);
  CHECK_EQ_INT(opus_tags_get_album_gain(op_tags(of,-1),&album_q8),0);
  CHECK_EQ_INT(album_q8,OPF_GAIN_6DB_Q8);
  op_free(of);

  opf_decode_both_formats(&fx,0,OPF_TAKE_NONE,OP_HEADER_GAIN,0,&header_mode);
  opf_decode_both_formats(&fx,1,OPF_TAKE_ALL,OP_ALBUM_GAIN,0,&album_mode);

  rms_header=opf_rms(header_mode.f,header_mode.nf,1,0);
  rms_album=opf_rms(album_mode.f,album_mode.nf,1,0);
  CHECK_CLOSE((float)(rms_album/rms_header),
   opf_predicted_scale(OPF_GAIN_6DB_Q8),OPF_ENERGY_TOL);

  opf_decoded_clear(&header_mode);
  opf_decoded_clear(&album_mode);
  opf_fixture_clear(&fx);
}

/*Application gain responsibility: the offset is relative to the chosen
  gain type, and OP_ABSOLUTE_GAIN ignores header/tag gains entirely.*/
OPF_TEST(application_offset_and_absolute_gain_responsibilities){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OpfDecoded baseline;
  OpfDecoded offset_header;
  OpfDecoded absolute;
  OpfDecoded absolute_take;
  double rms_base;
  double rms_off;
  double rms_abs;

  /*+6 dB in the header; the app then steers the total explicitly.*/
  opf_gain_spec(&spec,1,OPF_GAIN_6DB_Q8,OPF_GAIN_6DB_Q8,INT_MIN);
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  opf_decode_both_formats(&fx,0,OPF_TAKE_NONE,OP_HEADER_GAIN,0,&baseline);
  /*App offsets the header-relative total by -6 dB, canceling the header.*/
  opf_decode_both_formats(&fx,0,OPF_TAKE_NONE,OP_HEADER_GAIN,
   OPF_GAIN_NEG_6DB_Q8,&offset_header);
  /*Absolute -6 dB: header and tag are both disregarded.*/
  opf_decode_both_formats(&fx,0,OPF_TAKE_NONE,OP_ABSOLUTE_GAIN,
   OPF_GAIN_NEG_6DB_Q8,&absolute);
  opf_decode_both_formats(&fx,1,OPF_TAKE_EVEN,OP_ABSOLUTE_GAIN,
   OPF_GAIN_NEG_6DB_Q8,&absolute_take);

  rms_base=opf_rms(baseline.f,baseline.nf,1,0);
  rms_off=opf_rms(offset_header.f,offset_header.nf,1,0);
  rms_abs=opf_rms(absolute.f,absolute.nf,1,0);

  /*Header+(-6 dB offset) == unity, i.e. half the +6 dB baseline level.*/
  CHECK_CLOSE((float)(rms_off/rms_base),
   opf_predicted_scale(OPF_GAIN_NEG_6DB_Q8),OPF_ENERGY_TOL);
  /*Absolute -6 dB relative to the same +6 dB baseline is a quarter level
     (two times -6 dB).*/
  CHECK_CLOSE((float)(rms_abs/rms_base),
   opf_predicted_scale(2*OPF_GAIN_NEG_6DB_Q8),OPF_ENERGY_TOL);
  /*Takeover honors the absolute application gain identically.*/
  CHECK_EQ_INT(memcmp(absolute.f,absolute_take.f,
   (size_t)absolute.nf*sizeof(float)),0);

  /*Invalid gain types are rejected publicly and leave no decode output
     dependency on internal state.*/
  {
    OggOpusFile *of;
    of=opf_fixture_open(&fx);
    CHECK_EQ_INT(op_set_gain_offset(of,4242,0),OP_EINVAL);
    op_free(of);
  }

  opf_decoded_clear(&baseline);
  opf_decoded_clear(&offset_header);
  opf_decoded_clear(&absolute);
  opf_decoded_clear(&absolute_take);
  opf_fixture_clear(&fx);
}

/*After clipping and float->short conversion the final loudness is still
  explainable from the documented total gain and the nominal short range.
  A large positive gain drives the 16-bit output into saturation while the
  float output is allowed to exceed its nominal [-1,1] range.*/
OPF_TEST(clipping_and_format_conversion_keep_level_explainable){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OpfDecoded unity;
  OpfDecoded loud;
  OpfDecoded loud_take;
  int i;
  int saturated;
  int over_unity_float;
  float predicted;

  opf_gain_spec(&spec,1,0,INT_MIN,INT_MIN);
  spec.amplitude=0.45f;
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  opf_decode_both_formats(&fx,0,OPF_TAKE_NONE,OP_ABSOLUTE_GAIN,0,&unity);
  /*+12 dB -> factor four; 0.45*4 = 1.8, well past the short full-scale.*/
  opf_decode_both_formats(&fx,0,OPF_TAKE_NONE,OP_ABSOLUTE_GAIN,
   OPF_GAIN_12DB_Q8,&loud);
  opf_decode_both_formats(&fx,1,OPF_TAKE_EVEN,OP_ABSOLUTE_GAIN,
   OPF_GAIN_12DB_Q8,&loud_take);

  predicted=opf_predicted_scale(OPF_GAIN_12DB_Q8);
  CHECK_CLOSE(predicted,4.0f,0.001f);
  /*Float path: no hard clip at 1.0; the gain remains audibly present.*/
  over_unity_float=0;
  for(i=0;i<loud.nf;i++)if(fabsf(loud.f[i])>1.0f)over_unity_float++;
  CHECK(over_unity_float>0);
  /*The ratio of non-saturated regions still tracks the predicted factor
     against the unity-gain decode.*/
  CHECK_CLOSE(opf_peak_float(loud.f,loud.nf)/
   opf_peak_float(unity.f,unity.nf),predicted,OPF_ENERGY_TOL);

  /*Short path: samples are clamped into the documented [-32768,32767].*/
  saturated=0;
  for(i=0;i<loud.ns;i++){
    if(loud.s[i]==32767||loud.s[i]==-32768)saturated++;
  }
  CHECK(saturated>0);
  CHECK(opf_peak_short_abs(loud.s,loud.ns)<=32768);

  /*Takeover and default give byte-identical clipped short output and
     identical float output: clipping is a property of the playback
     semantics, not of which entity invoked the decoder.*/
  CHECK_EQ_INT(memcmp(loud.f,loud_take.f,
   (size_t)loud.nf*sizeof(float)),0);
  CHECK_EQ_INT(memcmp(loud.s,loud_take.s,
   (size_t)loud.ns*sizeof(opus_int16)),0);

  /*Every saturated short corresponds to a float whose scaled magnitude
     reaches the short full scale.*/
  for(i=0;i<loud.ns;i++){
    if(loud.s[i]==32767)CHECK(loud.f[i]*32768.0f>=32767.0f-1.0f);
    if(loud.s[i]==-32768)CHECK(loud.f[i]*32768.0f<=-32768.0f+1.0f);
  }

  opf_decoded_clear(&unity);
  opf_decoded_clear(&loud);
  opf_decoded_clear(&loud_take);
  opf_fixture_clear(&fx);
}

/*The documented total-gain clamp at [-32768,32767]/256 dB means an
  extreme offset cannot drive the 16-bit output beyond its range or the
  float result toward infinities.*/
OPF_TEST(extreme_gain_is_clamped_and_output_stays_finite){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OpfDecoded huge;
  int i;
  opf_gain_spec(&spec,1,0,INT_MIN,INT_MIN);
  spec.amplitude=0.3f;
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  opf_decode_both_formats(&fx,1,OPF_TAKE_ALL,OP_ABSOLUTE_GAIN,30000,&huge);
  for(i=0;i<huge.nf;i++){
    CHECK(isfinite(huge.f[i]));
    CHECK(huge.s[i]>=-32768&&huge.s[i]<=32767);
  }
  /*At the clamp ceiling the short output must be saturating, which is the
     audible consequence predicted by the documented clamp.*/
  CHECK(opf_peak_short_abs(huge.s,huge.ns)==32768);
  opf_decoded_clear(&huge);
  opf_fixture_clear(&fx);
}

/*An application that bypasses the configured decoder gain while taking
  packets over breaks the playback-level contract: the missing header gain
  becomes measurable. This pins down *why* a conforming callback must keep
  using the decoder (and its configured gain) rather than swapping in an
  unconfigured one.*/
OPF_TEST(bypassing_decoder_gain_breaks_predicted_level){
  OpfFixture fx;
  OpfFixtureSpec spec;
  OggOpusFile *of;
  OpfCallbackCtx ctx;
  float *contract;
  float *bypassed;
  int cap_c;
  int cap_b;
  int nc;
  int nb;
  int li;
  int r;
  cap_c=0;
  cap_b=0;
  nc=0;
  nb=0;
  contract=NULL;
  bypassed=NULL;
  opf_gain_spec(&spec,1,OPF_GAIN_6DB_Q8,INT_MIN,INT_MIN);
  CHECK_EQ_INT(opf_fixture_build(&fx,&spec),0);

  of=opf_fixture_open(&fx);
  for(;;){
    float chunk[5760];
    r=op_read_float(of,chunk,5760,&li);
    if(r<=0)break;
    if((nc+r)>cap_c){
      int ncap=cap_c?cap_c:2*5760;
      while(ncap<nc+r)ncap*=2;
      contract=realloc(contract,(size_t)ncap*sizeof(float));
      CHECK(contract!=NULL);
      cap_c=ncap;
    }
    memcpy(contract+nc,chunk,(size_t)r*sizeof(float));
    nc+=r;
  }
  op_free(of);

  of=opf_fixture_open(&fx);
  opf_callback_ctx_init(&ctx,OPF_TAKE_ALL);
  ctx.bypass_decoder_gain=1;
  op_set_decode_callback(of,opf_test_decode_cb,&ctx);
  nb=0;
  for(;;){
    float chunk[5760];
    r=op_read_float(of,chunk,5760,&li);
    if(r<=0)break;
    if((nb+r)>cap_b){
      int ncap=cap_b?cap_b:2*5760;
      while(ncap<nb+r)ncap*=2;
      bypassed=realloc(bypassed,(size_t)ncap*sizeof(float));
      CHECK(bypassed!=NULL);
      cap_b=ncap;
    }
    memcpy(bypassed+nb,chunk,(size_t)r*sizeof(float));
    nb+=r;
  }
  op_free(of);
  CHECK_EQ_INT(nb,nc);

  /*The bypassed decode is 6 dB quieter (half the level): exactly the
     header gain it failed to apply.*/
  CHECK_CLOSE(opf_rms(contract,nc,1,0)/opf_rms(bypassed,nb,1,0),
   opf_predicted_scale(OPF_GAIN_6DB_Q8),OPF_ENERGY_TOL);
  /*And it fails the equality that the conforming interleaved path satisfies
     elsewhere, so this is a meaningful semantic difference, not noise.*/
  CHECK(memcmp(contract,bypassed,(size_t)nc*sizeof(float))!=0);

  free(contract);
  free(bypassed);
  opf_fixture_clear(&fx);
}
