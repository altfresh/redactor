# Redactor for a team

One server, one Linux account and one `redactor --serve` per person. Each
person opens `https://<name>.<domain>/` in a browser, with a password of their
own, and gets their files, git, language servers and a shell on the server.

This is for people who trust each other: Linux accounts keep them out of each
other's files, but they share a kernel. For students or the public, give each
person a container or VM instead (`cloud/README.md` has the image).

Use a server that hosts nothing else, since everybody gets a shell on it. For
10 people, start at about 8 cores and 32 GB of RAM for C++ (clangd is what
needs it), or 16 GB for mostly Python and JavaScript, then measure.

## Set up the server

Ubuntu 24.04 or later. Open ports 80 and 443, and point `*.<domain>` at the
server (a wildcard A record, and AAAA if it has IPv6).

1. Install Caddy 2.8 or later from [Caddy's own
   repository](https://caddyserver.com/docs/install#debian-ubuntu-raspbian);
   Ubuntu's package can be too old. Then git and the language servers:

   ```bash
   sudo apt install build-essential clangd git nodejs npm openssl
   sudo npm install --global typescript-language-server@4.3.3 typescript@5.3.3 pyright@1.1.414
   ```

2. Build the Linux tarball (`misc/release/package.sh`, into `dist/`) and the
   web build with threads (`docs/user/installation.md`, "Opening a server's
   folder in the browser"). Copy both and this folder to the server.

3. Install them:

   ```bash
   sudo ./team-ide setup ide.example.org redactor-linux-x86_64.tar.gz build-web-threads
   ```

## People

```bash
sudo ./team-ide add anna        # prints the link, user name and password
sudo ./team-ide password anna   # a new password
sudo ./team-ide token anna      # a new link; closes their open terminals
sudo ./team-ide remove anna     # closes the IDE, keeps /home/anna
sudo ./team-ide list
```

Send the login privately: with the link and password, somebody has a shell as
that person. Their project folder is `/home/<name>/work`. Everybody works in
their own git clone there and shares through branches; there is no editing of
one file together.

Each person's IDE, with all it runs, gets at most 6 GB of memory and 4 cores.
`sudo systemctl edit redactor-ide@anna` changes that for one person; for
everybody, edit `redactor-ide@.service` here and run `setup` again.

## Look after it

- **Update Redactor:** run `setup` again with the new files, then
  `sudo systemctl restart 'redactor-ide@*'`. That closes open terminals, so
  ask people to save first.
- **Logs:** `journalctl -u redactor-ide@anna`, and
  `/var/log/caddy/redactor-ide.log` for requests (tokens are left out).
- **Back up** `/home`, `/etc/redactor-ide` and `/etc/caddy`. Nothing here
  does that.

## Known limits

- Creating, renaming and deleting files in the file tree doesn't reach the
  server from the browser: those go through `std::filesystem`, not `FS`
  (`src/Redactor/FileTree.cpp`). Use the terminal for them.
- Only checked in Chromium. Try the browsers your team uses, Safari above all,
  since the login has to be sent with the WebSocket as well.
- A server listens on a local port that others on the machine can connect to;
  the token is what keeps them out.
