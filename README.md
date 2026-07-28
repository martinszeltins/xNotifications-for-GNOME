# xNotifications

A lightweight GTK 3 toast app for GNOME. It watches a notifications file, shows each unread notification as a small always-on-top window in the bottom-left corner, and lets you mark them as read.

## Requirement: notifications file

This app does **not** talk to the desktop notification bus itself. It expects notifications to be written to:

```text
$XDG_RUNTIME_DIR/notifications
```

Use the GNOME Shell extension **[Notifications to file](https://extensions.gnome.org/extension/1136/notifications-to-file/)** (or a similar tool) for that.

That extension pushes desktop notifications into `$XDG_RUNTIME_DIR/notifications` so other tools can read them.

## Notification format

New notifications are appended to the file. Each entry starts with an uppercase letter and a space (for example `N ` or `C `) and ends with an em dash (`—`):

```text
N [jira] Filter changed
Removed:
- FE development — 
C HELLO — 
```

## What it does

1. On start, reads `$XDG_RUNTIME_DIR/notifications` and shows every unread complete notification.
2. Watches the file for new appends and pops a toast for each new one.
3. One window per notification, stacked upward from the bottom-left, kept above other windows.
4. **Close** marks that notification as read and dismisses it.
5. **Close All** marks every currently shown notification as read and dismisses them all.
6. When you mark a notification as read in GNOME, the extension removes it from the runtime file; xNotifications detects that and dismisses the matching toast automatically.

Read state is stored in a `read` file next to the app binary. Each notification is identified by its byte offset in the notifications file, so identical messages can still appear separately.

The runtime notifications file is cleared on reboot (it lives under `$XDG_RUNTIME_DIR`). The `read` file is therefore **boot-scoped**: it starts with `boot=<boot-id>` from `/proc/sys/kernel/random/boot_id`, plus a persisted `size=` of the last seen notifications file. After a reboot, old offsets are discarded. If the notifications file is empty or missing, read state is reset. When the extension removes individual entries (for example after marking them read in GNOME), the app reconciles visible toasts and read offsets against the current file instead of clearing all read state.

## Build

Needs `libgtk-3-dev` (GTK 3).

```sh
./build
```

This produces `./xnotifications`.

## Run

```sh
./xnotifications
```

Leave it running in the background. Enable the notifications-to-file extension (or equivalent) so the runtime file is updated when desktop notifications arrive.
