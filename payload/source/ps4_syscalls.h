/*
 * ps4_syscalls.h - minimal raw PS4 Orbis userland syscall interface
 *
 * Copyright (C) 2024-2026 fbsdloader authors
 *
 * This code is licensed under the 2-clause BSD license. See LICENSE.
 */

#ifndef PS4_SYSCALLS_H
#define PS4_SYSCALLS_H

#include <fbsd_types.h>

#define O_RDONLY       0x0000
#define O_WRONLY       0x0001
#define O_CREAT        0x0200
#define O_TRUNC        0x0400
#define SEEK_SET       0
#define SEEK_END       2
#define PROT_READ      0x01
#define PROT_WRITE     0x02
#define MAP_PRIVATE    0x0002
#define MAP_ANON       0x1000
#define MAP_FAILED     ((void *)-1)
#define SIGUSR1        30

struct ps4_timespec {
	int64_t tv_sec;
	int64_t tv_nsec;
};

extern int ps4_errno;

ssize_t ps4_read(int fd, void *buf, size_t nbytes);
ssize_t ps4_write(int fd, const void *buf, size_t nbytes);
int ps4_open(const char *path, int flags, int mode);
int ps4_close(int fd);
int ps4_unlink(const char *path);
int ps4_rename(const char *from, const char *to);
int ps4_mkdir(const char *path, int mode);
int64_t ps4_lseek(int fd, int64_t offset, int whence);
void *ps4_mmap(void *addr, size_t len, int prot, int flags, int fd, int64_t off);
int ps4_kill(int pid, int sig);
int ps4_nanosleep(const struct ps4_timespec *rqtp, struct ps4_timespec *rmtp);
int ps4_kexec(void *func, void *uap);

int ps4_evf_open(const char *name);
int ps4_evf_close(int id);
int ps4_evf_cancel(int id, uint64_t set_pattern, uint64_t *num_wait);

int fbsd_kexec_load(void *image, uint64_t image_size,
		    void *env, uint64_t env_size);

#endif /* PS4_SYSCALLS_H */
