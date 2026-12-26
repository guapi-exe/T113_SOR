/* Offline, bounded spelling lattice for the built-in notes editor. Generated
 * tables are read-only; no user input is logged or written to the dictionary. */
#include "note_words.h"

enum { PY_LEN=48, PY_FRONT=12, PY_PICK=12, PY_SYLLABLES=sizeof(note_pinyin)/sizeof(note_pinyin[0]) };

typedef struct {
    int end, cost, next, first;
    const unsigned char *word; /* NULL for a single glyph */
} PyStep;
typedef struct {
    const char *input;
    int length, initials, count;
    PyStep path[PY_LEN+1], front[PY_FRONT];
} PyQuery;

static int py_match(const PyQuery *q,int at,int index){
    const char *key=note_pinyin[index].reading;
    if(at>=q->length || q->input[at]!=*key)return -1;
    if(q->initials)return at+1;
    int len=(int)strlen(key);
    if(strncmp(q->input+at,key,len))return -1;
    at+=len;
    return at+(q->input[at]=='\'');
}
static int py_better(PyStep a,PyStep b){
    if(a.end!=b.end)return a.end>b.end;
    if(a.cost!=b.cost)return a.cost<b.cost;
    return a.next>b.next;
}
static void py_offer(PyQuery *q,int start,int next,int first,const unsigned char *word,int cost){
    PyStep s={q->path[next].end,cost+q->path[next].cost,next,first,word};
    if(py_better(s,q->path[start]))q->path[start]=s;
    if(start || !word)return;
    int i=q->count;
    while(i>0 && py_better(s,q->front[i-1])){
        if(i<PY_FRONT)q->front[i]=q->front[i-1];
        i--;
    }
    if(i<PY_FRONT){q->front[i]=s;if(q->count<PY_FRONT)q->count++;}
}
static int py_index(const unsigned char *p,int item,int *glyph){
    int code=p[2*item]+256*p[2*item+1];
    *glyph=code&127;
    return code>>7;
}
/* Optimize the longest convertible prefix first. Keeping the tail uncommitted
 * makes an unfinished syllable or typo recoverable, even after selecting a word. */
static void py_solve(PyQuery *q){
    for(int i=q->length;i>=0;--i){
        q->path[i]=(PyStep){i,0,i,-1,NULL};
        if(i==q->length)continue;
        for(int k=0;k<(int)PY_SYLLABLES;k++){
            int after=py_match(q,i,k);
            if(after<0)continue;
            const char *r=note_pinyin[k].reading;
            if(!q->initials){
                int rare=!strcmp(r,"m")||!strcmp(r,"n")||!strcmp(r,"ng")||!strcmp(r,"hng");
                py_offer(q,i,after,k,NULL,rare?120:42);
            }
            if(after==q->length)continue;
            const unsigned char *p=note_words+2*note_offsets[k],*end=note_words+2*note_offsets[k+1];
            for(;p<end;){
                int n=2+(p[0]>>6),at=after,penalty=0;
                for(int j=1;j<n && at>=0;j++){
                    int glyph,idx=py_index(p,j,&glyph);
                    int from=at;
                    at=py_match(q,from,idx);
                    /* Allow the last typed syllable of a word to be incomplete,
                     * below exact phrases but ahead of unrelated single glyphs. */
                    if(at<0 && !q->initials && j==n-1 && from<q->length &&
                       !strncmp(q->input+from,note_pinyin[idx].reading,q->length-from)){
                        at=q->length;penalty=28;
                    }
                }
                if(at>=0)py_offer(q,i,at,k,p,76-(p[0]&63)+penalty);
                p+=2*n;
            }
        }
    }
}

/* All glyphs of the bundled GB2312 inventory have three-byte UTF-8 encodings. */
static int py_append(char *text,int pos,PyStep s){
    const unsigned char *p=s.word;
    int n=p?2+(p[0]>>6):1;
    for(int j=0;j<n;j++){
        int glyph=p?p[1]:0,idx=j?py_index(p,j,&glyph):s.first;
        memcpy(text+pos,note_pinyin[idx].characters+3*glyph,3);pos+=3;
    }
    text[pos]=0;return pos;
}
static void py_choice(cJSON *list,const char *text,int used){
    cJSON *item=cJSON_CreateObject();
    cJSON_AddStringToObject(item,"text",text);cJSON_AddNumberToObject(item,"used",used);
    cJSON_AddItemToArray(list,item);
}
static void py_candidates(cJSON *ctx,const char *input){
    size_t n=strlen(input);
    if(!n||n>PY_LEN||strspn(input,"abcdefghijklmnopqrstuvwxyz'")!=n)return;
    PyQuery q={.input=input,.length=(int)n};
    q.initials=n>=2 && !strpbrk(input,"aeiouv'");
    py_solve(&q);
    if(q.initials && q.path[0].end!=q.length){q.initials=0;q.count=0;py_solve(&q);}
    PyStep best=q.path[0];
    if(best.first<0)return;
    cJSON *list=cJSON_AddArrayToObject(ctx,"noteChoices");
    char sentence[PY_PICK*3+1]={0},word[16];int used=0,bytes=0;
    while(used<best.end){
        PyStep s=q.path[used];
        int chars=s.word?2+(s.word[0]>>6):1;
        if(bytes+chars*3>PY_PICK*3)break;
        bytes=py_append(sentence,bytes,s);used=s.next;
    }
    py_choice(list,sentence,used);
    /* Keep the original spelling for edits. Only the preview is segmented. */
    if(!q.initials){
        char display[PY_LEN*2+1];int size=0,start=0;
        while(start<best.end){
            PyStep step=q.path[start];const unsigned char *word=step.word;
            int count=word?2+(word[0]>>6):1;
            for(int j=0;j<count && start<step.next;j++){
                int glyph,idx=j?py_index(word,j,&glyph):step.first;
                int end=py_match(&q,start,idx);
                if(end<0)end=step.next;
                if(size && input[start-1]!='\'')display[size++]=' ';
                memcpy(display+size,input+start,end-start);size+=end-start;start=end;
            }
        }
        if(start<q.length && input[start-1]!='\'')display[size++]=' ';
        memcpy(display+size,input+start,n-start+1);
        cJSON_AddStringToObject(ctx,"noteSpelling",display);
    }
    for(int i=0;i<q.count;i++){
        PyStep s=q.front[i];
        if(best.word && s.first==best.first && s.next<best.next &&
           (s.word[0]>>6)==(best.word[0]>>6))continue;
        py_append(word,0,s);
        if(strcmp(word,sentence))py_choice(list,word,s.next);
    }
    if(q.initials)return;
    int first=best.first;
    for(int k=0;k<(int)PY_SYLLABLES;k++){
        if(!strcmp(note_pinyin[k].reading,input)){
            /* Legacy card versions expect one string of exact single characters. */
            cJSON_AddStringToObject(ctx,"noteCandidates",note_pinyin[k].characters);
            first=k;break;
        }
    }
    int take=py_match(&q,0,first);
    for(const char *p=note_pinyin[first].characters;*p;p+=3){
        memcpy(word,p,3);word[3]=0;
        if(strcmp(word,sentence))py_choice(list,word,take);
    }
}
