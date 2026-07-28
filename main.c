#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define TOAST_WIDTH 380
#define TOAST_MARGIN 20
#define TOAST_GAP 10
#define EM_DASH "\xE2\x80\x94"
#define BOOT_ID_PATH "/proc/sys/kernel/random/boot_id"

static gboolean is_record_marker(const gchar *cursor, const gchar *end) {
  return end - cursor >= 2 && g_ascii_isupper((gchar)cursor[0]) && cursor[1] == ' ';
}

static const gchar *find_record_start(const gchar *cursor, const gchar *contents,
                                      const gchar *end) {
  if (cursor == contents && is_record_marker(cursor, end))
    return cursor;

  while (cursor < end) {
    const gchar *newline = g_strstr_len(cursor, end - cursor, "\n");
    if (newline == NULL)
      break;
    cursor = newline + 1;
    if (is_record_marker(cursor, end))
      return cursor;
  }
  return NULL;
}

static const gchar *TOAST_CSS =
    "window.toast-window {"
    "  background-color: transparent;"
    "}"
    "window.toast-window decoration {"
    "  background-color: transparent;"
    "  border: none;"
    "  box-shadow: none;"
    "}"
    ".toast-frame {"
    "  background-color: #1c1f26;"
    "  border: 1px solid #2e3440;"
    "  border-radius: 12px;"
    "  border-left: 3px solid #4ecdc4;"
    "  box-shadow: 0 8px 28px rgba(0, 0, 0, 0.45);"
    "  padding: 14px 16px 12px 16px;"
    "}"
    ".toast-title {"
    "  color: #4ecdc4;"
    "  font-size: 11px;"
    "  font-weight: 700;"
    "  letter-spacing: 0.08em;"
    "  opacity: 0.9;"
    "  margin-bottom: 2px;"
    "}"
    ".toast-label {"
    "  color: #e8eaed;"
    "  font-size: 13px;"
    "  font-weight: 500;"
    "}"
    ".toast-label selection {"
    "  background-color: #4ecdc4;"
    "  color: #1c1f26;"
    "}"
    ".toast-actions {"
    "  margin-top: 4px;"
    "}"
    ".toast-button {"
    "  background-image: none;"
    "  background-color: #2a303c;"
    "  color: #d0d4dc;"
    "  border: 1px solid #3a4150;"
    "  border-radius: 8px;"
    "  padding: 6px 14px;"
    "  font-size: 12px;"
    "  font-weight: 600;"
    "  min-height: 0;"
    "  box-shadow: none;"
    "  outline: none;"
    "  transition: 120ms ease;"
    "}"
    ".toast-button:hover {"
    "  background-color: #353c4a;"
    "  color: #ffffff;"
    "  border-color: #4a5366;"
    "}"
    ".toast-button:active {"
    "  background-color: #222833;"
    "}"
    ".toast-button.primary {"
    "  background-color: #2a4543;"
    "  color: #4ecdc4;"
    "  border-color: #3a5f5b;"
    "}"
    ".toast-button.primary:hover {"
    "  background-color: #355a56;"
    "  color: #6ee0d8;"
    "  border-color: #4ecdc4;"
    "}";

typedef struct {
  GtkWidget *window;
  gchar *id;
  gchar *body;
} Toast;

typedef struct {
  size_t offset;
  gchar *body;
} NotificationRecord;

static GHashTable *read_ids = NULL;
static GPtrArray *toasts = NULL;
static gchar *read_path = NULL;
static gchar *notifications_path = NULL;
static GHashTable *shown_ids = NULL;
static GFileMonitor *file_monitor = NULL;
static GFileMonitor *dir_monitor = NULL;
static GtkApplication *app = NULL;
static gchar *boot_id = NULL;
static gboolean have_notifications_size = FALSE;
static gsize last_notifications_size = 0;

static void apply_toast_css(void) {
  GtkCssProvider *provider = gtk_css_provider_new();
  gtk_css_provider_load_from_data(provider, TOAST_CSS, -1, NULL);
  gtk_style_context_add_provider_for_screen(
      gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider),
      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref(provider);
}

static gchar *app_directory(void) {
  gchar *exe = g_file_read_link("/proc/self/exe", NULL);
  if (exe == NULL)
    return g_get_current_dir();
  gchar *dir = g_path_get_dirname(exe);
  g_free(exe);
  return dir;
}

static gchar *current_boot_id(void) {
  gchar *contents = NULL;
  if (!g_file_get_contents(BOOT_ID_PATH, &contents, NULL, NULL) || contents == NULL)
    return g_strdup("unknown");
  g_strstrip(contents);
  if (contents[0] == '\0') {
    g_free(contents);
    return g_strdup("unknown");
  }
  return contents;
}

static void persist_read_file(void) {
  FILE *file = fopen(read_path, "w");
  if (file == NULL)
    return;

  fprintf(file, "boot=%s\n", boot_id);
  fprintf(file, "size=%zu\n", last_notifications_size);

  if (read_ids != NULL) {
    GHashTableIter iterator;
    gpointer key = NULL;
    g_hash_table_iter_init(&iterator, read_ids);
    while (g_hash_table_iter_next(&iterator, &key, NULL))
      fprintf(file, "%s\n", (const gchar *)key);
  }

  fclose(file);
}

static void reset_read_state(void) {
  if (read_ids != NULL)
    g_hash_table_remove_all(read_ids);
  if (shown_ids != NULL)
    g_hash_table_remove_all(shown_ids);
  last_notifications_size = 0;
  have_notifications_size = TRUE;
  persist_read_file();
}

static void load_read_ids(void) {
  read_ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  have_notifications_size = FALSE;
  last_notifications_size = 0;

  gchar *contents = NULL;
  gsize length = 0;
  if (!g_file_get_contents(read_path, &contents, &length, NULL) || contents == NULL) {
    persist_read_file();
    return;
  }

  gchar **lines = g_strsplit(contents, "\n", -1);
  g_free(contents);

  gboolean valid_boot = FALSE;
  if (lines[0] != NULL) {
    g_strstrip(lines[0]);
    if (g_str_has_prefix(lines[0], "boot=")) {
      const gchar *stored_boot = lines[0] + 5;
      if (g_strcmp0(stored_boot, boot_id) == 0)
        valid_boot = TRUE;
    }
  }

  if (!valid_boot) {
    g_strfreev(lines);
    reset_read_state();
    return;
  }

  for (gint index = 1; lines[index] != NULL; index++) {
    g_strstrip(lines[index]);
    if (lines[index][0] == '\0')
      continue;
    if (g_str_has_prefix(lines[index], "size=")) {
      last_notifications_size = g_ascii_strtoull(lines[index] + 5, NULL, 10);
      have_notifications_size = TRUE;
      continue;
    }
    g_hash_table_add(read_ids, g_strdup(lines[index]));
  }
  g_strfreev(lines);
}

static void mark_read(const gchar *id) {
  if (g_hash_table_contains(read_ids, id))
    return;
  g_hash_table_add(read_ids, g_strdup(id));
  persist_read_file();
}

static void free_notification_record(gpointer data) {
  NotificationRecord *record = data;
  g_free(record->body);
  g_free(record);
}

static GPtrArray *collect_notification_records(const gchar *contents, gsize length) {
  GPtrArray *records = g_ptr_array_new_with_free_func(free_notification_record);
  const gchar *cursor = contents;
  const gchar *end = contents + length;

  while (cursor < end) {
    const gchar *start = find_record_start(cursor, contents, end);
    if (start == NULL)
      break;

    const gchar *body_start = start + 2;
    const gchar *dash = g_strstr_len(body_start, end - body_start, EM_DASH);
    if (dash == NULL)
      break;

    gchar *body = g_strndup(body_start, dash - body_start);
    g_strstrip(body);
    if (body[0] != '\0') {
      NotificationRecord *record = g_new(NotificationRecord, 1);
      record->offset = (size_t)(start - contents);
      record->body = body;
      g_ptr_array_add(records, record);
    } else {
      g_free(body);
    }

    cursor = dash + strlen(EM_DASH);
  }

  return records;
}

static const gchar *notification_body_at_offset(GPtrArray *records, size_t offset) {
  for (guint index = 0; index < records->len; index++) {
    NotificationRecord *record = g_ptr_array_index(records, index);
    if (record->offset == offset)
      return record->body;
  }
  return NULL;
}

static GHashTable *build_offset_set(GPtrArray *records) {
  GHashTable *offsets = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  for (guint index = 0; index < records->len; index++) {
    NotificationRecord *record = g_ptr_array_index(records, index);
    gchar *id = g_strdup_printf("%zu", record->offset);
    g_hash_table_add(offsets, id);
  }
  return offsets;
}

static void restack_toasts(void) {
  GdkDisplay *display = gdk_display_get_default();
  GdkMonitor *monitor = gdk_display_get_primary_monitor(display);
  if (monitor == NULL && gdk_display_get_n_monitors(display) > 0)
    monitor = gdk_display_get_monitor(display, 0);
  if (monitor == NULL)
    return;

  GdkRectangle workarea;
  gdk_monitor_get_workarea(monitor, &workarea);

  gint bottom = workarea.y + workarea.height - TOAST_MARGIN;
  gint left = workarea.x + TOAST_MARGIN;

  for (guint index = 0; index < toasts->len; index++) {
    Toast *toast = g_ptr_array_index(toasts, index);
    GtkWidget *window = toast->window;
    gint width = 0;
    gint height = 0;
    gtk_window_get_size(GTK_WINDOW(window), &width, &height);
    if (height <= 1)
      height = 80;
    bottom -= height;
    gtk_window_move(GTK_WINDOW(window), left, bottom);
    bottom -= TOAST_GAP;
  }
}

static void remove_toast(Toast *toast) {
  for (guint index = 0; index < toasts->len; index++) {
    if (g_ptr_array_index(toasts, index) == toast) {
      g_ptr_array_remove_index(toasts, index);
      break;
    }
  }
  g_hash_table_remove(shown_ids, toast->id);
  gtk_widget_destroy(toast->window);
  g_free(toast->id);
  g_free(toast->body);
  g_free(toast);
  restack_toasts();
}

static void reconcile_with_file(GPtrArray *records) {
  GHashTable *current_offsets = build_offset_set(records);
  gboolean read_state_changed = FALSE;

  for (gint index = (gint)toasts->len - 1; index >= 0; index--) {
    Toast *toast = g_ptr_array_index(toasts, index);
    size_t offset = (size_t)g_ascii_strtoull(toast->id, NULL, 10);
    const gchar *file_body = notification_body_at_offset(records, offset);

    if (file_body == NULL || g_strcmp0(file_body, toast->body) != 0) {
      mark_read(toast->id);
      remove_toast(toast);
    }
  }

  GList *stale_keys = NULL;
  GHashTableIter iterator;
  gpointer key = NULL;
  g_hash_table_iter_init(&iterator, read_ids);
  while (g_hash_table_iter_next(&iterator, &key, NULL)) {
    if (!g_hash_table_contains(current_offsets, (const gchar *)key))
      stale_keys = g_list_prepend(stale_keys, g_strdup((const gchar *)key));
  }

  for (GList *node = stale_keys; node != NULL; node = node->next) {
    g_hash_table_remove(read_ids, (const gchar *)node->data);
    read_state_changed = TRUE;
    g_free(node->data);
  }
  g_list_free(stale_keys);

  if (read_state_changed)
    persist_read_file();

  g_hash_table_destroy(current_offsets);
}

static void on_close_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  Toast *toast = user_data;
  mark_read(toast->id);
  remove_toast(toast);
}

static void on_close_all_clicked(GtkButton *button, gpointer user_data) {
  (void)button;
  (void)user_data;

  while (toasts->len > 0) {
    Toast *toast = g_ptr_array_index(toasts, 0);
    mark_read(toast->id);
    g_ptr_array_remove_index(toasts, 0);
    g_hash_table_remove(shown_ids, toast->id);
    gtk_widget_destroy(toast->window);
    g_free(toast->id);
    g_free(toast->body);
    g_free(toast);
  }
}

static gboolean on_toast_delete(GtkWidget *widget, GdkEvent *event, gpointer user_data) {
  (void)widget;
  (void)event;
  Toast *toast = user_data;
  mark_read(toast->id);
  for (guint index = 0; index < toasts->len; index++) {
    if (g_ptr_array_index(toasts, index) == toast) {
      g_ptr_array_remove_index(toasts, index);
      break;
    }
  }
  g_hash_table_remove(shown_ids, toast->id);
  g_free(toast->id);
  g_free(toast->body);
  g_free(toast);
  restack_toasts();
  return FALSE;
}

static gboolean on_toast_draw(GtkWidget *widget, cairo_t *cr, gpointer user_data) {
  (void)widget;
  (void)user_data;
  cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
  cairo_paint(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
  return FALSE;
}

static void show_toast(const gchar *id, const gchar *body) {
  if (g_hash_table_contains(read_ids, id))
    return;
  if (g_hash_table_contains(shown_ids, id))
    return;

  Toast *toast = g_new0(Toast, 1);
  toast->id = g_strdup(id);
  toast->body = g_strdup(body);

  GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  toast->window = window;
  gtk_window_set_title(GTK_WINDOW(window), "Notification");
  gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
  gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
  gtk_window_set_keep_above(GTK_WINDOW(window), TRUE);
  gtk_window_set_accept_focus(GTK_WINDOW(window), FALSE);
  gtk_window_set_focus_on_map(GTK_WINDOW(window), FALSE);
  gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window), TRUE);
  gtk_window_set_skip_pager_hint(GTK_WINDOW(window), TRUE);
  gtk_window_set_type_hint(GTK_WINDOW(window), GDK_WINDOW_TYPE_HINT_NOTIFICATION);
  gtk_window_set_default_size(GTK_WINDOW(window), TOAST_WIDTH, -1);
  gtk_widget_set_can_focus(window, FALSE);
  gtk_widget_set_app_paintable(window, TRUE);
  gtk_style_context_add_class(gtk_widget_get_style_context(window), "toast-window");
  gtk_application_add_window(app, GTK_WINDOW(window));

  GdkScreen *screen = gtk_widget_get_screen(window);
  GdkVisual *visual = gdk_screen_get_rgba_visual(screen);
  if (visual != NULL)
    gtk_widget_set_visual(window, visual);

  g_signal_connect(window, "draw", G_CALLBACK(on_toast_draw), NULL);

  GtkWidget *frame = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  gtk_style_context_add_class(gtk_widget_get_style_context(frame), "toast-frame");
  gtk_container_add(GTK_CONTAINER(window), frame);

  GtkWidget *title = gtk_label_new("NOTIFICATION");
  gtk_label_set_xalign(GTK_LABEL(title), 0.0f);
  gtk_style_context_add_class(gtk_widget_get_style_context(title), "toast-title");
  gtk_box_pack_start(GTK_BOX(frame), title, FALSE, FALSE, 0);

  GtkWidget *label = gtk_label_new(body);
  gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
  gtk_label_set_yalign(GTK_LABEL(label), 0.0f);
  gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
  gtk_label_set_line_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars(GTK_LABEL(label), 42);
  gtk_style_context_add_class(gtk_widget_get_style_context(label), "toast-label");
  gtk_box_pack_start(GTK_BOX(frame), label, TRUE, TRUE, 0);

  GtkWidget *button_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_style_context_add_class(gtk_widget_get_style_context(button_box), "toast-actions");
  gtk_box_pack_start(GTK_BOX(frame), button_box, FALSE, FALSE, 0);

  GtkWidget *close_button = gtk_button_new_with_label("Close");
  GtkWidget *close_all_button = gtk_button_new_with_label("Close All");
  gtk_widget_set_can_focus(close_button, FALSE);
  gtk_widget_set_can_focus(close_all_button, FALSE);
  gtk_style_context_add_class(gtk_widget_get_style_context(close_button), "toast-button");
  gtk_style_context_add_class(gtk_widget_get_style_context(close_button), "primary");
  gtk_style_context_add_class(gtk_widget_get_style_context(close_all_button), "toast-button");
  gtk_box_pack_end(GTK_BOX(button_box), close_all_button, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(button_box), close_button, FALSE, FALSE, 0);

  g_signal_connect(close_button, "clicked", G_CALLBACK(on_close_clicked), toast);
  g_signal_connect(close_all_button, "clicked", G_CALLBACK(on_close_all_clicked), NULL);
  g_signal_connect(window, "delete-event", G_CALLBACK(on_toast_delete), toast);

  g_ptr_array_add(toasts, toast);
  g_hash_table_add(shown_ids, g_strdup(id));

  gtk_widget_show_all(window);
  restack_toasts();
}

static void scan_notifications(void) {
  if (!g_file_test(notifications_path, G_FILE_TEST_EXISTS)) {
    GPtrArray *records = g_ptr_array_new_with_free_func(free_notification_record);
    reconcile_with_file(records);
    g_ptr_array_unref(records);
    if (have_notifications_size && last_notifications_size > 0)
      reset_read_state();
    else if (g_hash_table_size(read_ids) > 0)
      reset_read_state();
    have_notifications_size = TRUE;
    last_notifications_size = 0;
    persist_read_file();
    return;
  }

  gchar *contents = NULL;
  gsize length = 0;
  GError *error = NULL;

  if (!g_file_get_contents(notifications_path, &contents, &length, &error)) {
    if (error != NULL)
      g_error_free(error);
    return;
  }

  GPtrArray *records = collect_notification_records(contents, length);
  reconcile_with_file(records);

  if (length == 0) {
    reset_read_state();
    g_ptr_array_unref(records);
    g_free(contents);
    return;
  }

  if (!have_notifications_size || last_notifications_size != length) {
    last_notifications_size = length;
    have_notifications_size = TRUE;
    persist_read_file();
  }

  for (guint index = 0; index < records->len; index++) {
    NotificationRecord *record = g_ptr_array_index(records, index);
    gchar *id = g_strdup_printf("%zu", record->offset);
    show_toast(id, record->body);
    g_free(id);
  }

  g_ptr_array_unref(records);
  g_free(contents);
}

static void setup_file_monitor(void);

static void on_file_changed(GFileMonitor *monitor, GFile *file, GFile *other_file,
                            GFileMonitorEvent event, gpointer user_data) {
  (void)monitor;
  (void)file;
  (void)other_file;
  (void)user_data;

  if (event == G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT ||
      event == G_FILE_MONITOR_EVENT_CHANGED ||
      event == G_FILE_MONITOR_EVENT_CREATED ||
      event == G_FILE_MONITOR_EVENT_DELETED) {
    if (event == G_FILE_MONITOR_EVENT_DELETED || event == G_FILE_MONITOR_EVENT_CREATED)
      setup_file_monitor();
    scan_notifications();
  }
}

static void on_dir_changed(GFileMonitor *monitor, GFile *file, GFile *other_file,
                           GFileMonitorEvent event, gpointer user_data) {
  (void)monitor;
  (void)other_file;
  (void)user_data;

  if (event != G_FILE_MONITOR_EVENT_CREATED && event != G_FILE_MONITOR_EVENT_CHANGED)
    return;

  gchar *name = g_file_get_basename(file);
  if (g_strcmp0(name, "notifications") == 0) {
    setup_file_monitor();
    scan_notifications();
  }
  g_free(name);
}

static void setup_file_monitor(void) {
  if (file_monitor != NULL) {
    g_object_unref(file_monitor);
    file_monitor = NULL;
  }

  GFile *file = g_file_new_for_path(notifications_path);
  if (g_file_query_exists(file, NULL)) {
    file_monitor = g_file_monitor_file(file, G_FILE_MONITOR_NONE, NULL, NULL);
    if (file_monitor != NULL)
      g_signal_connect(file_monitor, "changed", G_CALLBACK(on_file_changed), NULL);
  }
  g_object_unref(file);
}

static void setup_dir_monitor(void) {
  gchar *dir_path = g_path_get_dirname(notifications_path);
  GFile *dir = g_file_new_for_path(dir_path);
  dir_monitor = g_file_monitor_directory(dir, G_FILE_MONITOR_NONE, NULL, NULL);
  if (dir_monitor != NULL)
    g_signal_connect(dir_monitor, "changed", G_CALLBACK(on_dir_changed), NULL);
  g_object_unref(dir);
  g_free(dir_path);
}

static void on_activate(GtkApplication *application, gpointer user_data) {
  (void)user_data;
  app = application;
  g_application_hold(G_APPLICATION(application));
  apply_toast_css();

  gchar *directory = app_directory();
  read_path = g_build_filename(directory, "read", NULL);
  g_free(directory);

  boot_id = current_boot_id();

  const gchar *runtime_dir = g_getenv("XDG_RUNTIME_DIR");
  if (runtime_dir == NULL || runtime_dir[0] == '\0')
    runtime_dir = "/tmp";
  notifications_path = g_build_filename(runtime_dir, "notifications", NULL);

  toasts = g_ptr_array_new();
  shown_ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  load_read_ids();
  setup_dir_monitor();
  setup_file_monitor();
  scan_notifications();
}

int main(int argc, char **argv) {
  GtkApplication *application =
      gtk_application_new("com.local.xnotifications", G_APPLICATION_FLAGS_NONE);
  g_signal_connect(application, "activate", G_CALLBACK(on_activate), NULL);
  int status = g_application_run(G_APPLICATION(application), argc, argv);
  g_object_unref(application);
  return status;
}
