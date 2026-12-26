#ifndef DSC_KEY_GRID_H
#define DSC_KEY_GRID_H
/* Stable cells across all three native surfaces. Each row is <=10 bytes.
 * The symbol map covers all 32 ASCII punctuation marks, including ~ and grave. */
static inline const char *desk_key_row(int row,int upper,int symbols){
    static const char *const map[3][4]={
        {"1234567890","qwertyuiop","asdfghjkl","zxcvbnm.-/"},
        {"1234567890","QWERTYUIOP","ASDFGHJKL","ZXCVBNM.-/"},
        {"!@#$%^&*","()-_=+~\x60","[]{}<>\\|",";:'\",./?"}
    };
    return row>=0&&row<4?map[symbols?2:upper?1:0][row]:"";
}
/* Keys are optically separated but adjacent taps share a boundary. */
static inline int desk_key_left(int pitch,int count){return (1024-pitch*count)/2;}
#endif
