# wmfiles

The file manager of Waymaker, on libwings: a window per folder with the
list, grid and column views of libwings' file panel and everything it
does to files (copy, cut, paste, rename, new folders and files, the
Trash, properties). A file opened goes to the program of its MIME type,
read from the freedesktop.org files themselves (shared-mime-info, the
mimeapps.list files, the .desktop files) by libwings (`WDesktop.h`).

    wmfiles [FOLDER|FILE|file://URI]...

A file given opens its folder with the file chosen; without arguments,
the home. The last window closed ends the program.

One process has every window: a second `wmfiles` hands what it was
given to the running one (its name on the session bus is
`org.waymaker.Files`) and leaves. It answers
`org.freedesktop.FileManager1` too (ShowFolders, ShowItems,
ShowItemProperties: the "show in folder" of other programs), on its own
name and on the freedesktop one when no other file manager has it.
In Waymaker's session, when the bus can start no file manager for the
freedesktop name (no D-Bus service file of that name), Waymaker holds it
and hands the calls to `org.waymaker.Files`, which the bus starts: no
service file of the freedesktop name is installed, so the sessions of
other desktops keep their own file manager.

Each file shows the icon of its type from the icon theme the person
chose for GTK or KDE (`gtk-icon-theme-name`, `kdeglobals`), and the
Type column what shared-mime-info calls it, in the session's language;
the home and the user folders have their own icons.

The scrollers of the files and of the places are over them, at their
right: hidden, a thin line as the pointer moves over them or they scroll,
whole when the pointer reaches it. A line separates the two.

At the left, the places (F9 shows or hides them): the home, the user
folders, the Trash, the file system and wmfiles' bookmarks
(`~/.local/share/waymaker/wmfiles/bookmarks`, the lines of
`~/.config/gtk-3.0/bookmarks`, begun with those the first time); a
folder dropped there is bookmarked. A press on no file and a drag draw a
rectangle that chooses the files it touches (Control: added to those
chosen).

The tool bar has back, forward and home, the location (click it, or
Ctrl+L, to type one), Split (F3): two folders side by side, the view (a
click goes from the list to the grid to the columns; Ctrl+1, 2, 3) and
the menu of the view (zoom, sort, groups, hidden files). New folders are
made with Ctrl+Shift+N or the menu of the right button. Files dragged onto a
folder or a pane are moved with Shift, copied with Control, linked with
both; without them a menu asks (move, copy, link, move to a new folder).
Files dragged from other programs are taken the same way. Each folder
opens as it was last shown (its sort, groups, icon size, hidden
files: `$XDG_STATE_HOME/libwings/folder-views`), the others as the last
ones chosen; the view (list, grid, columns) stays from folder to folder,
the last one chosen also that of a new window; a new window has the size of the last one. The status line says
what the folder has and its free space, or the type, size and date of
the file chosen; its slider (and Ctrl+wheel, Ctrl+plus and minus) sizes
the icons.

The menu of the right button has Open With: the programs of the file's
type, the default first, or every program; the one chosen can be made
the default (written to `$XDG_CONFIG_HOME/mimeapps.list`).

The Trash is the freedesktop.org one, shared with other file managers.
While it is viewed, the tool bar has Empty Trash, also in the menu of
its files and of its place in the sidebar: every Trash (the home's and
those of the mounted disks) emptied, once asked. Delete there deletes
for good, with what said where the item came from.

Each window can have tabs (Ctrl+T, Ctrl+W, Ctrl+Tab) and a preview at
the right (F11): an image, the first lines of a text, a folder's
contents. The path is a button for each folder. Typing narrows the
folder to the names that hold it; Ctrl+F searches the folder and those
inside it (by name, `type:`, `size:`, `after:`, `before:`, `content:`),
the results shown as they come. The places also have the recent files,
the disks UDisks2 knows (mounted with a click, Unmount, Eject, Power Off,
their free space; without the udisks2 package they are shown but not
mounted, the status line saying so when one is clicked) and the network: servers mounted by sshfs or rclone
(SFTP, SMB, WebDAV, FTP), the password asked and never written. The
Network place shows, in the window, the servers remembered and those the
local network announces (multicast DNS), and at the bottom one line to
connect (the kind of server, its address, a gear for the user, password,
name and folder, Connect). Connect looks for the server first; once it
answers, the password kept in the keyring is used, else the user and the
password are asked. The password can be kept in the keyring of the
session: the freedesktop Secret Service over D-Bus (Waymaker's
wmsecrets, opened by the login, or any program that serves it), spoken by
libwings itself, nothing linked; never in a file of its own. An address typed in the
location bar (`sftp://user@host/folder`, `smb://host/share`) opens it
there. Copy Location (Ctrl+Alt+C) puts where the files chosen are (the
folder when none is) on the clipboard as text: on a server, its address.

Copying, moving, the Trash, deleting, compressing and extracting run in
the background when they take time (the File Operations window: progress,
time left, Pause, Cancel); an item over another one asks what to do,
once for all if asked. Every operation is undone with Ctrl+Z and done
again with Ctrl+Shift+Z. The Trash shows where each item came from and
restores it. Folders follow what other programs change in them as it
happens. The grid shows the thumbnails of the Thumbnail Managing
Standard, shared with the other programs. See `wmfiles(1)`.

Build with `make` (libwings first), `make check`, `make install
PREFIX=/usr/local` (the program, `wmfiles.desktop`, the icon, the D-Bus
service that starts it). From the
top of the tree `make run` puts this build first, its `.desktop` file
and icon too.

What comes next is in [ROADMAP-FILES.md](../../ROADMAP-FILES.md).
