#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <ctype.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <pthread.h>

#define CHAT_PORT 8080
#define MAX_CLIENTS 10
#define BUFFER_SIZE 1024
#define NICKNAME_SIZE 30
#define ROOM_NAME_SIZE 50

typedef struct {
    int socket_fd;
    char nickname[NICKNAME_SIZE];
    char room_name[ROOM_NAME_SIZE];
} ClientInfo;

ClientInfo clients[MAX_CLIENTS];
int client_count = 0;
pthread_mutex_t clients_mutex = PTHREAD_MUTEX_INITIALIZER;

/* 앞뒤 공백 및 줄바꿈 제거 */
static void trim_whitespace(char *str) {
    if (str == NULL)
        return;
    char *start = str;
    while (*start && isspace((unsigned char)*start))
        start++;
    if (start != str)
        memmove(str, start, strlen(start) + 1);
    size_t len = strlen(str);
    while (len > 0 && isspace((unsigned char)str[len - 1])) {
        str[--len] = '\0';
    }
}

/* 소켓에 줄바꿈 포함 문자열 전체를 전송 (TCP 패킷 경계 보장) */
int send_line(int sock_fd, const char *message) {
    char line_buf[BUFFER_SIZE + 8];
    int n = snprintf(line_buf, sizeof(line_buf), "%s\n", message);
    if (n < 0)
        return -1;
    size_t total = 0;
    size_t length = (size_t)n;
    if (length >= sizeof(line_buf))
        length = sizeof(line_buf) - 1;
    while (total < length) {
        ssize_t sent = send(sock_fd, line_buf + total,
                            length - total, MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (sent == 0)
            return -1;
        total += (size_t)sent;
    }
    return 0;
}

/* 채팅방에 속한 모든 사용자들에게 메시지 전달 */
void send_system_message_to_room(const char *room_name,
                                 const char *message) {
    pthread_mutex_lock(&clients_mutex);
    for (int i = 0; i < client_count; i++) {
        if (strcmp(clients[i].room_name, room_name) == 0) {
            int rc = send_line(clients[i].socket_fd, message);
            printf("[ROOM '%s' -> %s (fd=%d, rc=%d)]: %s\n",
                   room_name, clients[i].nickname,
                   clients[i].socket_fd, rc, message);
        }
    }
    pthread_mutex_unlock(&clients_mutex);
}

/* 닉네임을 기준으로 특정 클라이언트에게 메시지 전달 */
int send_to_client(const char *target_nickname, const char *message) {
    int found = 0;
    pthread_mutex_lock(&clients_mutex);
    for (int i = 0; i < client_count; i++) {
        if (strcmp(clients[i].nickname, target_nickname) == 0) {
            if (send_line(clients[i].socket_fd, message) == 0) {
                found = 1;
            }
            break;
        }
    }
    pthread_mutex_unlock(&clients_mutex);
    return found;
}

/* 접속 종료 클라이언트를 목록에서 삭제 */
void remove_client(int sock_fd) {
    char leaving_room[ROOM_NAME_SIZE] = "";
    char leaving_nickname[NICKNAME_SIZE] = "";
    pthread_mutex_lock(&clients_mutex);
    for (int i = 0; i < client_count; i++) {
        if (clients[i].socket_fd == sock_fd) {
            snprintf(leaving_room, sizeof(leaving_room), "%s",
                     clients[i].room_name);
            snprintf(leaving_nickname, sizeof(leaving_nickname), "%s",
                     clients[i].nickname);
            for (int j = i; j < client_count - 1; j++) {
                clients[j] = clients[j + 1];
            }
            client_count--;
            break;
        }
    }
    pthread_mutex_unlock(&clients_mutex);
    close(sock_fd);
    if (leaving_room[0] != '\0') {
        char leave_msg[160];
        printf("Client disconnected: %s from room %s\n",
               leaving_nickname, leaving_room);
        snprintf(leave_msg, sizeof(leave_msg),
                 "[SERVER] %s has left the chat room.",
                 leaving_nickname);
        send_system_message_to_room(leaving_room, leave_msg);
    }
}

/* 클라이언트가 참여한 채팅방 정보 갱신 */
void set_client_room(const char *nickname, const char *new_room) {
    pthread_mutex_lock(&clients_mutex);
    for (int i = 0; i < client_count; i++) {
        if (strcmp(clients[i].nickname, nickname) == 0) {
            snprintf(clients[i].room_name,
                     sizeof(clients[i].room_name), "%s", new_room);
            break;
        }
    }
    pthread_mutex_unlock(&clients_mutex);
}

/* 단일 명령 라인 처리 */
static void process_command_line(int client_sock,
                                 const char *nickname,
                                 char *current_room,
                                 size_t current_room_size,
                                 char *line) {
    char success_msg[160];
    char fail_msg[160];

    trim_whitespace(line);
    if (line[0] == '\0')
        return;

    char *command = line;
    char *param = strchr(line, ':');
    if (param != NULL)
        *param++ = '\0';

    /* 채팅방 생성 및 참여 */
    if (strcmp(command, "CREATE_ROOM") == 0 ||
        strcmp(command, "JOIN_ROOM") == 0) {
        if (param != NULL)
            trim_whitespace(param);
        if (param != NULL && strlen(param) > 0) {
            if (current_room[0] != '\0') {
                snprintf(success_msg, sizeof(success_msg),
                         "[SERVER] %s has left room '%s'.",
                         nickname, current_room);
                send_system_message_to_room(current_room, success_msg);
            }
            snprintf(current_room, current_room_size, "%s", param);
            set_client_room(nickname, current_room);
            snprintf(success_msg, sizeof(success_msg),
                     "[SERVER] %s has entered room '%s'.",
                     nickname, current_room);
            send_system_message_to_room(current_room, success_msg);
            printf("%s has entered room '%s'\n", nickname, current_room);
        } else {
            send_line(client_sock,
                      "[SERVER] Invalid room command format.");
        }
    }
    /* 일반 채팅 메시지 전달 */
    else if (strcmp(command, "MSG") == 0) {
        if (current_room[0] != '\0' && param != NULL) {
            send_system_message_to_room(current_room, param);
            printf("Received message in room '%s': %s\n",
                   current_room, param);
        } else {
            send_line(client_sock,
                      "[SERVER] You must join a room first.");
        }
    }
    /* 파일 전송 요청 처리 */
    else if (strcmp(command, "FILE_REQ") == 0) {
        char *save_ptr = NULL;
        char *target = NULL;
        char *filename = NULL;
        char *filesize = NULL;
        char *sender_ip = NULL;
        char *sender_port = NULL;
        if (param != NULL) {
            target = strtok_r(param, ":", &save_ptr);
            filename = strtok_r(NULL, ":", &save_ptr);
            filesize = strtok_r(NULL, ":", &save_ptr);
            sender_ip = strtok_r(NULL, ":", &save_ptr);
            sender_port = strtok_r(NULL, ":", &save_ptr);
        }
        if (target && filename && filesize &&
            sender_ip && sender_port) {
            trim_whitespace(target);
            char alert_msg[BUFFER_SIZE];
            snprintf(alert_msg, sizeof(alert_msg),
                     "FILE_ALERT:%s:%s:%s:%s:%s",
                     nickname, filename, filesize,
                     sender_ip, sender_port);
            if (send_to_client(target, alert_msg)) {
                printf("File transfer alert sent from %s to %s\n",
                       nickname, target);
                snprintf(success_msg, sizeof(success_msg),
                         "[SERVER] File request sent to %s.",
                         target);
                send_line(client_sock, success_msg);
            } else {
                snprintf(fail_msg, sizeof(fail_msg),
                         "[SERVER] User %s not found.",
                         target);
                send_line(client_sock, fail_msg);
            }
        } else {
            send_line(client_sock,
                      "[SERVER] File request format error.");
        }
    }
    /* 정의되지 않은 명령어 처리 */
    else {
        send_line(client_sock,
                  "[SERVER] Unknown command or protocol error.");
    }
}

/* 소켓에서 줄바꿈(\n) 기준으로 한 줄씩 정확히 읽기 */
static ssize_t recv_line(int sock_fd, char *out_buf, size_t max_len,
                         char *stash, size_t *stash_len) {
    while (1) {
        for (size_t i = 0; i < *stash_len; i++) {
            if (stash[i] == '\n') {
                size_t line_len = i;
                if (line_len >= max_len)
                    line_len = max_len - 1;
                memcpy(out_buf, stash, line_len);
                out_buf[line_len] = '\0';
                size_t remaining = *stash_len - (i + 1);
                if (remaining > 0)
                    memmove(stash, stash + i + 1, remaining);
                *stash_len = remaining;
                return (ssize_t)line_len;
            }
        }
        if (*stash_len >= max_len - 1) {
            memcpy(out_buf, stash, max_len - 1);
            out_buf[max_len - 1] = '\0';
            *stash_len = 0;
            return (ssize_t)(max_len - 1);
        }
        ssize_t n = recv(sock_fd, stash + *stash_len,
                         (max_len - 1) - *stash_len, 0);
        if (n <= 0)
            return n;
        *stash_len += (size_t)n;
    }
}

/* 클라이언트별 통신 처리 스레드 */
void *handle_client(void *arg) {
    int client_sock = *(int *)arg;
    free(arg);
    char line_buf[BUFFER_SIZE];
    char stash[BUFFER_SIZE * 2];
    size_t stash_len = 0;
    char nickname[NICKNAME_SIZE] = "Unknown";
    char current_room[ROOM_NAME_SIZE] = "";
    ssize_t bytes_read;

    /* 1. 최초 접속 및 닉네임 등록 */
    bytes_read = recv_line(client_sock, line_buf, sizeof(line_buf),
                           stash, &stash_len);
    if (bytes_read <= 0) {
        close(client_sock);
        return NULL;
    }
    trim_whitespace(line_buf);
    snprintf(nickname, sizeof(nickname), "%s", line_buf);

    pthread_mutex_lock(&clients_mutex);
    if (client_count >= MAX_CLIENTS) {
        send_line(client_sock, "[SERVER] Max clients reached.");
        close(client_sock);
        pthread_mutex_unlock(&clients_mutex);
        return NULL;
    }
    clients[client_count].socket_fd = client_sock;
    snprintf(clients[client_count].nickname,
             sizeof(clients[client_count].nickname), "%s", nickname);
    clients[client_count].room_name[0] = '\0';
    client_count++;
    printf("New client connected: %s\n", nickname);
    send_line(client_sock,
              "[SERVER] Connected! Enter or join a room to start chatting.");
    pthread_mutex_unlock(&clients_mutex);

    /* 2. 클라이언트 명령어 처리 */
    while ((bytes_read = recv_line(client_sock, line_buf, sizeof(line_buf),
                                   stash, &stash_len)) > 0) {
        process_command_line(client_sock, nickname,
                             current_room, sizeof(current_room),
                             line_buf);
    }

    /* 3. 연결 종료 및 자원 정리 */
    remove_client(client_sock);
    return NULL;
}

/* 서버 초기화 및 클라이언트 접속 대기 */
int main(void) {
    int server_sock;
    int new_sock;
    struct sockaddr_in server_addr;
    struct sockaddr_in client_addr;
    socklen_t client_len;
    pthread_t tid;

    setvbuf(stdout, NULL, _IOLBF, 0);

    if ((server_sock = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
        perror("socket creation failed");
        exit(EXIT_FAILURE);
    }
    int opt = 1;
    setsockopt(server_sock, SOL_SOCKET, SO_REUSEADDR,
               &opt, sizeof(opt));
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(CHAT_PORT);

    if (bind(server_sock, (struct sockaddr *)&server_addr,
             sizeof(server_addr)) < 0) {
        perror("bind failed");
        close(server_sock);
        exit(EXIT_FAILURE);
    }
    if (listen(server_sock, 10) < 0) {
        perror("listen failed");
        close(server_sock);
        exit(EXIT_FAILURE);
    }

    printf("Chat Server running on port %d...\n", CHAT_PORT);
    while (1) {
        client_len = sizeof(client_addr);
        new_sock = accept(server_sock,
                          (struct sockaddr *)&client_addr,
                          &client_len);
        if (new_sock < 0) {
            perror("accept failed");
            continue;
        }
        int *client_arg = malloc(sizeof(int));
        if (client_arg == NULL) {
            perror("memory allocation failed");
            close(new_sock);
            continue;
        }
        *client_arg = new_sock;
        int thread_error = pthread_create(&tid, NULL,
                                          handle_client, client_arg);
        if (thread_error != 0) {
            fprintf(stderr, "thread creation failed: %s\n",
                    strerror(thread_error));
            free(client_arg);
            close(new_sock);
            continue;
        }
        pthread_detach(tid);
    }

    close(server_sock);
    return 0;
}
