/* Some desktop FreeType distributions omit the FTC module. Their LVGL
 * fallback loads and rasterizes a glyph on every width measurement. Cache
 * the actual 8-bit result, never a pointer to the shared mutable FT slot.
 * Hardware using LVGL's FTC manager does not allocate a second cache. */
#if LV_USE_FREETYPE && LV_FREETYPE_CACHE_SIZE < 0
#define DSC_FT_FALLBACK 1
#define GLYPH_WAYS 4
#define GLYPH_SLOTS 1024
#define GLYPH_LIMIT (1024u*1024u)
typedef struct {
    const lv_font_t *face;
    uint32_t letter;
    lv_font_glyph_dsc_t metrics;
    uint8_t *bitmap;
    uint64_t stamp;
} DeskGlyph;
typedef struct {
    DeskGlyph entries[GLYPH_SLOTS];
    size_t bytes;
    uint64_t requests,hits;
} DeskGlyphs;
typedef struct {
    lv_font_t view;
    const lv_font_t *source;
    DeskGlyphs *store;
    unsigned size;
} DeskFace;
static void glyph_release(DeskGlyphs *s,DeskGlyph *e){
    s->bytes-=(size_t)e->metrics.box_w*e->metrics.box_h;
    free(e->bitmap);memset(e,0,sizeof(*e));
}
static void glyph_close(DeskGlyphs *s){
    for(unsigned i=0;i<GLYPH_SLOTS;i++)glyph_release(s,&s->entries[i]);
}
static DeskGlyph *glyph_lookup(const lv_font_t *font,uint32_t letter,lv_font_glyph_dsc_t *metrics){
    const DeskFace *face=(const DeskFace*)font->dsc;DeskGlyphs *s=face->store;
    const lv_font_t *raw=face->source;
    uint32_t key=(letter*2654435761u)^(face->size*2246822519u);
    DeskGlyph *set=s->entries+(key>>24)*GLYPH_WAYS,*slot=set;
    s->requests++;
    for(unsigned i=0;i<GLYPH_WAYS;i++){
        DeskGlyph *e=set+i;
        if(e->face==raw&&e->letter==letter){
            s->hits++;e->stamp=s->requests;*metrics=e->metrics;return e;
        }
        if(e->stamp<slot->stamp)slot=e;
    }
    /* The no-FTC backend ignores letter_next and produces grayscale only. */
    if(!raw->get_glyph_dsc(raw,metrics,letter,0))return NULL;
    size_t size=(size_t)metrics->box_w*metrics->box_h;
    if((size&&metrics->bpp!=8)||size>GLYPH_LIMIT/8)return NULL;
    const uint8_t *bits=size?raw->get_glyph_bitmap(raw,letter):NULL;
    if(size&&!bits)return NULL;
    glyph_release(s,slot);
    while(s->bytes+size>GLYPH_LIMIT){
        DeskGlyph *old=NULL;
        for(unsigned i=0;i<GLYPH_SLOTS;i++){
            DeskGlyph *e=s->entries+i;
            if(e->bitmap&&(!old||e->stamp<old->stamp))old=e;
        }
        if(!old)return NULL;
        glyph_release(s,old);
    }
    if(size){slot->bitmap=malloc(size);if(!slot->bitmap)return NULL;memcpy(slot->bitmap,bits,size);}
    s->bytes+=size;slot->face=raw;slot->letter=letter;slot->metrics=*metrics;slot->stamp=s->requests;
    return slot;
}
static bool glyph_dsc(const lv_font_t *font,lv_font_glyph_dsc_t *metrics,uint32_t letter,uint32_t next){
    const DeskFace *face=(const DeskFace*)font->dsc;
    return glyph_lookup(font,letter,metrics)!=NULL||face->source->get_glyph_dsc(face->source,metrics,letter,next);
}
static const uint8_t *glyph_bitmap(const lv_font_t *font,uint32_t letter){
    lv_font_glyph_dsc_t m={0};DeskGlyph *entry=glyph_lookup(font,letter,&m);
    if(entry)return entry->bitmap;
    const DeskFace *face=(const DeskFace*)font->dsc;
    if(!face->source->get_glyph_dsc(face->source,&m,letter,0))return NULL;
    return face->source->get_glyph_bitmap(face->source,letter);
}
static const lv_font_t *glyph_view(DeskFace *face,DeskGlyphs *s,const lv_font_t *source,unsigned size){
    if(face->source!=source){
        face->source=source;face->store=s;face->size=size;face->view=*source;
        face->view.dsc=face;face->view.get_glyph_dsc=glyph_dsc;face->view.get_glyph_bitmap=glyph_bitmap;
    }
    return &face->view;
}
#endif
