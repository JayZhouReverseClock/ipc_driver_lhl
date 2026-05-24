#ifndef _IPC_INTERNAL_H_
#define _IPC_INTERNAL_H_

#include <linux/module.h>
#include <linux/version.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/mm.h>
#include <linux/poll.h>
#include <linux/wait.h>
#include <linux/sched.h>
#include <linux/hashtable.h>
#include <linux/rwlock.h>
#include <linux/spinlock.h>
#include <linux/mutex.h>
#include <linux/vmalloc.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/bitmap.h>
#include "ipc_driver.h"

struct ipc_object;

/* Per-thread structure for client threads */
struct ipc_thread {
    pid_t tid;                           /* Thread ID (current->pid in kernel) */
    struct ipc_proc *proc;               /* Pointer to parent process */
    struct list_head thread_entry;       /* Linked into proc->thread_list */
    wait_queue_head_t wait_queue;        /* Client thread waits here for sync reply */
    int reply_page_index;                /* Page index where reply data is located */
    size_t reply_size;                   /* Reply data size */
    bool has_reply;                      /* Sync flag indicating reply is ready */
};

/* Per-process structure */
struct ipc_proc {
    pid_t pid;                           /* Process ID (current->tgid in kernel) */
    struct list_head service_list;        /* List of ipc_object registered by this process */

    /* Memory Pool (Backend only) */
    struct page *pages[IPC_MAX_PAGES];   /* 256 physical pages */
    void *kernel_vaddr;                  /* vmap'ped kernel virtual address */
    unsigned long bitmap[BITS_TO_LONGS(IPC_MAX_PAGES)]; /* Page allocation位图 */
    spinlock_t bitmap_lock;              /* Protects bitmap and active_clients */

    /* O(1) Routing Array */
    struct ipc_thread *active_clients[IPC_MAX_PAGES]; /* Routing by page index */

    /* Backend poll/epoll wait queue */
    wait_queue_head_t wait_queue;

    /* Request FIFO Ring Buffer (Index queue) */
    int pending_reqs[IPC_MAX_PAGES];
    int req_head;
    int req_tail;
    size_t request_sizes[IPC_MAX_PAGES];
    int request_page_counts[IPC_MAX_PAGES];
    int request_handles[IPC_MAX_PAGES];  /* Store handle for each request */
    spinlock_t request_lock;             /* Protects pending_reqs ring buffer */

    /* Thread tracking */
    struct list_head thread_list;
    spinlock_t thread_lock;              /* Protects thread_list */

    struct mutex lock;                   /* Protects proc-level heavy operations */
    bool is_backend;                     /* Set to true when mmap is invoked */
};

/* Service registry structure */
struct ipc_object {
    int handle;                          /* Unique service handle ID */
    char name[IPC_MAX_NAME_LEN];         /* Service name */
    struct ipc_proc *proc;               /* Serving process */
    struct hlist_node hash_node;         /* Node in global hash table */
    struct list_head proc_entry;         /* Linked into proc->service_list */
};

/* --- Global Service Registry Functions --- */
void ipc_service_init(void);
void ipc_service_cleanup(void);
int ipc_register_service(struct ipc_proc *proc, const char *name, int *out_handle);
int ipc_get_handle(const char *name, int *out_handle);
struct ipc_proc *ipc_find_service_proc(int handle);
void ipc_unregister_proc_service(struct ipc_proc *proc);
void ipc_cleanup_client_connections(struct ipc_proc *client_proc);

/* --- Memory Pool Management Functions --- */
int ipc_alloc_pages(struct ipc_proc *proc, int count);
void ipc_free_pages(struct ipc_proc *proc, int start_index, int count);
void ipc_cleanup_memory(struct ipc_proc *proc);

/* --- Thread Management Functions --- */
struct ipc_thread *ipc_get_current_thread(struct ipc_proc *proc);
void ipc_cleanup_threads(struct ipc_proc *proc);

/* --- Device Definitions --- */
#define DEVICE_NAME "lhl_ipc"
#define CLASS_NAME  "lhl_ipc_class"

#endif /* _IPC_INTERNAL_H_ */
