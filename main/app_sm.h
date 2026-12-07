/* The impure half of the state machine: owns the state variable, drains the
 * event queue, and executes the actions that core/sm.c hands back. Every
 * other task posts events here and never reads the state directly. */
#pragma once

#include "config_store.h"
#include "core/sm.h"
#include "perf_bench.h"

/* Takes a copy of cfg; the credentials are read once at boot. */
void app_sm_start(const app_config_t *cfg);

/* Safe from any task, the screen's frame task included. Drops the event if the
 * queue is full rather than blocking a caller that may be drawing a frame. */
void app_sm_post(app_event_t event);

/* The Phrases screen's tap: type stored phrase `index` of the list of
 * generation `gen` (config_each_phrase()), then strike the Send key, if the
 * machine is in a state that takes it (EV_PHRASE in core/sm.c). The phrase is
 * read from the store when the machine gets to it, and not typed if the list
 * has changed since the screen read it. Safe from any task; a second call
 * before the machine has taken the first replaces it. */
void app_sm_phrase(int index, uint32_t gen);

/* Snapshot for the UI. Cheap; no lock needed, single writer, word-sized. */
app_state_t app_sm_state(void);

/* At least one dictation has been typed since the last Send and not undone,
 * so Send and Undo would act on something. Same snapshot rules as
 * app_sm_state(). */
bool app_sm_has_pending(void);

/* An Undo now would take something back: idle with a dictation to undo, or in
 * the middle of an Undo with more dictations left than Undos already waiting
 * behind it (app_sm queues those). Same snapshot rules as app_sm_state(). */
bool app_sm_can_undo(void);

#if PERF_HARNESS
/* For `stt bench` (perf_bench.c), bring-up builds only: starts the clip's
 * upload and levels the clip while it connects, through the very code a
 * dictation's release runs, with stt_bench_start() for stt_start(), so the
 * outcome goes to the bench. The caller makes sure the machine is idle. */
esp_err_t app_sm_bench_upload(void);
#endif
