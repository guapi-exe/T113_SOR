#ifndef DESK_AGENT_H
#define DESK_AGENT_H
/* Native bounded port of event/tool/memory semantics from MIT Cortico.
 * Upstream: Pal-AI-Lab/Cortico 2b18fd247783e0c59c189d1a303678910579e288.
 * Copyright (c) 2026 Phantivia. MIT attribution and permission in agent.c.
 * This is not the Node Cortico runtime and contains no Coopanion AGPL code. */
#include "desk.h"
typedef struct DeskAgent DeskAgent;
/* validate MUST be pure. Every call in a reply is validated before any execute.
 * execute returns owned JSON result (or NULL with error); never public history. */
typedef int (*DeskAgentValidate)(void *context,const char *name,const cJSON *arguments,char *error);
typedef cJSON *(*DeskAgentExecute)(void *context,const char *name,const cJSON *arguments,char *error);
DeskAgent *desk_agent_open(const char *state_dir,char *error);
void desk_agent_close(DeskAgent *agent);
int desk_agent_enqueue(DeskAgent *agent,const char *utf8,char *error);
/* Starts one FIFO event; copies into a >=1025 byte buffer. Runtime never auto-replays. */
int desk_agent_begin(DeskAgent *agent,char event[1025],char *error);
void desk_agent_cancel(DeskAgent *agent);
/* Ends the current event; leaves later FIFO events available to begin(). */
void desk_agent_finish(DeskAgent *agent);
/* message is the Chat Completions assistant message, not the envelope.
 * Returns 1 on success, 0 on rejection. *messages is owned JSON array:
 * assistant tool_calls followed by role=tool results. NULL for a final text reply.
 * 4 reply rounds / 8 total calls per run; IDs unique across a run.
 * Structural rejection has no effects. Runtime failures become tool error results;
 * already committed tools are not rolled back as a batch. */
int desk_agent_process_reply(DeskAgent *agent,const cJSON *message,DeskAgentValidate validate,
    DeskAgentExecute execute,void *context,cJSON **messages,char *error);
cJSON *desk_agent_status(const DeskAgent *agent);
cJSON *desk_agent_memory_list(const DeskAgent *agent);
cJSON *desk_agent_memory_read(const DeskAgent *agent,const char *key,char *error);
int desk_agent_memory_write(DeskAgent *agent,const char *key,const char *value,double expected_revision,char *error);
int desk_agent_memory_delete(DeskAgent *agent,const char *key,double expected_revision,char *error);
int desk_agent_memory_clear(DeskAgent *agent,char *error);
#endif
