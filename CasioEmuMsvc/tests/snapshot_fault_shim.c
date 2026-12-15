/* Test-only Linux shim: report real I/O errors for snapshot staging files,
 * without modifying the application or faulting any other file. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

static int suffix(const char *p, const char *end) {
    if (!p) return 0;
    size_t a=strlen(p),b=strlen(end);
    return a>=b && strcmp(p+a-b,end)==0;
}
static int staging(const char *p) {
    return (p && strstr(p,".casioemu-snapshot-") && suffix(p,"/pending")) ||
        suffix(p,"/snapshots.snapshot.tmp");
}
static int staged_fd(int fd) {
    char path[64], target[4096];
    snprintf(path,sizeof(path),"/proc/self/fd/%d",fd);
    long n=syscall(SYS_readlinkat,AT_FDCWD,path,target,sizeof(target)-1);
    if (n<0) return 0;
    target[n]=0;
    return staging(target);
}
static int armed(const char *stage) {
    const int saved=errno;
    int match=0;
    const char *control=getenv("CASIOEMU_TEST_SNAPSHOT_FAULT");
    if (control && *control) {
        const int fd=(int)syscall(SYS_openat,AT_FDCWD,control,O_RDONLY|O_CLOEXEC,0);
        if (fd>=0) {
            char data[16]={0};
            ssize_t n=syscall(SYS_read,fd,data,sizeof(data)-1);
            syscall(SYS_close,fd);
            match=n>0 && strcmp(data,stage)==0;
        }
    }
    errno=saved;
    return match;
}
static void note(const char *stage) {
    const char *trace=getenv("CASIOEMU_TEST_SNAPSHOT_TRACE");
    if (!trace || !*trace) return;
    const int fd=(int)syscall(SYS_openat,AT_FDCWD,trace,O_WRONLY|O_APPEND|O_CREAT|O_CLOEXEC,0600);
    if (fd<0) return;
    syscall(SYS_write,fd,stage,strlen(stage));
    syscall(SYS_write,fd,"\n",1);
    syscall(SYS_close,fd);
}
static int fail_write(int fd) {
    if (!armed("write") || !staged_fd(fd)) return 0;
    note("write");
    errno=ENOSPC;
    return 1;
}
ssize_t write(int fd,const void *buffer,size_t count) {
    if (fail_write(fd)) return -1;
    return syscall(SYS_write,fd,buffer,count);
}
ssize_t writev(int fd,const struct iovec *vector,int count) {
    if (fail_write(fd)) return -1;
    return syscall(SYS_writev,fd,vector,count);
}
size_t fwrite(const void *ptr,size_t size,size_t nmemb,FILE *stream) {
    if (fail_write(fileno(stream))) return 0;
    size_t (*real)(const void *,size_t,size_t,FILE *)=dlsym(RTLD_NEXT,"fwrite");
    return real(ptr,size,nmemb,stream);
}
int close(int fd) {
    const int fail=armed("close") && staged_fd(fd);
    const int result=(int)syscall(SYS_close,fd);
    if (fail && result==0) { note("close"); errno=EIO; return -1; }
    return result;
}
int fclose(FILE *stream) {
    const int fail=armed("close") && staged_fd(fileno(stream));
    int (*real)(FILE *)=dlsym(RTLD_NEXT,"fclose");
    const int result=real(stream);
    if (fail && result==0) { note("close"); errno=EIO; return EOF; }
    return result;
}
static int fail_rename(const char *from,const char *to) {
    if (!armed("rename") || !staging(from) || !suffix(to,"/snapshots.snapshot"))
        return 0;
    note("rename");
    errno=EACCES;
    return 1;
}
int rename(const char *from,const char *to) {
    if (fail_rename(from,to)) return -1;
    return syscall(SYS_renameat,AT_FDCWD,from,AT_FDCWD,to);
}
int renameat(int fromfd,const char *from,int tofd,const char *to) {
    if (fail_rename(from,to)) return -1;
    return syscall(SYS_renameat,fromfd,from,tofd,to);
}
