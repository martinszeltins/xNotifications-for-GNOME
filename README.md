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

New notifications are appended to the file. Each entry starts with `N ` and ends with an em dash (`—`):

```text
N [jira] Filter changed
Removed:
- FE development — 
N HELLO — 
```

## What it does

1. On start, reads `$XDG_RUNTIME_DIR/notifications` and shows every unread complete notification.
2. Watches the file for new appends and pops a toast for each new one.
3. One window per notification, stacked upward from the bottom-left, kept above other windows.
4. **Close** marks that notification as read and dismisses it.
5. **Close All** marks every currently shown notification as read and dismisses them all.

Read state is stored in a `read` file next to the app binary. Each notification is identified by its byte offset in the notifications file, so identical messages can still appear separately.

The runtime notifications file is cleared on reboot (it lives under `$XDG_RUNTIME_DIR`). The `read` file is therefore **boot-scoped**: it starts with `boot=<boot-id>` from `/proc/sys/kernel/random/boot_id`, plus a persisted `size=` of the last seen notifications file. After a reboot, old offsets are discarded. If the notifications file was truncated or cleared while the app was stopped, startup compares `size=` to the current file and resets read state the same way. Appends alone do not clear read state.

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
