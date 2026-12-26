/* Tests the persisted request reservation with an injected wall clock.
 * No provider polling, curl initialization, network call or API key is used. */
#include "desk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#define remove_directory _rmdir
#else
#include <unistd.h>
#define remove_directory rmdir
#endif

static int failures;
#define CHECK(condition,message) do{if(!(condition)){fprintf(stderr,"FAIL: %s\n",message);failures++;}}while(0)

int main(int argc,char **argv){
    char directory[DESK_PATH],path[DESK_PATH],original[DESK_PATH],error[DESK_ERR]={0};
    const time_t start=(time_t)1700000000;time_t quota_until=start+3600+86400;
    Desk d;cJSON *notice;unsigned long process;
    if(argc!=2){fprintf(stderr,"Usage: desk-provider-tests TEST_DIRECTORY\n");return 2;}
#ifdef _WIN32
    process=(unsigned long)GetCurrentProcessId();
#else
    process=(unsigned long)getpid();
#endif
    if(!desk_mkdir(argv[1]))return 2;
    snprintf(directory,sizeof(directory),"%s/run-%lu-%llu",argv[1],process,(unsigned long long)desk_millis());
    if(!desk_init(&d,directory,directory,error)){fprintf(stderr,"%s\n",error);return 2;}

    CHECK(desk_stock_claim(&d,start,error),"first shared provider request is reserved");
    CHECK(d.stock_next_allowed==start+3600&&d.stock_next_index==1,"one hourly slot advances shared symbol rotation");
    CHECK(!desk_stock_claim(&d,start,error),"another symbol cannot spend the same slot");
    CHECK(!desk_stock_claim(&d,start+3599,error),"hourly request cannot run early");
    CHECK(!desk_stock_claim(&d,start-60,error),"clock rollback does not reset the budget");
    desk_close(&d);

    CHECK(desk_init(&d,directory,directory,error),"reload device after ordinary restart");
    CHECK(d.stock_next_allowed==start+3600&&d.stock_next_index==1,"deadline and rotation survive restart");
    CHECK(!desk_stock_claim(&d,start+1,error),"restart cannot trigger an immediate request burst");
    CHECK(desk_stock_claim(&d,start+3600,error),"next request becomes available after one hour");
    CHECK(d.stock_next_allowed==start+7200&&d.stock_next_index==2,"second reservation uses the next shared slot");

    notice=dj_parse("{\"Information\":\"Our standard API rate limit is 25 requests per day.\"}");
    CHECK(desk_stock_is_rate_limit(notice),"official Information quota response recognized");cJSON_Delete(notice);
    notice=dj_parse("{\"Note\":\"Please reduce your API call frequency.\"}");
    CHECK(desk_stock_is_rate_limit(notice),"legacy Note quota response recognized");cJSON_Delete(notice);
    notice=dj_parse("{\"Error Message\":\"Invalid API call.\"}");
    CHECK(!desk_stock_is_rate_limit(notice),"ordinary provider error is not mistaken for a quota notice");cJSON_Delete(notice);
    CHECK(desk_stock_defer(&d,quota_until,error),"quota notice persists a conservative 24-hour delay");
    CHECK(desk_stock_defer(&d,start+7200,error)&&d.stock_next_allowed==quota_until,"shorter delay cannot undo quota backoff");
    desk_close(&d);

    CHECK(desk_init(&d,directory,directory,error),"reload after a quota backoff");
    CHECK(d.stock_next_allowed==quota_until&&d.stock_next_index==2,"quota delay and rotation survive restart");
    CHECK(!desk_stock_claim(&d,quota_until-1,error),"quota backoff blocks early retries");

    /* If a reservation cannot be committed, the caller must not send it. */
    snprintf(original,sizeof(original),"%s",d.state_dir);
    snprintf(d.state_dir,sizeof(d.state_dir),"%s/missing/subdirectory",directory);
    CHECK(!desk_stock_claim(&d,quota_until,error),"failed persistence rejects a new request reservation");
    CHECK(d.stock_next_allowed==quota_until&&d.stock_next_index==2,"failed reservation does not consume an in-memory slot");
    snprintf(d.state_dir,sizeof(d.state_dir),"%s",original);
    CHECK(desk_stock_claim(&d,quota_until,error),"request resumes after the persisted quota deadline");
    desk_close(&d);

    snprintf(path,sizeof(path),"%s/provider-budget.json",directory);remove(path);
    snprintf(path,sizeof(path),"%s/packages",directory);remove_directory(path);
    remove_directory(directory);
    if(!failures)puts("Provider budget passed: one shared hourly request, atomic reservation, restart/clock rollback protection, persistent quota backoff; no network used.");
    return failures?1:0;
}
