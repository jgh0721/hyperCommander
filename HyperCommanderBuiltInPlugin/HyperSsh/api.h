#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C"
{
#endif
    // All callback arguments are borrowed for the duration of the call.
    // Handles, channel state and output storage never cross CRT ownership.
    enum
    {
        HC_SSH_ABI = 1,
        HC_SSH_OK = 0,
        HC_SSH_LINK = 1,
        HC_SSH_HOST = 2,
        HC_SSH_AUTH = 3,
        HC_SSH_CANCEL = 4,
        HC_SSH_LIMIT = 5
    };
    enum
    {
        HC_SSH_AGENT = 1,
        HC_SSH_KEY,
        HC_SSH_PASSWORD,
        HC_SSH_INTERACTIVE,
        HC_SSH_NONE
    };
    enum
    {
        HC_SSH_NEED_KEY = 6,
        HC_SSH_PARTIAL = 7
    };
    typedef struct HcSshBytes
    {
        const char *data;
        uint32_t size;
    } HcSshBytes;
    typedef struct HcSshHop
    {
        HcSshBytes host, user;
        uint32_t port;
        HcSshBytes preferred;
        int compress, legacy;
    } HcSshHop;
    typedef struct HcSshCallbacks
    {
        uint32_t size;
        void *context;
        int (*cancelled)(void *);
        int (*hostKey)(void *, uint32_t, HcSshBytes, HcSshBytes, HcSshBytes);
        int (*authenticate)(void *, uint32_t, void *);
        int (*respond)(void *, uint32_t, HcSshBytes, HcSshBytes, HcSshBytes, int, int, int, char *, uint32_t);
        void *wake;
        int (*remaining)(void *);
        void (*connected)(void *, HcSshBytes, HcSshBytes);
        // While set, exec keeps the command's stdin open until it ends.
        void (*serviceFiles)(void *);
        void *serviceContext;
    } HcSshCallbacks;
    enum
    {
        HC_SFTP_STAT = 1,
        HC_SFTP_LIST,
        HC_SFTP_READ,
        HC_SFTP_CLOSE,
        HC_SFTP_CREATE,
        HC_SFTP_WRITE,
        HC_SFTP_SYNC,
        HC_SFTP_MKDIR,
        HC_SFTP_REMOVE,
        HC_SFTP_RENAME,
        HC_SFTP_REPLACE,
        HC_SFTP_ATTR,
        HC_SFTP_COPY,
        HC_SFTP_INFO, // count = negotiated version, data = borrowed key exchange name (valid until disconnect)
        HC_SFTP_STAGE_GROUP,
        HC_SFTP_READ_GROUP,
        HC_SFTP_PUBLISH
    };
    typedef struct HcSftpEntry
    {
        HcSshBytes name, longName, target;
        uint32_t flags, type, mode, uid, gid, mtime;
        uint64_t length;
        HcSshBytes canonical;
        int linkDirectory;
        // Only for HC_SFTP_STAT with flags & 1. Zero when the server does not tell.
        uint64_t bytesFree, bytesTotal;
    } HcSftpEntry;
    typedef struct HcSftpRequest
    {
        uint32_t op;
        HcSshBytes path, other, data;
        uint64_t offset, cursor;
        uint32_t count, mode, mtime, flags;
        void *context;
        int (*entry)(void *, const HcSftpEntry *);
        int (*accept)(void *, const HcSftpEntry *);
        void (*yield)(void *);
        void (*advanced)(void *);
        int (*idleRemaining)(void *);
    } HcSftpRequest;
    // One channel, no outstanding libssh requests. Each entry refers to caller-owned storage.
    typedef struct HcSftpSmall
    {
        HcSshBytes path, stage;
        char *data;
        uint32_t size, mtime;
        int setTime, created, ready;
        HcSftpEntry attributes;
    } HcSftpSmall;
    typedef struct HcSftpGroup
    {
        HcSftpRequest request;
        HcSftpSmall *items;
        int (*accept)(void *, uint32_t, const HcSftpEntry *);
    } HcSftpGroup;
    // PTY shells beside the files and commands of one session. No call blocks except WAIT.
    enum
    {
        HC_SHELL_OPEN = 1, // columns, rows -> id. READ drives the opening and reports the state.
        HC_SHELL_WRITE,    // data -> count accepted by the channel window
        HC_SHELL_RESIZE,   // columns, rows
        HC_SHELL_READ,     // data = caller storage -> count, state, exit, trip
        HC_SHELL_CLOSE,
        // count = ms. Returns on socket traffic, callbacks.wake or the limit. Without a shell the traffic is
        // read and answered here, and only a closed link (HC_SSH_LINK) or HC_SHELL_DOUBT ends the wait early.
        HC_SHELL_WAIT
    };
    enum
    {
        HC_SHELL_OPENING = 0,
        HC_SHELL_RUNNING,
        HC_SHELL_ENDED,
        HC_SHELL_NO_CHANNEL, // The server accepts no further session channel.
        HC_SHELL_REFUSED,    // The server denies a terminal to this account.
        HC_SHELL_DOUBT       // WAIT only: the socket keeps waking without input. A probe has to tell.
    };
    typedef struct HcSshShell
    {
        uint32_t op, id, columns, rows;
        HcSshBytes data;
        uint32_t count, state;
        uint32_t exit; // UINT32_MAX = unknown
        uint32_t trip; // ms from the channel request to its confirmation
    } HcSshShell;
    typedef struct HcSshApi
    {
        uint32_t version, size;
        void *(*create)(void);
        void (*release)(void *);
        int (*connect)(void *, const HcSshHop *, uint32_t, const HcSshCallbacks *);
        int (*exec)(void *, HcSshBytes, const HcSshCallbacks *, HcSshBytes *, uint32_t *);
        int (*auth)(void *, uint32_t, HcSshBytes, HcSshBytes);
        uint32_t (*methods)(void *);
        int (*probe)(void *, const HcSshCallbacks *);
        int (*file)(void *, HcSftpRequest *, const HcSshCallbacks *);
        int (*shell)(void *, HcSshShell *, const HcSshCallbacks *);
    } HcSshApi;
    typedef const HcSshApi *(*HcSshEntry)(uint32_t, uint32_t);
#ifdef __cplusplus
}
#endif
