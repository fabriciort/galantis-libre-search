# Security and privacy

## Updates

A new version comes from the releases on GitHub, but it is the signature that says whether it is accepted. Whoever controls the network, the account or the files of a release cannot make a version that the installed copies install.

- **Signature:** `update.json` is signed with Ed25519. The public key is in the program. The private one has a password and is not on GitHub. Nothing in the file is read before the signature is right, and it has the size and the SHA-256 of the package and of each picture.
- **Transport:** `curl`, only HTTPS, with a limit of size and time for each file.
- **Pictures:** the interface opens the pictures of a release, because they are signed. They are not files of the user.
- **Order:** only a newer version is accepted, so an old one, with a known problem, cannot be offered again.

`update-install` is the only program of Search that runs as root. The polkit rule lets the person in the active local session start it without a password; remote and inactive sessions cannot. It takes one folder, and:

1. clears the environment and opens the files as the user who asked, without following links;
2. copies them to a folder in `/run` that only root can change, and checks the signature, the hash, the name and the version there;
3. refuses while another program uses `dpkg`;
4. simulates the installation, with `--no-remove`: a version that needs to remove a package, or that lacks something, is not installed;
5. installs it and starts the command and the interface as the user. If they do not open, installs the previous package, which went through the same checks.

It does not accept an address, a package name or options. A program of the same user can only make it install a newer version signed by the project, which is what the timer does.

## Installation script

`install.sh` is a file of each release, made from `packaging/install.sh.in`. It is the only shell script that a person runs, and it does by hand what the updates do:

- **Signature:** it has the public key of the project and checks `update.json` with `openssl` before reading it. The package must have the size, the SHA-256, the name and the version written there. A version older than the script is refused.
- **As the user:** the downloads, the checks and the simulation of `apt`, in a private folder that is removed at the end. It uses only the programs of the system folders, and only HTTPS.
- **As root:** one step, after the confirmation, with `sudo` or `pkexec`. It copies the package to a folder in `/run` that only root can change, checks the hash again there and calls `apt-get install`. The password is asked by `sudo` or by polkit; the script does not see it.
- **Limits:** it does not add repositories and does not remove programs, except the previous names of Search. When one of these is needed, it stops and explains.
- **Interrupted download:** the script only begins in its last line, so a part of it does nothing. `Ctrl+C` stops it until `apt` starts.

The script itself is not signed: who runs it trusts GitHub and HTTPS for that first file. To read it before:

```bash
curl -fsSLO https://github.com/fabriciort/galantis-libre-search/releases/latest/download/install.sh
less install.sh
bash install.sh
```

## What stays on the computer

Index, history, usage and quick keys stay in the user's folders only. Nothing is sent, with three exceptions that you can turn off in the preferences:

- **Web search:** opens the browser when you choose that result.
- **Online dictionary:** uses the network only when you type `define`, `definir` or `significado`.
- **Updates:** once a day, asks GitHub for the latest version, and downloads it when it is newer. The request has the name of the package and nothing about the user or the computer. As with any site, GitHub sees the IP address.

The search history only keeps what was confirmed with `Enter`, never the contents of the clipboard.

## Rules

- **Commands:** programs are called with a list of arguments, never through the shell. Search does not run custom actions.
- **Actions with fields:** the typed text goes as data to `galantis-libre-actions`, when it is installed. The type, size and amount of what the service answers are checked. See the [contract](ARCHITECTURE.md#actions-and-galantis-libre-actions).
- **Configuration:** the type and limits of each field are checked. An invalid value is ignored when reading and refused when writing.
- **Writing:** files are written to a temporary one, synced and renamed. The previous valid version stays in `.bak`.
- **Online dictionary:** HTTPS only, redirects included, limited to 2 seconds and 1 MB.
- **Exclusions:** ignored folders and extensions apply to the index and to the thumbnails. The index does not enter folders that are symbolic links.
- **Destructive actions:** shutting down, restarting, emptying the trash and clearing histories ask for confirmation.

## Permissions

The `galantis-libre-search` folders in `~/.config`, `~/.local/share` and `~/.cache` are `0700`, and the files that the program creates in them are `0600`. More open permissions are closed on the next run.

## Communication between processes

The sockets are in `$XDG_RUNTIME_DIR` with `0600` permission. Both sides check through the kernel (`SO_PEERCRED`) that the other belongs to the same user. A request can have up to 1 MB and an answer up to 16 MB. Above that, or if it takes too long, the connection is closed.

This does not separate programs of the same user: a program that already runs in your account can talk to Search.

## Thumbnails and preview

Images, PDFs, texts and AppImages can come from anywhere. Neither the daemon nor the interface reads them: the `thumbnailer` does, a separate process for each file:

| Limit | Value |
|---|---|
| Time | 5 s for an image and an AppImage, 2 s for PDF and text |
| Memory | 1 GB |
| Size | 200 MB in the preview, 50 MB in the thumbnail of an image, 80 MB in that of a PDF, 256 KB for the shortcut and 16 MB for the icon inside an AppImage |
| Files | none for image, text and AppImage; read-only access to `/usr`, `/etc` and the document itself for PDF (Landlock) |
| Network, sockets and other processes | blocked (seccomp) |

On a kernel without Landlock, the other limits still apply.

In the `Ctrl+Y` preview, the `thumbnailer` returns finished pixels, at the size of the screen. The interface only checks the measures and draws them, decoding nothing. Changing the item cancels the previous preview.

The thumbnails in the list are PNGs from the `thumbnailer` or from the system's shared cache (`~/.cache/thumbnails`), made by other programs.

The wallpaper gives its colours to the light of the window that asks about an AppImage. Its path comes from the service of the system that changes it (`org.cutefish.Services`, with 150 ms to answer) or, without an answer, from its settings (`~/.config/cutefish/services.conf`, at most 256 KB). The `thumbnailer` turns the picture into at most 96 × 96 pixels, with a limit of 3 s, and the window checks the measures and keeps only nine numbers.

To be moved, the search asks the session where its window is (`org.cutefish.WindowDebug1`). The answer lists every window: at most 4 MB are read, only the entry with the application identifier and the title of the search is used, and nothing of the others is kept or written to a log. The only window it moves is its own.

The icon of a Reef application is the `.icns` that its `Info.plist` names, inside the `Resources` folder of the bundle. The `thumbnailer` reads it with the limits of an image. An application without an `.icns` keeps the generic icon.

An AppImage is a file with the extension `.AppImage` and the mark of the format, in an indexed folder, in the personal folder, in `~/Applications` or in `~/AppImages`. Finding it never runs it: the `thumbnailer` reads the shortcut and the icon from the squashfs inside it, with `libsquashfs`, and follows links only inside that image. The name, the description, the categories and the keywords come from the shortcut. Its command and its file types are ignored. Only type 2 has its contents read; type 1 appears with the name of the file.

An AppImage runs only after the user allows it in a window of its own (`permission`), even when the file already has the permission to run. The window shows the name of the file, its folder and the site that the browser wrote down. It gets the request as an argument, without the site, because the other users of the computer can see the arguments of a program. In its first 0.7 s the button that allows does not answer, so that the `Enter` that opened the window does not agree with it. The answer is kept in `state.db` with the path and the identity of the file: device, inode, size and time of the change. The contents are not compared. A file with another identity, or without the permission to run, is asked about again. The preferences list the allowed ones and take each answer back; the file and its permission to run stay as they are.

Right before opening, the identity is checked again on a descriptor that does not follow links. If the file cannot run yet, only the permission of its owner is added, on that same descriptor. A disk mounted with `noexec` is respected. The AppImage then runs like any other application, with the access of the user: Search does not isolate it.

The icons of the other applications come from the icon theme, or from the path that the shortcut gives, and the toolkit draws them. The interface reads the first 64 bytes before, to know whether the format can be drawn.

## Copied passwords

Password managers mark what they copy with `x-kde-passwordManagerHint`. The compositor does not keep those copies, and Search also ignores any item in the history with that mark. A password copied from a program that does not use the mark is kept as plain text: clear the history in Search Preferences.

## Service

`galantis-libre-searchd.service` runs without network and with a read-only file system. It only writes to its own folders, to the clipboard history (to clear it) and to the folder of the socket.

The interface service does not have those restrictions: the apps opened from Search would inherit them. When it ends, the apps stay open.

## Build

All programs use PIE, full RELRO, stack protector and `_FORTIFY_SOURCE=3`. To check: `readelf -hlWd build/overlay`.

## Found a problem?

Open an issue without personal data. If the flaw can be exploited, describe only the effect and ask for a private contact.
