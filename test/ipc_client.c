#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include "../ipc_driver.h"

struct thread_args {
    int fd;
    int handle;
    int a;
    int b;
};

void *client_thread_func(void *arg)
{
    struct thread_args *t_args = (struct thread_args *)arg;
    int ret;
    long tid = syscall(SYS_gettid);
    pid_t pid = getpid();
    
    /* Allocate buffer for payload containing 2 arguments */
    size_t req_size = sizeof(struct ipc_payload) + sizeof(int) * 2;
    struct ipc_payload *payload = malloc(req_size);
    if (!payload) {
        perror("malloc");
        return NULL;
    }

    payload->code = 1; /* Add command code */
    payload->arg_count = 2;
    payload->args[0] = t_args->a;
    payload->args[1] = t_args->b;

    struct ipc_send_args send_args;
    memset(&send_args, 0, sizeof(send_args));
    send_args.handle = t_args->handle;
    send_args.data = payload;
    send_args.size = req_size;

    printf("[Client-Thread pid=%d tid=%ld] Sending: %d + %d\n", pid, tid, t_args->a, t_args->b);
    
    /* Blocks here until server replies */
    ret = ioctl(t_args->fd, IPC_SEND_REQUEST, &send_args);
    if (ret < 0) {
        perror("ioctl(SEND_REQUEST)");
        free(payload);
        return NULL;
    }

    /* Process reply which was copied back into our buffer */
    printf("[Client-Thread pid=%d tid=%ld] Received reply: page_index=%d, reply_page_index=%d, reply_size=%lu\n",
           pid, tid, send_args.page_index, send_args.reply_page_index, send_args.reply_size);
    printf("[Client-Thread pid=%d tid=%ld] Reply payload: status=%d, val=%d\n",
           pid, tid, payload->code, payload->args[0]);

    free(payload);
    return NULL;
}

int main(void)
{
    int fd;
    int ret;
    struct ipc_handle_args h_args;
    pthread_t threads[3];
    struct thread_args t_args[3];
    long tid = syscall(SYS_gettid);
    pid_t pid = getpid();

    printf("[Client pid=%d tid=%ld] Opening device...\n", pid, tid);
    fd = open("/dev/lhl_ipc", O_RDWR);
    if (fd < 0) {
        perror("open");
        return EXIT_FAILURE;
    }

    printf("[Client pid=%d tid=%ld] Resolving service 'test_service'...\n", pid, tid);
    memset(&h_args, 0, sizeof(h_args));
    strncpy(h_args.name, "test_service", IPC_MAX_NAME_LEN - 1);
    
    ret = ioctl(fd, IPC_GET_HANDLE, &h_args);
    if (ret < 0) {
        perror("ioctl(GET_HANDLE)");
        close(fd);
        return EXIT_FAILURE;
    }
    printf("[Client pid=%d tid=%ld] Service handle: %d\n", pid, tid, h_args.handle);

    /* Spawn 3 concurrent client threads to test multi-threaded O(1) routing and wakeups */
    t_args[0].fd = fd;
    t_args[0].handle = h_args.handle;
    t_args[0].a = 12;
    t_args[0].b = 34;

    t_args[1].fd = fd;
    t_args[1].handle = h_args.handle;
    t_args[1].a = 100;
    t_args[1].b = 250;

    t_args[2].fd = fd;
    t_args[2].handle = h_args.handle;
    t_args[2].a = 999;
    t_args[2].b = 1;

    for (int i = 0; i < 3; i++) {
        if (pthread_create(&threads[i], NULL, client_thread_func, &t_args[i]) != 0) {
            perror("pthread_create");
            close(fd);
            return EXIT_FAILURE;
        }
    }

    for (int i = 0; i < 3; i++) {
        pthread_join(threads[i], NULL);
    }

    close(fd);
    printf("[Client pid=%d tid=%ld] All threads finished successfully!\n", pid, tid);
    return EXIT_SUCCESS;
}
