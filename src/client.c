#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#define SERVER_IP "127.0.0.1"
#define CHAT_PORT 8080
#define BUFFER_SIZE 1024
#define NICK_SIZE 30
#define ROOM_SIZE 50

static GtkWidget *main_window;
static GtkWidget *chat_view;
static GtkWidget *message_entry;
static int chat_fd = -1;
static pthread_t receive_tid;
static pthread_mutex_t send_mutex = PTHREAD_MUTEX_INITIALIZER;
static char my_nickname[NICK_SIZE];

static gboolean append_message(gpointer data) {
    char *message = data;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(chat_view));
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buffer, &end);
    gtk_text_buffer_insert(buffer, &end, message, -1);
    gtk_text_buffer_insert(buffer, &end, "\n", 1);

    GtkWidget *viewport = gtk_widget_get_parent(chat_view);
    GtkWidget *scroll = viewport ? gtk_widget_get_parent(viewport) : NULL;
    if (GTK_IS_SCROLLED_WINDOW(scroll)) {
        GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
        gtk_adjustment_set_value(adj, gtk_adjustment_get_upper(adj));
    }
    g_free(message);
    return G_SOURCE_REMOVE;
}

static void show_message(const char *message) {
    g_idle_add(append_message, g_strdup(message));
}

static int send_line(const char *message) {
    if (chat_fd < 0) return -1;

    char line[BUFFER_SIZE + 2];
    int length = snprintf(line, sizeof(line), "%s\n", message);
    if (length < 0 || (size_t)length >= sizeof(line)) return -1;

    pthread_mutex_lock(&send_mutex);
    size_t sent = 0;
    while (sent < (size_t)length) {
        ssize_t n = send(chat_fd, line + sent, (size_t)length - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            pthread_mutex_unlock(&send_mutex);
            return -1;
        }
        if (n == 0) {
            pthread_mutex_unlock(&send_mutex);
            return -1;
        }
        sent += (size_t)n;
    }
    pthread_mutex_unlock(&send_mutex);
    return 0;
}

static void *receive_thread(void *unused) {
    (void)unused;
    int fd = chat_fd;
    char line[BUFFER_SIZE];
    size_t used = 0;
    char buffer[512];

    while (fd >= 0) {
        ssize_t n = recv(fd, buffer, sizeof(buffer), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;

        for (ssize_t i = 0; i < n; i++) {
            if (buffer[i] == '\n') {
                line[used] = '\0';
                if (used) show_message(line);
                used = 0;
            } else if (buffer[i] != '\r' && used + 1 < sizeof(line)) {
                line[used++] = buffer[i];
            }
        }
    }

    show_message("[SYSTEM] 서버와 연결이 끊어졌습니다.");
    return NULL;
}

static void on_send_clicked(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    const char *text = gtk_entry_get_text(GTK_ENTRY(message_entry));
    if (!text || !text[0]) return;

    char command[BUFFER_SIZE + 8];
    snprintf(command, sizeof(command), "MSG:%s", text);
    if (send_line(command) < 0)
        show_message("[SYSTEM] 메시지 전송에 실패했습니다.");
    else
        gtk_entry_set_text(GTK_ENTRY(message_entry), "");
}

static void on_entry_activate(GtkEntry *entry, gpointer data) {
    (void)entry;
    on_send_clicked(NULL, data);
}

static void on_window_destroy(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    if (chat_fd >= 0) {
        shutdown(chat_fd, SHUT_RDWR);
        close(chat_fd);
        chat_fd = -1;
