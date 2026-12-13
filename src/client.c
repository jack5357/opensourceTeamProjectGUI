#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <errno.h>

#define SERVER_IP "127.0.0.1"
#define CHAT_PORT 8080
#define BUFFER_SIZE 1024
#define NICKNAME_SIZE 30
#define ROOM_NAME_SIZE 50
#define FILE_TRANSFER_PORT 8081

GtkTextView *chat_output;
GtkEntry *message_entry;
GtkWidget *main_window;

char my_nickname[NICKNAME_SIZE] = "";
char my_external_ip[16] = "";
int chat_sock_fd = -1;

typedef struct {
    int listen_sock;
    char filepath[BUFFER_SIZE];
} FileSendArgs;

typedef struct {
    char sender_ip[16];
    int port;
    char filename[BUFFER_SIZE];
    long filesize;
    char sender_nickname[NICKNAME_SIZE];
} FileRecvArgs;

/* 함수 선언 */
static gboolean add_message_to_textview(gpointer data);
static void show_status(const char *message);
static int send_all(int sock_fd, const void *data, size_t length);
static int send_line(int sock_fd, const char *message);
static int write_all(int file_fd, const void *data, size_t length);
static int get_external_ip(char *ip_buffer, size_t buffer_size);
static int create_file_listener(int port);
static int connect_to_file_sender(const char *sender_ip, int port);
void on_send_button_clicked(GtkWidget *widget, gpointer data);
void on_file_button_clicked(GtkWidget *widget, gpointer data);
void connect_and_start_chat(const char *nickname, GtkWidget *parent_window);
void *receive_thread(void *arg);
void *file_receive_client_thread(void *arg);
void *file_send_server_thread(void *arg);

/* 채팅 화면에 메시지 출력 */
static gboolean add_message_to_textview(gpointer data) {
    const char *message = (const char *)data;
    GtkTextBuffer *text_buffer;
    GtkTextIter end_iter;
    text_buffer = gtk_text_view_get_buffer(chat_output);
    gtk_text_buffer_get_end_iter(text_buffer, &end_iter);
    gtk_text_buffer_insert(text_buffer, &end_iter, message, -1);
    gtk_text_buffer_insert(text_buffer, &end_iter, "\n", -1);
    GtkWidget *scroll_area = gtk_widget_get_parent(GTK_WIDGET(chat_output));
    GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment(
        GTK_SCROLLED_WINDOW(scroll_area));
    gtk_adjustment_set_value(adjustment,
                             gtk_adjustment_get_upper(adjustment));
    g_free(data);
    return G_SOURCE_REMOVE;
}

/* GUI 및 터미널 로그 메시지 전달 */
static void show_status(const char *message) {
    fprintf(stderr, "[CLIENT %s] %s\n",
            my_nickname[0] ? my_nickname : "?", message);
    g_idle_add(add_message_to_textview, g_strdup(message));
}

/* 모든 데이터를 전송할 때까지 반복 */
static int send_all(int sock_fd, const void *data, size_t length) {
    const char *bytes = (const char *)data;
    size_t sent_total = 0;
    while (sent_total < length) {
        ssize_t sent = send(sock_fd, bytes + sent_total,
                            length - sent_total, MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (sent == 0)
            return -1;
        sent_total += (size_t)sent;
    }
    return 0;
}

/* 줄바꿈(\n) 단위로 명령어/메시지 전송 */
static int send_line(int sock_fd, const char *message) {
    char line_buf[BUFFER_SIZE + NICKNAME_SIZE + 32];
    int n = snprintf(line_buf, sizeof(line_buf), "%s\n", message);
    if (n < 0)
        return -1;
    size_t len = (size_t)n;
    if (len >= sizeof(line_buf))
        len = sizeof(line_buf) - 1;
    return send_all(sock_fd, line_buf, len);
}

/* 파일 데이터 전체 기록 */
static int write_all(int file_fd, const void *data, size_t length) {
    const char *bytes = (const char *)data;
    size_t written_total = 0;
    while (written_total < length) {
        ssize_t written = write(file_fd, bytes + written_total,
                                length - written_total);
        if (written < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (written == 0)
            return -1;
        written_total += (size_t)written;
    }
    return 0;
}

/* 외부 IP 주소 확인 */
static int get_external_ip(char *ip_buffer, size_t buffer_size) {
    const char *command = "curl -s --max-time 3 icanhazip.com > external_ip.txt";
    int status = system(command);
    if (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        fprintf(stderr,
                "[ERROR] Failed to execute curl command to get external IP. (Status: %d)\n",
                status);
        remove("external_ip.txt");
        return -1;
    }
    FILE *fp = fopen("external_ip.txt", "r");
    if (fp == NULL) {
        fprintf(stderr, "[ERROR] Failed to open external_ip.txt.\n");
        remove("external_ip.txt");
        return -1;
    }
    if (fgets(ip_buffer, (int)buffer_size, fp) == NULL) {
        fclose(fp);
        fprintf(stderr, "[ERROR] Failed to read IP from file.\n");
        remove("external_ip.txt");
        return -1;
    }
    fclose(fp);
    ip_buffer[strcspn(ip_buffer, "\r\n")] = '\0';
    remove("external_ip.txt");
    return 0;
}

/* 파일 전송용 포트를 미리 열어 연결 대기 */
static int create_file_listener(int port) {
    int listen_sock;
    int option = 1;
    struct sockaddr_in server_addr;
    listen_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_sock < 0)
        return -1;
    setsockopt(listen_sock, SOL_SOCKET, SO_REUSEADDR,
               &option, sizeof(option));
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    server_addr.sin_addr.s_addr = INADDR_ANY;
    if (bind(listen_sock, (struct sockaddr *)&server_addr,
             sizeof(server_addr)) < 0 || listen(listen_sock, 1) < 0) {
        int saved_errno = errno;
        close(listen_sock);
        errno = saved_errno;
        return -1;
    }
    return listen_sock;
}

/* 송신자 파일 서버 연결 (외부 IP 시도 후 로컬 테스트 환경이면 127.0.0.1 대체 시도) */
static int connect_to_file_sender(const char *sender_ip, int port) {
    const char *candidates[2];
    int candidate_count = 0;

    if (sender_ip != NULL && sender_ip[0] != '\0') {
        candidates[candidate_count++] = sender_ip;
    }
    if (strcmp(SERVER_IP, "127.0.0.1") == 0 &&
        (sender_ip == NULL || strcmp(sender_ip, "127.0.0.1") != 0)) {
        candidates[candidate_count++] = "127.0.0.1";
    }

    int last_errno = EHOSTUNREACH;
    for (int i = 0; i < candidate_count; i++) {
        int sock = socket(AF_INET, SOCK_STREAM, 0);
        if (sock < 0) {
            last_errno = errno;
            continue;
        }
        struct sockaddr_in sender_addr;
        memset(&sender_addr, 0, sizeof(sender_addr));
        sender_addr.sin_family = AF_INET;
        sender_addr.sin_port = htons(port);
        if (inet_pton(AF_INET, candidates[i], &sender_addr.sin_addr) <= 0) {
            last_errno = EINVAL;
            close(sock);
            continue;
        }
        if (connect(sock, (struct sockaddr *)&sender_addr, sizeof(sender_addr)) == 0) {
            return sock;
        }
        last_errno = errno;
        close(sock);
    }

    errno = last_errno;
    return -1;
}

/* 파일 송신 스레드 */
void *file_send_server_thread(void *arg) {
    FileSendArgs *args = (FileSendArgs *)arg;
    int listen_sock = -1;
    int data_sock = -1;
    int file_fd = -1;
    int transfer_ok = 1;
    struct sockaddr_in client_addr;
    socklen_t client_len = sizeof(client_addr);
    char file_buffer[BUFFER_SIZE];
    ssize_t read_bytes;
    if (args == NULL)
        return NULL;
    listen_sock = args->listen_sock;
    file_fd = open(args->filepath, O_RDONLY);
    if (file_fd < 0) {
        show_status("[SERVER] Failed to open file for sending.");
        goto cleanup;
    }
    show_status("[SERVER] Waiting for receiver to connect...");
    data_sock = accept(listen_sock,
                       (struct sockaddr *)&client_addr,
                       &client_len);
    if (data_sock < 0) {
        show_status("[SERVER] File transfer accept failed.");
        goto cleanup;
    }
    show_status("[SERVER] Receiver connected. Starting file transfer...");
    while ((read_bytes = read(file_fd, file_buffer,
                              sizeof(file_buffer))) > 0) {
        if (send_all(data_sock, file_buffer,
                     (size_t)read_bytes) < 0) {
            show_status("[SERVER] File transfer error during send.");
            transfer_ok = 0;
            break;
        }
    }
    if (read_bytes < 0) {
        show_status("[SERVER] File transfer error during send.");
        transfer_ok = 0;
    }
    if (transfer_ok)
        show_status("[SERVER] File sent successfully.");
cleanup:
    if (data_sock >= 0)
        close(data_sock);
    if (listen_sock >= 0)
        close(listen_sock);
    if (file_fd >= 0)
        close(file_fd);
    free(args);
    return NULL;
}

/* 파일 수신 스레드 */
void *file_receive_client_thread(void *arg) {
    FileRecvArgs *args = (FileRecvArgs *)arg;
    int data_sock = -1;
    int file_fd = -1;
    char file_buffer[BUFFER_SIZE];
    char recv_filename[BUFFER_SIZE + 5];
    long received_size = 0;
    int receive_ok = 1;
    ssize_t recv_bytes;
    if (args == NULL)
        return NULL;
    snprintf(recv_filename, sizeof(recv_filename),
             "recv_%s", args->filename);
    file_fd = open(recv_filename, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (file_fd < 0) {
        show_status("[SERVER] Failed to create file for receiving.");
        goto cleanup;
    }
    data_sock = connect_to_file_sender(args->sender_ip, args->port);
    if (data_sock < 0) {
        char error_message[160];
        snprintf(error_message, sizeof(error_message),
                 "[SERVER] Failed to connect to file sender: %s",
                 strerror(errno));
        show_status(error_message);
        goto cleanup;
    }
    show_status("[SERVER] Connected to sender. Receiving file...");
    while (received_size < args->filesize) {
        size_t request_size = sizeof(file_buffer);
        long remaining = args->filesize - received_size;
        if (remaining < (long)request_size)
            request_size = (size_t)remaining;
        recv_bytes = recv(data_sock, file_buffer, request_size, 0);
        if (recv_bytes < 0) {
            if (errno == EINTR)
                continue;
            receive_ok = 0;
            break;
        }
        if (recv_bytes == 0) {
            receive_ok = 0;
            break;
        }
        if (write_all(file_fd, file_buffer,
                      (size_t)recv_bytes) < 0) {
            receive_ok = 0;
            break;
        }
        received_size += recv_bytes;
    }
    if (received_size == args->filesize && receive_ok) {
        char success_message[BUFFER_SIZE + 80];
        snprintf(success_message, sizeof(success_message),
                 "[SERVER] File received successfully as %s.",
                 recv_filename);
        show_status(success_message);
    } else {
        show_status("[SERVER] File receive completed but size mismatch or error.");
    }
cleanup:
    if (data_sock >= 0)
        close(data_sock);
    if (file_fd >= 0)
        close(file_fd);
    free(args);
    return NULL;
}

/* 파일 선택 및 수신 대상 지정 */
void on_file_button_clicked(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    GtkWidget *file_dialog;
    gint result;
    file_dialog = gtk_file_chooser_dialog_new(
        "Select File to Send",
        GTK_WINDOW(main_window),
        GTK_FILE_CHOOSER_ACTION_OPEN,
        "Cancel", GTK_RESPONSE_CANCEL,
        "Select", GTK_RESPONSE_ACCEPT,
        NULL);
    result = gtk_dialog_run(GTK_DIALOG(file_dialog));
    if (result == GTK_RESPONSE_ACCEPT) {
        char *filepath = gtk_file_chooser_get_filename(
            GTK_FILE_CHOOSER(file_dialog));
        if (filepath == NULL) {
            show_status("[SERVER] Failed to get selected file path.");
            gtk_widget_destroy(file_dialog);
            return;
        }
        GtkWidget *target_dialog = gtk_dialog_new_with_buttons(
            "Enter Target Nickname",
            GTK_WINDOW(main_window),
            GTK_DIALOG_MODAL,
            "Cancel", GTK_RESPONSE_CANCEL,
            "Send", GTK_RESPONSE_ACCEPT,
            NULL);
        GtkWidget *content_area = gtk_dialog_get_content_area(
            GTK_DIALOG(target_dialog));
        GtkWidget *target_label = gtk_label_new("Target Nickname:");
        GtkWidget *target_entry = gtk_entry_new();
        gtk_entry_set_max_length(GTK_ENTRY(target_entry), NICKNAME_SIZE - 1);
        gtk_container_add(GTK_CONTAINER(content_area), target_label);
        gtk_container_add(GTK_CONTAINER(content_area), target_entry);
        gtk_widget_show_all(target_dialog);
        gint target_result = gtk_dialog_run(GTK_DIALOG(target_dialog));
        if (target_result == GTK_RESPONSE_ACCEPT) {
            const gchar *target_nickname = gtk_entry_get_text(
                GTK_ENTRY(target_entry));
            if (target_nickname[0] == '\0') {
                show_status("[SERVER] Target nickname cannot be empty.");
            } else {
                struct stat file_info;
                if (stat(filepath, &file_info) == 0) {
                    char *filename = strrchr(filepath, '/');
                    char request_message[BUFFER_SIZE];
                    const char *sender_ip = (my_external_ip[0] != '\0')
                                                ? my_external_ip
                                                : "127.0.0.1";
                    int transfer_port = FILE_TRANSFER_PORT;
                    if (filename != NULL)
                        filename++;
                    else
                        filename = filepath;

                    snprintf(request_message, sizeof(request_message),
                             "FILE_REQ:%s:%s:%ld:%s:%d",
                             target_nickname,
                             filename,
                             (long)file_info.st_size,
                             sender_ip,
                             transfer_port);

                    FileSendArgs *thread_args = malloc(sizeof(*thread_args));
                    if (thread_args == NULL) {
                        show_status("[SERVER] Memory allocation failed.");
                    } else {
                        thread_args->listen_sock =
                            create_file_listener(transfer_port);
                        snprintf(thread_args->filepath,
                                 sizeof(thread_args->filepath),
                                 "%s", filepath);
                        if (thread_args->listen_sock < 0) {
                            char error_message[160];
                            snprintf(error_message, sizeof(error_message),
                                     "[SERVER] Failed to bind/listen for file transfer: %s",
                                     strerror(errno));
                            show_status(error_message);
                            free(thread_args);
                        } else if (chat_sock_fd == -1 ||
                                   send_line(chat_sock_fd, request_message) < 0) {
                            show_status("[SERVER] Connection lost.");
                            close(thread_args->listen_sock);
                            free(thread_args);
                        } else {
                            pthread_t transfer_thread;
                            int thread_result = pthread_create(
                                &transfer_thread,
                                NULL,
                                file_send_server_thread,
                                thread_args);
                            if (thread_result != 0) {
                                show_status("[SERVER] Failed to start file send thread.");
                                close(thread_args->listen_sock);
                                free(thread_args);
                            } else {
                                pthread_detach(transfer_thread);
                                char status_message[BUFFER_SIZE];
                                snprintf(status_message, sizeof(status_message),
                                         "[SERVER] Request sent to send '%s' (%ld bytes) to %s. Sender IP: %s",
                                         filename,
                                         (long)file_info.st_size,
                                         target_nickname,
                                         sender_ip);
                                show_status(status_message);
                            }
                        }
                    }
                } else {
                    show_status("[SERVER] Failed to get file information.");
                }
            }
        }
        gtk_widget_destroy(target_dialog);
        g_free(filepath);
    }
    gtk_widget_destroy(file_dialog);
}

/* 채팅 메시지 전송 */
void on_send_button_clicked(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    const gchar *text = gtk_entry_get_text(message_entry);
    if (text[0] != '\0' && chat_sock_fd != -1) {
        char message[BUFFER_SIZE + NICKNAME_SIZE + 10];
        snprintf(message, sizeof(message),
                 "MSG:%s: %s", my_nickname, text);
        if (send_line(chat_sock_fd, message) < 0) {
            show_status("[SERVER] Failed to send message.");
        } else {
            gtk_entry_set_text(message_entry, "");
        }
    }
}

/* 서버 메시지 수신 및 파일 전송 알림 처리 (줄바꿈 단위 분리 처리) */
void *receive_thread(void *arg) {
    (void)arg;
    char buffer[BUFFER_SIZE];
    char line_stash[BUFFER_SIZE * 2];
    size_t stash_len = 0;
    int bytes_read;
    while (chat_sock_fd != -1 &&
           (bytes_read = recv(chat_sock_fd, buffer,
                              sizeof(buffer) - 1, 0)) > 0) {
        if (stash_len + (size_t)bytes_read >= sizeof(line_stash)) {
            stash_len = 0;
        }
        memcpy(line_stash + stash_len, buffer, (size_t)bytes_read);
        stash_len += (size_t)bytes_read;
        line_stash[stash_len] = '\0';

        char *line_start = line_stash;
        char *newline_pos = NULL;
        while ((newline_pos = strchr(line_start, '\n')) != NULL) {
            *newline_pos = '\0';
            if (strncmp(line_start, "FILE_ALERT:", 11) == 0) {
                char *save_ptr = NULL;
                char *alert_data = line_start + 11;
                char *sender_nickname =
                    strtok_r(alert_data, ":", &save_ptr);
                char *filename =
                    strtok_r(NULL, ":", &save_ptr);
                char *filesize_text =
                    strtok_r(NULL, ":", &save_ptr);
                char *sender_ip =
                    strtok_r(NULL, ":", &save_ptr);
                char *port_text =
                    strtok_r(NULL, ":", &save_ptr);
                if (sender_nickname && filename && filesize_text &&
                    sender_ip && port_text) {
                    FileRecvArgs *thread_args =
                        malloc(sizeof(*thread_args));
                    if (thread_args == NULL) {
                        show_status("[SERVER] Memory allocation failed for file receive.");
                    } else {
                        snprintf(thread_args->sender_nickname,
                                 sizeof(thread_args->sender_nickname),
                                 "%s", sender_nickname);
                        snprintf(thread_args->filename,
                                 sizeof(thread_args->filename),
                                 "%s", filename);
                        snprintf(thread_args->sender_ip,
                                 sizeof(thread_args->sender_ip),
                                 "%s", sender_ip);
                        thread_args->filesize = atol(filesize_text);
                        thread_args->port = atoi(port_text);
                        if (thread_args->filesize < 0 ||
                            thread_args->port <= 0 ||
                            thread_args->port > 65535) {
                            show_status("[SERVER] Invalid file alert format received.");
                            free(thread_args);
                        } else {
                            pthread_t receive_tid;
                            int thread_result = pthread_create(
                                &receive_tid,
                                NULL,
                                file_receive_client_thread,
                                thread_args);
                            if (thread_result != 0) {
                                show_status("[SERVER] Failed to start file receive thread.");
                                free(thread_args);
                            } else {
                                pthread_detach(receive_tid);
                                char alert_message[BUFFER_SIZE];
                                snprintf(alert_message, sizeof(alert_message),
                                         "[SERVER] Receiving file '%s' from %s...",
                                         filename, sender_nickname);
                                show_status(alert_message);
                            }
                        }
                    }
                } else {
                    show_status("[SERVER] Invalid file alert format received.");
                }
            } else if (line_start[0] != '\0') {
                show_status(line_start);
            }
            line_start = newline_pos + 1;
        }
        size_t leftover = strlen(line_start);
        if (leftover > 0)
            memmove(line_stash, line_start, leftover + 1);
        stash_len = leftover;
    }
    if (chat_sock_fd != -1) {
        show_status("[SERVER] Connection lost.");
        close(chat_sock_fd);
        chat_sock_fd = -1;
    }
    return NULL;
}

/* 서버 연결 및 채팅방 설정 */
void connect_and_start_chat(const char *nickname,
                            GtkWidget *parent_window) {
    struct sockaddr_in server_addr;
    chat_sock_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (chat_sock_fd < 0) {
        fprintf(stderr, "Socket creation error\n");
        return;
    }
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(CHAT_PORT);
    if (inet_pton(AF_INET, SERVER_IP,
                  &server_addr.sin_addr) <= 0) {
        fprintf(stderr, "Invalid address/ Address not supported\n");
        close(chat_sock_fd);
        chat_sock_fd = -1;
        return;
    }
    if (connect(chat_sock_fd, (struct sockaddr *)&server_addr,
                sizeof(server_addr)) < 0) {
        perror("Connection Failed");
        close(chat_sock_fd);
        chat_sock_fd = -1;
        return;
    }
    /* 닉네임 서버 등록 */
    if (send_line(chat_sock_fd, nickname) < 0) {
        close(chat_sock_fd);
        chat_sock_fd = -1;
        return;
    }
    /* 외부 IP 확인 */
    if (get_external_ip(my_external_ip,
                        sizeof(my_external_ip)) != 0) {
        show_status("[SERVER] WARNING: Failed to get external IP. Falling back to 127.0.0.1.");
        snprintf(my_external_ip, sizeof(my_external_ip), "127.0.0.1");
    } else {
        char status_message[80];
        snprintf(status_message, sizeof(status_message),
                 "[SERVER] External IP registered: %s",
                 my_external_ip);
        show_status(status_message);
    }
    /* 수신 스레드 생성 */
    pthread_t receive_tid;
    int thread_result = pthread_create(
        &receive_tid, NULL, receive_thread, NULL);
    if (thread_result != 0) {
        fprintf(stderr, "Receive thread creation failed\n");
        close(chat_sock_fd);
        chat_sock_fd = -1;
        return;
    }
    pthread_detach(receive_tid);
    /* 채팅방 선택 대화상자 */
    GtkWidget *room_dialog = gtk_dialog_new_with_buttons(
        "Room Selection",
        GTK_WINDOW(parent_window),
        GTK_DIALOG_MODAL,
        "Create", 1,
        "Join", 2,
        NULL);
    GtkWidget *content_area = gtk_dialog_get_content_area(
        GTK_DIALOG(room_dialog));
    GtkWidget *room_label = gtk_label_new("Enter Room Name:");
    GtkWidget *room_entry = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(room_entry),
                             ROOM_NAME_SIZE - 1);
    gtk_container_add(GTK_CONTAINER(content_area), room_label);
    gtk_container_add(GTK_CONTAINER(content_area), room_entry);
    gtk_widget_show_all(room_dialog);
    gint response = gtk_dialog_run(GTK_DIALOG(room_dialog));
    const char *room_name = gtk_entry_get_text(
        GTK_ENTRY(room_entry));
    if (room_name[0] != '\0' && chat_sock_fd != -1) {
        char command[ROOM_NAME_SIZE + 15];
        if (response == 1) {
            snprintf(command, sizeof(command),
                     "CREATE_ROOM:%s", room_name);
            send_line(chat_sock_fd, command);
        } else if (response == 2) {
            snprintf(command, sizeof(command),
                     "JOIN_ROOM:%s", room_name);
            send_line(chat_sock_fd, command);
        }
    } else if (response == GTK_RESPONSE_DELETE_EVENT ||
               response == GTK_RESPONSE_NONE) {
        show_status("[SERVER] Room selection skipped or cancelled. Disconnecting...");
        if (chat_sock_fd != -1) {
            close(chat_sock_fd);
            chat_sock_fd = -1;
        }
    }
    gtk_widget_destroy(room_dialog);
}

/* GTK 메인 화면 및 닉네임 입력 */
static void activate(GtkApplication *app, gpointer user_data) {
    (void)user_data;
    main_window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(main_window), "C/GTK Messenger");
    gtk_window_set_default_size(GTK_WINDOW(main_window), 600, 400);
    GtkWidget *vertical_box =
        gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
    gtk_container_add(GTK_CONTAINER(main_window), vertical_box);
    GtkWidget *scrolled_window =
        gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_vexpand(scrolled_window, TRUE);
    gtk_box_pack_start(GTK_BOX(vertical_box), scrolled_window,
                       TRUE, TRUE, 0);
    chat_output = GTK_TEXT_VIEW(gtk_text_view_new());
    gtk_text_view_set_editable(chat_output, FALSE);
    gtk_text_view_set_cursor_visible(chat_output, FALSE);
    gtk_container_add(GTK_CONTAINER(scrolled_window),
                      GTK_WIDGET(chat_output));
    GtkWidget *horizontal_box =
        gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_box_pack_start(GTK_BOX(vertical_box), horizontal_box,
                       FALSE, TRUE, 0);
    message_entry = GTK_ENTRY(gtk_entry_new());
    gtk_box_pack_start(GTK_BOX(horizontal_box),
                       GTK_WIDGET(message_entry), TRUE, TRUE, 0);
    g_signal_connect(message_entry, "activate",
                     G_CALLBACK(on_send_button_clicked), NULL);
    GtkWidget *send_button = gtk_button_new_with_label("Send");
    gtk_box_pack_start(GTK_BOX(horizontal_box), send_button,
                       FALSE, FALSE, 0);
    g_signal_connect(send_button, "clicked",
                     G_CALLBACK(on_send_button_clicked), NULL);
    GtkWidget *file_button = gtk_button_new_with_label("File");
    gtk_box_pack_start(GTK_BOX(horizontal_box), file_button,
                       FALSE, FALSE, 0);
    g_signal_connect(file_button, "clicked",
                     G_CALLBACK(on_file_button_clicked), NULL);
    /* 최초 실행 시 닉네임 입력 창 표시 */
    GtkWidget *nickname_dialog = gtk_dialog_new_with_buttons(
        "Enter Your Nickname",
        GTK_WINDOW(main_window),
        GTK_DIALOG_MODAL,
        "Cancel", GTK_RESPONSE_CANCEL,
        "Connect", GTK_RESPONSE_ACCEPT,
        NULL);
    GtkWidget *content_area = gtk_dialog_get_content_area(
        GTK_DIALOG(nickname_dialog));
    GtkWidget *nickname_entry = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(nickname_entry),
                             NICKNAME_SIZE - 1);
    gtk_container_add(GTK_CONTAINER(content_area), nickname_entry);
    gtk_widget_show_all(nickname_dialog);
    gint response = gtk_dialog_run(GTK_DIALOG(nickname_dialog));
    if (response == GTK_RESPONSE_ACCEPT) {
        const char *nickname = gtk_entry_get_text(
            GTK_ENTRY(nickname_entry));
        if (nickname[0] != '\0') {
            snprintf(my_nickname, sizeof(my_nickname),
                     "%s", nickname);
            connect_and_start_chat(my_nickname, main_window);
            if (chat_sock_fd != -1) {
                gtk_widget_show_all(main_window);
            }
        }
    }
    gtk_widget_destroy(nickname_dialog);
}

/* 프로그램 시작 및 종료 */
int main(int argc, char *argv[]) {
    GtkApplication *app;
    int status;
    app = gtk_application_new(
        "org.gtk.messenger",
        G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    if (chat_sock_fd != -1)
        close(chat_sock_fd);
    return status;
}
