/* Session-local CedarC operations for the two raw phone protocols. Keep the
 * SDK's global table untouched: other users include the PC and DLNA paths. */
#include "../../../device/include/wfd_budget.h"
#include <pthread.h>
static struct ScMemOpsS wfd_ops;
static pthread_mutex_t wfd_alloc_lock=PTHREAD_MUTEX_INITIALIZER;
static int wfd_alloc_failed;

static int wfd_meminfo(int *available,int *reserved){
    FILE *file=fopen("/proc/meminfo","r");
    if(!file)return 0;
    int kb=0,cma=0;char line[128];
    while(fgets(line,sizeof line,file)){
        if(sscanf(line,"MemAvailable: %d",&kb)==1)continue;
        if(sscanf(line,"CmaFree: %d",&cma)==1&&kb>0)break;
    }
    fclose(file);
    *available=kb;*reserved=cma;
    return kb>0;
}
static int wfd_available(int need_kb){
    int kb,cma;
    return wfd_meminfo(&kb,&cma)&&dsc_wfd_room(kb,cma,need_kb);
}
int video_wfd_fits(unsigned w,unsigned h,int refs){
    int kb,cma;
    return wfd_meminfo(&kb,&cma)&&dsc_wfd_fits(kb,cma,w,h,refs);
}
int video_mobile_fits(unsigned w,unsigned h,int refs){
    int kb,cma;
    return wfd_meminfo(&kb,&cma)&&dsc_mobile_decoder_fits(kb,cma,w,h,refs);
}
static void *wfd_alloc(int size,void *ops,void *self,int uncached){
    void *(*allocate)(int,void *,void *)=uncached?memory->palloc_no_cache:memory->palloc;
    if(size<=0||!allocate)return NULL;
    if(size<65536)return allocate(size,ops,self);
    pthread_mutex_lock(&wfd_alloc_lock);
    void *p=NULL;
    if(!wfd_alloc_failed&&wfd_available(((unsigned)size+1023)/1024))p=allocate(size,ops,self);
    if(!p)wfd_alloc_failed=1;
    pthread_mutex_unlock(&wfd_alloc_lock);
    return p;
}
static void *wfd_cached(int n,void *ops,void *self){return wfd_alloc(n,ops,self,0);}
static void *wfd_uncached(int n,void *ops,void *self){return wfd_alloc(n,ops,self,1);}
static int wfd_guard(VConfig *cfg){
    if(!memory||!memory->palloc)return 0;
    wfd_alloc_failed=0;wfd_ops=*memory;
    wfd_ops.palloc=wfd_cached;
    if(memory->palloc_no_cache)wfd_ops.palloc_no_cache=wfd_uncached;
    cfg->memops=&wfd_ops;
    return 1;
}
