/*Generates a chained Ogg Opus file with three links for link-change callback
   testing.
  Link 0: mono,   TITLE=ONE
  Link 1: stereo, TITLE=TWO
  Link 2: mono,   TITLE=THREE
  Each link is ~1 s of a distinct sine tone, so PCM identity can also be
   checked.*/
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ogg/ogg.h>
#include <opus.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define FRAME_SIZE 960
#define NFRAMES    50

static void put_u16le(unsigned char *p,unsigned v){
  p[0]=(unsigned char)(v&0xFF);
  p[1]=(unsigned char)(v>>8&0xFF);
}

static void put_u32le(unsigned char *p,opus_uint32 v){
  p[0]=(unsigned char)(v&0xFF);
  p[1]=(unsigned char)(v>>8&0xFF);
  p[2]=(unsigned char)(v>>16&0xFF);
  p[3]=(unsigned char)(v>>24&0xFF);
}

static int write_all(FILE *fp,const ogg_page *og){
  return fwrite(og->header,1,og->header_len,fp)==(size_t)og->header_len
   &&fwrite(og->body,1,og->body_len,fp)==(size_t)og->body_len;
}

/*Flush every page currently available from the stream state.*/
static int flush_pages(FILE *fp,ogg_stream_state *os,int flush){
  ogg_page og;
  int      got;
  got=0;
  for(;;){
    int r;
    r=flush?ogg_stream_flush(os,&og):ogg_stream_pageout(os,&og);
    if(r==0)break;
    if(!write_all(fp,&og))return -1;
    got++;
  }
  return got;
}

static int make_head_packet(unsigned char *out,int channels,int pre_skip){
  int p;
  memcpy(out,"OpusHead",8);
  p=8;
  out[p++]=1;                       /*version*/
  out[p++]=(unsigned char)channels;
  put_u16le(out+p,(unsigned)pre_skip);p+=2;
  put_u32le(out+p,48000);p+=4;      /*input sample rate*/
  put_u16le(out+p,0);p+=2;          /*output gain*/
  out[p++]=0;                       /*mapping family 0: mono/stereo*/
  return p;
}

static int make_tags_packet(unsigned char *out,const char *title){
  const char *vendor="link-notify-test";
  char        comment[64];
  int         clen;
  int         p;
  int         vi;
  memcpy(out,"OpusTags",8);
  p=8;
  vi=(int)strlen(vendor);
  put_u32le(out+p,(opus_uint32)vi);p+=4;
  memcpy(out+p,vendor,vi);p+=vi;
  put_u32le(out+p,1);p+=4;          /*one comment*/
  clen=snprintf(comment,sizeof(comment),"TITLE=%s",title);
  put_u32le(out+p,(opus_uint32)clen);p+=4;
  memcpy(out+p,comment,clen);p+=clen;
  return p;
}

static int write_link(FILE *fp,int serial,int channels,const char *title,
 double freq){
  ogg_stream_state os;
  ogg_packet       op;
  OpusEncoder     *enc;
  unsigned char    head[64];
  unsigned char    tags[128];
  unsigned char    payload[4000];
  opus_int16       pcm[FRAME_SIZE*2];
  int              head_len;
  int              tags_len;
  int              pre_skip;
  int              err;
  int              fi;
  opus_int64       granule;
  if(ogg_stream_init(&os,serial)!=0)return -1;
  err=0;
  enc=opus_encoder_create(48000,channels,OPUS_APPLICATION_AUDIO,&err);
  if(enc==NULL||err!=0){
    fprintf(stderr,"encoder create failed: %d\n",err);
    return -1;
  }
  opus_encoder_ctl(enc,OPUS_GET_LOOKAHEAD(&pre_skip));
  /*ID header packet on the BOS page.*/
  head_len=make_head_packet(head,channels,pre_skip);
  memset(&op,0,sizeof(op));
  op.packet=head;
  op.bytes=head_len;
  op.b_o_s=1;
  op.granulepos=0;
  op.packetno=0;
  ogg_stream_packetin(&os,&op);
  if(flush_pages(fp,&os,1)<0)return -1;
  /*Comment header packet.*/
  tags_len=make_tags_packet(tags,title);
  memset(&op,0,sizeof(op));
  op.packet=tags;
  op.bytes=tags_len;
  op.granulepos=0;
  op.packetno=1;
  ogg_stream_packetin(&os,&op);
  if(flush_pages(fp,&os,1)<0)return -1;
  /*Audio packets.*/
  granule=pre_skip;
  for(fi=0;fi<NFRAMES;fi++){
    int nbytes;
    int s;
    for(s=0;s<FRAME_SIZE;s++){
      opus_int16 v;
      v=(opus_int16)(12000.0*sin(2.0*M_PI*freq*(s+fi*FRAME_SIZE)/48000.0));
      pcm[s*channels]=v;
      if(channels==2)pcm[s*2+1]=(opus_int16)(v*0.5);
    }
    nbytes=channels==2?
     opus_encode(enc,pcm,FRAME_SIZE,payload,sizeof(payload)):
     opus_encode(enc,pcm,FRAME_SIZE,payload,sizeof(payload));
    if(nbytes<0){
      fprintf(stderr,"encode failed: %d\n",nbytes);
      return -1;
    }
    granule+=FRAME_SIZE;
    memset(&op,0,sizeof(op));
    op.packet=payload;
    op.bytes=nbytes;
    op.e_o_s=fi==NFRAMES-1;
    op.granulepos=granule;
    op.packetno=2+fi;
    ogg_stream_packetin(&os,&op);
    if(flush_pages(fp,&os,0)<0)return -1;
  }
  /*Final flush marks the last page with EOS.*/
  if(flush_pages(fp,&os,1)<0)return -1;
  opus_encoder_destroy(enc);
  ogg_stream_clear(&os);
  return 0;
}

int main(int argc,char **argv){
  FILE *fp;
  if(argc!=2){
    fprintf(stderr,"usage: %s out.opus\n",argv[0]);
    return 1;
  }
  fp=fopen(argv[1],"wb");
  if(fp==NULL){
    perror("fopen");
    return 1;
  }
  if(write_link(fp,1001,1,"ONE",440.0)!=0
   ||write_link(fp,2002,2,"TWO",660.0)!=0
   ||write_link(fp,3003,1,"THREE",880.0)!=0){
    fclose(fp);
    return 1;
  }
  if(fclose(fp)!=0){
    perror("fclose");
    return 1;
  }
  return 0;
}
