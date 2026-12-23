/**
 * @file    syscalls.c
 * @brief   Minimal newlib syscall stubs for Wellhead_Bootloader
 */
#include <sys/stat.h>
#include <stddef.h>
#include <errno.h>
#include <stdint.h>

extern char end; /* Defined by linker script */
static char *s_heap_end = NULL;

void *_sbrk(ptrdiff_t incr)
{
    if (s_heap_end == NULL) {
        s_heap_end = &end;
    }
    char *prev = s_heap_end;
    s_heap_end += incr;
    return (void *)prev;
}

__attribute__((weak)) int _write(int file, char *ptr, int len)
{
    (void)file;
    (void)ptr;
    return len;
}

int _read(int file, char *ptr, int len)
{
    (void)file;
    (void)ptr;
    (void)len;
    return 0;
}

int _close(int file)
{
    (void)file;
    return -1;
}

int _fstat(int file, struct stat *st)
{
    (void)file;
    st->st_mode = S_IFCHR;
    return 0;
}

int _isatty(int file)
{
    (void)file;
    return 1;
}

int _lseek(int file, int ptr, int dir)
{
    (void)file;
    (void)ptr;
    (void)dir;
    return 0;
}

int _getpid(void)
{
    return 1;
}

int _kill(int pid, int sig)
{
    (void)pid;
    (void)sig;
    errno = EINVAL;
    return -1;
}

void _exit(int status)
{
    (void)status;
    while (1) {
    }
}
