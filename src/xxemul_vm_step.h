/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT */
#ifndef XXEMUL_VM_STEP_H
#define XXEMUL_VM_STEP_H

#include <xxfclib/threads/xx_threads.h>

/* One controller owns each session. The interpreter yields before changing
 * state, keeping its recursive call frames live. Only one side accesses the
 * VM at a time. Both the VM and this structure must outlive the worker. */
typedef struct vm_step_control {
    xx_thread_t *worker;
    xx_semaphore_t *stopped, *resume;
    void (*invoke)(void *);
    void *context;
    int cancel, finished;
} vm_step_control;

static int vm_step_worker(void *arg)
{
    vm_step_control *control = (vm_step_control *)arg;
    control->invoke(control->context);
    control->finished = 1;
    xx_semaphore_post(control->stopped, 1);
    return 0;
}

static xxemul_status vm_step_begin(vm_step_control *control, void (*invoke)(void *), void *context)
{
    control->invoke = invoke;
    control->context = context;
    control->stopped = xx_semaphore_create(0);
    control->resume = xx_semaphore_create(0);
    if (!control->stopped || !control->resume) return XXEMUL_STATUS_OUT_OF_MEMORY;
    control->worker = xx_thread_create_ex(vm_step_worker, control, 4u * 1024u * 1024u);
    if (!control->worker) return XXEMUL_STATUS_OUT_OF_MEMORY;
    return xx_semaphore_wait(control->stopped, XX_WAIT_INFINITE) == XX_WAIT_OK ? XXEMUL_STATUS_OK : XXEMUL_STATUS_IO_ERROR;
}

static xxemul_status vm_step_pause(vm_step_control *control)
{
    if (control->cancel) return XXEMUL_STATUS_BREAKPOINT;
    if (!xx_semaphore_post(control->stopped, 1) || xx_semaphore_wait(control->resume, XX_WAIT_INFINITE) != XX_WAIT_OK)
        return XXEMUL_STATUS_IO_ERROR;
    return control->cancel ? XXEMUL_STATUS_BREAKPOINT : XXEMUL_STATUS_OK;
}

static xxemul_status vm_step_advance(vm_step_control *control, const xxemul_status *result)
{
    if (!control->finished && (!xx_semaphore_post(control->resume, 1) || xx_semaphore_wait(control->stopped, XX_WAIT_INFINITE) != XX_WAIT_OK))
        return XXEMUL_STATUS_IO_ERROR;
    if (!control->finished) return XXEMUL_STATUS_OK;
    return *result == XXEMUL_STATUS_OK ? XXEMUL_STATUS_HALTED : *result;
}

static void vm_step_end(vm_step_control *control)
{
    if (control->worker) {
        if (!control->finished) {
            control->cancel = 1;
            xx_semaphore_post(control->resume, 1);
        }
        xx_thread_join(control->worker, NULL);
    }
    if (control->stopped) xx_semaphore_destroy(control->stopped);
    if (control->resume) xx_semaphore_destroy(control->resume);
}
#endif
