#ifndef DSC_MANAGEMENT_H
#define DSC_MANAGEMENT_H
#include "desk.h"
void desk_management_init(Desk *d);
void desk_management_close(void);
void desk_management_poll(Desk *d);
int desk_management_authorized(const char *token);
const char *desk_cast_touch_key(const char *token);
const char *desk_management_id(void);
int desk_management_pairing_active(void);
cJSON *desk_usb_cast_pair(Desk *d,const char *action,const cJSON *body,int *status);
cJSON *desk_management_pairing_scene(Desk *d);
int desk_management_pairing_input(Desk *d,const cJSON *event);
int desk_terminal_attach_screen(char id[33],int cols,int rows,char *error);
void desk_terminal_detach_screen(const char *id);
int desk_terminal_screen_attached(const char *id);
int desk_terminal_screen_write(const char *id,const char *bytes,size_t length);
int desk_terminal_screen_scroll(const char *id,int rows);
/* Returns 1 for a recognized route. Caller owns result; status is HTTP status. */
int desk_management_route(Desk *d,const char *method,const char *path,const cJSON *body,int authenticated,cJSON **result,int *status);
#endif
