/*Short-only verification for OP_DISABLE_FLOAT_API / fixed-point builds.*/
#include <stdio.h>
#include <string.h>
#include <opusfile.h>

typedef struct State State;
struct State{
  int   events;
  int   last_li;
  int   ch[8];
  char  title[8][64];
};

static void cb(void *_ctx,int _li,opus_uint32 _serialno,
 const OpusHead *_head,OpusTags *_tags){
  State *st;
  const char *t;
  (void)_serialno;
  st=(State *)_ctx;
  st->ch[st->events]=_head->channel_count;
  t=opus_tags_query(_tags,"TITLE",0);
  strncpy(st->title[st->events],t?t:"",63);
  st->title[st->events][63]='\0';
  st->last_li=_li;
  st->events++;
  opus_tags_clear(_tags);
}

int main(int argc,char **argv){
  OggOpusFile *of;
  State st;
  opus_int16 pcm[5760];
  int ret;
  long samples;
  if(argc!=2)return 1;
  memset(&st,0,sizeof(st));
  of=op_open_file(argv[1],&ret);
  if(of==NULL)return 2;
  op_set_link_change_callback(of,cb,&st);
  samples=0;
  for(;;){
    int n;
    n=op_read_stereo(of,pcm,(int)(sizeof(pcm)/sizeof(*pcm)));
    if(n==OP_HOLE)continue;
    if(n<0){
      fprintf(stderr,"read error %d\n",n);
      return 3;
    }
    if(n==0)break;
    samples+=n;
  }
  op_free(of);
  if(st.events!=3||st.ch[0]!=1||st.ch[1]!=2||st.ch[2]!=1
   ||strcmp(st.title[0],"ONE")||strcmp(st.title[1],"TWO")
   ||strcmp(st.title[2],"THREE")||st.last_li!=2||samples<=0){
    fprintf(stderr,"FAIL events=%d last=%d samples=%ld\n",
     st.events,st.last_li,samples);
    return 4;
  }
  printf("PASS short-only: %d notifications, %ld samples\n",st.events,samples);
  return 0;
}
