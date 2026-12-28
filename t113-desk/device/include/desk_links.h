#ifndef DESK_LINKS_H
#define DESK_LINKS_H
#include "desk.h"
/* Only the installed, immutable builtins may access their own projection. */
int desk_links_card(const char *id);
void desk_links_init(Desk *d);
void desk_links_close(Desk *d);
int desk_links_tick(Desk *d);
cJSON *desk_links_snapshot(Desk *d,const char *id);
cJSON *desk_links_exchange(Desk *d,const cJSON *command,int *status);
int desk_links_action(Desk *d,DeskCard *card,const char *id);
/* Pure feed adapters, also used by offline fixture tests. */
cJSON *desk_links_metrics(char *text,const char *mount,const cJSON *last);
cJSON *desk_links_calendar(const char *html);
cJSON *desk_links_events(const cJSON *array);
cJSON *desk_links_entities(const cJSON *array,const cJSON *ids);
#endif
