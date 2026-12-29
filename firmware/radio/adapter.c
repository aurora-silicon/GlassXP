/* J516c polled transport, separate from the Win11 WDF device lifecycle. */
#include "AppleBcmWifi.h"
#include "radio.h"
#include "G9Image.h"
#include "g9_control.h"
#include <string.h>

static APPLE_BCM_WIFI_DEVICE_CONTEXT dev;
static struct apple_bcm_wifi_manifest manifest;
static unsigned char queue[64][1536];
static unsigned short lengths[64];
static unsigned head,tail;
static int running, linkup, ring;
static unsigned char peer[6];
static int ismac(const unsigned char *a) {
  unsigned z=0;
  for(int i=0;i<6;++i)z|=a[i];
  return z && !(a[0]&1);
}
int g9_ioctl(unsigned cmd,const void *in,unsigned n,void *out,unsigned cap,unsigned *used,int set){
  (void)set;
  if(n>65535 || cap>65535 || (n&&!in) || (cap&&!out))return -1;
  uint16_t got=0;
  NTSTATUS status=AppleBcmWifiHwIoctl(&dev,cmd,in,(uint16_t)n,out,(uint16_t)cap,&got);
  if(used)*used=got;
  return NT_SUCCESS(status)?0:(int)status;
}
static BOOLEAN Receive(PAPPLE_BCM_WIFI_DEVICE_CONTEXT c,const UCHAR *buf,ULONG len) {
  unsigned t=(tail+1)%64;
  if(t==head || len<14 || len>sizeof(queue[0]))return 0;
  if(buf[12]==0x88 && buf[13]==0x6c){g9_control_event(buf,len);return 0;}
  memcpy(queue[tail],buf,len);lengths[tail]=(unsigned short)len;tail=t;return 1;
}
static void Event(PAPPLE_BCM_WIFI_DEVICE_CONTEXT c,const struct apple_bcm_wifi_event *e) {
  (void)c;
  if(e->data && e->data_length) { g9_control_event(e->data-72,72+e->data_length);return; }
  unsigned char h[72]={0}; h[12]=0x88;h[13]=0x6c;h[20]=0x10;h[21]=0x18;h[23]=1;
  h[24]=e->version>>8;h[25]=e->version;h[26]=e->flags>>8;h[27]=e->flags;
  for(int i=0;i<4;++i){
    h[28+i]=e->event_code>>(24-i*8);h[32+i]=e->status>>(24-i*8);
    h[36+i]=e->reason>>(24-i*8);h[40+i]=((unsigned)e->auth_type)>>(24-i*8);
  }
  memcpy(h+48,e->address,6);h[70]=e->interface_index;h[71]=e->bss_config_index;
  g9_control_event(h,72);
}
unsigned g9_rx(unsigned char *buf,unsigned cap){
  if(head==tail || !buf)return 0;
  unsigned n=lengths[head];if(n<=cap)memcpy(buf,queue[head],n);
  head=(head+1)%64;return n<=cap?n:0;
}
int g9_link(void){return running && linkup && ring;}
int g9_tx(const unsigned char *p,unsigned n) {
  if(!g9_link() || !p || n<14 || n>1518 || memcmp(p+6,dev.MacAddress,6))return 0;
  unsigned char *tx=AppleBcmWifiHwGetTxBuffer(&dev);
  if(!tx)return 0;
  memcpy(tx,p,n);
  return AppleBcmWifiHwSubmitPreparedTransmit(&dev,n)!=0;
}
void g9_tick(void) {
  if(!running)return;
  AppleBcmWifiHwPollService(&dev);
  g9_control_tick();
  if(!g9_control_link()) {
    if(linkup){ AppleBcmWifiHwSetConnectedProfile(&dev,0);head=tail=0;linkup=0;g9_stage("disconnected",0);}
    return;
  }
  if(linkup)return;
  unsigned bytes=0;const unsigned char zero[6]={0};
  static unsigned long long retry;
  if(g9_time_us()<retry)return;
  retry=g9_time_us()+3000000;
  if(g9_ioctl(23,zero,6,peer,6,&bytes,0)!=0 || bytes<6 || !ismac(peer))return;
  if(!ring){
    static const UCHAR all[6]={255,255,255,255,255,255};
    NTSTATUS s=AppleBcmWifiHwCreateTxFlowRing(&dev,dev.MacAddress,all);
    if(!NT_SUCCESS(s)){g9_stage("TX flow",s);return;}
    ring=1;
  }
  AppleBcmWifiHwConfigureConnectedLink(&dev,peer);
  linkup=1;g9_stage("associated",0);
}
void g9_stop(void) {
  if(running)AppleBcmWifiHwStop(&dev);
  running=linkup=ring=0;head=tail=0;
}
int g9_request(unsigned op,unsigned x,unsigned y,const char *txt,char *gen,char *status,char *rows){
  return g9_control_request(op,x,y,txt,gen,status,rows);
}

#define TRY(what,expr) do{g9_stage(what,0);NTSTATUS ret=(expr);if(!NT_SUCCESS(ret)){g9_stage(what,(unsigned)ret);return 0;}}while(0)
#define CHECK(what,expr) do{if(!(expr)){g9_stage(what,1);return 0;}}while(0)
static int bind_otp(void){
  struct apple_bcm_wifi_otp_plan plan;
  uint32_t addr=0,n=0;
  if(!AppleBcmWifiOtpPlanForChip(dev.ChipCommonId,&plan))return 0;
  if(!AppleBcmWifiOtpResolveRegion(&dev.Erom,&plan,&addr,&n)||!n||n>16384)return 0;
  unsigned char *tmp=g9_alloc(n);if(!tmp)return 0;
  int ok=NT_SUCCESS(AppleBcmWifiReadBackplaneOtpWords16(&dev,addr,tmp,n)) &&
    AppleBcmWifiParseWifiOtpPage(tmp,n,&dev.OtpIdentity);
  g9_free(tmp);
  if(!ok)return 0;
  return !strcmp(dev.OtpIdentity.wifi_module,manifest.otp_wifi_module) &&
         !strcmp(dev.OtpIdentity.wifi_vendor,manifest.otp_wifi_vendor) &&
         !strcmp(dev.OtpIdentity.wifi_version,manifest.otp_wifi_version) &&
         (!dev.ChipRevisionLetter || (dev.ChipRevisionLetter&~32)==(manifest.otp_wifi_chip_revision[0]&~32));
}
int g9_start(struct g9_hardware *hw,const unsigned char *img,unsigned size) {
  static const int roles[6]={APPLE_BCM_WIFI_ROLE_WIFI_FIRMWARE,APPLE_BCM_WIFI_ROLE_WIFI_NVRAM,
    APPLE_BCM_WIFI_ROLE_WIFI_SIGNATURE,APPLE_BCM_WIFI_ROLE_WIFI_CLM,APPLE_BCM_WIFI_ROLE_WIFI_TXCAP,
    APPLE_BCM_WIFI_ROLE_WIFI_CALIBRATION_MSF};
  static const struct apple_bcm_wifi_adt_identity board={"J516c","apple,j516c","apple,jura"};
  const unsigned char *data[8];unsigned n[8];unsigned off=32;
  unsigned char digest[32];struct apple_bcm_wifi_sha256_context sc;
  char status[128];
  CHECK("input size",size==G9_IMAGE_BYTES && size>=32);
  AppleBcmWifiSha256Init(&sc); AppleBcmWifiSha256Update(&sc,img,size); AppleBcmWifiSha256Final(&sc,digest);
  CHECK("input digest",AppleBcmWifiSha256DigestMatchesHex(digest,G9_IMAGE_SHA));
  memset(&dev,0,sizeof(dev));memcpy(n,img,sizeof(n));
  for(unsigned i=0;i<8;i++) {
    CHECK("input bounds",n[i]!=0 && n[i]<=size-off);
    data[i]=img+off;off+=n[i];
  }
  CHECK("input layout",off==size && n[7]==4096);
  CHECK("manifest",AppleBcmWifiManifestParseForMachine((const char *)data[0],n[0],&board,&manifest,status,sizeof(status)));
  for(int i=0;i<6;i++){
    const struct apple_bcm_wifi_manifest_file *file=AppleBcmWifiManifestGetFile(&manifest,roles[i]);
    CHECK("firmware digest",file && AppleBcmWifiManifestVerifyRole(file,data[i+1],n[i+1]));
  }

  TRY("platform",AppleBcmWifiPortInitContext(&dev,hw->bar0,0x10000,(g9_u64)hw->bar0,
                                            hw->bar2,0x1000000,(g9_u64)hw->bar2));
  dev.PortCallbacks.OnRxFrame=Receive;
  dev.PortCallbacks.OnEvent=Event;
  TRY("DART open",AppleBcmDartClientOpen(NULL,&dev.DartClient,"WiFi"));
  TRY("DART partition",AppleBcmWifiPortSetDartPartition(&dev.DartClient,hw->arena_iova,APPLE_BCM_WIFI_ARENA_BYTES));
  TRY("DART stream",AppleBcmDartClientAcquire(&dev.DartClient,NTASI_DART_CLIENT_WIFI_RID,1,"WiFi"));
  TRY("DART arena",AppleBcmDartArenaCreate(&dev.DartClient,&dev.Arena,APPLE_BCM_WIFI_ARENA_BYTES,"WiFi"));
  dev.DartClientActive=1;
  TRY("chip identification",AppleBcmWifiHwIdentify(&dev));
  CHECK("BCM4388 identity",(dev.ChipCommonId&0xffff)==APPLE_BCM_WIFI_CHIP_ID_4388);
  CHECK("OTP matching",bind_otp());
  TRY("passive cores",AppleBcmWifiHwSetPassive(&dev));
  CHECK("DMA enable",g9_master());
  TRY("signed boot",AppleBcmWifiHwDownloadFirmware(&dev,data[1],n[1],data[2],n[2],data[3],n[3]));
  TRY("firmware shared memory",AppleBcmWifiHwReadSharedInfo(&dev));
  TRY("message rings",AppleBcmWifiHwInitRings(&dev));
  TRY("datapath",AppleBcmWifiHwStartDatapath(&dev));
  TRY("firmware version",AppleBcmWifiHwQueryFirmwareVersion(&dev,status,sizeof(status)));
  AppleBcmWifiHwNegotiateProtocolVersions(&dev);
  uint32_t pushed=0,fw=0;
  TRY("regulatory data",AppleBcmWifiHwDownloadClm(&dev,data[4],n[4],&pushed));
  TRY("power limits",AppleBcmWifiHwDownloadBlob(&dev,"txcapload","txcapload_status",data[5],n[5],&pushed,&fw));
  TRY("calibration",AppleBcmWifiHwDownloadBlob(&dev,"calload","calload_status",data[6],n[6],&pushed,&fw));
  TRY("event mask",AppleBcmWifiHwActivateEvents(&dev));
  TRY("radio up",AppleBcmWifiHwIoctl(&dev,APPLE_BCM_WIFI_C_UP,0,0,0,0,0));
  unsigned char mac[6],arg[20]="cur_etheraddr"; unsigned used=0;
  if(ismac(hw->mac)){
    memcpy(arg+14,hw->mac,6);
    (void)g9_ioctl(APPLE_BCM_WIFI_C_SET_VAR,arg,20,0,0,0,1);
  }
  memset(arg+14,0,6);
  CHECK("read MAC",!g9_ioctl(APPLE_BCM_WIFI_C_GET_VAR,arg,20,mac,6,&used,0) && used>=6 && ismac(mac));
  CHECK("STA identity",!ismac(hw->mac)||!memcmp(hw->mac,mac,6));
  memcpy(dev.MacAddress,mac,6); memcpy(hw->mac,mac,6);
  dev.MacAddressValid=1;dev.FirmwareReady=1;
  g9_control_init(dev.Hardware.ScanVersion,dev.Hardware.JoinVersion);
  running=1;g9_stage("radio ready",0);return 1;
}
