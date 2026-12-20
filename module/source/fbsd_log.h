/*
 * fbsd_log.h - the output of the loader
 *
 * The loader writes to the UART of the console directly: it takes no lock
 * and it works whatever the state of the console of the kernel is, which
 * matters when the loader crashes.
 *
 * Copyright (C) 2024 fbsdloader authors
 *
 * This code is licensed to you under the 2-clause BSD license. See the
 * LICENSE file for more information.
 */

#ifndef FBSD_LOG_H
#define FBSD_LOG_H

#include "fbsd_types.h"

/*
 * fbsd_log() - a printf with the formats that the loader needs: %s, %c,
 * %d, %u, %x, %X, %p and the "0x%016llX" style (a width with zeros in
 * front).
 */
void fbsd_log(const char *fmt, ...);

/*
 * fbsd_step() - a marker in the chain of the boot.
 *
 * Every step of the chain has a number, so that the output says where the
 * loader was when it crashed: "[fbsd 12] the kernel image is parsed".
 */
void fbsd_step(u32 step, const char *fmt, ...);

/*
 * The steps of the chain of the boot.  The number is the one of the
 * marker in the output, so that the last marker that is printed is the
 * step after which the loader failed.
 *
 * The first two steps are the ones of the module itself; the ones of the
 * trap handlers are printed by the console of the kernel (they come before
 * the direct map of the kernel is known).
 */
#define FBSD_STEP_INIT        1    /* the module is initialized */
#define FBSD_STEP_SYSCALL     2    /* the syscall is installed */
#define FBSD_STEP_HANDOVER    3    /* the syscall that carries the image */
#define FBSD_STEP_COPY        4    /* the image is copied to the kernel */
#define FBSD_STEP_ENV         5    /* the environment is copied */
#define FBSD_STEP_HOOK        6    /* the hook of the shutdown is installed */
#define FBSD_STEP_ARMED       7    /* the boot is armed */
#define FBSD_STEP_SHUTDOWN    8    /* the hook of the shutdown fires */
#define FBSD_STEP_ACPI        9    /* the ACPI tables are fixed */
#define FBSD_STEP_INTERRUPTS  10   /* the interrupts are cleaned up */
#define FBSD_STEP_MTRR        11   /* the MTRRs are set up */
#define FBSD_STEP_WAIT        12   /* waiting for the secondary CPUs */
#define FBSD_STEP_QUIESCE     13   /* the secondary CPUs are quiesced */
#define FBSD_STEP_PARSE       14   /* the kernel image is parsed */
#define FBSD_STEP_LAYOUT      15   /* the layout of the boot state */
#define FBSD_STEP_STATE       16   /* the metadata and the environment */
#define FBSD_STEP_PAGES       17   /* the page tables are built */
#define FBSD_STEP_SCRATCH     18   /* the GDT and the thunk are prepared */
#define FBSD_STEP_PLACE       19   /* the kernel image is placed */
#define FBSD_STEP_WRITE       20   /* the metadata and the environment */
#define FBSD_STEP_JUMP        21   /* the jump into the FreeBSD kernel */

#endif /* FBSD_LOG_H */
