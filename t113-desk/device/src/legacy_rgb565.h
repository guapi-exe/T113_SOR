/* Transitional build only for the 0.9.2-preview.1 controller with a
 * pre-FRM DT. New images set lcd_frm in the DT and in the U-Boot logo.
 * Caller has the display lock and a verified, unlit RGB565 panel. */
#define LCD0_NODE "/proc/device-tree/soc@3000000/lcd0@5461000/"
#define LCD_DUMP "/sys/class/sunxi_dump/"
static const unsigned frm_565[11]={0x80000050,1,3,5,7,11,13,
    0x01010000,0x15151111,0x57575555,0x7f7f7777};
static int frm_request(const char *path,const char *text){
    int fd=open(path,O_WRONLY|O_CLOEXEC);
    if(fd<0)return 0;
    ssize_t rc=write(fd,text,strlen(text));close(fd);
    return rc==(ssize_t)strlen(text);
}
static int frm_read(unsigned reg[15]){
    if(!frm_request(LCD_DUMP "dump","0x05461010,0x05461048\n"))return 0;
    FILE *in=fopen(LCD_DUMP "dump","r");
    if(!in)return 0;
    int ok=0;
    for(unsigned i=0;i<15;i++){
        unsigned addr;
        if(i%4==0&&(fscanf(in," %x:",&addr)!=1||addr!=0x05461010+4*i))goto done;
        if(fscanf(in," %x",&reg[i])!=1)goto done;
    }
    ok=reg[11]==0 && reg[12]==0x81000000 && reg[13]==0xf0000004 && reg[14]==0x07ff05ff;
done:
    fclose(in);return ok;
}
static int frm_set(unsigned i){
    char command[32];
    if(i>=11)return 0;
    snprintf(command,sizeof(command),"%08x %08x",0x05461010+4*i,frm_565[i]);
    return frm_request(LCD_DUMP "write",command);
}
static int legacy_rgb565(void){
    static const char model[]="T113-S3 custom board, UART3 SPI NAND bring-up";
    unsigned reg[15];
    if(!exact_value("/proc/device-tree/model",model,sizeof(model))||
       !exact_value(LCD0_NODE "lcd_x","\0\0\x08\0",4)||
       !exact_value(LCD0_NODE "lcd_y","\0\0\x06\0",4)||
       !exact_value(LCD0_NODE "lcd_dsi_format","\0\0\0\3",4)||
       !exact_value(LCD0_NODE "lcd_dsi_lane","\0\0\0\4",4)||
       !exact_value(LCD0_NODE "lcd_frm","\0\0\0\0",4)||!frm_read(reg))return 0;
    if(!memcmp(reg,frm_565,sizeof(frm_565)))return 1;
    /* The LCD driver clears only FRM enable on reattach. Restore just
     * that bit if the mode, geometry and the entire seed table match. */
    if(reg[0]==(frm_565[0]&0x7fffffffU) &&
       !memcmp(reg+1,frm_565+1,sizeof(frm_565)-sizeof(unsigned)))
        return frm_set(0)&&frm_read(reg)&&!memcmp(reg,frm_565,sizeof(frm_565));
    /* An unknown mode must not be overwritten. Commit last, only after
     * reading the complete seed table back with FRM still disabled. */
    for(unsigned i=0;i<11;i++)if(reg[i])return 0;
    for(unsigned i=1;i<11;i++)if(!frm_set(i))return 0;
    if(!frm_read(reg)||reg[0]||memcmp(reg+1,frm_565+1,sizeof(frm_565)-sizeof(unsigned)))return 0;
    return frm_set(0)&&frm_read(reg)&&!memcmp(reg,frm_565,sizeof(frm_565));
}
