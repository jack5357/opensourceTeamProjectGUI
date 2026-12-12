        } else if (response == 2) {
            snprintf(command, sizeof(command),
                     "JOIN_ROOM:%s", room_name);
            send_all(chat_sock_fd, command, strlen(command));
        }
    }
}/* GTK 메인 화면 및 닉네임 입력 */
static void activate(GtkApplication *app, gpointer user_data) {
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
    /* 최초 실행 시 닉네임 및 채팅방 입력 창 표시 */
    GtkWidget *setup_dialog = gtk_dialog_new_with_buttons(
        "Messenger Setup",
        GTK_WINDOW(main_window),
        GTK_DIALOG_MODAL,
        "Cancel", GTK_RESPONSE_CANCEL,
        "Create", 1,
        "Join", 2,
        NULL);
    GtkWidget *content_area = gtk_dialog_get_content_area(
        GTK_DIALOG(setup_dialog));
    GtkWidget *nickname_label = gtk_label_new("Nickname:");
    GtkWidget *nickname_entry = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(nickname_entry),
                             NICKNAME_SIZE - 1);
    GtkWidget *room_label = gtk_label_new("Room Name:");
    GtkWidget *room_entry = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(room_entry),
                             ROOM_NAME_SIZE - 1);
    gtk_container_add(GTK_CONTAINER(content_area), nickname_label);
    gtk_container_add(GTK_CONTAINER(content_area), nickname_entry);
    gtk_container_add(GTK_CONTAINER(content_area), room_label);
    gtk_container_add(GTK_CONTAINER(content_area), room_entry);
    gtk_widget_show_all(setup_dialog);
    gint response = gtk_dialog_run(GTK_DIALOG(setup_dialog));
    const char *nickname = gtk_entry_get_text(
        GTK_ENTRY(nickname_entry));
    const char *room_name = gtk_entry_get_text(
        GTK_ENTRY(room_entry));
    if ((response == 1 || response == 2) &&
        nickname[0] != '\0' && room_name[0] != '\0') {
        snprintf(my_nickname, sizeof(my_nickname),
                 "%s", nickname);
        connect_and_start_chat(my_nickname, room_name, response);
        if (chat_sock_fd != -1)
            gtk_widget_show_all(main_window);
    }
    gtk_widget_destroy(setup_dialog);
}/* 프로그램 시작 및 종료 */
int main(int argc, char *argv[]) {
    GtkApplication *app;
    int status;
    app = gtk_application_new(
        "org.gtk.messenger",
        G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    if (chat_sock_fd != -1)
        close(chat_sock_fd);
    return status;
}
