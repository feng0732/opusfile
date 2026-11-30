/********************************************************************
 *                                                                  *
 * Test fixtures for the libopusfile decode-callback test suite.    *
 *                                                                  *
 ********************************************************************/
#include "opf_test_fixtures.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <opus/opus_multistream.h>

#ifndef OPF_PRE_SKIP
/*A fixed, small pre-skip so the first playable granule positions are known
   to the tests without reading any internal state.
  312/48000 s = 6.5 ms, a legal pre-skip for 48 kHz Opus.*/
#define OPF_PRE_SKIP (312)
#endif

typedef struct OpfByteBuffer{
  unsigned char *data;
  long           len;
  long           cap;
} OpfByteBuffer;

static void opf_byte_buffer_init(OpfByteBuffer *_b){
  _b->data=NULL;
  _b->len=0;
  _b->cap=0;
}

static int opf_byte_buffer_append(OpfByteBuffer *_b,
 const unsigned char *_p,long _n){
  long new_cap;
  unsigned char *grown;
  if(_n<0)return EINVAL;
  if(_b->len+_n<=_b->cap){
    memcpy(_b->data+_b->len,_p,_n);
    _b->len+=_n;
    return 0;
  }
  new_cap=_b->cap? _b->cap:4096;
  while(new_cap<_b->len+_n){
    if(new_cap>LONG_MAX/2)return ENOMEM;
    new_cap*=2;
  }
  grown=(unsigned char *)realloc(_b->data,(size_t)new_cap);
  if(grown==NULL)return ENOMEM;
  _b->data=grown;
  _b->cap=new_cap;
  memcpy(_b->data+_b->len,_p,_n);
  _b->len+=_n;
  return 0;
}

static void opf_byte_buffer_clear(OpfByteBuffer *_b){
  free(_b->data);
  _b->data=NULL;
  _b->len=0;
  _b->cap=0;
}

/*Drain every currently available page of an ogg_stream_state into _out.
  libogg computes the Ogg CRC for us, which makes the pages acceptable to
   libopusfile.*/
static int opf_ogg_flush(OpfByteBuffer *_out,ogg_stream_state *_os){
  ogg_page og;
  while(ogg_stream_flush(_os,&og)){
    int rc;
    rc=opf_byte_buffer_append(_out,og.header,og.header_len);
    if(rc!=0)return rc;
    rc=opf_byte_buffer_append(_out,og.body,og.body_len);
    if(rc!=0)return rc;
  }
  return 0;
}

static int opf_put_le16(unsigned char *_p,opus_int32 _x){
  _p[0]=(unsigned char)(_x&0xFF);
  _p[1]=(unsigned char)((_x>>8)&0xFF);
  return 2;
}

static int opf_put_le32(unsigned char *_p,opus_uint32 _x){
  _p[0]=(unsigned char)(_x&0xFF);
  _p[1]=(unsigned char)((_x>>8)&0xFF);
  _p[2]=(unsigned char)((_x>>16)&0xFF);
  _p[3]=(unsigned char)((_x>>24)&0xFF);
  return 4;
}

/*Serialize the 19-byte OpusHead for mapping family 0 (mono or stereo).*/
static int opf_build_head(unsigned char *_head,const OpfFixtureSpec *_spec){
  opus_int32 gain;
  memcpy(_head,"OpusHead",8);
  _head[8]=1;                                   /*version*/
  _head[9]=(unsigned char)_spec->channels;
  opf_put_le16(_head+10,OPF_PRE_SKIP);
  opf_put_le32(_head+12,48000);
  gain=(opus_int32)_spec->header_gain_q8;
  opf_put_le16(_head+16,gain);
  _head[18]=0;                                  /*mapping family 0*/
  return 19;
}

/*Append one "NAME=value" Vorbis comment, returning the number of bytes added
   to _tags, or -1 if the fixed buffer would overflow.*/
static int opf_add_comment(unsigned char *_tags,int _cap,int _pos,
 const char *_name,long _value_q8){
  char text[48];
  int  text_len;
  text_len=snprintf(text,sizeof(text),"%s=%ld",_name,(long)_value_q8);
  if(text_len<=0||text_len>=(int)sizeof(text))return -1;
  if(_pos+4+text_len>_cap)return -1;
  _tags[_pos++]=(unsigned char)(text_len&0xFF);
  _tags[_pos++]=(unsigned char)((text_len>>8)&0xFF);
  _tags[_pos++]=(unsigned char)((text_len>>16)&0xFF);
  _tags[_pos++]=(unsigned char)((text_len>>24)&0xFF);
  memcpy(_tags+_pos,text,(size_t)text_len);
  return 4+text_len;
}

/*Serialize an OpusTags packet carrying the encoder string and the requested
   R128 gain comments. The comment *count* is filled in last, once known.*/
static int opf_build_tags(unsigned char *_tags,int _cap,
 const OpfFixtureSpec *_spec){
  static const char ENCODER[]="ENCODER=opf_test_fixtures";
  int pos;
  int ncomments;
  int count_pos;
  int added;
  pos=0;
  memcpy(_tags+pos,"OpusTags",8);
  pos+=8;
  /*vendor string*/
  _tags[pos++]=(unsigned char)((sizeof(ENCODER)-1)&0xFF);
  _tags[pos++]=0;
  _tags[pos++]=0;
  _tags[pos++]=0;
  memcpy(_tags+pos,ENCODER,sizeof(ENCODER)-1);
  pos+=(int)sizeof(ENCODER)-1;
  count_pos=pos;
  pos+=4;
  ncomments=0;
  if(_spec->track_gain_q8!=INT_MIN){
    added=opf_add_comment(_tags,_cap,pos,
     "R128_TRACK_GAIN",(long)_spec->track_gain_q8);
    if(added<0)return -1;
    pos+=added;
    ncomments++;
  }
  if(_spec->album_gain_q8!=INT_MIN){
    added=opf_add_comment(_tags,_cap,pos,
     "R128_ALBUM_GAIN",(long)_spec->album_gain_q8);
    if(added<0)return -1;
    pos+=added;
    ncomments++;
  }
  _tags[count_pos]=(unsigned char)(ncomments&0xFF);
  _tags[count_pos+1]=(unsigned char)((ncomments>>8)&0xFF);
  _tags[count_pos+2]=(unsigned char)((ncomments>>16)&0xFF);
  _tags[count_pos+3]=(unsigned char)((ncomments>>24)&0xFF);
  return pos;
}

void opf_ref_signal(float *_pcm,int _nsamples,int _nchannels,
 float _amplitude,float _frequency_hz){
  int i;
  int ci;
  for(i=0;i<_nsamples;i++){
    float v;
    v=_amplitude*sinf(2.0f*3.14159265358979323846f*_frequency_hz*
     (float)i/48000.0f);
    for(ci=0;ci<_nchannels;ci++)_pcm[i*_nchannels+ci]=v;
  }
}

int opf_fixture_build(OpfFixture *_fixture,const OpfFixtureSpec *_spec){
  static const unsigned char SERIAL[4]={0x6F,0x70,0x75,0x73};
  OpusMSEncoder    *enc;
  ogg_stream_state  os;
  ogg_packet        packet;
  OpfByteBuffer     out;
  unsigned char     head[19];
  unsigned char     tags[160];
  unsigned char     encoded[4000];
  float            *pcm;
  opus_uint32       serial;
  int               head_len;
  int               tags_len;
  int               frame;
  int               total_frames;
  int               rc;
  int               i;
  if(_fixture==NULL||_spec==NULL)return EINVAL;
  if(_spec->channels!=1&&_spec->channels!=2)return EINVAL;
  if(_spec->nframes<=0)return EINVAL;
  frame=960;
  total_frames=_spec->nframes;
  enc=opus_multistream_encoder_create(48000,_spec->channels,
   _spec->channels==2?1:1,
   _spec->channels==2?1:0,
   (const unsigned char *)(_spec->channels==2? "\x00\x01":"\x00"),
   OPUS_APPLICATION_AUDIO,&rc);
  if(enc==NULL)return rc<0? -rc:ENOMEM;
  /*CBR makes the signal level across frames predictable; any valid bitrate
     works because the tests compare *ratios* of identical source material.*/
  opus_multistream_encoder_ctl(enc,OPUS_SET_VBR(0));
  opus_multistream_encoder_ctl(enc,OPUS_SET_BITRATE(96000));
  rc=ogg_stream_init(&os,
   (int)(serial=(opus_uint32)SERIAL[0]|(opus_uint32)SERIAL[1]<<8|
    (opus_uint32)SERIAL[2]<<16|(opus_uint32)SERIAL[3]<<24));
  if(rc!=0){
    opus_multistream_encoder_destroy(enc);
    return ENOMEM;
  }
  opf_byte_buffer_init(&out);
  /*BOS page: OpusHead.*/
  head_len=opf_build_head(head,_spec);
  memset(&packet,0,sizeof(packet));
  packet.packet=head;
  packet.bytes=(long)head_len;
  packet.b_o_s=1;
  packet.granulepos=0;
  ogg_stream_packetin(&os,&packet);
  rc=opf_ogg_flush(&out,&os);
  /*Second header page: OpusTags.*/
  if(rc==0){
    tags_len=opf_build_tags(tags,(int)sizeof(tags),_spec);
    if(tags_len<0)rc=EINVAL;
    else{
      memset(&packet,0,sizeof(packet));
      packet.packet=tags;
      packet.bytes=(long)tags_len;
      ogg_stream_packetin(&os,&packet);
      rc=opf_ogg_flush(&out,&os);
    }
  }
  /*Audio pages: one Opus packet per page so packet boundaries and granule
     positions are unambiguous for the decode callback.*/
  pcm=(float *)malloc((size_t)frame*_spec->channels*sizeof(*pcm));
  if(pcm==NULL)rc=ENOMEM;
  if(rc==0){
    for(i=0;i<total_frames&&rc==0;i++){
      int encoded_len;
      opf_ref_signal(pcm,frame,_spec->channels,
       _spec->amplitude,_spec->frequency_hz);
      if(i==_spec->garbage_packet_index){
        /*An oversized payload cannot match any legal Opus frame layout for
           this single-stream packet and is rejected outright by libopus
           (OPUS_INVALID_PACKET), instead of being concealed as packet loss.
           The alternating pattern keeps it deterministic.*/
        encoded_len=(int)sizeof(encoded);
        {
          int k;
          for(k=0;k<encoded_len;k++){
            encoded[k]=(unsigned char)(0xA5^(k*37));
          }
        }
      }
      else{
        encoded_len=opus_multistream_encode_float(enc,pcm,frame,
         encoded,(opus_int32)sizeof(encoded));
        if(encoded_len<0){
          rc=ENOMEM;
          break;
        }
      }
      memset(&packet,0,sizeof(packet));
      packet.packet=encoded;
      packet.bytes=(long)encoded_len;
      /*Granule position counts 48 kHz PCM samples from the stream origin,
         including pre-skip: gp_i = pre_skip + (i+1)*frame.*/
      packet.granulepos=(ogg_int64_t)OPF_PRE_SKIP+
       (ogg_int64_t)(i+1)*frame;
      if(i==total_frames-1)packet.e_o_s=1;
      ogg_stream_packetin(&os,&packet);
      rc=opf_ogg_flush(&out,&os);
    }
  }
  free(pcm);
  ogg_stream_clear(&os);
  opus_multistream_encoder_destroy(enc);
  if(rc!=0){
    opf_byte_buffer_clear(&out);
    return rc;
  }
  _fixture->data=out.data;
  _fixture->size=out.len;
  _fixture->raw_samples_per_channel=total_frames*frame;
  _fixture->pre_skip=OPF_PRE_SKIP;
  return 0;
}

void opf_fixture_clear(OpfFixture *_fixture){
  if(_fixture==NULL)return;
  free(_fixture->data);
  _fixture->data=NULL;
  _fixture->size=0;
  _fixture->raw_samples_per_channel=0;
  _fixture->pre_skip=0;
}

OggOpusFile *opf_fixture_open(const OpfFixture *_fixture){
  int error;
  OggOpusFile *of;
  error=0;
  of=op_open_memory(_fixture->data,(size_t)_fixture->size,&error);
  if(of==NULL){
    fprintf(stderr,"opf_fixture_open: op_open_memory failed (%d)\n",error);
    abort();
  }
  return of;
}
