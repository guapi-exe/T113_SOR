#ifndef DSC_POCKET_HID_H
#define DSC_POCKET_HID_H
#include "pocket_core.h"

/* Small, fixed-size interpreter for one joystick/gamepad Input report.
 * No output/feature reports, vendor commands, or platform-specific key codes. */
typedef struct { int32_t lo,hi; unsigned offset,width; } PocketField;
typedef struct {
    PocketField x,y,hat,buttons[12],dpad[4];
    unsigned id,bits,button_count;
} PocketHid;
int pocket_hid_parse(PocketHid *pad,const uint8_t *bytes,size_t length);
int pocket_hid_report(const PocketHid *pad,const uint8_t *bytes,size_t length,unsigned *keys);
unsigned pocket_axis(int64_t value,int64_t min_value,int64_t max_value,int vertical);
unsigned pocket_hat(int direction);
int pocket_wired_360(int vendor,int product);
int pocket_360_report(const uint8_t *bytes,size_t size,unsigned *keys);
unsigned pocket_button_bits(unsigned bits,unsigned count);
#endif
