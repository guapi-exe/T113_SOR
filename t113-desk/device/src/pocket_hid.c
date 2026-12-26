#include "pocket_hid.h"
#include <string.h>

unsigned pocket_axis(int64_t v,int64_t lo,int64_t hi,int vertical){
    if(hi<=lo||v<lo||v>hi)return 0;
    int64_t delta=(2*v-hi-lo)*5,band=(hi-lo)*2;
    if(delta>band)return vertical?PK_DOWN:PK_RIGHT;
    if(delta< -band)return vertical?PK_UP:PK_LEFT;
    return 0;
}
unsigned pocket_hat(int direction){
    static const unsigned directions[]={PK_UP,PK_UP|PK_RIGHT,PK_RIGHT,PK_DOWN|PK_RIGHT,
                                       PK_DOWN,PK_DOWN|PK_LEFT,PK_LEFT,PK_UP|PK_LEFT};
    return (unsigned)direction<8?directions[direction]:0;
}
unsigned pocket_button_bits(unsigned bits,unsigned count){
    unsigned keys=(bits&1?PK_A:0)|(bits&2?PK_B:0);
    if(count>=6)keys|=(bits&4?PK_VIEW_KEY:0)|(bits&8?PK_MENU:0);
    if(count>=8)keys|=(bits&16?PK_L:0)|(bits&32?PK_R:0);
    if(count>=4){
        unsigned pair=count>=10?8:count>=8?6:count>=6?4:2;
        keys|=(bits&(1u<<pair)?PK_SELECT:0)|(bits&(2u<<pair)?PK_START:0);
    }
    return keys;
}

static int32_t signed_bits(uint32_t n,unsigned bits){
    if(!bits)return 0;
    uint32_t sign=1u<<(bits-1);
    return (int32_t)((n^sign)-sign);
}
/* Known wired XUSB devices only, never the wireless receiver, chatpad or
 * Xbox One/GIP interfaces. Standard 20-byte input has a positive-up stick. */
int pocket_wired_360(int vendor,int product){
    return (vendor==0x045e&&(product==0x028e||product==0x028f))||
           (vendor==0x046d&&(product==0xc21d||product==0xc21e||product==0xc21f));
}
int pocket_360_report(const uint8_t *bytes,size_t size,unsigned *keys){
    if(!bytes||!keys||!size||bytes[0])return 0;
    if(size<20||bytes[1]!=20)return -1;
    static const unsigned controls[16]={PK_UP,PK_DOWN,PK_LEFT,PK_RIGHT,PK_START,PK_SELECT,0,0,
        PK_L,PK_R,0,0,PK_A,PK_B,PK_VIEW_KEY,PK_MENU};
    unsigned buttons=bytes[2]+256u*bytes[3],b=0;
    for(unsigned i=0;i<16;i++)if(buttons&(1u<<i))b|=controls[i];
    int x=signed_bits(bytes[6]+256u*bytes[7],16),y=signed_bits(bytes[8]+256u*bytes[9],16);
    *keys=b|pocket_axis(x,-32768,32767,0)|pocket_axis(-1-y,-32768,32767,1);
    return 1;
}
typedef struct {unsigned page,size,count,id;int32_t min,max;} HidGlobals;
static uint32_t usage(unsigned page,uint32_t value,unsigned bytes){
    return bytes==4?value:((page&0xffff)<<16)|(value&0xffff);
}
/* Track the bit offsets of unrelated fields too. Reject ambiguous composite
 * layouts instead of interpreting a keyboard or a different report as a pad. */
int pocket_hid_parse(PocketHid *pad,const uint8_t *data,size_t n){
    HidGlobals g={0},stack[4];unsigned sp=0,depth=0,game=0,found=0;
    unsigned offsets[256]={0},ids=0,usages[32],nu=0,start=0,end=0;
    memset(pad,0,sizeof *pad);
    for(size_t i=0;i<n;){
        unsigned tag=data[i++],len=tag&3;if(len==3)len=4;
        if(tag==0xfe||len>n-i)return 0;
        unsigned value=0;for(unsigned j=0;j<len;j++)value|=(uint32_t)data[i++]<<(j*8);
        switch(tag&0xfc){
        case 0x04:g.page=value;continue;
        case 0x14:g.min=signed_bits(value,len*8);continue;
        case 0x24:g.max=g.min<0?signed_bits(value,len*8):(int32_t)value;continue;
        case 0x74:g.size=value;continue;
        case 0x94:g.count=value;continue;
        case 0x84:if(!value||value>255)return 0;g.id=value;ids=1;continue;
        case 0xa4:if(sp==4)return 0;stack[sp++]=g;continue;
        case 0xb4:if(!sp)return 0;g=stack[--sp];continue;
        case 0x08:if(nu==32)return 0;usages[nu++]=usage(g.page,value,len);continue;
        case 0x18:start=usage(g.page,value,len);continue;
        case 0x28:end=usage(g.page,value,len);continue;
        case 0xa0:
            if(++depth>16)return 0;
            if(value==1){
                if(depth!=1||found||!nu||(usages[0]!=0x10004&&usages[0]!=0x10005))return 0;
                game=found=1;
            }
            break;
        case 0xc0:if(!depth)return 0;if(!--depth)game=0;break;
        case 0x80:{
            if(!g.size||g.size>32||!g.count||g.count>512||offsets[g.id]+g.count*g.size>1024)return 0;
            unsigned pos=offsets[g.id];offsets[g.id]+=g.count*g.size;
            if(!game||(value&7)!=2)break; /* absolute variable inputs only */
            for(unsigned j=0;j<g.count;j++){
                unsigned u=j<nu?usages[j]:start&&end>=start&&j-nu<=end-start?start+j-nu:0;
                PocketField *field=NULL;
                if(u==0x10030)field=&pad->x;
                else if(u==0x10031)field=&pad->y;
                else if(u==0x10039)field=&pad->hat;
                else if(u>=0x10090&&u<=0x10093)field=&pad->dpad[u-0x10090];
                else if(u>=0x90001&&u<=0x9000c){
                    unsigned b=u-0x90000;field=&pad->buttons[b-1];
                    if(b>pad->button_count)pad->button_count=b;
                }
                if(!field||field->width)continue;
                if((pad->bits&&g.id!=pad->id)||g.size>16)return 0;
                pad->id=g.id;pad->bits=1;
                *field=(PocketField){g.min,g.max,pos+j*g.size,g.size};
            }
            break;
        }
        default:if(tag&12)continue;break;
        }
        nu=start=end=0;
    }
    pad->bits=offsets[pad->id];
    int axes=pad->x.width&&pad->y.width&&pad->x.hi>pad->x.lo&&pad->y.hi>pad->y.lo;
    int dpad=pad->dpad[0].width&&pad->dpad[1].width&&pad->dpad[2].width&&pad->dpad[3].width;
    return found&&!depth&&!sp&&(!ids||pad->id)&&pad->buttons[0].width&&pad->buttons[1].width&&
        (axes||pad->hat.width||dpad)&&pad->bits+(pad->id?8:0)<=1024;
}

static int32_t field_value(const uint8_t *bytes,PocketField field){
    unsigned value=0;
    for(unsigned i=0;i<field.width;i++){
        unsigned bit=field.offset+i;
        value|=((bytes[bit>>3]>>(bit&7))&1u)<<i;
    }
    return field.lo<0?signed_bits(value,field.width):(int32_t)value;
}
int pocket_hid_report(const PocketHid *pad,const uint8_t *bytes,size_t length,unsigned *keys){
    if(pad->id){if(!length||*bytes!=pad->id)return 0;bytes++;length--;}
    if(length<(pad->bits+7)/8)return -1;
    unsigned bits=0;
    for(unsigned i=0;i<pad->button_count;i++)if(field_value(bytes,pad->buttons[i]))bits|=1u<<i;
    unsigned k=pocket_button_bits(bits,pad->button_count);
    k|=pocket_axis(field_value(bytes,pad->x),pad->x.lo,pad->x.hi,0);
    k|=pocket_axis(field_value(bytes,pad->y),pad->y.lo,pad->y.hi,1);
    if(pad->hat.width){
        int64_t pos=(int64_t)field_value(bytes,pad->hat)-pad->hat.lo;
        int64_t span=(int64_t)pad->hat.hi-pad->hat.lo;
        if(pos>=0&&pos<=span&&pos<8)k|=pocket_hat((int)pos*(span==3?2:1));
    }
    static const unsigned dir[]={PK_UP,PK_DOWN,PK_RIGHT,PK_LEFT};
    for(unsigned i=0;i<4;i++)if(field_value(bytes,pad->dpad[i]))k|=dir[i];
    *keys=k;return 1;
}
