/* LAN printer service. Only the worker owns profiles, credentials and network
 * handles. The UI exchanges bounded owned JSON through a short-held mutex. */
#include "desk_printers.h"
#include "desk_clock.h"
#include "management.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
/* Winsock2 must precede windows.h; sddl.h depends on Windows types. */
// clang-format off
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <sddl.h>
#include <io.h>
#include <sys/stat.h>
// clang-format on
typedef CRITICAL_SECTION PMutex;
#define LOCK(p) EnterCriticalSection(&(p)->mutex)
#define UNLOCK(p) LeaveCriticalSection(&(p)->mutex)
#define sockclose closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
typedef pthread_mutex_t PMutex;
#define LOCK(p) pthread_mutex_lock(&(p)->mutex)
#define UNLOCK(p) pthread_mutex_unlock(&(p)->mutex)
#define sockclose close
#endif
#ifdef DESK_WITH_CURL
#include <curl/curl.h>
#endif
#define PMAX 16
#define QMAX 32
#define REPLY_MAX (1024U * 1024U)
typedef struct {
    cJSON *pair, *status;
#ifdef DESK_WITH_CURL
    CURL *mqtt;
    cJSON *mqtt_state;
    uint64_t mqtt_last;
#endif
    uint64_t due, last_fresh;
    unsigned failures;
    char control_job[257];
    int control_target,force_report;
    uint64_t requested_at;
    char active_job[257],completed_job[257];
    int job_active,completion_pending;
} Printer;
static void disconnect_mqtt(Printer *r){
#ifdef DESK_WITH_CURL
    if(r->mqtt)curl_easy_cleanup(r->mqtt);
    cJSON_Delete(r->mqtt_state);r->mqtt_state=NULL;
    r->mqtt=NULL;r->mqtt_last=0;
#else
    (void)r;
#endif
}
#define FARM_MAX (2*PMAX)
#define FARM_HISTORY 64
typedef struct {
    char key[72],title[257],last_issue[32],stamp[32];
    int active,partial,cooling,armed;
    double task,subtask,start,elapsed,grams,mm;
    unsigned material_attempts,plate;
    uint64_t material_after;
    uint64_t seen;
} FarmMachine;
typedef struct {
    FarmMachine units[FARM_MAX];
    cJSON *history,*pending;
    char path[DESK_PATH];
    int dirty,failed;
} Farm;
typedef struct {
    PMutex mutex;
#ifdef _WIN32
    HANDLE thread;
#else
    pthread_t thread;
#endif
    int started, stop, changed, writable, available, video;
    unsigned revision;
    char path[DESK_PATH], error[DESK_ERR];
    cJSON *published, *candidates, *queue[QMAX];
    unsigned qhead, qcount;
    cJSON *receipts;
    char completed[PMAX][420],completed_key[PMAX][72],pending[65];
    unsigned completed_count, recent_cursor;
    struct { char serial[65]; uint64_t at; int cloud; } recent_finish[PMAX];
    int scanning;
    Printer printers[PMAX];
    unsigned count, next_poll;
    struct DeskCloud *cloud;
    Farm farm;
    struct PrinterMedia *media;
} Printers;
/* Only workers close their own network handles. Drain explicit commands
 * even when an unrelated TV stream has suspended periodic sampling. */
void desk_printers_video(Desk *d,int active){
    Printers *p=d->printers;if(!p)return;
    LOCK(p);p->video=active;UNLOCK(p);
}
static int stopping(Printers *p) {
    int v;
    LOCK(p);
    v = p->stop;
    UNLOCK(p);
    return v;
}
static void text(cJSON *v, const char *k, const char *s) { dj_set(v, k, cJSON_CreateString(s)); }
static int clean(const char *s, size_t max) {
    if (!s || strlen(s) > max)
        return 0;
    for (; *s; s++)
        if ((unsigned char)*s < 32 || (unsigned char)*s == 127)
            return 0;
    return 1;
}
static int ident(const char *s) {
    if (!s || !*s || strlen(s) > 64)
        return 0;
    for (; *s; s++)
        if (!isalnum((unsigned char)*s) && *s != '_' && *s != '-')
            return 0;
    return 1;
}
/* Deliberately accept literal RFC1918/link-local IPv4 only: no DNS rebinding,
 * public destinations, proxy inheritance, userinfo or URL path ambiguity. */
static int endpoint(const cJSON *profile, char *out, size_t cap) {
    const char *kind = dj_str(profile, "kind", "");
    const char *a = dj_str(profile, "address", "");
    char host[128], tail;
    unsigned a0, a1, a2, a3, port = 0;
    int n = 0, tls = 0;
    if (!strncmp(a, "http://", 7))
        a += 7;
    else if (!strncmp(a, "https://", 8)) {
        a += 8;
        tls = 1;
    }
    if (strlen(a) >= sizeof(host))
        return 0;
    strcpy(host, a);
    char *colon = strchr(host, ':');
    if (colon) {
        *colon++ = 0;
        if (sscanf(colon, "%u%c", &port, &tail) != 1 || !port || port > 65535)
            return 0;
    }
    if (sscanf(host, "%u.%u.%u.%u%n", &a0, &a1, &a2, &a3, &n) != 4 || host[n] || a0 > 255 ||
        a1 > 255 || a2 > 255 || a3 == 0 || a3 >= 255)
        return 0;
    if (!(a0 == 10 || (a0 == 172 && a1 >= 16 && a1 <= 31) || (a0 == 192 && a1 == 168) ||
          (a0 == 169 && a1 == 254)))
        return 0;
    if (!strcmp(kind, "bambu")) {
        tls = 1;
        if (!port)
            port = 8883;
    } else if (!strcmp(kind, "moonraker")) {
        if (!port)
            port = tls ? 443 : 7125;
    } else if (!strcmp(kind, "octoprint")) {
        if (!port)
            port = tls ? 443 : 80;
    } else
        return 0;
    snprintf(out, cap, "%s://%u.%u.%u.%u:%u", tls ? "https" : "http", a0, a1, a2, a3, port);
    return 1;
}
static cJSON *empty_status(void) {
    return dj_parse(
        "{\"connection\":\"unconfigured\",\"stale\":true,\"state\":\"unknown\",\"jobName\":null,"
        "\"progress\":null,\"remainingSeconds\":null,\"currentLayer\":null,\"totalLayers\":null,"
        "\"nozzle\":{\"actual\":null,\"target\":null},\"bed\":{\"actual\":null,\"target\":null},"
        "\"chamber\":{\"actual\":null,\"target\":null},\"lightOn\":null,\"capabilities\":[],"
        "\"message\":\"Awaiting local printer\",\"updatedAt\":null}");
}
/* Called under the publisher lock by both transports. A single physical
 * machine may finish the same job over LAN and cloud a few seconds apart. */
static void queue_completion(Printers *p,Printer *r,int cloud) {
    if(!r->completion_pending||p->completed_count>=PMAX)return;
    const cJSON *pr=dj_get(r->pair,"profile");
    char normalized[65];const char *sn=dj_str(pr,"serial","");
    snprintf(normalized,sizeof(normalized),"%.64s",sn);
    for(char *t=normalized;*t;t++)*t=(char)tolower((unsigned char)*t);
    sn=normalized;
    r->completion_pending=0;
    if(*sn&&!strcmp(dj_str(pr,"kind",""),"bambu")){
        uint64_t now=desk_millis();
        for(unsigned i=0;i<PMAX;i++){
            if(p->recent_finish[i].cloud==cloud||now-p->recent_finish[i].at>30000)continue;
            if(!strcmp(p->recent_finish[i].serial,sn))return;
        }
        unsigned i=p->recent_cursor++%PMAX;
        p->recent_finish[i].at=now;p->recent_finish[i].cloud=cloud;
        snprintf(p->recent_finish[i].serial,sizeof(p->recent_finish[i].serial),"%.64s",sn);
    }
    int serial_key=*sn&&!strcmp(dj_str(pr,"kind",""),"bambu");
    snprintf(p->completed_key[p->completed_count],sizeof(p->completed_key[0]),"%s%.64s",
             serial_key?"b-":"l-",serial_key?sn:dj_str(pr,"id",""));
    snprintf(p->completed[p->completed_count++],sizeof(p->completed[0]),"%s%s%s",
             dj_str(pr,"name","3D 打印机"),*r->completed_job?" · ":"",r->completed_job);
}
static void publish(Printers *p) {
    cJSON *s = cJSON_CreateObject(), *list = cJSON_CreateArray();
    cJSON_AddBoolToObject(s, "available", p->available);
    cJSON_AddBoolToObject(s, "scanning", p->scanning);
    cJSON_AddStringToObject(s, "error", p->error);
    cJSON_AddNumberToObject(s, "revision", ++p->revision);
    cJSON_AddItemToObject(s, "printers", list);
    cJSON_AddItemToObject(s, "candidates", dj_clone(p->candidates));
    cJSON_AddItemToObject(s,"receipts",p->receipts?dj_clone(p->receipts):cJSON_CreateArray());
    for (unsigned i = 0; i < p->count; i++) {
        Printer *r = &p->printers[i];
        const cJSON *profile=dj_get(r->pair,"profile");
        if (!dj_bool(profile,"enabled",1)||(r->last_fresh && desk_millis() - r->last_fresh > 15000+1000*dj_num(profile,"pollIntervalSeconds",5))) {
            dj_set(r->status, "stale", cJSON_CreateTrue());
            dj_set(r->status, "capabilities", cJSON_CreateArray());
        }
        cJSON *v = cJSON_CreateObject();
        cJSON_AddItemToObject(v, "profile", dj_clone(dj_get(r->pair, "profile")));
        cJSON_AddStringToObject(dj_get(v,"profile"),"certificateFingerprint",dj_str(r->pair,"certificateSha256",""));
        cJSON_AddBoolToObject(v, "secretConfigured", *dj_str(r->pair, "secret", "") != 0);
        cJSON_AddItemToObject(v, "status", dj_clone(r->status));
        cJSON_AddItemToArray(list, v);
    }
    LOCK(p);
    cJSON *old = p->published;
    for(unsigned i=0;i<p->count;i++)queue_completion(p,&p->printers[i],0);
    p->published = s;
    p->changed = 1;
    UNLOCK(p);
    cJSON_Delete(old);
}
static int persist(Printers *p) {
    if (!p->writable) {
        snprintf(p->error, sizeof(p->error), "Private printer storage is unavailable");
        return 0;
    }
    cJSON *a = cJSON_CreateArray();
    for (unsigned i = 0; i < p->count; i++)
        cJSON_AddItemToArray(a, dj_clone(p->printers[i].pair));
    char *t = cJSON_PrintUnformatted(a);
    cJSON_Delete(a);
    if (!t)
        return 0;
    char tmp[DESK_PATH + 8];
    snprintf(tmp, sizeof(tmp), "%s.tmp", p->path);
    int ok = 0;
#ifdef _WIN32
    PSECURITY_DESCRIPTOR sd = NULL;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(A;;FA;;;OW)", SDDL_REVISION_1,
                                                             &sd, NULL)) {
        SECURITY_ATTRIBUTES sa = {sizeof(sa), sd, FALSE};
        HANDLE f = CreateFileA(tmp, GENERIC_WRITE, 0, &sa, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            BY_HANDLE_FILE_INFORMATION info;
            DWORD written = 0;
            size_t len = strlen(t);
            ok = GetFileInformationByHandle(f, &info) &&
                 !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                 SetFileSecurityA(
                     tmp, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sd) &&
                 WriteFile(f, t, (DWORD)len, &written, NULL) && written == len &&
                 FlushFileBuffers(f);
            CloseHandle(f);
        }
        LocalFree(sd);
    }
    if (ok)
        ok = MoveFileExA(tmp, p->path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd >= 0) {
        if (fchmod(fd, 0600) == 0) {
            size_t left = strlen(t), off = 0;
            while (left) {
                ssize_t n = write(fd, t + off, left);
                if (n < 0 && errno == EINTR)
                    continue;
                if (n <= 0)
                    break;
                left -= (size_t)n;
                off += (size_t)n;
            }
            ok = left == 0 && fsync(fd) == 0;
        }
        if (close(fd))
            ok = 0;
    }
    if (ok)
        ok = rename(tmp, p->path) == 0;
    /* The pin must survive a power loss before any credential is sent. */
    if (ok) {
        char directory[DESK_PATH];
        snprintf(directory, sizeof(directory), "%s", p->path);
        char *slash = strrchr(directory, '/');
        if (slash) *slash = 0;
        int parent = open(slash && *directory ? directory : ".", O_RDONLY | O_DIRECTORY);
        ok = parent >= 0 && fsync(parent) == 0;
        if (parent >= 0) close(parent);
    }
#endif
    memset(t, 0, strlen(t));
    free(t);
    if (!ok)
        snprintf(p->error, sizeof(p->error), "Private printer pairing could not be saved");
    return ok;
}
static void failed(Printer *r, const char *message) {
    uint64_t now = desk_millis();
    uint64_t interval = (uint64_t)dj_num(dj_get(r->pair,"profile"),"pollIntervalSeconds",5)*1000;
    if (r->failures < 6) r->failures++;
    uint64_t retry_window = interval * 2;
    if (retry_window < 60000) retry_window = 60000;
    int recently_online = r->last_fresh && now - r->last_fresh < retry_window;
    int missing_credentials = strstr(message,"credential is not configured") ||
        strstr(message,"requires serial and LAN access code");
    int certificate_problem = strstr(message,"certificate changed") ||
        strstr(message,"cannot save certificate pin") || strstr(message,"cannot expose certificate");
    const char *connection = missing_credentials ? "unconfigured" : certificate_problem ? "error" :
        r->failures < 6 && (!r->last_fresh || recently_online) ? "connecting" : "offline";
    text(r->status, "connection", connection);
    dj_set(r->status, "stale", cJSON_CreateTrue());
    dj_set(r->status, "capabilities", cJSON_CreateArray());
    text(r->status, "message", message);
    r->due = now + ((uint64_t)1000 << (r->failures > 4 ? 4 : r->failures));
}
static void number(cJSON *to, const char *k, const cJSON *v, double scale, double min, double max) {
    if (cJSON_IsNumber(v) && isfinite(v->valuedouble) && v->valuedouble >= min &&
        v->valuedouble <= max)
        dj_set(to, k, cJSON_CreateNumber(v->valuedouble * scale));
}
static void temperature(cJSON *s, const char *k, const cJSON *v, const char *a, const char *t) {
    cJSON *o = dj_get(s, k);
    number(o, "actual", dj_get(v, a), 1, -50, 1000);
    number(o, "target", dj_get(v, t), 1, 0, 1000);
}
static int capable(const cJSON *s, const char *act) {
    cJSON *a = dj_get(s, "capabilities");
    for (cJSON *v = a ? a->child : NULL; v; v = v->next)
        if (cJSON_IsString(v) && !strcmp(v->valuestring, act))
            return 1;
    return 0;
}
/* Fixed, typed controls only. A job confirmation never carries printer code. */
static const char *const adjustments[]={"speed","fanPart","fanAux","fanChamber"};
static int adjustment_index(const char *type){
    for(int i=0;i<4;++i)if(!strcmp(type,adjustments[i]))return i;
    return -1;
}
static int valid_adjustment(int i,const cJSON *target){
    if(i<0||i>3||!cJSON_IsNumber(target))return 0;
    double n=target->valuedouble;
    if(!isfinite(n)||n<0||n>100||n!=floor(n))return 0;
    return i==0?(n>=1&&n<=4):((int)n%25==0);
}
static int printer_control(const char *type){
    return !strcmp(type,"pause")||!strcmp(type,"resume")||!strcmp(type,"cancel")||
           !strcmp(type,"lightOn")||!strcmp(type,"lightOff")||adjustment_index(type)>=0;
}
static void fresh(Printer *r, cJSON *s, int controls) {
    char stamp[32];
    desk_iso(time(NULL), stamp);
    text(s, "updatedAt", stamp);
    text(s, "connection", "online");
    dj_set(s, "stale", cJSON_CreateFalse());
    cJSON *c = dj_get(s, "capabilities");
    const cJSON *pr=dj_get(r->pair,"profile");
    int lan_bambu=!strcmp(dj_str(pr,"kind",""),"bambu")&&strcmp(dj_str(pr,"source",""),"cloud");
    int enabled=dj_bool(pr,"allowControl",0)&&dj_bool(pr,"enabled",1);
    if (controls && enabled) {
        const char *state = dj_str(s, "state", "");
        if (!strcmp(state, "printing")) {
            cJSON_AddItemToArray(c, cJSON_CreateString("pause"));
            cJSON_AddItemToArray(c, cJSON_CreateString("cancel"));
        }
        if (!strcmp(state, "paused")) {
            cJSON_AddItemToArray(c, cJSON_CreateString("resume"));
            cJSON_AddItemToArray(c, cJSON_CreateString("cancel"));
        }
        if(lan_bambu&&!strcmp(state,"printing")&&*dj_str(s,"jobName","")){
            for(int i=0;i<4;i++)if(cJSON_IsNumber(dj_get(s,adjustments[i])))
                cJSON_AddItemToArray(c,cJSON_CreateString(adjustments[i]));
        }
    }
    /* Bambu exposes chamber LEDs separately from signed print commands.
     * Require local opt-in and a real lamp report, rechecked before sending. */
    if(enabled&&cJSON_IsBool(dj_get(s,"lightOn"))&&(controls||lan_bambu)){
        cJSON_AddItemToArray(c,cJSON_CreateString(dj_bool(s,"lightOn",0)?"lightOff":"lightOn"));
    }
    const char *job_state=dj_str(s,"state",""),*name=dj_str(s,"jobName","");
    if(!strcmp(job_state,"printing")||!strcmp(job_state,"paused")){
        r->job_active=1;
        if(*name)snprintf(r->active_job,sizeof(r->active_job),"%s",name);
    }else if(strcmp(job_state,"unknown")){
        int finished=!strcmp(job_state,"complete");
        if(r->job_active&&finished&&(!*name||!*r->active_job||!strcmp(name,r->active_job))){
            r->completion_pending=1;
            snprintf(r->completed_job,sizeof(r->completed_job),"%s",*name?name:r->active_job);
        }
        r->job_active=0;r->active_job[0]=0;
    }
    cJSON_Delete(r->status);
    r->status = s;
    r->failures = 0;
    r->last_fresh = desk_millis();
    r->due = r->last_fresh + (uint64_t)dj_num(dj_get(r->pair,"profile"),"pollIntervalSeconds",5)*1000;
}
#ifdef DESK_WITH_CURL
/* SHA-256 is local to certificate pinning and needs no TLS SDK headers. */
static uint32_t rr(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }
static void sha256(const unsigned char *data, size_t len, char out[65]) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2};
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    size_t blocks = (len + 9 + 63) / 64;
    for (size_t z = 0; z < blocks; z++) {
        unsigned char b[64] = {0};
        uint32_t w[64];
        for (unsigned j = 0; j < 64; j++) {
            size_t pos = z * 64 + j;
            if (pos < len)
                b[j] = data[pos];
            else if (pos == len)
                b[j] = 128;
            else if (pos >= blocks * 64 - 8)
                b[j] = (unsigned char)(((uint64_t)len * 8) >> ((blocks * 64 - 1 - pos) * 8));
        }
        for (int j = 0; j < 16; j++)
            w[j] = ((uint32_t)b[j * 4] << 24) | ((uint32_t)b[j * 4 + 1] << 16) |
                   ((uint32_t)b[j * 4 + 2] << 8) | b[j * 4 + 3];
        for (int j = 16; j < 64; j++)
            w[j] = w[j - 16] + (rr(w[j - 15], 7) ^ rr(w[j - 15], 18) ^ (w[j - 15] >> 3)) +
                   w[j - 7] + (rr(w[j - 2], 17) ^ rr(w[j - 2], 19) ^ (w[j - 2] >> 10));
        uint32_t a = h[0], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], v = h[7], bb = h[1];
        for (int j = 0; j < 64; j++) {
            uint32_t t = v + (rr(e, 6) ^ rr(e, 11) ^ rr(e, 25)) + ((e & f) ^ ((~e) & g)) + k[j] +
                         w[j],
                     u = (rr(a, 2) ^ rr(a, 13) ^ rr(a, 22)) + ((a & bb) ^ (a & c) ^ (bb & c));
            v = g;
            g = f;
            f = e;
            e = d + t;
            d = c;
            c = bb;
            bb = a;
            a = t + u;
        }
        h[0] += a;
        h[1] += bb;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += v;
    }
    for (int i = 0; i < 8; i++)
        snprintf(out + i * 8, 9, "%08x", (unsigned)h[i]);
}
static int printer_cert(CURL *c, char out[65]) {
    struct curl_certinfo *info = NULL;
    if (curl_easy_getinfo(c, CURLINFO_CERTINFO, &info) != CURLE_OK || !info ||
        info->num_of_certs < 1)
        return 0;
    for (struct curl_slist *l = info->certinfo[0]; l; l = l->next) {
        const char *b = strstr(l->data, "-----BEGIN CERTIFICATE-----");
        if (!b)
            continue;
        b += 27;
        unsigned char der[16384];
        size_t n = 0;
        unsigned accum = 0, bits = 0;
        for (; *b && *b != '-'; b++) {
            const char *alphabet =
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            const char *x = strchr(alphabet, *b);
            if (*b == '=')
                break;
            if (!x)
                continue;
            accum = (accum << 6) | (unsigned)(x - alphabet);
            bits += 6;
            if (bits >= 8) {
                bits -= 8;
                if (n == sizeof(der))
                    return 0;
                der[n++] = (unsigned char)(accum >> bits);
            }
        }
        if (n < 32)
            return 0;
        sha256(der, n, out);
        return 1;
    }
    return 0;
}
typedef struct {
    char *data;
    size_t len;
    Printers *p;
} Reply;
static size_t receive(char *data, size_t size, size_t count, void *arg) {
    Reply *r = arg;
    size_t n = size * count;
    if (n > REPLY_MAX - r->len || stopping(r->p))
        return 0;
    char *t = realloc(r->data, r->len + n + 1);
    if (!t)
        return 0;
    r->data = t;
    memcpy(t + r->len, data, n);
    r->len += n;
    t[r->len] = 0;
    return n;
}
static int progress(void *arg, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d) {
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    return stopping(arg);
}
static CURL *transport(Printers *p, const char *url) {
    CURL *c = curl_easy_init();
    if (!c)
        return NULL;
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_PROXY, "");
    curl_easy_setopt(c, CURLOPT_NOPROXY, "*");
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 2000L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, 4000L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, p);
    return c;
}
static cJSON *http(Printers *p, Printer *r, const char *path, const char *body, int v2, char *err) {
    char base[256], url[512];
    if (!endpoint(dj_get(r->pair, "profile"), base, sizeof(base)))
        return NULL;
    snprintf(url, sizeof(url), "%s/%s", base, path);
    CURL *c = transport(p, url);
    if (!c) {
        snprintf(err, DESK_ERR, "HTTP transport unavailable");
        return NULL;
    }
    Reply reply = {NULL, 0, p};
    struct curl_slist *h = NULL;
    char key[320];
    const char *secret = dj_str(r->pair, "secret", "");
    if (*secret) {
        snprintf(key, sizeof(key), "X-Api-Key: %s", secret);
        h = curl_slist_append(h, key);
    }
    if (v2)
        h = curl_slist_append(h, "X-OctoPrint-Api-Version: 2.0.0");
    if (body) {
        h = curl_slist_append(h, "Content-Type: application/json");
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body);
    }
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &reply);
    CURLcode code = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    cJSON *v = NULL;
    if (code == CURLE_OK && status >= 200 && status < 300) {
        v = reply.len ? dj_parse(reply.data) : cJSON_CreateNull();
        if (dj_get(v, "error")) {
            cJSON_Delete(v);
            v = NULL;
        }
    }
    if (!v)
        snprintf(err, DESK_ERR,
                 code == CURLE_OK ? "Printer API refused/invalid reply (HTTP %ld)"
                                  : "Printer connection failed (HTTP %ld)",
                 status);
    free(reply.data);
    curl_slist_free_all(h);
    curl_easy_cleanup(c);
    return v;
}
static int http_poll(Printers *p, Printer *r, const char *action, char *err) {
    const char *kind = dj_str(dj_get(r->pair, "profile"), "kind", "");
    int moon = !strcmp(kind, "moonraker"), v2 = 0;
    cJSON *s = empty_status(), *a = NULL, *b = NULL;
    if (!moon) {
        cJSON *ver = http(p, r, "api/version", NULL, 0, err);
        if (!ver)
            goto bad;
        const char *sv = dj_str(ver, "server", "");
        v2 = atoi(sv) >= 2;
        if (!*sv) {
            cJSON_Delete(ver);
            snprintf(err, DESK_ERR, "Invalid OctoPrint version");
            goto bad;
        }
        cJSON_Delete(ver);
    }
    if (moon) {
        a = http(p, r,
                 "printer/objects/query?webhooks&virtual_sdcard&print_stats&extruder&heater_bed&fan&gcode_move",
                 NULL, 0, err);
        if (!a)
            goto bad;
        cJSON *st = dj_get(dj_get(a, "result"), "status"), *ps = dj_get(st, "print_stats");
        if (!cJSON_IsObject(ps)) {
            snprintf(err, DESK_ERR, "Moonraker has no print status");
            goto bad;
        }
        const char *raw = dj_str(ps, "state", "unknown");
        text(s, "state",
             !strcmp(raw, "standby") || !strcmp(raw, "cancelled") ? "idle"
             : !strcmp(raw, "printing") || !strcmp(raw, "paused") || !strcmp(raw, "complete") ||
                     !strcmp(raw, "error")
                 ? raw
                 : "unknown");
        if (strcmp(dj_str(dj_get(st, "webhooks"), "state", "ready"), "ready"))
            text(s, "state", "error");
        if (*dj_str(ps, "filename", ""))
            text(s, "jobName", dj_str(ps, "filename", ""));
        number(s,"elapsedSeconds",dj_get(ps,"print_duration"),1,0,1e8);
        number(s,"filamentMm",dj_get(ps,"filament_used"),1,0,1e9);
        number(s,"fanPart",dj_get(dj_get(st,"fan"),"speed"),100,0,1);
        number(s,"speedPercent",dj_get(dj_get(st,"gcode_move"),"speed_factor"),100,0,5);
        number(s, "progress", dj_get(dj_get(st, "virtual_sdcard"), "progress"), 100, 0, 1);
        number(s, "currentLayer", dj_get(dj_get(ps, "info"), "current_layer"), 1, 0, 1e9);
        number(s, "totalLayers", dj_get(dj_get(ps, "info"), "total_layer"), 1, 0, 1e9);
        temperature(s, "nozzle", dj_get(st, "extruder"), "temperature", "target");
        temperature(s, "bed", dj_get(st, "heater_bed"), "temperature", "target");
        text(s, "message", "Moonraker local status");
    } else {
        a = http(p, r, "api/job", NULL, v2, err);
        b = a ? http(p, r, "api/printer", NULL, v2, err) : NULL;
        if (!a || !b)
            goto bad;
        const char *raw = dj_str(a, "state", "");
        if (!*raw) {
            snprintf(err, DESK_ERR, "OctoPrint has no state");
            goto bad;
        }
        cJSON *flags = dj_get(dj_get(b, "state"), "flags");
        const char *state = dj_bool(flags, "error", 0)                             ? "error"
                            : dj_bool(flags, "paused", 0)                          ? "paused"
                            : dj_bool(flags, "printing", 0)                        ? "printing"
                            : !strcmp(raw, "Operational") || !strcmp(raw, "Ready") ? "idle"
                                                                                   : "unknown";
        if(!strcmp(state,"idle")&&dj_num(dj_get(a,"progress"),"completion",-1)>=100&&
           !dj_bool(flags,"cancelling",0)&&!dj_bool(flags,"error",0))state="complete";
        if(dj_bool(flags,"cancelling",0)||!strcmp(raw,"Cancelling"))state="cancelled";
        text(s, "state", state);
        cJSON *f = dj_get(dj_get(a, "job"), "file");
        const char *name = dj_str(f, "display", dj_str(f, "name", ""));
        if (*name)
            text(s, "jobName", name);
        number(s,"elapsedSeconds",dj_get(dj_get(a,"progress"),"printTime"),1,0,1e8);
        number(s, "progress", dj_get(dj_get(a, "progress"), "completion"), 1, 0, 100);
        number(s, "remainingSeconds", dj_get(dj_get(a, "progress"), "printTimeLeft"), 1, 0, 1e9);
        cJSON *t = dj_get(b, "temperature");
        temperature(s, "nozzle", dj_get(t, "tool0"), "actual", "target");
        temperature(s, "bed", dj_get(t, "bed"), "actual", "target");
        temperature(s, "chamber", dj_get(t, "chamber"), "actual", "target");
        text(s, "message", "OctoPrint local status");
    }
    int offline = !moon && (!strcmp(dj_str(a, "state", ""), "Offline") ||
                            !strcmp(dj_str(a, "state", ""), "Offline after error"));
    cJSON_Delete(a);
    cJSON_Delete(b);
    fresh(r, s, 1);
    if (offline) {
        text(r->status, "connection", "offline");
        dj_set(r->status, "stale", cJSON_CreateTrue());
        dj_set(r->status, "capabilities", cJSON_CreateArray());
    }
    if (action) {
        if ((*r->control_job && strcmp(r->control_job, dj_str(r->status, "jobName", ""))) ||
            !capable(r->status, action)) {
            snprintf(err, DESK_ERR, "Control no longer supported in current state");
            return 0;
        }
        char path[128], body[100];
        if (moon) {
            snprintf(path, sizeof(path), "printer/print/%s", action);
            strcpy(body, "{}");
        } else {
            strcpy(path, "api/job");
            if (!strcmp(action, "cancel"))
                strcpy(body, "{\"command\":\"cancel\"}");
            else
                snprintf(body, sizeof(body), "{\"command\":\"pause\",\"action\":\"%s\"}", action);
        }
        cJSON *result = http(p, r, path, body, v2, err);
        if (!result)
            return 0;
        if (moon && strcmp(dj_str(result, "result", ""), "ok")) {
            cJSON_Delete(result);
            snprintf(err, DESK_ERR, "Moonraker did not accept control");
            return 0;
        }
        cJSON_Delete(result);
        text(r->status, "message", "Command accepted; awaiting printer state");
        dj_set(r->status, "capabilities", cJSON_CreateArray());
        r->due = desk_millis() + 1000;
    }
    return 1;
bad:
    cJSON_Delete(a);
    cJSON_Delete(b);
    cJSON_Delete(s);
    return 0;
}
typedef struct {
    CURL *c;
    Printers *p;
    uint64_t deadline;
} Mqtt;
static int wire(Mqtt *m, unsigned char *b, size_t len, int send) {
    size_t off = 0;
    while (off < len && !stopping(m->p) && desk_millis() < m->deadline) {
        size_t n = 0;
        CURLcode rc = send ? curl_easy_send(m->c, b + off, len - off, &n)
                           : curl_easy_recv(m->c, b + off, len - off, &n);
        if (rc == CURLE_AGAIN) {
            desk_sleep(10);
            continue;
        }
        if (rc != CURLE_OK || !n)
            return 0;
        off += n;
    }
    return off == len;
}
static int packet(Mqtt *m, unsigned char h, const unsigned char *b, size_t n) {
    unsigned char head[5];
    size_t z = 1, left = n;
    head[0] = h;
    do {
        unsigned char x = (unsigned char)(left % 128);
        left /= 128;
        if (left)
            x |= 128;
        head[z++] = x;
    } while (left && z < 5);
    return wire(m, head, z, 1) && wire(m, (unsigned char *)b, n, 1);
}
static int packet_body(Mqtt *m, unsigned char **out, size_t *len) {
    unsigned char b;
    size_t n = 0, mul = 1;
    *out = NULL;
    for (int i = 0; i < 4; i++) {
        if (!wire(m, &b, 1, 0))
            return 0;
        n += (b & 127) * mul;
        if (!(b & 128))
            break;
        if (i == 3)
            return 0;
        mul *= 128;
    }
    if (n > REPLY_MAX)
        return 0;
    unsigned char *t = malloc(n + 1);
    if (!t)
        return 0;
    if (!wire(m, t, n, 0)) {
        free(t);
        return 0;
    }
    t[n] = 0;
    *out = t;
    *len = n;
    return 1;
}
static int next_packet(Mqtt *m, unsigned char *h, unsigned char **out, size_t *len) {
    *out=NULL;
    return wire(m,h,1,0)&&packet_body(m,out,len);
}
static size_t utf(unsigned char *b, const char *s) {
    size_t n = strlen(s);
    b[0] = (unsigned char)(n >> 8);
    b[1] = (unsigned char)n;
    memcpy(b + 2, s, n);
    return n + 2;
}
static int mqtt_publish(Mqtt *m, const char *serial, const char *payload, int qos) {
    unsigned char b[2048];
    char topic[128];
    snprintf(topic, sizeof(topic), "device/%s/request", serial);
    size_t n = utf(b, topic);
    if (qos) {
        b[n++] = 0;
        b[n++] = 2;
    }
    size_t z = strlen(payload);
    if (n + z > sizeof(b))
        return 0;
    memcpy(b + n, payload, z);
    return packet(m, qos ? 0x32 : 0x30, b, n + z);
}
static cJSON *mqtt_report(Mqtt *m, unsigned char h, unsigned char *b, size_t n,
                          const char *serial) {
    if ((h >> 4) != 3 || n < 2)
        return NULL;
    size_t topic = ((size_t)b[0] << 8) | b[1], off = 2 + topic;
    char wanted[128];
    snprintf(wanted, sizeof(wanted), "device/%s/report", serial);
    if (off > n || topic != strlen(wanted) || memcmp(b + 2, wanted, topic))
        return NULL;
    unsigned qos = (h >> 1) & 3;
    if (qos == 1) {
        if (off + 2 > n)
            return NULL;
        unsigned char ack[2] = {b[off], b[off + 1]};
        if (!packet(m, 0x40, ack, 2))
            return NULL;
        off += 2;
    } else if (qos)
        return NULL;
    if (off >= n)
        return NULL;
    return dj_parse((char *)b + off);
}
#include "printer_telemetry.inc"
static void merge(cJSON *to, const cJSON *from) {
    /* P1 reports are deltas. Retain only the fields used by this screen,
     * bounded independently of the printer's AMS and diagnostic payloads. */
    static const char *const fields[]={"gcode_state","subtask_name","gcode_file","mc_percent",
        "mc_remaining_time","layer_num","total_layer_num","nozzle_temper","nozzle_target_temper",
        "bed_temper","bed_target_temper","chamber_temper","lights_report","fun","flag3",
        "spd_lvl","spd_mag","cooling_fan_speed","big_fan1_speed","big_fan2_speed","wifi_signal",
        "stg_cur","print_error","task_id","subtask_id","plate_idx","print_type","gcode_start_time","total_weight"};
    if(dj_num(from,"msg",-1)==0){
        cJSON_DeleteItemFromObjectCaseSensitive(to,"ams");
        cJSON_DeleteItemFromObjectCaseSensitive(to,"hmsFault");
        for(size_t i=0;i<sizeof(fields)/sizeof(fields[0]);i++)cJSON_DeleteItemFromObjectCaseSensitive(to,fields[i]);
    }
    ams_merge(to,dj_get(from,"ams"));
    const cJSON *errors=dj_get(from,"hms");
    if(cJSON_IsArray(errors)){
        int fault=0;
        for(const cJSON *v=errors->child;v;v=v->next){
            uint64_t code=0;if(!numeric_flag(dj_get(v,"code"),10,&code))continue;
            unsigned level=(unsigned)(code>>16)&65535;
            if(level==1||level==2)fault=1;
        }
        dj_set(to,"hmsFault",cJSON_CreateBool(fault));
    }
    for(size_t i=0;i<sizeof(fields)/sizeof(fields[0]);i++){
        const cJSON *value=dj_get(from,fields[i]);
        if(value)dj_set(to,fields[i],dj_clone(value));
    }
}
static int status_report(Mqtt *m,unsigned char header,unsigned char *body,size_t len,
                         const char *serial,cJSON *state){
    cJSON *report=mqtt_report(m,header,body,len,serial);
    const cJSON *pr=dj_get(report,"print");
    int received=cJSON_IsObject(pr)&&(!strcmp(dj_str(pr,"command",""),"push_status")||
        dj_get(pr,"gcode_state")||dj_get(pr,"nozzle_temper")||dj_get(pr,"mc_percent")||
        dj_get(pr,"lights_report")||dj_get(pr,"fun")||dj_get(pr,"flag3"));
    if(received)merge(state,pr);
    cJSON_Delete(report);
    return received;
}
static const char *const report_keys[]={"spd_lvl","cooling_fan_speed","big_fan1_speed","big_fan2_speed"};
static int numeric_flag(const cJSON *value,int base,uint64_t *out);
static void bambu_metrics(cJSON *s,const cJSON *raw){
    uint64_t value;
    for(int i=0;i<4;++i){
        if(!numeric_flag(dj_get(raw,report_keys[i]),10,&value))continue;
        if((i==0&&(value<1||value>4))||(i>0&&value>15))continue;
        dj_set(s,adjustments[i],cJSON_CreateNumber(i?(value*100+7)/15:value));
    }
    if(numeric_flag(dj_get(raw,"spd_mag"),10,&value)&&value>0&&value<=500)
        dj_set(s,"speedPercent",cJSON_CreateNumber(value));
    const char *wifi=dj_str(raw,"wifi_signal","");
    if(*wifi=='-'){
        char *tail=NULL;long level=strtol(wifi,&tail,10);
        if(level<0&&level>=-120&&(!*tail||!strcmp(tail,"dBm")))
            dj_set(s,"signalDbm",cJSON_CreateNumber(level));
    }
}
static int bambu_controls(const cJSON *raw);
static cJSON *bambu_status(const cJSON *raw) {
    cJSON *s = empty_status();
    const char *st = dj_str(raw, "gcode_state", "");
    text(s, "state",
         !strcmp(st, "RUNNING")  ? "printing"
         : !strcmp(st, "PAUSE")  ? "paused"
         : !strcmp(st, "IDLE")   ? "idle"
         : !strcmp(st, "FINISH") ? "complete"
         : !strcmp(st, "FAILED") ? "error"
                                 : "unknown");
    const char *name = dj_str(raw, "subtask_name", dj_str(raw, "gcode_file", ""));
    if (*name)
        text(s, "jobName", name);
    number(s, "progress", dj_get(raw, "mc_percent"), 1, 0, 100);
    number(s, "remainingSeconds", dj_get(raw, "mc_remaining_time"), 60, 0, 1e7);
    number(s, "currentLayer", dj_get(raw, "layer_num"), 1, 0, 1e9);
    number(s, "totalLayers", dj_get(raw, "total_layer_num"), 1, 0, 1e9);
    temperature(s, "nozzle", raw, "nozzle_temper", "nozzle_target_temper");
    temperature(s, "bed", raw, "bed_temper", "bed_target_temper");
    temperature(s, "chamber", raw, "chamber_temper", "__absent");
    cJSON *lights = dj_get(raw, "lights_report");
    for (cJSON *l = lights ? lights->child : NULL; l; l = l->next)
        if (!strcmp(dj_str(l, "node", ""), "chamber_light")) {
            const char *mode = dj_str(l, "mode", "");
            if (!strcmp(mode, "on") || !strcmp(mode, "off"))
                dj_set(s, "lightOn", cJSON_CreateBool(!strcmp(mode, "on")));
        }
    bambu_metrics(s,raw);
    farm_telemetry(s,raw);
    int access=bambu_controls(raw);
    text(s,"controlAccess",access==1?"available":access==2?"signed-required":"unknown");
    text(s, "message", access==2 ? "打印任务仅可查看" : "Bambu LAN status");
    return s;
}
static int numeric_flag(const cJSON *value,int base,uint64_t *out){
    if(cJSON_IsNumber(value)){
        double number=value->valuedouble;
        if(!isfinite(number)||number<0||number>4294967295.0||floor(number)!=number)return 0;
        *out=(uint64_t)number;return 1;
    }
    if(!cJSON_IsString(value)||!value->valuestring)return 0;
    const char *start=value->valuestring;while(isspace((unsigned char)*start))start++;
    size_t length=strlen(start);while(length&&isspace((unsigned char)start[length-1]))length--;
    if(!length||length>=64)return 0;
    char text[64];memcpy(text,start,length);text[length]=0;
    if(base==10&&!strncmp(text,"0x",2)){base=16;memmove(text,text+2,length-1);}
    if(!isxdigit((unsigned char)text[0]))return 0;
    char *end=NULL;errno=0;unsigned long long number=strtoull(text,&end,base);
    if(errno||end==text||*end)return 0;
    *out=(uint64_t)number;return 1;
}
static int bambu_controls(const cJSON *raw) {
    const cJSON *fun=dj_get(raw,"fun");uint64_t flags;
    /* Match the printer's current report. An explicit fun wins over a
     * retained flag3; only firmware without fun uses the fallback bit. */
    if(cJSON_IsString(fun)){
        const char *s=fun->valuestring;
        while(s&&isspace((unsigned char)*s))s++;
        if(!s||!*s)fun=NULL;
    }
    if(fun&&!cJSON_IsNull(fun)){
        if(!numeric_flag(fun,16,&flags))return -1;
        return flags&0x20000000U?2:1;
    }
    if(numeric_flag(dj_get(raw,"flag3"),10,&flags))return flags&0x10000U?2:1;
    return -1;
}
static int bambu_control_allowed(const cJSON *raw) {
    return bambu_controls(raw)==1;
}
static int adjustment_payload(char *buf,size_t len,const char *seq,int i,int target){
    if(i<0||i>3)return 0;
    int n;
    if(i==0){
        if(target<1||target>4)return 0;
        n=snprintf(buf,len,"{\"print\":{\"sequence_id\":\"%s\",\"command\":\"print_speed\",\"param\":\"%d\"}}",seq,target);
    }else{
        if(target<0||target>100||target%25)return 0;
        n=snprintf(buf,len,"{\"print\":{\"sequence_id\":\"%s\",\"command\":\"gcode_line\",\"param\":\"M106 P%d S%d\\n\"}}",seq,i,(target*255+50)/100);
    }
    return n>0&&(size_t)n<len;
}
static int adjustment_observed(int i,int target,const cJSON *patch,const cJSON *s){
    if(i<0||i>3||!dj_get(patch,report_keys[i]))return 0;
    /* 16 fan steps: a 50% command can be reported as either 47% or 53%. */
    return fabs(dj_num(s,adjustments[i],-1000)-target)<=(i?4:0);
}
static int observed(const char *a, cJSON *s) {
    const char *state = dj_str(s, "state", "");
    return !strcmp(a, "pause")      ? !strcmp(state, "paused")
           : !strcmp(a, "resume")   ? !strcmp(state, "printing")
           : !strcmp(a, "cancel")   ? (!strcmp(state, "idle") || !strcmp(state, "complete"))
           : !strcmp(a, "lightOn")  ? dj_bool(s, "lightOn", 0)
           : !strcmp(a, "lightOff") ? cJSON_IsFalse(dj_get(s, "lightOn"))
                                    : 0;
}
static int mqtt_poll(Printers *p, Printer *r, const char *action, char *err) {
    char url[256], pin[65], topic[128];
    const cJSON *profile = dj_get(r->pair, "profile");
    const char *serial = dj_str(profile, "serial", ""), *secret = dj_str(r->pair, "secret", "");
    CURL *c = NULL;
    cJSON *raw = NULL;
    int ok = 0, received = 0;
    unsigned char *body = NULL, h;
    size_t n;
    Mqtt m={NULL,p,0};
    if(r->mqtt && desk_millis()-r->mqtt_last>45000)disconnect_mqtt(r);
    raw=r->mqtt_state?r->mqtt_state:cJSON_CreateObject();
    r->mqtt_state=NULL;
    if(!raw){snprintf(err,DESK_ERR,"Printer state unavailable");disconnect_mqtt(r);return 0;}
    if(r->mqtt){
        c=r->mqtt;r->mqtt=NULL;
        m.c=c;m.deadline=desk_millis()+4500;
        goto subscribed;
    }
    if (!*secret || strlen(secret) > 256 || !ident(serial)) {
        snprintf(err, DESK_ERR, "Bambu requires serial and LAN access code");
        goto done;
    }
    if (!endpoint(profile, url, sizeof(url)))
        goto done;
    c = transport(p, url);
    if (!c)
        goto done;
    curl_easy_setopt(c, CURLOPT_CONNECT_ONLY, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(c, CURLOPT_CERTINFO, 1L);
    if (curl_easy_perform(c) != CURLE_OK) {
        snprintf(err, DESK_ERR, "Bambu TLS connection failed");
        goto done;
    }
    if (!printer_cert(c, pin)) {
        snprintf(err, DESK_ERR, "TLS backend cannot expose certificate; credentials withheld");
        goto done;
    }
    const char *saved = dj_str(r->pair, "certificateSha256", "");
    if (*saved && strcmp(saved, pin)) {
        snprintf(
            err, DESK_ERR,
            "Printer certificate changed; credentials withheld. Remove and pair to trust again.");
        goto done;
    }
    if (!*saved) {
        text(r->pair, "certificateSha256", pin);
        if (!persist(p)) {
            cJSON_DeleteItemFromObjectCaseSensitive(r->pair, "certificateSha256");
            snprintf(err, DESK_ERR, "Cannot save certificate pin; credentials withheld");
            goto done;
        }
    }
    m.c=c;m.deadline=desk_millis()+4500;
    unsigned char connect[512] = {0, 4, 'M', 'Q', 'T', 'T', 4, 0xc2, 0, 60};
    size_t z = 10;
    char client[64];
    snprintf(client, sizeof(client), "dsc-%llu", (unsigned long long)desk_millis());
    z += utf(connect + z, client);
    z += utf(connect + z, "bblp");
    z += utf(connect + z, secret);
    if (!packet(&m, 0x10, connect, z))
        goto protocol;
    memset(connect, 0, sizeof(connect));
    if (!next_packet(&m, &h, &body, &n) || h != 0x20 || n != 2 || body[1] != 0)
        goto protocol;
    free(body);
    body = NULL;
    unsigned char sub[160] = {0, 1};
    snprintf(topic, sizeof(topic), "device/%s/report", serial);
    z = 2 + utf(sub + 2, topic);
    sub[z++] = 0;
    if (!packet(&m, 0x82, sub, z))
        goto protocol;
    for(;;){
        if(!next_packet(&m,&h,&body,&n))goto protocol;
        if(h==0x90&&n>=3&&body[0]==0&&body[1]==1&&body[2]!=128){free(body);body=NULL;break;}
        if((h>>4)!=3)goto protocol;
        received|=status_report(&m,h,body,n,serial,raw);free(body);body=NULL;
    }
subscribed:
    /* A PINGRESP establishes the end of the reports queued since last poll.
     * The P1 publishes status deltas. Keep accumulated state with its open
     * connection and do not repeatedly request a full report on every poll. */
    if(r->mqtt_last){
        if(!packet(&m,0xc0,NULL,0))goto protocol;
        for(;;){
            if(!next_packet(&m,&h,&body,&n))goto protocol;
            if(h==0xd0&&n==0){free(body);body=NULL;break;}
            received|=status_report(&m,h,body,n,serial,raw);free(body);body=NULL;
        }
    }
    /* Commands require a new explicit job report; never authorize via a
     * previously cached job state or permission. */
    if(action){cJSON_Delete(raw);raw=cJSON_CreateObject();received=0;}
    if(!raw)goto protocol;
    int got=!action&&received&&*dj_str(raw,"gcode_state","");
    if(r->force_report){r->force_report=0;got=0;}
    else if(!action&&!got&&r->mqtt_last&&desk_millis()-r->last_fresh < 15000+1000*dj_num(profile,"pollIntervalSeconds",5)){
        /* The heartbeat alone does not refresh status. When the actual report
         * ages out, ask for a new one even if the socket is still alive. */
        r->due=desk_millis()+(uint64_t)dj_num(dj_get(r->pair,"profile"),"pollIntervalSeconds",5)*1000;
        ok=1;goto done;
    }
    if (!got && !mqtt_publish(&m, serial, "{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\"}}",0))
        goto protocol;
    for (int i = 0; !got && i < 64 && desk_millis() < m.deadline; i++) {
        if (!next_packet(&m, &h, &body, &n))
            break;
        int update=status_report(&m,h,body,n,serial,raw);
        free(body);
        body = NULL;
        got=update&&*dj_str(raw,"gcode_state","");
    }
    if (!got)
        goto protocol;
    fresh(r, bambu_status(raw), bambu_control_allowed(raw));
    if (!action) {
        ok = 1;
        goto done;
    }
    if ((*r->control_job && strcmp(r->control_job, dj_str(r->status, "jobName", ""))) ||
        !capable(r->status, action)) {
        snprintf(err, DESK_ERR, "Firmware/current state does not permit this control");
        goto done;
    }
    if (stopping(p))
        goto done;
    char payload[512], sequence[40];
    snprintf(sequence, sizeof(sequence), "%llu", (unsigned long long)desk_millis());
    int ai=adjustment_index(action);
    if(ai>=0){
        if(!*r->control_job||!adjustment_payload(payload,sizeof(payload),sequence,ai,r->control_target)){
            snprintf(err,DESK_ERR,"Invalid adjustment");goto done;
        }
    }else if (!strcmp(action, "lightOn") || !strcmp(action, "lightOff"))
        snprintf(payload, sizeof(payload),
                 "{\"system\":{\"sequence_id\":\"%s\",\"command\":\"ledctrl\",\"led_node\":"
                 "\"chamber_light\",\"led_mode\":\"%s\",\"led_on_time\":500,\"led_off_time\":500,"
                 "\"loop_times\":0,\"interval_time\":0}}",
                 sequence, !strcmp(action, "lightOn") ? "on" : "off");
    else
        snprintf(payload, sizeof(payload),
                 "{\"print\":{\"sequence_id\":\"%s\",\"command\":\"%s\",\"param\":\"\"}}", sequence,
                 !strcmp(action, "cancel") ? "stop" : action);
    m.deadline = desk_millis() + 3000;
    if (!mqtt_publish(&m, serial, payload, 1)) {
        snprintf(err, DESK_ERR, "Command transport failed; outcome unknown; not retried");
        goto done;
    }
    int ack = 0;
    for (int i = 0; i < 64 && desk_millis() < m.deadline; i++) {
        if (!next_packet(&m, &h, &body, &n))
            break;
        if (h == 0x40 && n == 2 && body[0] == 0 && body[1] == 2)
            ack = 1;
        cJSON *v = mqtt_report(&m, h, body, n, serial);
        free(body);
        body = NULL;
        if (v) {
            const char *section = !strncmp(action, "light", 5) ? "system" : "print";
            cJSON *response = dj_get(v, section);
            if (!strcmp(dj_str(response, "sequence_id", ""), sequence)) {
                const char *result = dj_str(response, "result", "");
                if (*result && strcmp(result, "success") && strcmp(result, "ok")) {
                    cJSON_Delete(v);
                    snprintf(err, DESK_ERR,
                             "Printer rejected control; check Developer Mode on printer");
                    goto done;
                }
            }
            cJSON *pr = dj_get(v, "print");
            if (cJSON_IsObject(pr)) {
                merge(raw, pr);
                cJSON *s = bambu_status(raw);
                int matched=ai>=0 ? adjustment_observed(ai,r->control_target,pr,s)&&
                    !strcmp(r->control_job,dj_str(s,"jobName",""))&&!strcmp(dj_str(s,"state",""),"printing") :
                    dj_get(pr,!strncmp(action,"light",5)?"lights_report":"gcode_state")&&observed(action,s);
                if(matched){
                    fresh(r,s,bambu_control_allowed(raw));
                    text(r->status, "message", "Printer reported requested state");
                    cJSON_Delete(v);
                    ok = 1;
                    goto done;
                }
                cJSON_Delete(s);
            }
            cJSON_Delete(v);
        }
    }
    text(r->status, "message",
         ack ? "Command transport accepted; printer outcome unconfirmed"
             : "Command sent; outcome unknown; not retried");
    dj_set(r->status, "capabilities", cJSON_CreateArray());
    r->due = desk_millis() + 1000;
    ok = 1;
    goto done;
protocol:
    snprintf(err, DESK_ERR, "Bambu MQTT refused or timed out before fresh status");
done:
    free(body);
    if(c&&ok&&!action){r->mqtt=c;r->mqtt_state=raw;r->mqtt_last=desk_millis();c=NULL;raw=NULL;}
    else r->mqtt_last=0;
    cJSON_Delete(raw);
    if (c)
        curl_easy_cleanup(c);
    return ok;
}
#endif
#ifdef DESK_WITH_CURL
#ifdef _WIN32
typedef SOCKET PSocket;
#define PBAD INVALID_SOCKET
#else
typedef int PSocket;
#define PBAD (-1)
#endif
static void candidate(Printers *p, const char *kind, const char *host, unsigned port,
                      const char *name, const char *serial) {
    char id[96], address[96], url[256];
    snprintf(id, sizeof(id), "%s-%s-%u", kind, host, port);
    for (cJSON *v = p->candidates->child; v; v = v->next)
        if (!strcmp(dj_str(v, "id", ""), id))
            return;
    if (cJSON_GetArraySize(p->candidates) >= 64)
        return;
    snprintf(address, sizeof(address), "%s:%u", host, port);
    cJSON *v = cJSON_CreateObject();
    cJSON_AddStringToObject(v, "id", id);
    cJSON_AddStringToObject(v, "name", clean(name, 128) && *name ? name : kind);
    cJSON_AddStringToObject(v, "kind", kind);
    cJSON_AddStringToObject(v, "address", address);
    cJSON_AddStringToObject(v, "serial", ident(serial) ? serial : "");
    if (endpoint(v, url, sizeof(url)))
        cJSON_AddItemToArray(p->candidates, v);
    else
        cJSON_Delete(v);
}
static int header(const char *packet, const char *name, char *out, size_t cap) {
    size_t n = strlen(name);
    const char *p = strstr(packet, "\r\n");
    while (p) {
        p += 2;
        const char *e = strstr(p, "\r\n");
        if (!e)
            break;
        if ((size_t)(e - p) > n && p[n] == ':') {
            size_t i;
            for (i = 0; i < n; i++)
                if (tolower((unsigned char)p[i]) != tolower((unsigned char)name[i]))
                    break;
            if (i == n) {
                const char *v = p + n + 1;
                while (v < e && (*v == ' ' || *v == '\t'))
                    v++;
                size_t z = (size_t)(e - v);
                if (z >= cap)
                    return 0;
                memcpy(out, v, z);
                out[z] = 0;
                return 1;
            }
        }
        p = e;
    }
    return 0;
}
static unsigned be16(const unsigned char *b) { return ((unsigned)b[0] << 8) | b[1]; }
/* DNS name decoding is bounded and follows compression with a finite hop cap. */
static int dns_name(const unsigned char *b, size_t n, size_t *pos, char *out, size_t cap) {
    size_t at = *pos, end = 0, z = 0;
    unsigned hops = 0;
    while (at < n && hops++ < 64) {
        unsigned len = b[at++];
        if (!len) {
            *pos = end ? end : at;
            if (z && out[z - 1] == '.')
                z--;
            out[z] = 0;
            return 1;
        }
        if ((len & 192) == 192) {
            if (at >= n)
                return 0;
            if (!end)
                end = at + 1;
            at = ((len & 63) << 8) | b[at];
            continue;
        }
        if (len > 63 || at + len > n || z + len + 1 >= cap)
            return 0;
        for (unsigned i = 0; i < len; i++) {
            unsigned char c = b[at++];
            out[z++] = (c >= 32 && c < 127) ? (char)c : '_';
        }
        out[z++] = '.';
    }
    return 0;
}
static void mdns(Printers *p, const unsigned char *b, size_t n, const char *host) {
    if (n < 12 || !(b[2] & 128))
        return;
    size_t pos = 12;
    unsigned q = be16(b + 4), rrcount = be16(b + 6) + be16(b + 8) + be16(b + 10);
    if (q > 64 || rrcount > 256)
        return;
    char name[256];
    for (unsigned i = 0; i < q; i++) {
        if (!dns_name(b, n, &pos, name, sizeof(name)) || pos + 4 > n)
            return;
        pos += 4;
    }
    for (unsigned i = 0; i < rrcount; i++) {
        if (!dns_name(b, n, &pos, name, sizeof(name)) || pos + 10 > n)
            return;
        unsigned type = be16(b + pos), len = be16(b + pos + 8);
        pos += 10;
        if (pos + len > n)
            return;
        if (type == 33 && len >= 7) {
            const char *kind = strstr(name, "._moonraker._tcp.local")   ? "moonraker"
                               : strstr(name, "._octoprint._tcp.local") ? "octoprint"
                                                                        : NULL;
            if (kind) {
                unsigned port = be16(b + pos + 4);
                char *dot = strstr(name, "._");
                if (dot)
                    *dot = 0;
                if (port)
                    candidate(p, kind, host, port, name, "");
            }
        }
        pos += len;
    }
}
static size_t dns_query(unsigned char *b, const char *service) {
    memset(b, 0, 512);
    b[5] = 1;
    size_t z = 12;
    const char *p = service;
    while (*p) {
        const char *e = strchr(p, '.');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        b[z++] = (unsigned char)n;
        memcpy(b + z, p, n);
        z += n;
        if (!e)
            break;
        p = e + 1;
    }
    b[z++] = 0;
    b[z++] = 0;
    b[z++] = 12;
    b[z++] = 0x80;
    b[z++] = 1;
    return z;
}
/* Bambu publishes on 2021 and older devices answer 1990. Listening on
 * those advertised service ports is discovery, never a subnet port sweep. */
static PSocket multicast_listener(unsigned short port, const char *group) {
    PSocket socket_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (socket_fd == PBAD)
        return PBAD;
    int reuse = 1;
    setsockopt(socket_fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof(reuse));
    struct sockaddr_in local;
    memset(&local, 0, sizeof(local));
    local.sin_family = AF_INET;
    local.sin_port = htons(port);
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(socket_fd, (struct sockaddr *)&local, sizeof(local)) != 0) {
        sockclose(socket_fd);
        return PBAD;
    }
    struct ip_mreq membership;
    memset(&membership, 0, sizeof(membership));
    membership.imr_multiaddr.s_addr = inet_addr(group);
    membership.imr_interface.s_addr = htonl(INADDR_ANY);
    if (setsockopt(socket_fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, (const char *)&membership,
                   sizeof(membership)) != 0) {
        sockclose(socket_fd);
        return PBAD;
    }
    return socket_fd;
}
static void scan(Printers *p) {
    p->scanning = 1;
    cJSON_Delete(p->candidates);
    p->candidates = cJSON_CreateArray();
    publish(p);
    PSocket sockets[5] = {socket(AF_INET, SOCK_DGRAM, 0), socket(AF_INET, SOCK_DGRAM, 0),
                          multicast_listener(1990, "239.255.255.250"),
                          multicast_listener(2021, "239.255.255.250"),
                          multicast_listener(5353, "224.0.0.251")};
    struct sockaddr_in target;
    memset(&target, 0, sizeof(target));
    target.sin_family = AF_INET;
    target.sin_addr.s_addr = inet_addr("239.255.255.250");
    unsigned short ports[] = {1900, 1990, 2021};
    for (unsigned i = 0; i < 3; i++) {
        char query[256];
        target.sin_port = htons(ports[i]);
        snprintf(query, sizeof(query),
                 "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:%u\r\nMAN: \"ssdp:discover\"\r\n"
                 "MX: 2\r\nST: urn:bambulab-com:device:3dprinter:1\r\n\r\n",
                 ports[i]);
        if (sockets[0] != PBAD)
            sendto(sockets[0], query, (int)strlen(query), 0, (struct sockaddr *)&target,
                   sizeof(target));
    }
    target.sin_addr.s_addr = inet_addr("224.0.0.251");
    target.sin_port = htons(5353);
    for (unsigned i = 0; i < 2; i++) {
        unsigned char query[512];
        size_t len = dns_query(query, i ? "_octoprint._tcp.local" : "_moonraker._tcp.local");
        if (sockets[1] != PBAD)
            sendto(sockets[1], (const char *)query, (int)len, 0, (struct sockaddr *)&target,
                   sizeof(target));
        if (sockets[4] != PBAD)
            sendto(sockets[4], (const char *)query, (int)len, 0, (struct sockaddr *)&target,
                   sizeof(target));
    }
    uint64_t end = desk_millis() + 6500;
    while (!stopping(p) && desk_millis() < end) {
        fd_set set;
        FD_ZERO(&set);
        int count = 0, nf = 0;
        for (unsigned i = 0; i < 5; i++) {
            if (sockets[i] != PBAD) {
                FD_SET(sockets[i], &set);
                count++;
                if ((int)sockets[i] + 1 > nf)
                    nf = (int)sockets[i] + 1;
            }
        }
        if (!count)
            break;
        struct timeval tv = {0, 100000};
        if (select(nf, &set, NULL, NULL, &tv) <= 0)
            continue;
        for (unsigned i = 0; i < 5; i++) {
            PSocket socket_fd = sockets[i];
            if (socket_fd == PBAD || !FD_ISSET(socket_fd, &set))
                continue;
            char data[8193], host[64];
            struct sockaddr_in source;
#ifdef _WIN32
            int sl = sizeof(source);
#else
            socklen_t sl = sizeof(source);
#endif
            int n = (int)recvfrom(socket_fd, data, sizeof(data) - 1, 0, (struct sockaddr *)&source,
                                  &sl);
            if (n <= 0)
                continue;
            data[n] = 0;
            const char *ip = inet_ntoa(source.sin_addr);
            if (!ip)
                continue;
            snprintf(host, sizeof(host), "%s", ip);
            if (i == 1 || i == 4 || ntohs(source.sin_port) == 5353) {
                mdns(p, (unsigned char *)data, (size_t)n, host);
                continue;
            }
            char model[128], serial[128], name[128], location[128];
            if (strncmp(data, "HTTP/1.1 200", 12) && strncmp(data, "NOTIFY * HTTP/1.1", 17))
                continue;
            if (header(data, "devmodel.bambu.com", model, sizeof(model)) &&
                header(data, "usn", serial, sizeof(serial)) &&
                header(data, "location", location, sizeof(location)) && !strcmp(location, host) &&
                ident(serial)) {
                if (!header(data, "devname.bambu.com", name, sizeof(name)))
                    strcpy(name, "Bambu");
                candidate(p, "bambu", host, 8883, name, serial);
            }
        }
    }
    for (unsigned i = 0; i < 5; i++)
        if (sockets[i] != PBAD)
            sockclose(sockets[i]);
    p->scanning = 0;
    publish(p);
}
#endif
static void media_snapshot(Printers *p,cJSON *snapshot);
#include "printer_cloud.inc"
#include "printer_farm.inc"
#include "jpeg_decode.inc"
#include "printer_media.inc"

static int locate(Printers *p, const char *id) {
    for (unsigned i = 0; i < p->count; i++)
        if (!strcmp(dj_str(dj_get(p->printers[i].pair, "profile"), "id", ""), id))
            return (int)i;
    return -1;
}
static int same_identity(const cJSON *a, const cJSON *b) {
    return !strcmp(dj_str(a, "kind", ""), dj_str(b, "kind", "")) &&
           !strcmp(dj_str(a, "address", ""), dj_str(b, "address", "")) &&
           !strcmp(dj_str(a, "serial", ""), dj_str(b, "serial", ""));
}
static cJSON *canonical_profile(const cJSON *src) {
    const char *fields[] = {"id", "name", "kind", "address", "serial"};
    cJSON *p = cJSON_CreateObject();
    for (unsigned i = 0; i < 5; i++)
        cJSON_AddStringToObject(p, fields[i], dj_str(src, fields[i], ""));
    cJSON_AddBoolToObject(p, "allowControl", dj_bool(src, "allowControl", 0));
    cJSON_AddBoolToObject(p,"enabled",dj_bool(src,"enabled",1));
    cJSON_AddBoolToObject(p,"developerMode",dj_bool(src,"developerMode",0));
    cJSON_AddNumberToObject(p,"pollIntervalSeconds",dj_num(src,"pollIntervalSeconds",5));
    return p;
}
static void pair_action(Printers *p, const cJSON *a) {
    const cJSON *input = dj_get(a, "profile");
    cJSON *profile = canonical_profile(input);
    char id[65];
    const char *given = dj_str(profile, "id", "");
    if (!*given) {
        snprintf(id, sizeof(id), "printer-%llu-%u", (unsigned long long)desk_millis(), p->revision);
        text(profile, "id", id);
    }
    int index = locate(p, dj_str(profile, "id", ""));
    if (index < 0 && p->count >= PMAX) {
        snprintf(p->error, sizeof(p->error), "At most 16 printers can be paired");
        cJSON_Delete(profile);
        return;
    }
    const char *secret = dj_str(a, "secret", "");
    cJSON *old = index >= 0 ? p->printers[index].pair : NULL;
    int same = old && same_identity(profile, dj_get(old, "profile"));
    if (!*secret && same && !dj_bool(a,"clearSecret",0))
        secret = dj_str(old, "secret", "");
    /* A restored LAN profile is inert until the owner supplies credentials.
     * Never replace a pairing or carry a trust/control grant across a restore. */
    int importing = dj_bool(a,"restoreDisabled",0);
    if (importing && (old || *secret || dj_bool(profile,"enabled",1) ||
        dj_bool(profile,"allowControl",0) || dj_bool(profile,"developerMode",0))) {
        snprintf(p->error,sizeof p->error,"Expected a new inactive printer profile");
        cJSON_Delete(profile);return;
    }
    if (!importing && !*secret && strcmp(dj_str(profile, "kind", ""), "moonraker")) {
        snprintf(p->error, sizeof(p->error), "Enter a credential for this printer identity");
        cJSON_Delete(profile);
        return;
    }
    cJSON *pair = cJSON_CreateObject();
    cJSON_AddItemToObject(pair, "profile", profile);
    cJSON_AddStringToObject(pair, "secret", secret);
    if (old && !strcmp(dj_str(profile, "kind", ""), "bambu") &&
        !strcmp(dj_str(dj_get(old, "profile"), "kind", ""), "bambu") &&
        !strcmp(dj_str(profile, "serial", ""), dj_str(dj_get(old, "profile"), "serial", "")) &&
        *dj_str(old, "certificateSha256", ""))
        cJSON_AddStringToObject(pair, "certificateSha256", dj_str(old, "certificateSha256", ""));
    int created = index < 0;
    if (created)
        index = (int)p->count++;
    Printer *r = &p->printers[index];
    cJSON *previous = r->pair;
    r->pair = pair;
    if (!persist(p)) {
        r->pair = previous;
        if (created)
            p->count--;
        cJSON_Delete(pair);
        return;
    }
    cJSON_Delete(previous);
    disconnect_mqtt(r);
    if(!same){r->job_active=0;r->completion_pending=0;r->active_job[0]=0;}
    r->last_fresh=0;
    cJSON_Delete(r->status);
    r->status = empty_status();
    text(r->status,"connection",importing?"unconfigured":"connecting");
    r->due = 0;
    r->failures = 0;
    p->error[0] = 0;
}
static void poll_printer(Printers *p, Printer *r, const char *action) {
    char err[DESK_ERR] = "Printer transport unavailable";
    char attempted[32];
    desk_iso(time(NULL),attempted);
    if (strcmp(dj_str(dj_get(r->pair, "profile"), "kind", ""), "moonraker") &&
        !*dj_str(r->pair, "secret", "")) {
        failed(r, "Printer credential is not configured");
        text(r->status, "connection", "unconfigured");
        text(r->status, "lastAttemptAt", attempted);
        return;
    }
#ifdef DESK_WITH_CURL
    int reused=0;
    if(r->mqtt&&!action)reused=1;
    int ok = !strcmp(dj_str(dj_get(r->pair, "profile"), "kind", ""), "bambu")
                 ? mqtt_poll(p, r, action, err)
                 : http_poll(p, r, action, err);
    if(!ok&&reused&&!stopping(p))ok=mqtt_poll(p,r,NULL,err);
    if (!ok){
        if(action&&(!strncmp(err,"Firmware/current",16)||!strncmp(err,"Printer rejected",16)||
                     !strcmp(err,"Control no longer supported in current state"))){
            text(r->status,"message","打印机未允许本次操作，请检查当前任务和权限");
            dj_set(r->status,"capabilities",cJSON_CreateArray());r->due=desk_millis()+3500;
        }else failed(r,err);
    }
#else
    (void)p;
    (void)action;
    failed(r, err);
#endif
    text(r->status, "lastAttemptAt", attempted);
}
static void command(Printers *p, cJSON *a) {
    p->error[0] = 0;
    const char *type = dj_str(a, "type", "");
    if (!strcmp(type, "pair")) {
        pair_action(p, a);
        publish(p);
        return;
    }
#ifdef DESK_WITH_CURL
    if (!strcmp(type, "scan")) {
        scan(p);
        return;
    }
#endif
    const char *id = dj_str(a, "printerId", "");
    if (!strcmp(type, "refresh") && !*id) {
        for (unsigned i = 0; i < p->count; i++)
            p->printers[i].due = 0;
        return;
    }
    int i = locate(p, id);
    if (i < 0) {
        snprintf(p->error, sizeof(p->error), "Printer no longer paired");
        publish(p);
        return;
    }
    Printer *r = &p->printers[i];
    if (!strcmp(type, "remove")) {
        Printer removed = *r;
        for (unsigned j = (unsigned)i; j + 1 < p->count; j++)
            p->printers[j] = p->printers[j + 1];
        p->count--;
        if (!persist(p)) {
            for (unsigned j = p->count; j > (unsigned)i; j--)
                p->printers[j] = p->printers[j - 1];
            p->printers[i] = removed;
            p->count++;
        } else {
            disconnect_mqtt(&removed);
            cJSON_Delete(removed.pair);
            cJSON_Delete(removed.status);
            memset(&p->printers[p->count], 0, sizeof(Printer));
        }
        publish(p);
        return;
    }
    if (!strcmp(type, "refresh")) {
        if(!r->requested_at||desk_millis()-r->requested_at>=5000){
            r->requested_at=desk_millis();
            /* Bypass the idle heartbeat shortcut for an explicit user refresh. */
            r->force_report=1;
        }
        r->due = 0;
        return;
    }
    if (!capable(r->status, type) || !dj_bool(dj_get(r->pair, "profile"), "allowControl", 0) ||
        (!strcmp(type, "cancel") && !dj_bool(a, "confirmed", 0))) {
        snprintf(p->error, sizeof(p->error), "Control is not authorized for current printer state");
        publish(p);
        return;
    }
    const char *job = dj_str(a, "jobName", "");
    if (*job && strcmp(job, dj_str(r->status, "jobName", ""))) {
        snprintf(p->error, sizeof(p->error), "Print job changed; confirm the current job first");
        publish(p);
        return;
    }
    snprintf(r->control_job, sizeof(r->control_job), "%s", job);
    if(adjustment_index(type)>=0)r->control_target=(int)dj_num(a,"target",0);
    poll_printer(p, r, type);
    r->control_target=0;
    r->control_job[0] = 0;
    publish(p);
}
#ifdef _WIN32
static DWORD WINAPI worker(LPVOID arg)
#else
static void *worker(void *arg)
#endif
{
    Printers *p = arg;
    while (!stopping(p)) {
        farm_flush(p);
        media_lan_route(p);
        cJSON *a = NULL;
        LOCK(p);
        int video=p->video;
        if (p->qcount) {
            a = p->queue[p->qhead];
            p->queue[p->qhead] = NULL;
            p->qhead = (p->qhead + 1) % QMAX;
            p->qcount--;
        }
        UNLOCK(p);
        if (a) {
            command(p, a);
            if(printer_control(dj_str(a,"type",""))){LOCK(p);p->pending[0]=0;p->changed=1;UNLOCK(p);}
            const char *request=dj_str(a,"requestId","");
            if(*request){
                if(!p->receipts)p->receipts=cJSON_CreateArray();
                if(cJSON_GetArraySize(p->receipts)>=16)cJSON_DeleteItemFromArray(p->receipts,0);
                cJSON *receipt=cJSON_CreateObject();
                cJSON_AddStringToObject(receipt,"id",request);
                cJSON_AddStringToObject(receipt,"error",p->error);
                cJSON_AddItemToArray(p->receipts,receipt);
                publish(p);
            }
            cJSON_Delete(a);
            continue;
        }
        if(video){
            for(unsigned j=0;j<p->count;j++)disconnect_mqtt(&p->printers[j]);
            desk_sleep(120);continue;
        }
        int polled = 0;
        for (unsigned j = 0; j < p->count && !stopping(p); j++) {
            unsigned i = (p->next_poll + j) % p->count;
            if (dj_bool(dj_get(p->printers[i].pair,"profile"),"enabled",1)&&desk_millis() >= p->printers[i].due) {
                p->next_poll = (i + 1) % p->count;
                poll_printer(p, &p->printers[i], NULL);
                publish(p);
                polled = 1;
                break;
            }
        }
        if (!polled)
            desk_sleep(50);
    }
    return 0;
}
static int valid_profile(const cJSON *v) {
    char url[256];
    const char *id = dj_str(v, "id", "");
    double interval=dj_num(v,"pollIntervalSeconds",5);
    return cJSON_IsObject(v) && interval>=5 && interval<=300 && floor(interval)==interval && (!*id || ident(id)) && clean(dj_str(v, "name", ""), 128) &&
           *dj_str(v, "name", "") && endpoint(v, url, sizeof(url)) &&
           clean(dj_str(v, "serial", ""), 64) &&
           (!strcmp(dj_str(v, "kind", ""), "bambu") ? ident(dj_str(v, "serial", "")) : 1);
}
void desk_printers_load(Desk *d) {
    Printers *p = calloc(1, sizeof(*p));
    if (!p)
        return;
    d->printers = p;
#ifdef _WIN32
    InitializeCriticalSection(&p->mutex);
#else
    pthread_mutex_init(&p->mutex, NULL);
#endif
    p->candidates = cJSON_CreateArray();
    const char *dir = getenv("DSC_PRINTER_STATE");
    if (!dir || !*dir)
        dir = d->state_dir;
    p->writable = desk_mkdir(dir) && strlen(dir) + 24 < sizeof(p->path);
    snprintf(p->path, sizeof(p->path), "%s/printer-pairings.json", dir);
    if (!p->writable)
        snprintf(p->error, sizeof(p->error), "Private printer state directory unavailable");
#ifndef _WIN32
    struct stat sb;
    if (!lstat(p->path, &sb) &&
        (!S_ISREG(sb.st_mode) || sb.st_uid != geteuid() || (sb.st_mode & 077))) {
        p->writable = 0;
        snprintf(p->error, sizeof(p->error),
                 "Pairing file must be owned by this user with mode 0600");
    }
#endif
    farm_load(p,dir);
    char *t = p->writable ? desk_read(p->path, 65536) : NULL;
    if (t) {
        cJSON *list = dj_parse(t);
        memset(t, 0, strlen(t));
        free(t);
        if (!cJSON_IsArray(list) || cJSON_GetArraySize(list) > PMAX) {
            p->writable = 0;
            snprintf(p->error, sizeof(p->error),
                     "Invalid private pairing file; original preserved");
        } else
            for (cJSON *v = list->child; v; v = v->next) {
                if (!valid_profile(dj_get(v, "profile")) ||
                    !ident(dj_str(dj_get(v, "profile"), "id", "")) ||
                    !clean(dj_str(v, "secret", ""), 256) ||
                    locate(p, dj_str(dj_get(v, "profile"), "id", "")) >= 0) {
                    p->writable = 0;
                    snprintf(p->error, sizeof(p->error),
                             "Invalid private pairing entry; original preserved");
                    break;
                }
                Printer *r = &p->printers[p->count++];
                r->pair = dj_clone(v);
                dj_set(r->pair, "profile", canonical_profile(dj_get(v, "profile")));
                r->status = empty_status();
                text(r->status,"connection","connecting");
            }
        cJSON_Delete(list);
    }
#ifdef DESK_WITH_CURL
    const curl_version_info_data *cv = curl_version_info(CURLVERSION_NOW);
    p->available = cv && (cv->features & CURL_VERSION_SSL) &&
                   curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
#ifdef _WIN32
    WSADATA ws;
    if (WSAStartup(MAKEWORD(2, 2), &ws))
        p->available = 0;
#endif
    if (!p->available)
        snprintf(p->error, sizeof(p->error), "Printer transport requires curl TLS support");
#else
    p->available = 0;
    snprintf(p->error, sizeof(p->error), "Printer service unavailable: build with DESK_WITH_CURL");
#endif
    publish(p);
    if (!p->available)
        return;
    cloud_init(p,dir);
    media_start(p);
#ifdef _WIN32
    p->thread = CreateThread(NULL, 0, worker, p, 0, NULL);
    p->started = p->thread != NULL;
#else
    p->started = pthread_create(&p->thread, NULL, worker, p) == 0;
#endif
    if (!p->started) {
        p->available = 0;
        snprintf(p->error, sizeof(p->error), "Printer background worker unavailable");
        publish(p);
    }
}
void desk_printers_close(Desk *d) {
    Printers *p = d->printers;
    if (!p)
        return;
    LOCK(p);
    p->stop = 1;
    UNLOCK(p);
    cloud_close(p);
    if (p->started) {
#ifdef _WIN32
        WaitForSingleObject(p->thread, INFINITE);
        CloseHandle(p->thread);
#else
        pthread_join(p->thread, NULL);
#endif
    }
    media_close(p);
    for (unsigned i = 0; i < p->count; i++) {
        disconnect_mqtt(&p->printers[i]);
        cJSON *v = dj_get(p->printers[i].pair, "secret");
        if (cJSON_IsString(v))
            memset(v->valuestring, 0, strlen(v->valuestring));
        cJSON_Delete(p->printers[i].pair);
        cJSON_Delete(p->printers[i].status);
    }
    for (unsigned i = 0; i < QMAX; i++)
        cJSON_Delete(p->queue[i]);
    cJSON_Delete(p->published);
    cJSON_Delete(p->receipts);
    farm_flush(p);cJSON_Delete(p->farm.history);
    cJSON_Delete(p->candidates);
#ifdef _WIN32
    DeleteCriticalSection(&p->mutex);
#else
    pthread_mutex_destroy(&p->mutex);
#endif
    free(p);
    d->printers = NULL;
}
/* Keep the player tied to the visible device, including rapid navigation
 * while the renderer defers regular printer updates. No play bit is saved. */
static const cJSON *printer_detail(Desk *d){
    if(!d->focused||d->printer_editor||d->screen_terminal||d->display.state!=DESK_DISPLAY_ACTIVE||
       strcmp(dj_str(d->settings,"activeCardId",""),"printers")||strcmp(dj_str(d->settings,"mode",""),"cards")||
       desk_clock_has_ring(d->clock)||desk_management_pairing_active())return NULL;
    DeskCard *card=desk_find(d,"printers");
    return card?card->state:NULL;
}
void desk_printer_media_sync(Desk *d){
    Printers *p=d->printers;
    if(!p||!p->media)return;
    const cJSON *state=printer_detail(d);
    LOCK(p);printer_media_select(p,state,0);UNLOCK(p);
}
int desk_printer_camera(Desk *d,const char *id,int play){
    Printers *p=d->printers;
    const cJSON *state=printer_detail(d);
    if(!p||!p->media||!*id||strcmp(id,dj_str(state,"selected",""))||
       strcmp(dj_str(state,"section",""),"camera")||dj_bool(state,"cover",0))return 0;
    LOCK(p);printer_media_select(p,play?state:NULL,play);UNLOCK(p);
    return 1;
}
int desk_printers_tick(Desk *d) {
    Printers *p = d->printers;
    if (!p)
        return 0;
    const cJSON *detail=printer_detail(d);
    LOCK(p);
    int changed = p->changed;
    DeskCard *card=(changed||p->completed_count)?desk_find(d,"printers"):NULL;
    if(changed)farm_update(d,p,card);
    if(changed)printer_media_select(p,detail,0);
    if(p->completed_count){
        const cJSON *prefs=card?dj_get(card->state,"alerts"):NULL;
        for(unsigned i=0;i<p->completed_count;i++){
            const char *mode=dj_str(prefs,p->completed_key[i],"sound");
            if(strcmp(mode,"off"))desk_notify_from(d,DSC_MSG_PRINTER,"打印完成",p->completed[i],strcmp(mode,"silent")!=0);
        }
    }
    p->completed_count=0;
    p->changed = 0;
    UNLOCK(p);
    return changed;
}
cJSON *desk_printers_snapshot(Desk *d) {
    Printers *p = d->printers;
    if (!p)
        return dj_parse("{\"available\":false,\"scanning\":false,\"error\":\"Printer service "
                        "unavailable\",\"printers\":[],\"candidates\":[],\"revision\":0}");
    LOCK(p);
    cJSON *s = dj_clone(p->published);
    if(*p->pending)cJSON_AddStringToObject(s,"pendingId",p->pending);
    UNLOCK(p);
    return s;
}
int desk_printers_action(Desk *d, const cJSON *a, char *error) {
    Printers *p = d->printers;
    const char *type = dj_str(a, "type", "");
    int control=printer_control(type),ai=adjustment_index(type);
    if (!p || !p->available || !p->started) {
        snprintf(error, DESK_ERR, "Printer service unavailable");
        return 503;
    }
    if (strcmp(type, "scan") && strcmp(type, "pair") && strcmp(type, "remove") &&
        strcmp(type, "refresh") && !control) {
        snprintf(error, DESK_ERR, "Unknown printer action");
        return 400;
    }
    if (!strcmp(type, "pair") &&
        (!valid_profile(dj_get(a, "profile")) || !clean(dj_str(a, "secret", ""), 256))) {
        snprintf(error, DESK_ERR,
                 "Use a private IPv4 address[:port], valid kind/name/serial and credential");
        return 400;
    }
    if(dj_get(a,"requestId")&&!ident(dj_str(a,"requestId",""))){snprintf(error,DESK_ERR,"Invalid request ID");return 400;}
    const char *string_fields[] = {"type", "printerId", "jobName", "secret"};
    for (unsigned i = 0; i < 4; i++) {
        cJSON *field = dj_get(a, string_fields[i]);
        if (field && (!cJSON_IsString(field) || !clean(field->valuestring, i < 2 ? 64 : 256))) {
            snprintf(error, DESK_ERR, "Invalid printer action field");
            return 400;
        }
    }
    if(ai>=0&&(!valid_adjustment(ai,dj_get(a,"target"))||!cJSON_IsTrue(dj_get(a,"confirmed"))||!*dj_str(a,"jobName",""))){
        snprintf(error, DESK_ERR, "Choose a valid setting and confirm the active print");return 409;
    }
    if (!strcmp(type, "cancel") && !dj_bool(a, "confirmed", 0)) {
        snprintf(error, DESK_ERR, "Cancel requires confirmation");
        return 409;
    }
    LOCK(p);
    int code = 202;
    if (p->qcount >= QMAX) {
        snprintf(error, DESK_ERR, "Printer request queue full");
        code = 429;
    }
    if(code==202&&control&&*p->pending){snprintf(error,DESK_ERR,"请等待上次操作完成");code=409;}
    if (code == 202 && control) {
        const char *id = dj_str(a, "printerId", "");
        cJSON *list = dj_get(p->published, "printers"), *found = NULL;
        for (cJSON *v = list ? list->child : NULL; v; v = v->next)
            if (!strcmp(dj_str(dj_get(v, "profile"), "id", ""), id))
                found = v;
        if (!found || !dj_bool(dj_get(found, "profile"), "allowControl", 0) ||
            (ai>=0&&strcmp(dj_str(a,"jobName",""),dj_str(dj_get(found,"status"),"jobName",""))) ||
            !capable(dj_get(found, "status"), type) ||
            dj_bool(dj_get(found, "status"), "stale", 1)) {
            snprintf(error, DESK_ERR, "Control unavailable for this printer/state");
            code = 409;
        }
    }
    if (code == 202) {
        cJSON *copy = cJSON_CreateObject();
        if (copy) {
            const char *keys[] = {"type", "printerId", "confirmed", "jobName", "secret","requestId","clearSecret","target","restoreDisabled"};
            for (unsigned j = 0; j < sizeof(keys)/sizeof(keys[0]); j++) {
                cJSON *v = dj_get(a, keys[j]);
                if (v)
                    dj_set(copy, keys[j], dj_clone(v));
            }
            if (!strcmp(type, "pair"))
                dj_set(copy, "profile", canonical_profile(dj_get(a, "profile")));
            p->queue[(p->qhead + p->qcount) % QMAX] = copy;
            if(control){snprintf(p->pending,sizeof(p->pending),"%s",dj_str(a,"printerId",""));p->changed=1;}
            p->qcount++;
        } else {
            snprintf(error, DESK_ERR, "Insufficient printer memory");
            code = 500;
        }
    }
    UNLOCK(p);
    return code;
}
