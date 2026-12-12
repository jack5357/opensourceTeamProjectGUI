#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <errno.h>
#define SERVER_IP ""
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
static int write_all(int file_fd, const void *data, size_t length);
static int get_external_ip(char *ip_buffer, size_t buffer_size);
static int create_file_listener(int port);
void on_send_button_clicked(GtkWidget *widget, gpointer data);
void on_file_button_clicked(GtkWidget *widget, gpointer data);
void connect_and_start_chat(const char *nickname, const char *room_name, gint response);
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
}/* GUI 메시지 전달 */
static void show_status(const char *message) {
    g_idle_add(add_message_to_textview, g_strdup(message));
}/* 모든 데이터를 전송할 때까지 반복 */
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
}/* 파일 데이터 전체 기록 */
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
}/* 외부 IP 주소 확인 */
static int get_external_ip(char *ip_buffer, size_t buffer_size) {
    const char *command = "curl -s icanhazip.com > external_ip.txt";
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
