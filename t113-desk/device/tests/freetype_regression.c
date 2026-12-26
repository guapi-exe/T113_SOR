#include "desk.h"
#include "lvgl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(condition,message) do{if(!(condition)){fprintf(stderr,"FAIL: %s\n",message);failures++;}}while(0)

/* On a 128 MiB board /tmp is RAM. Keep pixel checks, but permit discarding
 * the three optional 9 MiB screenshots instead of retaining them together. */
static void discard_optional_evidence(const char *path){
    const char *keep=getenv("DESK_TEST_KEEP_PIXELS");
    if(keep&&!strcmp(keep,"0"))remove(path);
}

static cJSON *scene(void){
    cJSON *value=cJSON_CreateObject();
    cJSON_AddNumberToObject(value,"width",2048);
    cJSON_AddNumberToObject(value,"height",1536);
    cJSON_AddStringToObject(value,"background","#101820");
    cJSON_AddItemToObject(value,"nodes",cJSON_CreateArray());
    return value;
}

static void text_node(cJSON *value,const char *id,int size,int y){
    cJSON *node=cJSON_CreateObject();
    cJSON_AddStringToObject(node,"id",id);
    cJSON_AddStringToObject(node,"type","text");
    cJSON_AddNumberToObject(node,"x",32);
    cJSON_AddNumberToObject(node,"y",y);
    cJSON_AddNumberToObject(node,"width",1984);
    cJSON_AddNumberToObject(node,"height",400);
    cJSON_AddNumberToObject(node,"fontSize",size);
    cJSON_AddStringToObject(node,"color","#F0F0F0");
    cJSON_AddStringToObject(node,"text","桌面时钟 12:34");
    cJSON_AddItemToArray(dj_get(value,"nodes"),node);
}

static lv_obj_t *child(unsigned index){
    return lv_obj_get_child(lv_disp_get_scr_act(lv_disp_get_default()),(int32_t)index);
}

static const lv_font_t *label_font(unsigned index){
    lv_obj_t *label=child(index);
    return label?lv_obj_get_style_text_font(label,LV_PART_MAIN):NULL;
}

static int is_unicode_font(const lv_font_t *font){
    lv_font_glyph_dsc_t glyph;
    return font&&font!=&lv_font_simsun_16_cjk&&
        lv_font_get_glyph_dsc(font,&glyph,0x684c,0); /* 桌 */
}

static uint32_t glyph_pixels(const lv_font_t *font,uint32_t codepoint){
    lv_font_glyph_dsc_t glyph;uint32_t hash=2166136261u;
    if(!lv_font_get_glyph_dsc(font,&glyph,codepoint,0))return 0;
    const uint8_t *pixels=lv_font_get_glyph_bitmap(font,codepoint);
    if(!pixels||!glyph.box_w||!glyph.box_h)return 0;
    for(size_t i=0;i<(size_t)glyph.box_w*glyph.box_h;i++)hash=(hash^pixels[i])*16777619u;
    return hash;
}

static void shared_font_lifetime(const char *path){
    lv_ft_info_t small={0},large={0},reopened={0};
    small.name=large.name=reopened.name=path;
    small.weight=32;large.weight=96;reopened.weight=48;
    if(!lv_ft_font_init(&small)){CHECK(0,"load small font for lifetime test");return;}
    if(!lv_ft_font_init(&large)){lv_ft_font_destroy(small.font);CHECK(0,"load large font for lifetime test");return;}
    uint32_t original=glyph_pixels(large.font,0x684c);
    CHECK(original!=0,"initial Chinese glyph bitmap");
    lv_ft_font_destroy(small.font);
    CHECK(glyph_pixels(large.font,'8')&&glyph_pixels(large.font,0x684c)==original,
          "destroying another size preserves the live Chinese font");
    if(lv_ft_font_init(&reopened)){
        CHECK(glyph_pixels(reopened.font,0x684c)!=0,"reopen another size after releasing one font");
        lv_ft_font_destroy(reopened.font);
    }else CHECK(0,"reopen another font size");
    CHECK(glyph_pixels(large.font,'1')&&glyph_pixels(large.font,0x684c)==original,
          "cached glyphs survive a second font's destruction");
    lv_ft_font_destroy(large.font);
}

/* Observe the RGB pixels actually flushed by LVGL. Successful font lookup or
 * desk_renderer_scene() is insufficient: SBitCache can return success while
 * every large glyph bitmap is NULL. Keep the ROI away from other labels. */
static size_t visible_ink(Desk *d,const char *name,int x,int y,int width,int height){
    char path[DESK_PATH+64],error[DESK_ERR]={0},magic[3]={0};
    FILE *file=NULL;unsigned char *row=NULL;int frame_width,frame_height,maximum,yy,xx;
    size_t ink=0;
    snprintf(path,sizeof(path),"%s/font-pixel-check.ppm",d->state_dir);
    if(!desk_renderer_ppm(d,path,error)){fprintf(stderr,"FAIL: pixel readback %s: %s\n",name,error);failures++;return 0;}
    file=fopen(path,"rb");
    if(!file||fscanf(file,"%2s %d %d %d",magic,&frame_width,&frame_height,&maximum)!=4||
       strcmp(magic,"P6")||frame_width!=d->width||frame_height!=d->height||maximum!=255||fgetc(file)!='\n'){
        fprintf(stderr,"FAIL: invalid PPM readback for %s\n",name);failures++;goto done;
    }
    row=(unsigned char*)malloc((size_t)frame_width*3);
    if(!row){fprintf(stderr,"FAIL: pixel row allocation\n");failures++;goto done;}
    for(yy=0;yy<frame_height;yy++){
        if(fread(row,3,(size_t)frame_width,file)!=(size_t)frame_width){fprintf(stderr,"FAIL: truncated PPM\n");failures++;break;}
        if(yy<y||yy>=y+height)continue;
        for(xx=x<0?0:x;xx<frame_width&&xx<x+width;xx++){
            const unsigned char *pixel=row+(size_t)xx*3;
            if(pixel[0]>=128&&pixel[1]>=128&&pixel[2]>=128)ink++;
        }
    }
    printf("Pixel evidence: %s has %lu light pixels in [%d,%d,%d,%d].\n",name,(unsigned long)ink,x,y,width,height);
done:
    free(row);if(file)fclose(file);remove(path);return ink;
}

static void clock_pixels(Desk *d,const char *name){
    cJSON *node;
    for(node=dj_get(d->frame,"nodes")->child;node;node=node->next){
        if(!strcmp(dj_str(node,"id",""),"time")){
            size_t ink=visible_ink(d,name,(int)dj_num(node,"x",0),(int)dj_num(node,"y",0),
                (int)dj_num(node,"width",0),(int)dj_num(node,"height",0));
            CHECK(ink>2000,"native 2048px clock time region contains visible glyph pixels");
            return;
        }
    }
    CHECK(0,"native clock scene contains its time node");
}

int main(int argc,char **argv){
    Desk d;char error[DESK_ERR]={0};cJSON *value,*node;
    const lv_font_t *oversized,*previous_size,*actual;
    lv_font_glyph_dsc_t digit;
    int frame,i,round;unsigned labels;
    const char *cards[]={"clock","ai-usage","system","notes","printers","pc-monitor"};
    if(argc!=4){fprintf(stderr,"Usage: desk-font-tests FONT CARDS STATE\n");return 2;}
    if(!desk_init(&d,argv[2],argv[3],error)){fprintf(stderr,"%s\n",error);return 2;}
    d.width=2048;d.height=1536;d.headless=1;
    snprintf(d.font_path,sizeof(d.font_path),"%s",argv[1]);
    dj_set(d.settings,"showStatusBar",cJSON_CreateFalse());
    dj_set(d.settings,"rotation",cJSON_CreateNumber(0));
    dj_set(d.settings,"theme",cJSON_CreateString("dark"));
    dj_set(d.settings,"layout",cJSON_CreateString("single"));
    if(!desk_renderer_init(&d,NULL,error)){fprintf(stderr,"%s\n",error);desk_close(&d);return 2;}
    shared_font_lifetime(argv[1]);

    /* Oversized clock text must reuse its normalized 256px cache entry. */
    value=scene();text_node(value,"clock",298,32);
    CHECK(desk_renderer_scene(&d,value,error),"initial oversized FreeType render");
    oversized=label_font(0);
    CHECK(is_unicode_font(oversized)&&oversized->line_height>=200,"oversized clock keeps its large Unicode font");
    CHECK(lv_font_get_glyph_dsc(oversized,&digit,'8',0)&&digit.adv_w>=128&&digit.box_h>127,
        "large digit retains metrics beyond SBitCache signed-byte limits");
    CHECK(visible_ink(&d,"initial 298px request",32,32,1984,400)>2000,
        "large text has real pixels, not merely a valid font descriptor");
    for(frame=0;frame<48;frame++){
        node=cJSON_GetArrayItem(dj_get(value,"nodes"),0);
        dj_set(node,"fontSize",cJSON_CreateNumber(frame%2?298:900));
        CHECK(desk_renderer_scene(&d,value,error),"repeated oversized FreeType render");
        CHECK(label_font(0)==oversized,"normalized oversized requests reuse one font across frames");
    }
    CHECK(visible_ink(&d,"after 48 oversized frames",32,32,1984,400)>2000,
        "large glyph pixels survive repeated normalized font reuse");
    cJSON_Delete(value);

    /* More than sixteen live sizes must retain their exact requested metrics. */
    value=scene();
    for(i=0;i<16;i++){char id[16];snprintf(id,sizeof(id),"size-%d",i);text_node(value,id,32+14*i,i*24);}
    text_node(value,"exact",250,512);
    CHECK(desk_renderer_scene(&d,value,error),"cache capacity pressure render");
    previous_size=label_font(15);actual=label_font(16);
    CHECK(is_unicode_font(actual)&&actual!=previous_size&&actual->line_height>previous_size->line_height,
        "seventeenth font retains its exact size");
    for(i=0;i<40;i++){
        node=cJSON_GetArrayItem(dj_get(value,"nodes"),16);
        dj_set(node,"fontSize",cJSON_CreateNumber(70+i));
        CHECK(desk_renderer_scene(&d,value,error),"incremental font-size change");
        CHECK(label_font(15)==previous_size,"incremental updates retain other live font pointers");
        CHECK(is_unicode_font(label_font(16)),"incremental updates preserve Unicode fonts");
    }
    node=cJSON_GetArrayItem(dj_get(value,"nodes"),16);
    dj_set(node,"fontSize",cJSON_CreateNumber(250));
    CHECK(desk_renderer_scene(&d,value,error)&&label_font(16)==actual,"exact font survives incremental cache pressure");
    CHECK(glyph_pixels(oversized,'8')!=0,"retained large font survives later scene sizes");
    cJSON_Delete(value);

    /* Switch between the actual built-in cards, forcing safe cache turnover. */
    for(round=0;round<3;round++)for(i=0;i<(int)(sizeof(cards)/sizeof(cards[0]));i++){
        DeskCard *card=desk_find(&d,cards[i]);
        CHECK(card!=NULL,"built-in card exists for font regression");
        if(!card)continue;
        dj_set(d.settings,"activeCardId",cJSON_CreateString(cards[i]));
        CHECK(desk_render(&d,error),"built-in card FreeType render");
        if(i==0)clock_pixels(&d,"built-in clock after font-cache turnover");
        labels=0;
        for(node=dj_get(d.frame,"nodes")->child;node;node=node->next,labels++){
            if(!strcmp(dj_str(node,"type",""),"text"))
                CHECK(is_unicode_font(label_font(labels)),"card switching retains a real Unicode font");
            /* Chart/progress/bar scene nodes may create multiple LVGL objects;
             * inspect text widgets directly below instead of relying on index. */
            if(strcmp(dj_str(node,"type",""),"text"))break;
        }
        {
            lv_obj_t *screen=lv_disp_get_scr_act(lv_disp_get_default());
            uint32_t count=lv_obj_get_child_cnt(screen),j;
            for(j=0;j<count;j++){
                lv_obj_t *object=lv_obj_get_child(screen,(int32_t)j);
                if(lv_obj_check_type(object,&lv_label_class))
                    CHECK(is_unicode_font(lv_obj_get_style_text_font(object,LV_PART_MAIN)),"all card text widgets retain Unicode coverage");
            }
        }
    }

    /* The native 2048px panel needs a scaled, legible Chinese status bar. */
    value=scene();dj_set(d.settings,"showStatusBar",cJSON_CreateTrue());
    d.focused=0;CHECK(desk_renderer_scene(&d,value,error),"native-width status bar render");
    CHECK(lv_obj_get_height(child(0))>=64,"status bar scales above the old 28px height");
    actual=label_font(1);
    CHECK(is_unicode_font(actual)&&actual->line_height>=32,"status guidance uses a scaled Noto font");
    CHECK(strstr(lv_label_get_text(child(1)),"转动换卡")!=NULL,"unfocused Chinese guidance");
    CHECK(lv_obj_get_height(child(0))>=actual->line_height+16,"status bar contains the font line and padding");
    d.focused=1;CHECK(desk_renderer_scene(&d,value,error),"focused status bar render");
    CHECK(strstr(lv_label_get_text(child(1)),"长按返回")!=NULL,"focused Chinese guidance");
    cJSON_Delete(value);
    /* The saver must draw its own 2048px clock, including real glyph pixels,
     * even if the clock package is absent/disabled. No status bar is overlaid. */
    {
        cJSON *settings=dj_get(d.settings,"idleClock"),*clock_node;char path[DESK_PATH];
        dj_set(settings,"showDate",cJSON_CreateFalse());dj_set(settings,"showSeconds",cJSON_CreateFalse());dj_set(settings,"positionDrift",cJSON_CreateFalse());dj_set(settings,"fadeSeconds",cJSON_CreateNumber(0));
        CHECK(desk_display_action_at(&d,"sleep",1000,(time_t)1796216828,error),"independent idle-clock activation");
        CHECK(desk_render(&d,error),"native idle-clock render");
        clock_node=cJSON_GetArrayItem(dj_get(d.frame,"nodes"),0);
        CHECK(clock_node&&!strcmp(dj_str(clock_node,"id",""),"idle-time"),"idle clock is a built-in runtime scene");
        CHECK(visible_ink(&d,"2048px idle clock",(int)dj_num(clock_node,"x",0),(int)dj_num(clock_node,"y",0),(int)dj_num(clock_node,"width",0),(int)dj_num(clock_node,"height",0))>2000,"idle-clock time produces visible native pixels");
        CHECK(lv_obj_get_child_cnt(lv_disp_get_scr_act(lv_disp_get_default()))==1,"idle-clock suppresses status-bar widgets");
        snprintf(path,sizeof(path),"%s/idle-clock-2048.ppm",d.state_dir);CHECK(desk_renderer_ppm(&d,path,error),"save native idle-clock evidence");
        discard_optional_evidence(path);
        dj_set(settings,"showDate",cJSON_CreateTrue());
        dj_set(settings,"style",cJSON_CreateString("digital"));CHECK(desk_render(&d,error),"digital date saver render");snprintf(path,sizeof(path),"%s/idle-digital-date-2048.ppm",d.state_dir);CHECK(desk_renderer_ppm(&d,path,error),"save digital date idle-clock evidence");
        discard_optional_evidence(path);
        dj_set(settings,"style",cJSON_CreateString("minimal"));CHECK(desk_render(&d,error),"minimal date saver render");snprintf(path,sizeof(path),"%s/idle-minimal-date-2048.ppm",d.state_dir);CHECK(desk_renderer_ppm(&d,path,error),"save minimal date idle-clock evidence");
        discard_optional_evidence(path);
        CHECK(desk_display_action_at(&d,"off",1100,(time_t)1796216828,error)&&desk_render(&d,error),"off scene renders black");
        CHECK(visible_ink(&d,"off black framebuffer",0,0,2048,1536)==0,"manual off clears all visible pixels");
    }
    desk_close(&d);
    if(!failures)puts("FreeType regression passed: large-glyph pixel readback, 48 oversized frames, 17 live sizes, built-in card switches, native clock time pixels and Chinese status bar.");
    return failures?1:0;
}
