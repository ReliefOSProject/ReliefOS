/* Unix domain socket framing client used by every migrated ReliefOS service. */
#include <reliefos/unix_ipc.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

int reliefos_ipc_connect(const char *path)
{
    struct sockaddr_un address;
    int fd;
    if (!path || !path[0]) {
        errno = EINVAL;
        return -1;
    }
    if (strlen(path) >= sizeof(address.sun_path)) { errno = ENAMETOOLONG; return -1; }
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    strncpy(address.sun_path, path, sizeof(address.sun_path) - 1u);
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (connect(fd, (struct sockaddr *)&address,
                (socklen_t)(sizeof(sa_family_t) + strlen(address.sun_path) + 1u)) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

int reliefos_ipc_bind_listen(const char *path, int backlog)
{
    return reliefos_ipc_bind_listen_mode(path, backlog, 0600);
}

int reliefos_ipc_bind_listen_mode(const char *path, int backlog, uint32_t mode)
{
    struct sockaddr_un address;
    int fd;
    if (!path || !path[0] || (mode & ~0777u)) {
        errno = EINVAL;
        return -1;
    }
    if (strlen(path) >= sizeof(address.sun_path)) { errno = ENAMETOOLONG; return -1; }
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    strncpy(address.sun_path, path, sizeof(address.sun_path) - 1u);
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    socklen_t address_length = (socklen_t)(sizeof(sa_family_t) + strlen(address.sun_path) + 1u);
    int bound = bind(fd, (struct sockaddr *)&address, address_length);
    if (bound < 0 && errno == EADDRINUSE) {
        struct stat node;
        if (stat(path, &node) == 0 && S_ISSOCK(node.st_mode) &&
            connect(fd, (struct sockaddr *)&address, address_length) < 0 && errno == ECONNREFUSED &&
            unlink(path) == 0) bound = bind(fd, (struct sockaddr *)&address, address_length);
        else errno = EADDRINUSE;
    }
    if (bound < 0 || chmod(path, (mode_t)mode) < 0 || listen(fd, backlog > 0 ? backlog : 8) < 0) {
        int saved = errno;
        close(fd);
        if (bound == 0) unlink(path);
        errno = saved;
        return -1;
    }
    return fd;
}

int reliefos_ipc_accept(int listen_fd, struct ucred *peer)
{
    int fd = accept4(listen_fd, 0, 0, SOCK_CLOEXEC);
    if (fd >= 0 && peer && reliefos_ipc_peer_credentials(fd, peer) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

int reliefos_ipc_set_nonblock(int fd, int enabled)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return -1;
    if (enabled) flags |= O_NONBLOCK;
    else flags &= ~O_NONBLOCK;
    return fcntl(fd, F_SETFL, flags);
}

int reliefos_ipc_peer_credentials(int fd, struct ucred *credentials)
{
    socklen_t length = sizeof(*credentials);
    if (!credentials) {
        errno = EINVAL;
        return -1;
    }
    memset(credentials, 0, sizeof(*credentials));
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, credentials, &length) < 0) {
        return -1;
    }
    if (length != sizeof(*credentials) || credentials->pid <= 0 ||
        credentials->uid == (uid_t)-1 || credentials->gid == (gid_t)-1) {
        errno = EPROTO;
        return -1;
    }
    return 0;
}

/* At most one accepted frame tail per connection. A later send first drains
 * that tail; it cannot interleave a new header with an incomplete frame. */
struct ipc_send_state {
    struct ipc_send_state *next;
    int fd, busy, ancillary;
    uint32_t done, length;
    uint8_t bytes[RELIEFOS_IPC_ATOMIC_FRAME_CAP];
};

static struct ipc_send_state *send_states;
static unsigned send_lock;

static void send_states_lock(void)
{
    while (__atomic_exchange_n(&send_lock, 1, __ATOMIC_ACQUIRE)) __asm__ volatile("pause");
}

static void send_states_unlock(void)
{
    __atomic_store_n(&send_lock, 0, __ATOMIC_RELEASE);
}

static struct ipc_send_state *send_acquire(int fd, int create)
{
    send_states_lock();
    struct ipc_send_state *state = send_states;
    while (state && state->fd != fd) state = state->next;
    if (state && state->busy) {
        send_states_unlock();
        errno = EAGAIN;
        return NULL;
    }
    if (!state && create) {
        state = calloc(1, sizeof(*state));
        if (state) {
            state->fd = fd;
            state->ancillary = -1;
            state->next = send_states;
            send_states = state;
        }
    }
    if (state) state->busy = 1;
    else if (!create) errno = 0;
    send_states_unlock();
    return state;
}

static void send_release(struct ipc_send_state *state, int retain)
{
    send_states_lock();
    if (retain) state->busy = 0;
    else {
        struct ipc_send_state **p = &send_states;
        while (*p && *p != state) p = &(*p)->next;
        if (*p) *p = state->next;
    }
    send_states_unlock();
    if (!retain) {
        explicit_bzero(state, sizeof(*state));
        free(state);
    }
}

static int send_pending(struct ipc_send_state *state)
{
    while (state->done < state->length) {
        char control[CMSG_SPACE(sizeof(int))];
        struct iovec vector = {.iov_base = state->bytes + state->done,
                               .iov_len = state->length - state->done};
        struct msghdr message = {.msg_iov = &vector, .msg_iovlen = 1};
        if (state->ancillary >= 0 && !state->done) {
            memset(control, 0, sizeof(control));
            message.msg_control = control;
            message.msg_controllen = sizeof(control);
            struct cmsghdr *header = (struct cmsghdr *)control;
            header->cmsg_len = CMSG_LEN(sizeof(int));
            header->cmsg_level = SOL_SOCKET;
            header->cmsg_type = SCM_RIGHTS;
            memcpy(CMSG_DATA(header), &state->ancillary, sizeof(int));
        }
        ssize_t sent = sendmsg(state->fd, &message, MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (!sent) { errno = EPIPE; return -1; }
        state->done += (uint32_t)sent;
    }
    return 0;
}

static void send_finish(struct ipc_send_state *state, int result)
{
    int saved = errno;
    int pending = result < 0 && saved == EAGAIN && state->done != 0;
    /* A terminal error after a short write makes this stream unusable. Never
     * allow a later frame to be mistaken for the missing bytes. */
    if (result < 0 && !pending && state->done && state->done < state->length)
        (void)shutdown(state->fd, SHUT_RDWR);
    send_release(state, pending);
    errno = saved;
}

int reliefos_ipc_flush(int fd)
{
    struct ipc_send_state *state = send_acquire(fd, 0);
    if (!state) return errno ? -1 : 0;
    int result = send_pending(state);
    send_finish(state, result);
    return result;
}

int reliefos_ipc_send_fd(int fd, uint32_t type, const void *payload,
                       uint32_t length, int send_fd)
{
    if (length && !payload) { errno = EINVAL; return -1; }
    if (length > RELIEFOS_IPC_ATOMIC_FRAME_CAP - sizeof(struct reliefos_ipc_frame) -
                     sizeof(uint32_t)) {
        errno = EMSGSIZE;
        return -1;
    }
    struct ipc_send_state *state = send_acquire(fd, 1);
    if (!state) return -1;
    if (send_pending(state) < 0) {
        send_finish(state, -1);
        return -1;
    }
    struct reliefos_ipc_frame frame = {
        .magic = RELIEFOS_IPC_MAGIC,
        .version = RELIEFOS_IPC_VERSION,
        .length = sizeof(uint32_t) + length,
    };
    memcpy(state->bytes, &frame, sizeof(frame));
    memcpy(state->bytes + sizeof(frame), &type, sizeof(type));
    if (length) memcpy(state->bytes + sizeof(frame) + sizeof(type), payload, length);
    state->length = sizeof(frame) + sizeof(type) + length;
    state->done = 0;
    state->ancillary = send_fd;
    int result = send_pending(state);
    int accepted = result == 0 || (errno == EAGAIN && state->done != 0);
    send_finish(state, result);
    return accepted ? 0 : -1;
}

int reliefos_ipc_send(int fd, uint32_t type, const void *payload, uint32_t length)
{
    return reliefos_ipc_send_fd(fd, type, payload, length, -1);
}

struct ipc_receive_state {
    struct ipc_receive_state *next;
    int fd;
    int busy;
    int ancillary;
    uint32_t header_bytes;
    uint32_t body_bytes;
    int require_credentials;
    struct ucred expected;
    struct reliefos_ipc_frame frame;
    uint8_t *body;
};

static struct ipc_receive_state *receive_states;
static unsigned receive_lock;

static void receive_states_lock(void)
{
    while (__atomic_exchange_n(&receive_lock, 1, __ATOMIC_ACQUIRE)) __asm__ volatile("pause");
}

static void receive_states_unlock(void)
{
    __atomic_store_n(&receive_lock, 0, __ATOMIC_RELEASE);
}

static struct ipc_receive_state *receive_acquire(int fd)
{
    receive_states_lock();
    struct ipc_receive_state *state = receive_states;
    while (state && state->fd != fd) state = state->next;
    if (state && state->busy) {
        receive_states_unlock();
        errno = EAGAIN;
        return NULL;
    }
    if (!state) {
        state = calloc(1, sizeof(*state));
        if (state) {
            state->fd = fd;
            state->ancillary = -1;
            state->next = receive_states;
            receive_states = state;
        }
    }
    if (state) state->busy = 1;
    receive_states_unlock();
    return state;
}

static void receive_release(struct ipc_receive_state *state, int retain)
{
    receive_states_lock();
    if (retain) state->busy = 0;
    else {
        struct ipc_receive_state **p = &receive_states;
        while (*p && *p != state) p = &(*p)->next;
        if (*p) *p = state->next;
    }
    receive_states_unlock();
    if (!retain) {
        if (state->ancillary >= 0) close(state->ancillary);
        if (state->body) explicit_bzero(state->body, state->frame.length);
        free(state->body);
        free(state);
    }
}

static int receive_part(struct ipc_receive_state *state, void *destination,
                         uint32_t *done, uint32_t length)
{
    while (*done < length) {
        char control[CMSG_SPACE(4 * sizeof(int)) + CMSG_SPACE(sizeof(struct ucred))];
        struct iovec vector = {.iov_base = (uint8_t *)destination + *done, .iov_len = length - *done};
        struct msghdr message = {.msg_iov = &vector, .msg_iovlen = 1,
            .msg_control = control, .msg_controllen = sizeof(control)};
        ssize_t got = recvmsg(state->fd, &message, MSG_CMSG_CLOEXEC);
        if (got < 0) { if (errno == EINTR) continue; return -1; }
        if (!got) { errno = ECONNRESET; return -1; }
        *done += (uint32_t)got;
        int seen_credentials = 0, invalid_credentials = 0;
        for (struct cmsghdr *header = CMSG_FIRSTHDR(&message); header;
             header = CMSG_NXTHDR(&message, header)) {
            if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_CREDENTIALS) {
                struct ucred sender;
                if (header->cmsg_len != CMSG_LEN(sizeof(sender))) invalid_credentials = 1;
                else {
                    memcpy(&sender, CMSG_DATA(header), sizeof(sender));
                    ++seen_credentials;
                    if (state->require_credentials &&
                        (sender.pid != state->expected.pid || sender.uid != state->expected.uid ||
                         sender.gid != state->expected.gid)) invalid_credentials = 1;
                }
                continue;
            }
            if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS ||
                header->cmsg_len < CMSG_LEN(0)) continue;
            unsigned count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (unsigned i = 0; i < count; ++i) {
                int fd = ((int *)CMSG_DATA(header))[i];
                if (state->ancillary < 0) state->ancillary = fd;
                else close(fd);
            }
        }
        if (message.msg_flags & MSG_CTRUNC) { errno = EPROTO; return -1; }
        if (state->require_credentials && (seen_credentials != 1 || invalid_credentials)) {
            errno = seen_credentials ? EPERM : EPROTO;
            return -1;
        }
    }
    return 0;
}

static int receive_frame(int fd, uint32_t *type, void *payload, uint32_t capacity,
                          uint32_t *length, int *received_fd, const struct ucred *expected)
{
    if (received_fd) *received_fd = -1;
    if (length) *length = 0;
    /* Request/reply clients may have an accepted request tail to drain. Still
     * read on EAGAIN so two peers under backpressure can both make progress. */
    if (reliefos_ipc_flush(fd) < 0 && errno != EAGAIN) return -1;
    struct ipc_receive_state *state = receive_acquire(fd);
    if (!state) return -1;
    if (!state->header_bytes) {
        state->require_credentials = expected != NULL;
        if (expected) state->expected = *expected;
    } else if (state->require_credentials != (expected != NULL) ||
               (expected && (state->expected.pid != expected->pid || state->expected.uid != expected->uid ||
                             state->expected.gid != expected->gid))) {
        errno = EPROTO;
        goto error;
    }
    if (receive_part(state, &state->frame, &state->header_bytes, sizeof(state->frame)) < 0) goto error;
    if (state->frame.magic != RELIEFOS_IPC_MAGIC || state->frame.version != RELIEFOS_IPC_VERSION ||
        state->frame.length < sizeof(uint32_t) || state->frame.length > 1024u * 1024u) {
        errno = EPROTO;
        goto error;
    }
    if (!state->body) {
        state->body = malloc(state->frame.length);
        if (!state->body) goto error;
    }
    if (receive_part(state, state->body, &state->body_bytes, state->frame.length) < 0) goto error;
    uint32_t want = state->frame.length - sizeof(uint32_t);
    if (want > capacity) { errno = EMSGSIZE; goto error; }
    if (want && !payload) { errno = EINVAL; goto error; }
    if (type) memcpy(type, state->body, sizeof(*type));
    if (want) memcpy(payload, state->body + sizeof(uint32_t), want);
    if (length) *length = want;
    if (received_fd) {
        *received_fd = state->ancillary;
        state->ancillary = -1;
    }
    receive_release(state, 0);
    return 0;
error:;
    int saved = errno;
    receive_release(state, saved == EAGAIN && state->header_bytes != 0);
    errno = saved;
    return -1;
}

int reliefos_ipc_recv_fd(int fd, uint32_t *type, void *payload, uint32_t capacity,
                       uint32_t *length, int *received_fd)
{
    return receive_frame(fd, type, payload, capacity, length, received_fd, NULL);
}

int reliefos_ipc_recv_cred_fd(int fd, uint32_t *type, void *payload, uint32_t capacity,
                           uint32_t *length, int *received_fd, const struct ucred *expected)
{
    if (!expected) { errno = EINVAL; return -1; }
    return receive_frame(fd, type, payload, capacity, length, received_fd, expected);
}

int reliefos_ipc_recv(int fd, uint32_t *type, void *payload, uint32_t capacity,
                    uint32_t *length)
{
    return reliefos_ipc_recv_fd(fd, type, payload, capacity, length, 0);
}

int reliefos_ipc_close(int fd)
{
    struct ipc_send_state *pending = send_acquire(fd, 0);
    if (!pending && errno) return -1;
    if (pending) send_release(pending, 0);
    receive_states_lock();
    struct ipc_receive_state *state = receive_states;
    while (state && state->fd != fd) state = state->next;
    if (state && !state->busy) state->busy = 1;
    else state = NULL;
    receive_states_unlock();
    if (state) receive_release(state, 0);
    return fd >= 0 ? close(fd) : -1;
}
