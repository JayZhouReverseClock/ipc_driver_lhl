#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include "../ipc_driver.h"

#define MEM_SIZE (IPC_MAX_PAGES * IPC_PAGE_SIZE) /* 1MB */

/* Event handler structure for callback-driven epoll */
struct event_handler {
    int fd;
    void *mmap_base;
    void (*callback)(struct event_handler *self);
};

/* Callback function for handling client request events */
void on_ipc_request(struct event_handler *self)
{
    struct ipc_request_info req_info;
    int ret;
    long tid = syscall(SYS_gettid);
    pid_t pid = getpid();

    /* Read the incoming request details */
    ret = ioctl(self->fd, IPC_READ_REQUEST, &req_info);
    if (ret < 0) {
        perror("ioctl(READ_REQUEST)");
        return;
    }

    printf("[Server pid=%d tid=%ld] New Request: page_index=%d, page_count=%d, size=%lu\n",
           pid, tid, req_info.page_index, req_info.page_count, req_info.data_size);

    /* Locate request payload directly in mmap shared memory */
    void *req_ptr = (char *)self->mmap_base + req_info.page_index * IPC_PAGE_SIZE;
    struct ipc_payload *payload = (struct ipc_payload *)req_ptr;

    printf("[Server pid=%d tid=%ld] Payload: code=%d, arg_count=%d\n", pid, tid, payload->code, payload->arg_count);
    
    /* Handle business logic. Let's say code 1 is addition */
    int reply_code = -1; /* default to error */
    int reply_val = 0;

    if (payload->code == 1 && payload->arg_count >= 2) {
        int a = payload->args[0];
        int b = payload->args[1];
        reply_val = a + b;
        reply_code = 0; /* success */
        printf("[Server pid=%d tid=%ld] Executed ADD: %d + %d = %d\n", pid, tid, a, b, reply_val);
    } else {
        printf("[Server pid=%d tid=%ld] Unknown code %d or insufficient args\n", pid, tid, payload->code);
    }

    /* Modify the payload directly in mmap memory (Scheme A: in-place write) */
    payload->code = reply_code;
    payload->arg_count = 1;
    payload->args[0] = reply_val;

    /* Send Reply back. Because we modified it in-place in mmap,
     * data pointer can be NULL, which enables zero-copy write reply. */
    struct ipc_reply_args reply_args;
    reply_args.page_index = req_info.page_index;
    reply_args.data = NULL;
    reply_args.size = sizeof(struct ipc_payload) + sizeof(int) * 1;

    ret = ioctl(self->fd, IPC_SEND_REPLY, &reply_args);
    if (ret < 0) {
        perror("ioctl(SEND_REPLY)");
    } else {
        printf("[Server pid=%d tid=%ld] Replied successfully to page_index %d\n", pid, tid, req_info.page_index);
    }
}

int main(void)
{
    int fd;
    int ret;
    struct ipc_register_args reg_args;
    void *mmap_base;
    int epoll_fd;
    struct epoll_event ev, events[10];
    struct event_handler ipc_handler;
    long tid = syscall(SYS_gettid);
    pid_t pid = getpid();

    printf("[Server pid=%d tid=%ld] Opening device...\n", pid, tid);
    fd = open("/dev/lhl_ipc", O_RDWR);
    if (fd < 0) {
        perror("open");
        return EXIT_FAILURE;
    }

    printf("[Server pid=%d tid=%ld] Registering service 'test_service'...\n", pid, tid);
    memset(&reg_args, 0, sizeof(reg_args));
    strncpy(reg_args.name, "test_service", IPC_MAX_NAME_LEN - 1);
    ret = ioctl(fd, IPC_REGISTER_SERVICE, &reg_args);
    if (ret < 0) {
        perror("ioctl(REGISTER_SERVICE)");
        close(fd);
        return EXIT_FAILURE;
    }
    printf("[Server pid=%d tid=%ld] Registered successfully. Handle: %d\n", pid, tid, reg_args.handle);

    printf("[Server pid=%d tid=%ld] Mapping 1MB memory...\n", pid, tid);
    mmap_base = mmap(NULL, MEM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mmap_base == MAP_FAILED) {
        perror("mmap");
        close(fd);
        return EXIT_FAILURE;
    }
    printf("[Server pid=%d tid=%ld] Memory mapped at: %p\n", pid, tid, mmap_base);

    /* Setup epoll for multiplexing */
    epoll_fd = epoll_create1(0);
    if (epoll_fd < 0) {
        perror("epoll_create1");
        munmap(mmap_base, MEM_SIZE);
        close(fd);
        return EXIT_FAILURE;
    }

    /* Initialize the event handler with callback and ctx */
    ipc_handler.fd = fd;
    ipc_handler.mmap_base = mmap_base;
    ipc_handler.callback = on_ipc_request;

    ev.events = EPOLLIN;
    ev.data.ptr = &ipc_handler; /* Associate handler pointer with fd */
    if (epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &ev) < 0) {
        perror("epoll_ctl");
        close(epoll_fd);
        munmap(mmap_base, MEM_SIZE);
        close(fd);
        return EXIT_FAILURE;
    }

    printf("[Server pid=%d tid=%ld] Entering epoll loop, waiting for requests...\n", pid, tid);
    while (1) {
        int nfds = epoll_wait(epoll_fd, events, 10, -1);
        if (nfds < 0) {
            perror("epoll_wait");
            break;
        }

        for (int i = 0; i < nfds; i++) {
            struct event_handler *handler = (struct event_handler *)events[i].data.ptr;
            if (handler && handler->callback && (events[i].events & EPOLLIN)) {
                handler->callback(handler);
            }
        }
    }

    /* Cleanup */
    close(epoll_fd);
    munmap(mmap_base, MEM_SIZE);
    close(fd);
    return EXIT_SUCCESS;
}
