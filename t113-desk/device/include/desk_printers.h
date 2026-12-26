#ifndef DESK_PRINTERS_H
#define DESK_PRINTERS_H
#include "desk.h"
uint16_t *desk_printer_pixels(Desk *d,unsigned frame,unsigned *width,unsigned *height);
void desk_printers_load(Desk *d);
void desk_printers_close(Desk *d);
int desk_printers_tick(Desk *d);
void desk_printers_video(Desk *d,int active);
void desk_printer_media_sync(Desk *d);
int desk_printer_camera(Desk *d,const char *id,int play);
cJSON *desk_printers_snapshot(Desk *d);
int desk_printers_action(Desk *d,const cJSON *action,char *error);
/* The built-in card can see sanitized reports; the editor alone submits account fields. */
cJSON *desk_printer_card_snapshot(Desk *d);
cJSON *desk_cloud_view(Desk *d);
int desk_cloud_request(Desk *d, const char *op, int global, const char *account,
                       const char *code, int remember, const char *id, char *error);
#endif
