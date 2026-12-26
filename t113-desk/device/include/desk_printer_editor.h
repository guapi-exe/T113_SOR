#ifndef DESK_PRINTER_EDITOR_H
#define DESK_PRINTER_EDITOR_H

#include "desk.h"

int desk_printer_editor_open(Desk *d, const cJSON *action, char *error);
void desk_printer_editor_close(Desk *d);
int desk_printer_editor_cloud(Desk *d);
int desk_printer_editor_action(Desk *d, const char *id, char *error);
cJSON *desk_printer_editor_scene(Desk *d);

#endif
