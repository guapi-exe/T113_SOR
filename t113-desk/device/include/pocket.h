#ifndef DSC_POCKET_H
#define DSC_POCKET_H
#include "desk.h"
cJSON *desk_pocket_transfer(Desk *,const cJSON *,int *);
int desk_pocket_upload_busy(void);
void desk_pocket_transfer_poll(uint64_t);
int desk_pocket_open(Desk *d,char *error);
int desk_pocket_close(Desk *d,int force,char *error);
int desk_pocket_prepare_switch(Desk *d,char *error);
int desk_pocket_loaded(const Desk *d);
int desk_pocket_playing(const Desk *d);
void desk_pocket_suspend(Desk *d);
int desk_pocket_poll_pad(Desk *d,uint64_t now);
int desk_pocket_update(Desk *d,uint64_t now);
int desk_pocket_event(Desk *d,const cJSON *event,char *error);
/* Physical (panel normalized) contacts. One frame carries every active finger. */
int desk_pocket_contacts(Desk *d,const double xy[][2],int count);
cJSON *desk_pocket_scene(Desk *d);
const uint32_t *desk_pocket_pixels(Desk *d);
void desk_renderer_pocket(Desk *d);
#endif
