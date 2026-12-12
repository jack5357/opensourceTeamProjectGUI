#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>

#define CHAT_PORT 8080
#define MAX_CLIENTS 20
#define MAX_ROOMS 50
#define BUFFER_SIZE 1024
#define NICK_SIZE 30
#define ROOM_SIZE 50

typedef struct {
    int fd;
    int active;
    char nickname[NICK_SIZE];
    char room[ROOM_SIZE];
} Client;

static Client clients[MAX_CLIENTS];
static char rooms[MAX_ROOMS][ROOM_SIZE];
static int room_count = 0;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;

static int send_all(int fd, const char *data, size_t length) {
    size_t sent = 0;
    while (sent < length) {
        ssize_t n = send(fd, data + sent, length - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static int send_line(int fd, const char *message) {
    char line[BUFFER_SIZE + 2];
    int n = snprintf(line, sizeof(line), "%s\n", message);
    if (n < 0 || (size_t)n >= sizeof(line)) return -1;
    return send_all(fd, line, (size_t)n);
}

/* TCP 스트림에서 개행 문자까지 한 줄을 읽습니다. */
static int read_line(int fd, char *buffer, size_t size) {
    size_t used = 0;
    while (used + 1 < size) {
        char ch;
        ssize_t n = recv(fd, &ch, 1, 0);
        if (n == 0) return 0;
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (ch == '\n') break;
        if (ch != '\r') buffer[used++] = ch;
    }
    buffer[used] = '\0';
    return 1;
}

static int find_client_slot(void) {
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (!clients[i].active) return i;
    return -1;
}

static int nickname_exists(const char *nickname) {
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i].active &&
            strcmp(clients[i].nickname, nickname) == 0) return 1;
    return 0;
}

static int room_exists(const char *room) {
    for (int i = 0; i < room_count; i++)
        if (strcmp(rooms[i], room) == 0) return 1;
    return 0;
}

static void broadcast_room_locked(const char *room, const char *message) {
    char line[BUFFER_SIZE + 2];
    int n = snprintf(line, sizeof(line), "%s\n", message);
    if (n < 0 || (size_t)n >= sizeof(line)) return;

    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (clients[i].active && strcmp(clients[i].room, room) == 0) {
            if (send_all(clients[i].fd, line, (size_t)n) < 0) {
                /* 해당 클라이언트 스레드가 연결 종료를 정리합니다. */
            }
        }
    }
}

static void remove_client(int slot) {
    char room[ROOM_SIZE] = "";
    char nickname[NICK_SIZE] = "";

    pthread_mutex_lock(&mutex);
    if (clients[slot].active) {
        snprintf(room, sizeof(room), "%s", clients[slot].room);
        snprintf(nickname, sizeof(nickname), "%s", clients[slot].nickname);
        clients[slot].active = 0;
        clients[slot].fd = -1;
        clients[slot].room[0] = '\0';

        if (room[0]) {
            char message[128];
            snprintf(message, sizeof(message), "[SERVER] %s 님이 퇴장했습니다.", nickname);
            broadcast_room_locked(room, message);
        }
    }
    pthread_mutex_unlock(&mutex);
}

static void *handle_client(void *arg) {
    int fd = *(int *)arg;
    free(arg);

    char line[BUFFER_SIZE];
