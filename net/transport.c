/* The streams a session talks over: TCP, framed as dosbox3d frames it (a
 * three-byte big-endian length whose top bit marks a best-effort message),
 * and lobbylink rooms through wclobby. Each stream sorts what arrives into
 * a game queue, a chat queue and the best-effort positions. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200112L
#endif
/* Which on Darwin hides SO_NOSIGPIPE (NetSetNoSigPipe) unless asked. */
#ifdef __APPLE__
#define _DARWIN_C_SOURCE 1
#endif
#include "net/lobby.h"
#include "net/net_internal.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>
#include <pb_common.h>
#include <pb_decode.h>
#include <pb_encode.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET NetSocket;
#define NET_BAD_SOCKET INVALID_SOCKET
#define NetCloseSocket closesocket
#define NET_WOULD_BLOCK(err) ((err) == WSAEWOULDBLOCK)
static int NetSocketError(void)
{
    return WSAGetLastError();
}
#else
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int NetSocket;
#define NET_BAD_SOCKET (-1)
#define NetCloseSocket close
#define NET_WOULD_BLOCK(err) ((err) == EAGAIN || (err) == EWOULDBLOCK || (err) == EINPROGRESS)
static int NetSocketError(void)
{
    return errno;
}
#endif

#ifdef SDL_NET_LOBBY
#include "wclobby.h"
#endif

/* The largest message sent or taken. The game's own are a few kilobytes at
 * most (a start state: ten ships and their events); this is far more, and
 * far less than the 8 MiB a frame can announce or the 16 MiB a room carries.
 * One the other side would refuse is not sent. */
#define NET_MESSAGE_MOST (1 << 20)
/* A TCP frame's header: a best-effort bit and 23 bits of length. */
#define NET_FRAME_HEADER 3
#define NET_READ_SIZE 65536
/* The receive buffer never grows past one whole message and one read. */
#define NET_RX_LIMIT ((size_t)NET_MESSAGE_MOST + NET_FRAME_HEADER + NET_READ_SIZE)
#define NET_PUMP_READS 64
/* What a stream's unread messages may hold in memory, decoded: a repeated
 * entry of two bytes on the wire is a whole struct here. */
#define NET_QUEUED_MOST ((size_t)64 << 20)
/* What malloc keeps beside each block, about. */
#define NET_BLOCK_COST 16
/* Message types nest four deep; a peer's bytes may claim more. */
#define NET_NESTING_MOST 8
#define NET_QUEUE_LIMIT 1024
#define NET_BEST_EFFORT_KEPT 64

typedef struct NetQueue {
    wcnet_NetworkMessage *items[NET_QUEUE_LIMIT];
    size_t costs[NET_QUEUE_LIMIT];
    int head;
    int count;
} NetQueue;

struct NetStream {
    int lobby;
    int dead;
    int seat;
    NetSocket sock;
    unsigned char *rx;
    size_t rxSize;
    size_t rxCap;
    size_t queued; /* the memory of the messages in the queues */
    /* The game's password (WCPASSWORD), when it has one: ours goes before
     * our first message on a link, and nothing is taken from the link until
     * the other side's has come, the same (wc1.proto: Auth). */
    char password[NET_PASSWORD_MOST + 1];
    int authSent;
    int authSeen;
    double heardAt; /* when a message last came, any of the game's */
#ifdef SDL_NET_LOBBY
    wclobby_t *room;
    uint16_t player;
    uint32_t gen;
#endif
    NetQueue queues[2];
    NetQueue bestEffort;
};

struct NetListener {
    int lobby;
    NetSocket sock;
    int seats;
#ifdef SDL_NET_LOBBY
    wclobby_t *room;
#endif
};

static int nNetLogLevel = -1;

void SdlNetLog(int level, const char *format, ...)
{
    va_list args;

    if (nNetLogLevel < 0) {
        const char *env = getenv("WCNET_LOG");
        nNetLogLevel = env != NULL && *env != '\0' ? atoi(env) : 1;
    }
    if (level > nNetLogLevel)
        return;
    fprintf(stderr, "wcnet: ");
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
}

double SdlNetNowMs(void)
{
    return (double)SDL_GetPerformanceCounter() * 1000.0 /
           (double)SDL_GetPerformanceFrequency();
}

static void NetStartSockets(void)
{
#ifdef _WIN32
    static int started;
    WSADATA data;

    if (!started && WSAStartup(MAKEWORD(2, 2), &data) == 0)
        started = 1;
#endif
}

static void NetSetNonBlocking(NetSocket sock)
{
#ifdef _WIN32
    u_long on = 1;

    ioctlsocket(sock, FIONBIO, &on);
#else
    fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);
#endif
}

static void NetSetNoDelay(NetSocket sock)
{
    int on = 1;

    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (const char *)&on, sizeof(on));
}

/* A write to a link the other side has closed raises SIGPIPE on POSIX,
 * whose default ends the program: the game would quit where it should fly
 * on alone. Linux is told so on each send (MSG_NOSIGNAL), macOS and the
 * BSDs on the socket (SO_NOSIGPIPE); the send then fails with EPIPE, and
 * the stream is dead. Windows has no such signal. */
#ifdef MSG_NOSIGNAL
#define NET_SEND_FLAGS MSG_NOSIGNAL
#else
#define NET_SEND_FLAGS 0
#endif
#if !defined(_WIN32) && !defined(MSG_NOSIGNAL) && !defined(SO_NOSIGPIPE)
#error "no way to keep a closed link's SIGPIPE from ending the game"
#endif

static void NetSetNoSigPipe(NetSocket sock)
{
#ifdef SO_NOSIGPIPE
    int on = 1;

    setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, (const char *)&on, sizeof(on));
#else
    (void)sock;
#endif
}

void SdlNetFreeMessage(wcnet_NetworkMessage *msg)
{
    pb_release(wcnet_NetworkMessage_fields, msg);
    memset(msg, 0, sizeof(*msg));
}

/* What decoding a message would allocate, worked out from its bytes before
 * any of it is: every array entry, string and bytes field that nanopb keeps
 * behind a pointer, at every depth. 0 when the bytes do not parse. */
static int NetDecodeCost(const pb_msgdesc_t *desc, pb_istream_t *in, int depth, size_t *cost)
{
    /* The iterator's base, never read: the largest of the messages. */
    static wcnet_NetworkMessage scratch;

    if (depth > NET_NESTING_MOST)
        return 0;
    while (in->bytes_left > 0) {
        pb_field_iter_t field;
        pb_wire_type_t wire;
        uint32_t tag;
        uint32_t length;
        bool eof;
        int pointer;

        if (!pb_decode_tag(in, &wire, &tag, &eof))
            return 0;
        if (!pb_field_iter_begin(&field, desc, &scratch) || !pb_field_iter_find(&field, tag)) {
            if (!pb_skip_field(in, wire))
                return 0;
            continue;
        }
        pointer = PB_ATYPE(field.type) == PB_ATYPE_POINTER;
        if (wire != PB_WT_STRING) {
            /* A scalar; behind a pointer, one more array entry. */
            if (pointer)
                *cost += field.data_size + NET_BLOCK_COST;
            if (!pb_skip_field(in, wire))
                return 0;
            continue;
        }
        if (PB_LTYPE_IS_SUBMSG(field.type)) {
            pb_istream_t sub;
            int ok;

            if (pointer)
                *cost += field.data_size + NET_BLOCK_COST;
            if (!pb_make_string_substream(in, &sub))
                return 0;
            ok = NetDecodeCost(field.submsg_desc, &sub, depth + 1, cost);
            if (!pb_close_string_substream(in, &sub) || !ok)
                return 0;
            continue;
        }
        if (!pb_decode_varint32(in, &length) || length > in->bytes_left)
            return 0;
        if (pointer) {
            /* A string or bytes field, or a packed array: an entry takes at
             * least one byte. */
            if (PB_HTYPE(field.type) == PB_HTYPE_REPEATED)
                *cost += (size_t)length * field.data_size + NET_BLOCK_COST;
            else
                *cost += PB_BYTES_ARRAY_T_ALLOCSIZE(length) + 1 + NET_BLOCK_COST;
        }
        if (!pb_read(in, NULL, length))
            return 0;
    }
    return 1;
}

static wcnet_NetworkMessage *NetQueuePop(NetStream *stream, NetQueue *queue)
{
    wcnet_NetworkMessage *msg;

    if (queue->count == 0)
        return NULL;
    msg = queue->items[queue->head];
    stream->queued -= queue->costs[queue->head];
    queue->head = (queue->head + 1) % NET_QUEUE_LIMIT;
    queue->count--;
    return msg;
}

static void NetQueueDrop(NetStream *stream, NetQueue *queue)
{
    wcnet_NetworkMessage *old = NetQueuePop(stream, queue);

    if (old != NULL) {
        SdlNetFreeMessage(old);
        free(old);
    }
}

static void NetQueuePush(NetStream *stream, NetQueue *queue, wcnet_NetworkMessage *msg,
                         size_t cost, int keep)
{
    int at;

    if (queue->count >= keep)
        NetQueueDrop(stream, queue);
    at = (queue->head + queue->count) % NET_QUEUE_LIMIT;
    queue->items[at] = msg;
    queue->costs[at] = cost;
    queue->count++;
    stream->queued += cost;
}

static void NetQueueClear(NetStream *stream, NetQueue *queue)
{
    while (queue->count > 0)
        NetQueueDrop(stream, queue);
}

/* dosbox3d routes chat, and what WC1 does not know (other games' presence
 * and scenes), away from the game's own messages. */
static int NetCategory(const wcnet_NetworkMessage *msg)
{
    if (msg->has_chat)
        return NET_CAT_CHAT;
    if (!msg->has_connect && !msg->has_game && !msg->has_frame &&
        !msg->has_start_mission_req && !msg->has_start_briefing_req &&
        !msg->has_briefing_start)
        return NET_CAT_CHAT;
    return NET_CAT_GAME;
}

/* The page of a browser peer sends its own JSON after "WCL\1". */
static int NetIsPageMessage(const unsigned char *data, size_t size)
{
    return size >= 4 && data[0] == 0x57 && data[1] == 0x43 &&
           data[2] == 0x4C && data[3] == 0x01;
}

static int NetSendMessage(NetStream *stream, const wcnet_NetworkMessage *msg, int bestEffort);

/* The password's part of a message that has come: 1 when the message is the
 * game's to take. The host's password decides. A host with one takes a
 * guest's link only once the guest's has come, the same, as its first
 * message; one that brings another, or none, is told and closed. A host with
 * none takes every guest, whatever it brings. A guest takes its host's
 * messages whether or not the host sent one (authSeen from the start:
 * SdlNetConnectTcp, SdlNetOpenRoomHost): a host with another password, or
 * one that asks for one the guest has not, refuses the guest. */
static int NetTakeAuth(NetStream *stream, const wcnet_NetworkMessage *msg, int bestEffort)
{
    int ok;

    if (bestEffort)
        return stream->authSeen && !msg->has_auth;
    if (msg->has_auth && msg->auth.has_refused && msg->auth.refused) {
        SdlNetLog(0, "wrong password: the other side has another than ours%s",
                  stream->password[0] == '\0' ? " (we gave none)" : "");
        SdlNetNotice("Wrong password for this game");
        stream->dead = 1;
        return 0;
    }
    ok = msg->has_auth ? stream->password[0] == '\0' ||
                             (msg->auth.password != NULL &&
                              strcmp(msg->auth.password, stream->password) == 0)
                       : stream->authSeen;
    if (!ok) {
        wcnet_NetworkMessage refusal;

        memset(&refusal, 0, sizeof(refusal));
        refusal.has_auth = true;
        refusal.auth.has_refused = true;
        refusal.auth.refused = true;
        stream->authSent = 1;
        NetSendMessage(stream, &refusal, 0);
        SdlNetLog(0, msg->has_auth ? "wrong password from the other side: closing the link"
                                   : "no password from the other side, and ours is set: closing the link");
        stream->dead = 1;
        return 0;
    }
    if (msg->has_auth) {
        stream->authSeen = 1;
        return 0;
    }
    return 1;
}

static void NetDeliver(NetStream *stream, const unsigned char *data, size_t size,
                       int bestEffort)
{
    wcnet_NetworkMessage *msg;
    pb_istream_t in;
    size_t cost = sizeof(*msg);

    if (size == 0 || NetIsPageMessage(data, size))
        return;
    if (size > NET_MESSAGE_MOST) {
        SdlNetLog(0, "a message of %lu bytes, more than any of the game's: closing the link",
                  (unsigned long)size);
        stream->dead = 1;
        return;
    }
    /* Best-effort messages may be lost, and the oldest are to make room; a
     * peer that sends what does not parse, or more than is kept unread, loses
     * its link. All is weighed before anything is decoded. */
    in = pb_istream_from_buffer(data, size);
    if (!NetDecodeCost(wcnet_NetworkMessage_fields, &in, 0, &cost)) {
        SdlNetLog(0, "a message that does not parse: closing the link");
        stream->dead = 1;
        return;
    }
    while (bestEffort && stream->bestEffort.count > 0 &&
           stream->queued + cost > NET_QUEUED_MOST)
        NetQueueDrop(stream, &stream->bestEffort);
    if (stream->queued + cost > NET_QUEUED_MOST) {
        SdlNetLog(0, "more unread messages than are kept: closing the link");
        stream->dead = 1;
        return;
    }
    msg = (wcnet_NetworkMessage *)calloc(1, sizeof(*msg));
    if (msg == NULL)
        return;
    in = pb_istream_from_buffer(data, size);
    if (!pb_decode(&in, wcnet_NetworkMessage_fields, msg)) {
        SdlNetFreeMessage(msg);
        free(msg);
        SdlNetLog(0, "a message that does not parse (%s): closing the link", PB_GET_ERROR(&in));
        stream->dead = 1;
        return;
    }
    if (!NetTakeAuth(stream, msg, bestEffort)) {
        SdlNetFreeMessage(msg);
        free(msg);
        return;
    }
    stream->heardAt = SdlNetNowMs();
    if (bestEffort) {
        NetQueuePush(stream, &stream->bestEffort, msg, cost, NET_BEST_EFFORT_KEPT);
    } else if (stream->queues[NetCategory(msg)].count < NET_QUEUE_LIMIT) {
        NetQueuePush(stream, &stream->queues[NetCategory(msg)], msg, cost, NET_QUEUE_LIMIT);
    } else {
        SdlNetFreeMessage(msg);
        free(msg);
        SdlNetLog(0, "more unread messages than are kept: closing the link");
        stream->dead = 1;
    }
}

/* The frames complete in the buffer, delivered; what is left moves to its
 * start. */
static void NetDeliverFrames(NetStream *stream)
{
    size_t at = 0;

    while (!stream->dead && stream->rxSize - at >= NET_FRAME_HEADER) {
        const unsigned char *frame = stream->rx + at;
        int bestEffort = (frame[0] & 0x80) != 0;
        size_t length = ((size_t)(frame[0] & 0x7f) << 16) | ((size_t)frame[1] << 8) | frame[2];

        if (length == 0 || length > NET_MESSAGE_MOST) {
            if (length != 0)
                SdlNetLog(0, "a message of %lu bytes, more than any of the game's: closing the link",
                          (unsigned long)length);
            stream->dead = 1;
            break;
        }
        if (stream->rxSize - at < NET_FRAME_HEADER + length)
            break;
        NetDeliver(stream, frame + NET_FRAME_HEADER, length, bestEffort);
        at += NET_FRAME_HEADER + length;
    }
    if (stream->dead)
        at = stream->rxSize;
    memmove(stream->rx, stream->rx + at, stream->rxSize - at);
    stream->rxSize -= at;
}

/* Reads what has arrived, frame by frame. The buffer holds one frame of the
 * largest size and one read, and no more: its frames are delivered after
 * every read, so that a peer that keeps sending fills the queues, which drop
 * their oldest, and not the memory. A pump reads NET_PUMP_READS times at
 * most; the rest waits in the socket for the next. */
static void NetPumpTcp(NetStream *stream)
{
    int reads;

    for (reads = 0; reads < NET_PUMP_READS && !stream->dead; reads++) {
        int got;

        if (stream->rxCap - stream->rxSize < NET_READ_SIZE) {
            size_t cap = stream->rxCap ? stream->rxCap * 2 : 2 * NET_READ_SIZE;
            unsigned char *rx;

            if (cap > NET_RX_LIMIT)
                cap = NET_RX_LIMIT;
            /* NetDeliverFrames leaves less than a whole frame, so there is
             * room for a read under the limit. */
            if (cap - stream->rxSize < NET_READ_SIZE) {
                stream->dead = 1;
                return;
            }
            rx = (unsigned char *)realloc(stream->rx, cap);
            if (rx == NULL) {
                stream->dead = 1;
                return;
            }
            stream->rx = rx;
            stream->rxCap = cap;
        }
        got = recv(stream->sock, (char *)stream->rx + stream->rxSize, NET_READ_SIZE, 0);
        if (got == 0) {
            stream->dead = 1;
            break;
        }
        if (got < 0) {
            if (!NET_WOULD_BLOCK(NetSocketError()))
                stream->dead = 1;
            break;
        }
        stream->rxSize += (size_t)got;
        NetDeliverFrames(stream);
    }
}

#ifdef SDL_NET_LOBBY
static void NetPumpLobby(NetStream *stream)
{
    wclobby_buf_t buf;
    int got;

    for (;;) {
        got = wclobby_recv(stream->room, stream->player, stream->gen, 0, &buf);
        if (got < 0) {
            stream->dead = 1;
            break;
        }
        if (got == 0)
            break;
        NetDeliver(stream, buf.data, buf.len, 0);
        wclobby_buf_free(&buf);
    }
    for (;;) {
        got = wclobby_recv_best_effort(stream->room, stream->player, stream->gen, &buf);
        if (got <= 0)
            break;
        NetDeliver(stream, buf.data, buf.len, 1);
        wclobby_buf_free(&buf);
    }
}
#endif

static void NetPump(NetStream *stream)
{
    if (stream == NULL || stream->dead)
        return;
#ifdef SDL_NET_LOBBY
    if (stream->lobby) {
        NetPumpLobby(stream);
        return;
    }
#endif
    NetPumpTcp(stream);
}

static int NetSendAll(NetSocket sock, const unsigned char *data, size_t size)
{
    double deadline = SdlNetNowMs() + 5000.0;

    while (size > 0) {
        int sent = send(sock, (const char *)data, (int)size, NET_SEND_FLAGS);

        if (sent > 0) {
            data += sent;
            size -= (size_t)sent;
            continue;
        }
        if (sent < 0 && NET_WOULD_BLOCK(NetSocketError())) {
            fd_set writable;
            struct timeval wait;

            if (SdlNetNowMs() > deadline)
                return -1;
            FD_ZERO(&writable);
            FD_SET(sock, &writable);
            wait.tv_sec = 0;
            wait.tv_usec = 20000;
            select((int)sock + 1, NULL, &writable, NULL, &wait);
            continue;
        }
        return -1;
    }
    return 0;
}

static int NetSendMessage(NetStream *stream, const wcnet_NetworkMessage *msg,
                          int bestEffort)
{
    size_t size;
    unsigned char *data;
    pb_ostream_t out;
    int result = -1;

    if (stream == NULL || stream->dead)
        return -1;
    if (!stream->authSent && stream->password[0] != '\0' && !msg->has_auth) {
        wcnet_NetworkMessage auth;

        stream->authSent = 1;
        memset(&auth, 0, sizeof(auth));
        auth.has_auth = true;
        auth.auth.password = stream->password;
        if (NetSendMessage(stream, &auth, 0) != 0)
            return -1;
    }
    if (!pb_get_encoded_size(&size, wcnet_NetworkMessage_fields, msg) ||
        size == 0 || size > NET_MESSAGE_MOST)
        return bestEffort ? 0 : -1;
    data = (unsigned char *)malloc(size + 3);
    if (data == NULL)
        return -1;
    out = pb_ostream_from_buffer(data + 3, size);
    if (!pb_encode(&out, wcnet_NetworkMessage_fields, msg)) {
        SdlNetLog(0, "cannot encode a message: %s", PB_GET_ERROR(&out));
        free(data);
        return -1;
    }
#ifdef SDL_NET_LOBBY
    if (stream->lobby) {
        if (bestEffort)
            result = wclobby_send_best_effort(stream->room, stream->player,
                                              stream->gen, data + 3, size) < 0 ? -1 : 0;
        else
            result = wclobby_send(stream->room, stream->player, stream->gen,
                                  data + 3, size) < 0 ? -1 : 0;
        free(data);
        if (result < 0 && !bestEffort)
            stream->dead = 1;
        return result;
    }
#endif
    data[0] = (unsigned char)(((size >> 16) & 0x7f) | (bestEffort ? 0x80 : 0));
    data[1] = (unsigned char)(size >> 8);
    data[2] = (unsigned char)size;
    result = NetSendAll(stream->sock, data, size + 3);
    free(data);
    if (result < 0)
        stream->dead = 1;
    return result;
}

int SdlNetSend(NetStream *stream, const wcnet_NetworkMessage *msg)
{
    return NetSendMessage(stream, msg, 0);
}

int SdlNetSendBestEffort(NetStream *stream, const wcnet_NetworkMessage *msg)
{
    NetSendMessage(stream, msg, 1);
    return 0;
}

/* 1 with a message (free it with SdlNetFreeMessage), 0 with none, -1 when the
 * link has gone and nothing of that kind is left. */
int SdlNetPoll(NetStream *stream, int category, wcnet_NetworkMessage *msg)
{
    wcnet_NetworkMessage *got;

    if (stream == NULL)
        return -1;
    NetPump(stream);
    got = NetQueuePop(stream, &stream->queues[category]);
    if (got == NULL)
        return stream->dead ? -1 : 0;
    *msg = *got;
    free(got);
    return 1;
}

/* Positions that come while nobody takes them. */
void SdlNetDropBestEffort(NetStream *stream)
{
    if (stream != NULL)
        NetQueueClear(stream, &stream->bestEffort);
}

int SdlNetPollBestEffort(NetStream *stream, wcnet_NetworkMessage *msg)
{
    wcnet_NetworkMessage *got;

    if (stream == NULL)
        return -1;
    NetPump(stream);
    got = NetQueuePop(stream, &stream->bestEffort);
    if (got == NULL)
        return stream->dead ? -1 : 0;
    *msg = *got;
    free(got);
    return 1;
}

/* Sleeps until something arrives on the stream, or for ms at most. */
void SdlNetWait(NetStream *stream, int ms)
{
    if (stream != NULL && !stream->lobby && !stream->dead) {
        fd_set readable;
        struct timeval wait;

        FD_ZERO(&readable);
        FD_SET(stream->sock, &readable);
        wait.tv_sec = ms / 1000;
        wait.tv_usec = (ms % 1000) * 1000;
        select((int)stream->sock + 1, &readable, NULL, NULL, &wait);
        return;
    }
    SDL_Delay((Uint32)(ms > 0 ? ms : 1));
}

int SdlNetStreamOpen(const NetStream *stream)
{
    return stream != NULL && !stream->dead;
}

int SdlNetStreamSeat(const NetStream *stream)
{
    return stream != NULL ? stream->seat : -1;
}

double SdlNetStreamHeardAt(const NetStream *stream)
{
    return stream != NULL ? stream->heardAt : 0.0;
}

void SdlNetNormalPassword(const char *text, char *out, size_t size)
{
    size_t length;

    if (size == 0)
        return;
    out[0] = '\0';
    if (text == NULL)
        return;
    while (*text == ' ' || (*text >= '\t' && *text <= '\r'))
        text++;
    length = strlen(text);
    while (length > 0 && (text[length - 1] == ' ' ||
                          (text[length - 1] >= '\t' && text[length - 1] <= '\r')))
        length--;
    if (length > NET_PASSWORD_MOST)
        length = NET_PASSWORD_MOST;
    if (length > size - 1)
        length = size - 1;
    /* Not in the middle of a character. */
    if (length < strlen(text))
        while (length > 0 && ((unsigned char)text[length] & 0xC0) == 0x80)
            length--;
    memcpy(out, text, length);
    out[length] = '\0';
}

void SdlNetLogPassword(const char *password)
{
    size_t characters = 0;

    for (; password != NULL && *password != '\0'; password++)
        if (((unsigned char)*password & 0xC0) != 0x80)
            characters++;
    if (characters > 0)
        SdlNetLog(1, "You have set password of length %lu", (unsigned long)characters);
    else
        SdlNetLog(1, "You have no password set");
}

static NetStream *NetNewStream(void)
{
    NetStream *stream = (NetStream *)calloc(1, sizeof(NetStream));

    if (stream != NULL) {
        stream->sock = NET_BAD_SOCKET;
        stream->seat = -1;
        stream->heardAt = SdlNetNowMs();
        SdlNetNormalPassword(getenv("WCPASSWORD"), stream->password, sizeof(stream->password));
        stream->authSeen = stream->password[0] == '\0';
    }
    return stream;
}

void SdlNetCloseStream(NetStream *stream)
{
    int i;

    if (stream == NULL)
        return;
#ifdef SDL_NET_LOBBY
    if (stream->lobby)
        wclobby_hangup(stream->room, stream->player, stream->gen);
#endif
    if (stream->sock != NET_BAD_SOCKET)
        NetCloseSocket(stream->sock);
    for (i = 0; i < 2; i++)
        NetQueueClear(stream, &stream->queues[i]);
    NetQueueClear(stream, &stream->bestEffort);
    free(stream->rx);
    free(stream);
}

NetListener *SdlNetListenTcp(const char *port)
{
    struct addrinfo hints;
    struct addrinfo *found;
    struct addrinfo *ai;
    NetListener *listener;
    NetSocket sock = NET_BAD_SOCKET;
    int on = 1;
    int off = 0;
    int pass;
    const char *seats = getenv("WCPLAYERS");

    NetStartSockets();
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    if (getaddrinfo(NULL, port, &hints, &found) != 0)
        return NULL;
    /* An IPv6 socket that takes IPv4 too, first: Windows' take IPv6 alone
     * unless told, and its getaddrinfo can name :: first, where a guest
     * joining 192.168.x.y found nobody (issue #66). Then the others. */
    for (pass = 0; pass < 2 && sock == NET_BAD_SOCKET; pass++) {
        for (ai = found; ai != NULL; ai = ai->ai_next) {
            if ((ai->ai_family == AF_INET6) != (pass == 0))
                continue;
            sock = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            if (sock == NET_BAD_SOCKET)
                continue;
            setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof(on));
            if ((ai->ai_family != AF_INET6 ||
                 setsockopt(sock, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&off,
                            sizeof(off)) == 0) &&
                bind(sock, ai->ai_addr, (int)ai->ai_addrlen) == 0 && listen(sock, 5) == 0)
                break;
            NetCloseSocket(sock);
            sock = NET_BAD_SOCKET;
        }
    }
    freeaddrinfo(found);
    if (sock == NET_BAD_SOCKET) {
        SdlNetLog(0, "cannot listen on port %s", port);
        return NULL;
    }
    NetSetNonBlocking(sock);
    listener = (NetListener *)calloc(1, sizeof(NetListener));
    if (listener == NULL) {
        NetCloseSocket(sock);
        return NULL;
    }
    listener->sock = sock;
    listener->seats = seats != NULL && atoi(seats) >= 2 ? atoi(seats) : 2;
    SdlNetLog(1, "listening on port %s", port);
    return listener;
}

NetStream *SdlNetAccept(NetListener *listener)
{
    NetStream *stream;

    if (listener == NULL)
        return NULL;
#ifdef SDL_NET_LOBBY
    if (listener->lobby) {
        uint16_t player;
        uint32_t gen;

        if (wclobby_accept(listener->room, 0, &player, &gen) != 1)
            return NULL;
        stream = NetNewStream();
        if (stream == NULL)
            return NULL;
        stream->lobby = 1;
        stream->room = listener->room;
        stream->player = player;
        stream->gen = gen;
        stream->seat = player;
        return stream;
    }
#endif
    {
        NetSocket sock = accept(listener->sock, NULL, NULL);

        if (sock == NET_BAD_SOCKET)
            return NULL;
        NetSetNonBlocking(sock);
        NetSetNoDelay(sock);
        NetSetNoSigPipe(sock);
        stream = NetNewStream();
        if (stream == NULL) {
            NetCloseSocket(sock);
            return NULL;
        }
        stream->sock = sock;
        return stream;
    }
}

int SdlNetListenerSeats(NetListener *listener)
{
    if (listener == NULL)
        return 2;
#ifdef SDL_NET_LOBBY
    if (listener->lobby)
        return wclobby_max_players(listener->room);
#endif
    return listener->seats;
}

void SdlNetCloseListener(NetListener *listener)
{
    if (listener == NULL)
        return;
#ifdef SDL_NET_LOBBY
    if (listener->lobby) {
        free(listener);
        return;
    }
#endif
    if (listener->sock != NET_BAD_SOCKET)
        NetCloseSocket(listener->sock);
    free(listener);
}

static const char szNetGivenUp[] = "given up";
static const char *pszNetConnectProblem = "";

/* Why a connect failed. */
static const char *NetConnectProblem(int err)
{
    static char text[24];

#ifdef _WIN32
    if (err == WSAECONNREFUSED)
        return "refused";
    if (err == WSAENETUNREACH || err == WSAEHOSTUNREACH)
        return "unreachable";
#else
    if (err == ECONNREFUSED)
        return "refused";
    if (err == ENETUNREACH || err == EHOSTUNREACH)
        return "unreachable";
#endif
    SDL_snprintf(text, sizeof(text), "error %d", err);
    return text;
}

/* A connect under way, until it is made, fails, runs out of time or idle
 * gives up: NULL when it is made, else what stopped it. */
static const char *NetConnectWait(NetSocket sock, double deadline, int (*idle)(void))
{
    for (;;) {
        fd_set writable;
        fd_set failed;
        struct timeval wait;
        int ready;

        FD_ZERO(&writable);
        FD_SET(sock, &writable);
        FD_ZERO(&failed);
        FD_SET(sock, &failed);
        wait.tv_sec = 0;
        wait.tv_usec = 50000;
        ready = select((int)sock + 1, NULL, &writable, &failed, &wait);
        if (ready > 0) {
            int err = 0;
            socklen_t size = sizeof(err);

            if (getsockopt(sock, SOL_SOCKET, SO_ERROR, (char *)&err, &size) != 0)
                err = NetSocketError();
            return err == 0 ? NULL : NetConnectProblem(err);
        }
#ifndef _WIN32
        if (ready < 0 && errno != EINTR)
            return NetConnectProblem(errno);
#else
        if (ready < 0)
            return NetConnectProblem(NetSocketError());
#endif
        if (SdlNetNowMs() >= deadline)
            return "no answer";
        if (idle != NULL && idle())
            return szNetGivenUp;
    }
}

/* The host's game, each of its addresses tried for timeoutMs at most. A
 * blocking connect to a host whose firewall drops it held the game, its
 * window unanswered, for 21 s on Windows and two minutes on Linux; idle is
 * called between looks, and a nonzero return gives up. */
NetStream *SdlNetConnectTcp(const char *host, const char *port, int timeoutMs, int (*idle)(void))
{
    struct addrinfo hints;
    struct addrinfo *found;
    struct addrinfo *ai;
    NetSocket sock = NET_BAD_SOCKET;
    NetStream *stream;
    const char *problem = "no address";

    NetStartSockets();
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &found) != 0) {
        SdlNetLog(0, "cannot resolve %s", host);
        return NULL;
    }
    for (ai = found; ai != NULL; ai = ai->ai_next) {
        sock = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (sock == NET_BAD_SOCKET)
            continue;
        NetSetNonBlocking(sock);
        if (connect(sock, ai->ai_addr, (int)ai->ai_addrlen) == 0)
            break;
        problem = NET_WOULD_BLOCK(NetSocketError())
            ? NetConnectWait(sock, SdlNetNowMs() + timeoutMs, idle)
            : NetConnectProblem(NetSocketError());
        if (problem == NULL)
            break;
        NetCloseSocket(sock);
        sock = NET_BAD_SOCKET;
        if (problem == szNetGivenUp)
            break;
    }
    freeaddrinfo(found);
    pszNetConnectProblem = sock == NET_BAD_SOCKET ? problem : "";
    if (sock == NET_BAD_SOCKET) {
        SdlNetLog(1, "%s port %s: %s", host, port, problem);
        return NULL;
    }
    NetSetNoDelay(sock);
    NetSetNoSigPipe(sock);
    stream = NetNewStream();
    if (stream == NULL) {
        NetCloseSocket(sock);
        return NULL;
    }
    stream->sock = sock;
    stream->authSeen = 1;
    return stream;
}

/* Why the last SdlNetConnectTcp reached no game: "refused", "no answer"... */
const char *SdlNetConnectProblem(void)
{
    return pszNetConnectProblem;
}

/* The room with that code, joined by the lobby (lobby.c), which keeps it
 * for the program's run: the first in it hosts. The handle is a listener
 * for the host and the way to the host for the others. */
NetListener *SdlNetJoinRoom(const char *room, int *isHost)
{
#ifdef SDL_NET_LOBBY
    NetListener *listener;
    const char *callsign = getenv("WCCALLSIGN");

    if (!SdlNetLobbyJoined() && !SdlNetLobbyJoin(room, callsign))
        return NULL;
    listener = (NetListener *)calloc(1, sizeof(NetListener));
    if (listener == NULL)
        return NULL;
    listener->lobby = 1;
    listener->sock = NET_BAD_SOCKET;
    listener->room = (wclobby_t *)SdlNetLobbyRoom();
    *isHost = SdlNetLobbyIsHost();
    SdlNetLog(1, "in room %s as player %u of %u", room, wclobby_self_id(listener->room),
              wclobby_max_players(listener->room));
    return listener;
#else
    (void)isHost;
    SdlNetLog(0, "room %s: this build has no lobbylink rooms", room);
    return NULL;
#endif
}

/* A guest's link to the room's host (player 0). */
NetStream *SdlNetOpenRoomHost(NetListener *room, int timeoutMs)
{
#ifdef SDL_NET_LOBBY
    NetStream *stream;
    uint32_t gen;

    if (room == NULL || !room->lobby)
        return NULL;
    if (wclobby_peer_state(room->room, 0, &gen) == WCLOBBY_PEER_ABSENT) {
        SdlNetLog(1, "nobody holds the host's seat");
        return NULL;
    }
    /* The password is settled in the room first (net/lobby.c): a guest the
     * host turns away opens no link, and one whose host has none flies
     * without its own. */
    if (!SdlNetLobbyWaitForHost(timeoutMs))
        return NULL;
    if (wclobby_open(room->room, 0, timeoutMs, &gen) != 1)
        return NULL;
    stream = NetNewStream();
    if (stream == NULL)
        return NULL;
    /* The guest's end: the host decides (NetTakeAuth). A host whose game
     * has no password, as its hello said, is not sent ours: one of an older
     * build would refuse a password it has not (net/lobby.c). */
    stream->authSeen = 1;
    if (stream->password[0] != '\0' && SdlNetLobbyHostPassword() == 0) {
        SdlNetLog(1, "the host's game has no password: flying without ours");
        stream->password[0] = '\0';
    }
    stream->lobby = 1;
    stream->room = room->room;
    stream->player = 0;
    stream->gen = gen;
    stream->seat = wclobby_self_id(room->room);
    return stream;
#else
    (void)room;
    (void)timeoutMs;
    return NULL;
#endif
}
