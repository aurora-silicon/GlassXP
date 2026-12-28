#ifndef G9_RADIO_H
#define G9_RADIO_H
/* C ABI between the freestanding transport and the Mu BSP services. */
typedef unsigned long long g9_u64;
typedef unsigned char g9_u8;
typedef unsigned int g9_u32;
struct g9_hardware {
    void *bar0,*bar2,*arena;
    g9_u64 arena_iova;
    g9_u8 mac[6];
};
void g9_delay_us(unsigned);
g9_u64 g9_time_us(void);
void *g9_alloc(g9_u64);
void g9_free(void *);
int g9_random(void *,unsigned);
void g9_log(const char *,...);
int g9_config_read(unsigned,void *,unsigned);
int g9_config_write(unsigned,const void *,unsigned);
void g9_stage(const char *,unsigned);
int g9_master(void);
int g9_start(struct g9_hardware *,const g9_u8 *image,unsigned len);
void g9_stop(void);
void g9_tick(void);
int g9_link(void);
int g9_tx(const g9_u8 *,unsigned);
unsigned g9_rx(g9_u8 *,unsigned);
int g9_request(unsigned,unsigned,unsigned,const char *,char *,char *,char *);
#endif
