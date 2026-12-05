# remclaude

Wraps the `claude` CLI as a subprocess behind a small TCP service, so a
prompt sent from another host (over a private VPN) can drive a named,
resumable Claude Code conversation and get the reply back.

See [`PLAN.md`](PLAN.md) for the design, protocol, and phase roadmap.

## Install

### Server host (the one with Claude Code + VPN)

1. **Prereqs**: `claude` CLI already installed and logged in (this is the
   account that will run the actual conversations), plus build tools:

   ```sh
   sudo apt install g++ nlohmann-json3-dev make
   ```

2. **Get the code**:

   ```sh
   git clone git@github.com:camradeling/remclaude.git
   cd remclaude
   make
   ```

3. **Configure**:

   ```sh
   cp config.example.json config.json
   openssl rand -hex 32   # paste this into config.json's "token"
   ```

   Edit `config.json`: set `bind_ip` to the **VPN interface's** IP (not
   `0.0.0.0`), pick a `port`, set `project_workdir` to wherever you want
   sessions bucketed, and point `registry_path`/`log_path` somewhere
   writable (a plain subdirectory is fine to start).

   ```sh
   chmod 600 config.json   # it holds the shared token
   ```

4. **Test it manually first**:

   ```sh
   ./server config.json
   ```

   Leave it running, confirm it prints `Listening on <vpn-ip>:<port>`.

5. **Install as a service** (once the manual run works): edit
   `remai.service` (`User`, `Group`, `WorkingDirectory`, `ExecStart`
   paths) to match your setup, then:

   ```sh
   sudo cp remai.service /etc/systemd/system/
   sudo systemctl daemon-reload
   sudo systemctl enable --now remai.service
   sudo systemctl status remai.service
   journalctl -u remai.service -f
   ```

   **Several servers on one host** (e.g. separate projects or tokens): use
   the templated unit `remai@.service`. It reads
   `/etc/remai/<instance>.json`:

   ```sh
   sudo cp remai@.service /etc/systemd/system/
   sudo mkdir -p /etc/remai
   sudo cp config.json /etc/remai/work.json      # edit: port, token, paths
   sudo systemctl daemon-reload
   sudo systemctl enable --now remai@work remai@personal
   ```

   Give each instance its own `port`, `token`, `registry_path`, `log_path`,
   **and** `project_workdir`. Instances that share a workdir share
   Claude's transcript folder, so one instance's age-based eviction could
   delete the other's transcripts. In the GUI, each instance is its own
   profile: the same SSH host, a different server port and token.

   When upgrading an existing installation, copy any per-instance config
   to `/etc/remai/<instance>.json` and keep its current data paths. Stop
   and disable the old `remclaude.service` or `remclaude@<instance>.service`
   before enabling its `remai` replacement on the same port.

### Codex backend over SSH

Install Codex CLI on the Linux server and authenticate as the account that
runs remclaude. Use `codex login --device-auth` if supported by your account,
or configure an API key on the server. Check with `codex login status` under
the service account. Use a persistent, private `CODEX_HOME`; it contains
Codex credentials and thread history. If you set it explicitly, use the same
value for login and the service.

Create a separate instance configuration with these changes to
`config.example.json`:

- Set `"backend": "codex"`, `"bind_ip": "127.0.0.1"` and an unused port.
- Point `project_workdir` at the workspace Codex should operate in.
- Set independent paths for the registry, results and log, and choose a
  separate shared token. Keep existing Claude instance settings as they are.
- Optionally set `codex_binary` to an absolute path if Codex is unavailable
  on the service's PATH. `codex_timeout_sec` defaults to 1800 seconds.

Run the instance with `remai@.service` and create an ordinary connection
profile in the Linux or Android GUI. Use the server's SSH address, the
instance's loopback address and port as the tunnel destination, and its
shared token. OpenAI authentication stays on the server.

The existing clients can create, resume, and delete remclaude-managed Codex
sessions and recover completed replies after an SSH disconnect. Codex uses
workspace-write sandboxing with approvals disabled for this compatibility
mode. The client shows final replies and Cancel ends the local wait.

The Codex server also discovers saved interactive threads in the profile's
working directory each time the client refreshes its session list. Run
native Codex and remclaude as the same account with the same `CODEX_HOME`.
Discovered threads use their Codex titles, and selecting one resumes the
original thread. Hiding a discovered thread from remclaude preserves its
Codex history. Set `"codex_discover_sessions": false` to disable discovery.

Set `"codex_network_access": true` to allow Codex turn commands to use the
network, including local service sockets. It defaults to `false`. Codex
continues to run with the workspace-write filesystem policy.

To use one Codex profile for several projects, set `project_workdir` to
their common parent directory and set `"codex_discover_recursively": true`.
The list includes saved sessions from that directory and its subdirectories.
Resuming uses the session's saved working directory. New sessions created
through remclaude start in `project_workdir`. Use absolute registry, results
and log paths when changing the profile directory to keep using the same files.

Native Codex can follow a naming routine through `AGENTS.md` in
`CODEX_HOME`. The routine asks on the first interactive turn, retries after
three more prompts following a decline, and chooses a title after the third
decline. The assistant can set the conversation title with its thread title
tool or run `python3 /path/to/remclaude/rename-local-codex.py "Title"`
from the active thread. This routine applies to interactive native Codex
sessions and starts once the first prompt reaches the assistant.

### Client host (the other machine on the VPN)

The client only talks to the socket — it doesn't need `claude` installed
at all.

1. **Prereqs**:

   ```sh
   sudo apt install g++ nlohmann-json3-dev make
   ```

2. **Get the code and build just the client** (or copy the whole repo,
   doesn't matter):

   ```sh
   git clone git@github.com:camradeling/remclaude.git
   cd remclaude
   make client
   ```

3. **Get the token onto this host** — don't paste it through chat; copy it
   over the VPN itself, e.g.:

   ```sh
   scp server-host-vpn-ip:/path/to/remclaude/config.json /tmp/cfg.json
   python3 -c "import json;print(json.load(open('/tmp/cfg.json'))['token'])" > token.txt
   rm /tmp/cfg.json
   ```

   or just retype it manually into a file if you'd rather not copy the
   whole config.

4. **Run it**:

   ```sh
   ./client <server-vpn-ip> <port> @token.txt
   ```

That's it — the client shows the session menu (pick existing / create /
delete) and then drops into a prompt loop for the chosen session. Use
`:menu` to switch sessions and `:quit` to exit.

### GUI client over SSH (Ubuntu desktop and Android)

`gui/` is a Qt6/QML app (UI adapted from confucius) that drives the same
server through an **SSH tunnel**. It logs in to the server host with an SSH
key, opens a `direct-tcpip` channel to the remclaude port, and speaks the
protocol below. The server code does not change.

1. **Server side**: the remclaude socket only has to be reachable from the
   SSH host itself, so you can set `"bind_ip": "127.0.0.1"` in
   `config.json` (keeping the VPN IP also works, if you set the matching
   address in the app). Add the app's **public** key to
   `~/.ssh/authorized_keys` of the user the app logs in as.

2. **Build** (desktop):

   ```sh
   sudo apt install cmake g++ libssl-dev qt6-base-dev qt6-declarative-dev \
        qml6-module-qtquick-controls qml6-module-qtquick-layouts \
        qml6-module-qtquick-window qml6-module-qtqml-workerscript
   cmake -S gui -B gui/build -DCMAKE_BUILD_TYPE=Release
   cmake --build gui/build -j$(nproc)
   ```

   libssh2 1.11.1 is fetched and built statically by CMake (needs network on
   the first configure).

3. **Run** `gui/build/desktop/remclaude_gui` and create a **profile**
   (⋮ → Create a profile). A profile is one remclaude server and the
   credentials to reach it: SSH host, port, user, and key, plus the
   server's address and port behind the tunnel and its token file. Press
   *Create profile*, and the editor then shows that profile's own folder,
   `~/.local/share/remclaude/profiles/<id>/`.

4. **Put the private key and token in that folder** (the editor shows
   whether each file is found, and has a *Copy* button for the path):

   ```sh
   P=~/.local/share/remclaude/profiles/<id>
   cp ~/.ssh/id_ed25519_remclaude $P/id_ed25519 && chmod 600 $P/id_ed25519
   # token: first line of token.txt (same file the CLI client uses with @token.txt)
   cp token.txt $P/token.txt
   ```

   The key must be in OpenSSH format **without a passphrase** (ed25519 or
   RSA). Profiles can also point at a shared key anywhere: the paths are
   editable. Then press *Save and connect*.

5. **Use it**: ☰ creates, picks, or deletes sessions in the current
   profile. ■ stops waiting for a running prompt, but the server still
   finishes it, and the reply shows up in the chat when it's collected.

**Profiles.** Add more under ⋮ → All profiles. Use *Duplicate* for "same
machine, other port". Tap the profile chip in the header to switch, and
long-press it to jump back to the previous profile. Every profile you
have opened **stays connected in the background**: prompts keep running
on all of them at once, replies land in their own profile's history, and
an unread badge on the chip shows when another profile has new replies.
The chip's dot is green when connected, amber while Claude is working or
a reply is still owed, red after an error, and grey when the profile
hasn't been opened yet.

**Replies survive dropped connections.** Each prompt carries a request
id that the server stores the reply under before sending it. If the
connection dies (Wi-Fi switch, Android killing the app's sockets, the app
being closed), the app collects the reply after reconnecting, when you
return to the app, or at its next start. Questions Claude asks you
arrive the same way: one-shot `claude -p` puts the question in its reply,
and your answer is the next prompt in that session.

Notes:
- The server's SSH host key is trusted on first use and stored in
  `<data dir>/known_hosts`. If the key later changes, the app refuses to
  connect and tells you which entry to remove.
- The GUI caches chat history in one JSON file per session under
  `<data dir>/history/<profile id>/`. For Codex sessions, a compatible Remai
  server supplies the saved transcript, including prompts and replies from
  native Codex sessions. The GUI refreshes it when you open the session and
  periodically while the profile is active. Claude sessions and older servers
  use the local cache. Deleting a session in the app removes its local cache.
  Deleting a profile deletes its history and its `profiles/<id>/` folder,
  but never touches its sessions on the server.
- Profiles are stored in `<data dir>/profiles.json`, which holds no
  secrets: keys and tokens stay in files. When upgrading from the
  single-connection app, the old settings become a profile named
  "default", and its history is moved under it automatically.

**Restrict the app's key** on the server to tunnelling only. `restrict`
on its own still lets the key run commands, so add a forced no-op command:

```
command="/bin/false",restrict,port-forwarding,permitopen="127.0.0.1:8765" ssh-ed25519 AAAA... remclaude-phone
```

If one SSH host runs several server instances, list each port:
`permitopen="127.0.0.1:8765",permitopen="127.0.0.1:8766"`.

#### Android

Requires Qt 6.x for Android (`android_arm64_v8a`, built against the host
`gcc_64` Qt), the Android SDK and NDK, and the KDAB OpenSSL submodule
(`git submodule update --init --depth 1`). libcrypto is linked statically,
so no `.so` files are bundled. See `.claude/skills/buildapk/SKILL.md` for
the exact configure, build, and sign commands. The output is
`gui/build-android/remclaude.apk` (arm64, package `org.camradeling.remclaude`).

```sh
adb install -r gui/build-android/remclaude.apk
# open the app once so its folder exists, then:
# create the profile in the app first (⋮ → Create a profile); its editor
# shows the folder to push to:
adb push id_ed25519 token.txt /sdcard/Android/data/org.camradeling.remclaude/files/profiles/<id>/
```

In the app: ⋮ → Create a profile → host/IP + user → *Create profile* →
push the files → *Save and connect*. Notes:
- The app's packets must actually reach the server. If the phone runs a
  VPN that captures LAN traffic, either turn it off, let it bypass the
  local network, or put both devices on the same VPN.
- adb over Wi-Fi from a second Linux account: run `adb tcpip 5555` from the
  account that owns the USB device, then use a separate adb server port
  (`ANDROID_ADB_SERVER_PORT=5038 adb connect <phone-ip>:5555`) so the two
  servers don't fight over port 5037.

## Protocol

Newline-delimited JSON, one object per line, over a raw TCP socket:

```
-> {"token":"...","cmd":"list"}
<- {"ok":true,"sessions":[{"name":...,"id":...,"created":...,"last_used":...}]}

-> {"token":"...","cmd":"create","name":"..."}
<- {"ok":true,"name":"...","id":"..."}

-> {"token":"...","cmd":"delete","name":"..."}
<- {"ok":true}

-> {"token":"...","cmd":"prompt","name":"...","text":"...","req_id":"..."}
<- {"ok":true,"result":"...","is_error":false,"cost_usd":0.01}
<- {"ok":false,"error":"..."}   (any command, on failure)

-> {"token":"...","cmd":"results"}
<- {"ok":true,"results":[{"req_id":"...","session":"...","state":"pending"|"done",
                          "started":"...","finished":"...","response":{...}}]}

-> {"token":"...","cmd":"ack","req_ids":["...", ...]}
<- {"ok":true}
```

`req_id` is optional. With it, the server stores the prompt's response in
its result store (`results_path`, default `<registry_path>.results.json`)
**before** sending it, so a client whose connection died can fetch it
later with `results` and drop it with `ack`. Sending the same `req_id`
again doesn't re-run the prompt: it returns the stored response, or
`request is still running`. Uncollected results expire after
`results_max_age_hours` (default 72). Prompts cut off by a server restart
are marked done with an error. Deleting a session drops its stored
results.

## Security model

- Both hosts are assumed to be on a single-user VPN; the socket binds only
  to the VPN interface, never `0.0.0.0`.
- No TLS — the VPN tunnel is the confidentiality/integrity boundary. The
  shared token guards against misconfiguration or a stray second device on
  the VPN, not against a hostile network.
- The server runs `claude` with `--dangerously-skip-permissions`, so any
  prompt sent to it can execute shell commands / edit files with no
  confirmation step. Treat the token and the VPN as the only things
  standing between a sender and full tool execution on the server host.

TLS + a REST API are planned but deliberately deferred — see the Phase 3
section of `PLAN.md`.

## Pre-commit secret scan

The repo ships a pre-commit hook that blocks commits containing likely
secrets or private info: credential-like file names (`token.txt`,
`config.json`, `id_*` keys, `*.pem`, …), private keys, SSH public key
bodies, API tokens, long hex strings, JSON `"token"/"password"` values,
`/home/<user>/` paths, private IP addresses, and email addresses. It only
looks at what is being committed (staged file names and added lines).
Enable it once per clone:

```sh
git config core.hooksPath .githooks
```

For a false positive, add a narrow regex to `.githooks/secret-allowlist`.
To bypass on purpose: `git commit --no-verify`.
