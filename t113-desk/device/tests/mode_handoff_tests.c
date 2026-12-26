/* Descriptor handoff tests use pipes and a temporary shell helper. They never
 * call desk_input_poll, open /dev/gpiochip*, or touch PWM/display hardware. */
#include "desk.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;
#define CHECK(condition,message) do{if(!(condition)){fprintf(stderr,"FAIL: %s\n",message);failures++;}}while(0)

static int mock_gpio(void){
    int pipes[2];if(pipe(pipes))return -1;close(pipes[1]);return pipes[0];
}

static int closed_descriptor(int fd){errno=0;return fcntl(fd,F_GETFD)==-1&&errno==EBADF;}

static int set_mode(Desk *d,const char *mode,char *error){
    cJSON *settings=dj_clone(d->settings);int ok;
    dj_set(settings,"mode",cJSON_CreateString(mode));
    ok=desk_save_settings(d,settings,error);cJSON_Delete(settings);return ok;
}

int main(void){
    char directory[]="/tmp/t113-desk-mode-XXXXXX",helper[DESK_PATH],path[DESK_PATH];
    char error[DESK_ERR]={0};Desk d;int descriptor;FILE *file;
    if(!mkdtemp(directory)){perror("mkdtemp");return 2;}
    if(!desk_init(&d,directory,directory,error)){fprintf(stderr,"%s\n",error);rmdir(directory);return 2;}
    d.headless=1;d.gpio_requested=1;
    snprintf(helper,sizeof(helper),"%s/helper",directory);
    file=fopen(helper,"w");if(!file){desk_close(&d);return 2;}
    fputs("#!/bin/sh\ncase \"$1\" in cards|wired|wireless) exit 0;; *) exit 2;; esac\n",file);
    fclose(file);chmod(helper,0700);snprintf(d.legacy,sizeof(d.legacy),"%s",helper);

    descriptor=mock_gpio();CHECK(descriptor>=0,"mock GPIO descriptor opens");d.gpio_fd=descriptor;
    CHECK(set_mode(&d,"wired",error),"cards to wired helper succeeds");
    CHECK(closed_descriptor(descriptor),"legacy handoff closes the three-line GPIO handle");
    CHECK(d.gpio_fd==-1&&d.gpio_requested,"legacy mode releases GPIO but retains --gpio preference");
    CHECK(set_mode(&d,"cards",error),"wired to cards helper succeeds");
    CHECK(d.gpio_fd==-2&&d.gpio_requested,"cards mode schedules a fresh GPIO request");
    CHECK(d.gpio_prev==-1&&d.gpio_sum==0,"GPIO decoder resets for the new handle");

    /* Emulate the scheduled acquisition without opening a hardware device. */
    descriptor=mock_gpio();d.gpio_fd=descriptor;
    file=fopen(helper,"w");if(!file){desk_close(&d);return 2;}
    fputs("#!/bin/sh\n[ \"$1\" = cards ] && exit 0\nexit 7\n",file);fclose(file);
    CHECK(!set_mode(&d,"wireless",error),"failing legacy helper is reported");
    CHECK(closed_descriptor(descriptor),"failed handoff also closes the old GPIO handle");
    CHECK(!strcmp(dj_str(d.settings,"mode",""),"cards"),"failed handoff preserves cards mode");
    CHECK(d.gpio_fd==-2&&d.gpio_requested,"rollback restores the GPIO acquisition request");

    /* A runtime started without --gpio must never gain a GPIO request. */
    d.gpio_requested=0;d.gpio_fd=-1;
    file=fopen(helper,"w");fputs("#!/bin/sh\nexit 0\n",file);fclose(file);
    CHECK(set_mode(&d,"wired",error)&&set_mode(&d,"cards",error),"mode cycle without physical input");
    CHECK(d.gpio_fd==-1&&!d.gpio_requested,"mode cycle preserves disabled GPIO configuration");
    desk_close(&d);remove(helper);
    snprintf(path,sizeof(path),"%s/settings.json",directory);remove(path);
    snprintf(path,sizeof(path),"%s/packages",directory);rmdir(path);rmdir(directory);
    if(!failures)puts("Mode handoff passed: GPIO release, reacquisition request, helper rollback, disabled input preservation; no hardware accessed.");
    return failures?1:0;
}
