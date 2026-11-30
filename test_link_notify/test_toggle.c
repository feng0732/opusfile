/*Runtime subscribe/unsubscribe/re-subscribe semantics.*/
#include <stdio.h>
#include <string.h>
#include <opusfile.h>

typedef struct State State;
struct State{ int events; };

static void cb(void *_ctx,int _li,opus_uint32 _serialno,
 const OpusHead *_head,OpusTags *_tags){
  State *st;
  (void)_li;(void)_serialno;(void)_head;
  st=(State *)_ctx;
  st->events++;
  opus_tags_clear(_tags);
}

int main(int argc,char **argv){
  OggOpusFile *of;
  State st;
  float buf[4096];
  int ret;
  int n;
  if(argc!=2)return 1;
  memset(&st,0,sizeof(st));
  of=op_open_file(argv[1],&ret);
  if(of==NULL)return 2;
  op_set_link_change_callback(of,cb,&st);
  /*Read the first link only (roughly the first third by samples).*/
  n=0;
  while(n<40000){
    int li;
    int r;
    li=-1;
    r=op_read_float(of,buf,(int)(sizeof(buf)/sizeof(*buf)),&li);
    if(r<0)return 3;
    if(r==0)break;
    n+=r;
    if(li>=1)break;
  }
  if(st.events<1){fprintf(stderr,"FAIL: no event while subscribed\n");return 4;}
  /*Unsubscribe: further reads (including the two remaining link boundaries)
     must not invoke the callback.*/
  op_set_link_change_callback(of,NULL,NULL);
  while(op_read_float(of,buf,(int)(sizeof(buf)/sizeof(*buf)),NULL)>0);
  if(st.events!=1){
    fprintf(stderr,"FAIL: events changed after unsubscribe: %d\n",st.events);
    return 5;
  }
  /*Re-subscribe and seek into the last link: exactly one new notification.*/
  op_set_link_change_callback(of,cb,&st);
  ret=op_pcm_seek(of,op_pcm_total(of,-1)-1920);
  if(ret<0)return 6;
  do{
    ret=op_read_float(of,buf,(int)(sizeof(buf)/sizeof(*buf)),NULL);
  }while(ret==OP_HOLE);
  if(ret<0)return 7;
  if(st.events!=2){
    fprintf(stderr,"FAIL: expected 2 events after resubscribe, got %d\n",
     st.events);
    return 8;
  }
  op_free(of);
  printf("PASS toggle: subscribe/unsubscribe/re-subscribe semantics\n");
  return 0;
}
