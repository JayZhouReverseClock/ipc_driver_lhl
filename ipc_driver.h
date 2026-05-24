#ifndef _IPC_DRIVER_H_
#define _IPC_DRIVER_H_

#ifndef __KERNEL__
#include <sys/types.h>
#include <sys/ioctl.h>
#define __user
#else
#include <linux/types.h>
#include <linux/ioctl.h>
#endif

#define IPC_MAX_PAGES 256
#define IPC_PAGE_SIZE 4096
#define IPC_MAX_NAME_LEN 64

#define IPC_IOC_MAGIC 'I'

/* Unified payload structure for IPC communication, stored in the shared page */
struct ipc_payload {
    int code;           /* Request: function/command ID; Reply: return status code */
    int arg_count;      /* Number of arguments or return values */
    int args[0];        /* Flexible array member for arguments/results */
};

/* IOCTL structures */
struct ipc_register_args {
    char name[IPC_MAX_NAME_LEN]; /* Input: service name */
    int handle;                  /* Output: assigned handle */
};

struct ipc_handle_args {
    char name[IPC_MAX_NAME_LEN]; /* Input: target service name */
    int handle;                  /* Output: corresponding handle */
};

struct ipc_send_args {
    int handle;                  /* Input: target service handle */
    const void __user *data;     /* Input: pointer to user-space ipc_payload request */
    size_t size;                 /* Input: size of request data */
    int page_index;              /* Output: allocated page index in server's mmap memory */
    int reply_page_index;        /* Output: page index containing reply (Scheme A: same page_index) */
    size_t reply_size;           /* Output: reply size */
};

struct ipc_request_info {
    int page_index;              /* Output: page index containing the request payload */
    int page_count;              /* Output: number of consecutive pages allocated */
    size_t data_size;            /* Output: actual size of the request data */
    int handle;                  /* Output: target service handle */
};

struct ipc_reply_args {
    int page_index;              /* Input: page index of the request being replied to */
    const void __user *data;     /* Input: pointer to user-space ipc_payload reply (optional) */
    size_t size;                 /* Input: size of reply data */
};

/* IOCTL command definitions */
#define IPC_REGISTER_SERVICE  _IOW(IPC_IOC_MAGIC, 1, struct ipc_register_args)
#define IPC_READ_REQUEST      _IOR(IPC_IOC_MAGIC, 2, struct ipc_request_info)
#define IPC_SEND_REPLY        _IOW(IPC_IOC_MAGIC, 3, struct ipc_reply_args)
#define IPC_GET_HANDLE        _IOWR(IPC_IOC_MAGIC, 4, struct ipc_handle_args)
#define IPC_SEND_REQUEST      _IOWR(IPC_IOC_MAGIC, 5, struct ipc_send_args)

#endif /* _IPC_DRIVER_H_ */
