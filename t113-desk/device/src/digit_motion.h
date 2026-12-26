#ifndef DSC_DIGIT_MOTION_H
#define DSC_DIGIT_MOTION_H
#include <stdint.h>
#include <string.h>

/* One vertical reel per changed place. Slots refer to glyphs, not UTF-8
 * bytes. New/deleted leading digits have a blank partner (-1). */
enum { DIGIT_MS=190, DIGIT_GLYPHS=48, DIGIT_BYTES=128, DIGIT_LIMIT=18 };
typedef struct { int8_t was,now,dir; } DigitSlot;
typedef struct { DigitSlot slot[DIGIT_GLYPHS];int count; } DigitPlan;
static inline int is_decimal_digit(uint32_t c){return c>='0'&&c<='9';}
static inline int digit_sign(uint32_t c){return c=='-'||c==0x2212?-1:c=='+'?1:0;}
static inline int digit_end(const uint32_t *s,int i){
    if(!is_decimal_digit(s[i]))return i;
    while(is_decimal_digit(s[i])||(s[i]==','&&is_decimal_digit(s[i+1])))i++;
    return i;
}
static inline int digit_pair(DigitPlan *p,int a,int b,int direction){
    if(p->count==DIGIT_GLYPHS)return 0;
    p->slot[p->count++]=(DigitSlot){(int8_t)a,(int8_t)b,(int8_t)direction};return 1;
}
/* Decimal integer and fraction components use opposite alignment. A
 * missing place rolls to/from blank rather than resetting the whole label. */
static inline int digit_columns(DigitPlan *p,int i,int n,int j,int m,int fraction){
    int len=n>m?n:m;
    for(int k=0;k<len;k++){
        int l=fraction?k:k+n-len,r=fraction?k:k+m-len;
        if(!digit_pair(p,l<0||l>=n?-1:i+l,r<0||r>=m?-1:j+r,0))return 0;
    }
    return 1;
}
static inline int digit_compare(const uint32_t *a,int n,const uint32_t *b,int m,int fraction){
    /* Grouping commas do not count toward the magnitude. */
    if(!fraction){
        while(n&&(*a=='0'||*a==',')){a++;n--;}
        while(m&&(*b=='0'||*b==',')){b++;m--;}
        int len=0;
        for(int i=0;i<n;i++)len+=a[i]!=',';
        for(int i=0;i<m;i++)len-=b[i]!=',';
        if(len)return len<0?1:-1;
    }
    for(int i=0,j=0;i<n||j<m;){
        if(i<n&&a[i]==','){i++;continue;}
        if(j<m&&b[j]==','){j++;continue;}
        uint32_t x=i<n?a[i++]:'0',y=j<m?b[j++]:'0';
        if(x!=y)return y>x?1:-1;
    }
    return 0;
}
/* Only units produced by the card formatters. Adjacent k/M/B are Token
 * abbreviations. A separated B/s or KiB belongs to a different family.
 * Keep shared suffixes such as B/s still while the prefix changes. */
typedef struct { int family,rank,skip,prefix; } DigitUnit;
static inline DigitUnit digit_unit(const uint32_t *s){
    if(*s==' '){
        int rank=s[1]=='K'?1:s[1]=='M'?2:s[1]=='G'?3:s[1]=='T'?4:0;
        const uint32_t *u=s+1+(rank!=0);
        if(u[0]=='B'&&u[1]=='/'&&u[2]=='s')return (DigitUnit){2,rank,1,rank!=0};
        if(rank&&u[0]=='i'&&u[1]=='B')return (DigitUnit){3,rank,1,1};
    }
    int rank=*s=='k'?1:*s=='M'?2:*s=='B'?3:0;
    if(rank&&((s[1]>='A'&&s[1]<='Z')||(s[1]>='a'&&s[1]<='z')||s[1]=='/'))rank=0;
    return (DigitUnit){1,rank,0,rank!=0};
}
/* Both inputs are terminated by zero. Punctuation, labels and units must
 * match. Separate quantities in a label (e.g. used / total) move independently. */
static inline int digit_plan(DigitPlan *p,const uint32_t *a,const uint32_t *b,int clock_face,int forward){
    int i=0,j=0,changed=0;p->count=0;
    while(a[i]||b[j]){
        int sign_a=digit_sign(a[i])&&is_decimal_digit(a[i+1])?digit_sign(a[i]):0;
        int sign_b=digit_sign(b[j])&&is_decimal_digit(b[j+1])?digit_sign(b[j]):0;
        if(!sign_a&&!sign_b&&!is_decimal_digit(a[i])&&!is_decimal_digit(b[j])){
            if(a[i]!=b[j]||!digit_pair(p,i++,j++,0))return 0;
            continue;
        }
        int first=p->count,cmp=0,clock=0;
        if((sign_a||sign_b)&&!digit_pair(p,sign_a?i++:-1,sign_b?j++:-1,0))return 0;
        int midnight=clock_face&&a[i]=='2'&&a[i+1]=='3'&&b[j]=='0'&&b[j+1]=='0';
        for(;;){
            int n=digit_end(a,i)-i,m=digit_end(b,j)-j;
            if(!n||!m)return 0;
            if(!cmp)cmp=digit_compare(a+i,n,b+j,m,0);
            if(!digit_columns(p,i,n,j,m,0))return 0;
            i+=n;j+=m;
            if(a[i]!=':'||b[j]!=':'||!is_decimal_digit(a[i+1])||!is_decimal_digit(b[j+1]))break;
            clock=1;
            if(!digit_pair(p,i++,j++,0))return 0;
        }
        int dot_a=a[i]=='.'&&is_decimal_digit(a[i+1]);
        int dot_b=b[j]=='.'&&is_decimal_digit(b[j+1]);
        if(dot_a||dot_b){
            if(!digit_pair(p,dot_a?i++:-1,dot_b?j++:-1,0))return 0;
            int n=dot_a?digit_end(a,i)-i:0,m=dot_b?digit_end(b,j)-j:0;
            if(!cmp)cmp=digit_compare(a+i,n,b+j,m,1);
            if(!digit_columns(p,i,n,j,m,1))return 0;
            i+=n;j+=m;
        }
        DigitUnit x=digit_unit(a+i),y=digit_unit(b+j);
        if(x.family==y.family&&x.rank!=y.rank){
            /* Formatters promote only when the next unit threshold is hit. */
            cmp=x.rank<y.rank?1:-1;
            if(x.skip&&!digit_pair(p,i++,j++,0))return 0;
            if(!digit_pair(p,x.prefix?i++:-1,y.prefix?j++:-1,0))return 0;
        }
        if((sign_a<0)!=(sign_b<0))cmp=sign_a<0?1:-1;
        else if(sign_a<0)cmp=-cmp;
        if(forward||(midnight&&clock))cmp=1;
        for(int k=first;k<p->count;k++){
            DigitSlot *s=p->slot+k;
            if(s->was>=0&&s->now>=0&&a[s->was]==b[s->now])continue;
            if(!cmp)return 0;
            s->dir=(int8_t)cmp;changed=1;
        }
    }
    return changed;
}
#endif
