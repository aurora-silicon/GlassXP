/* Optional single-vCPU legacy lab transport. No guest pointers or filenames. */
#define G9W_MAGIC 0x42573947u
#define G9W_HEAD 6432u
#define G9W_LENGTH G9W_HEAD
typedef struct {
  CSM_U32 seq, n, pos, ready;
  CSM_U8 req[84];
  CSM_U8 data[G9W_LENGTH];
  CSM_BOOL active, filling;
} G9W_STATE;
static G9W_STATE mG9w;
static CSM_U32 G9wRead(CSM_MACHINE *M, CSM_U16 port)
{
  G9W_STATE *s=&mG9w;
  if(port==0x5040) return G9W_MAGIC;
  if(port==0x5044) return s->seq;
  if(port==0x5048){
    if(s->active) {
      CSM_U32 n=M->Host.WebPoll(M->Host.Ctx,s->seq,s->data);
      if(n) {
        s->active=CSM_FALSE;
        s->ready=(n==G9W_HEAD)?n:0xffffffffu;
        s->pos=0;
      }
    }
    return s->ready;
  }
  if(port==0x504c && s->ready<=G9W_LENGTH && s->pos<s->ready) {
    CSM_U32 val=CsmReadLe32(s->data+s->pos);
    s->pos+=4;
    return val;
  }
  return 0xffffffffu;
}
static void G9wWrite(CSM_MACHINE *M, CSM_U16 port, CSM_U32 v)
{
  G9W_STATE *s=&mG9w;
  if(port==0x5040 && v==G9W_MAGIC){
    s->active=CSM_FALSE;
    s->ready=0; s->n=8;
    s->filling=CSM_TRUE;
    if(!++s->seq) ++s->seq;
    CsmWriteLe32(s->req,G9W_MAGIC);
    CsmWriteLe32(s->req+4,s->seq);
    return;
  }
  if(!s->filling) return;
  if(port==0x5044 && s->n<=sizeof(s->req)-4) {
    CsmWriteLe32(s->req+s->n,v); s->n+=4;
    return;
  }
  s->filling=CSM_FALSE;
  if(port==0x5048 && v==1 && s->n>=20 &&
     CsmReadLe32(s->req+8)>=1 && CsmReadLe32(s->req+8)<=9 &&
     M->Host.WebSend(M->Host.Ctx,s->req,s->n)) s->active=CSM_TRUE;
  else s->ready=0xffffffffu;
  for(CSM_U32 k=0;k<sizeof(s->req);k++)((volatile CSM_U8 *)s->req)[k]=0;
}
