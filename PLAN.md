# remclaude — remote Claude Code session server

Wraps the `claude` CLI as a subprocess behind a small TCP service, so a prompt
sent from another host (over a private VPN) can drive a named, resumable
Claude Code conversation and get the reply back.

## Threat model / assumptions

- Both hosts are on a single-user VPN; the socket binds only to the VPN
  interface, never `0.0.0.0`.
- No TLS in the base design — the VPN tunnel is the confidentiality/integrity
  boundary. A shared token guards against misconfiguration or a stray second
  device on the VPN, not against a hostile network.
- `--dangerously-skip-permissions` is used so prompts run fully unattended
  (no TTY to answer permission prompts). This means any prompt sent to the
  server can execute shell commands / edit files with no confirmation step —
  acceptable only because the client side is trusted (you, over your own
  VPN). Treat the token and the VPN as the only things standing between a
  sender and full tool execution on the server host.

## Protocol (Phase 1)

Newline-delimited JSON, one object per line, over a raw TCP socket.

```
-> {"token":"...","cmd":"list"}
<- {"ok":true,"sessions":[{"name":...,"id":...,"created":...,"last_used":...}]}

-> {"token":"...","cmd":"create","name":"..."}
<- {"ok":true,"name":"...","id":"..."}

-> {"token":"...","cmd":"delete","name":"..."}
<- {"ok":true}

-> {"token":"...","cmd":"prompt","name":"...","text":"..."}
<- {"ok":true,"result":"...","is_error":false,"cost_usd":0.01}
<- {"ok":false,"error":"..."}   (any command, on failure)
```

## Phases

### Phase 1 — Core server + client (this delivery)

- `server.cpp`: POSIX socket server, thread-per-connection, shared-token
  check, JSON-file-backed session registry (name ↔ Claude session UUID),
  fork/exec wrapper around `claude -p ... --output-format json` (no shell,
  so prompt text can't be interpreted as shell syntax), per-session mutex
  so two overlapping prompts to the same session can't race on one
  transcript file.
  - One-time startup calibration call discovers which
    `~/.claude/projects/<encoded-cwd>/` bucket this server's cwd maps to,
    instead of reimplementing Claude Code's internal path-encoding scheme.
  - `--session-id <uuid>` on a session's first prompt, `--resume <uuid>` on
    every prompt after — both confirmed empirically against the real CLI.
  - Deleting a session removes it from the registry **and** deletes the
    underlying `<uuid>.jsonl` transcript (per your answer earlier).
- `client.cpp`: connects, on start fetches the session list and shows a
  menu (pick existing / new / delete), then drops into a prompt loop for
  the chosen session; `:menu` to switch sessions, `:quit` to exit.
- Manual run (no service manager yet): start `server` bound to the VPN
  interface IP on the host machine, start `client` pointed at that IP from
  the other host.

### Phase 2 — Hardening & running as an actual service (done)

- **Config file** (`config.example.json`) replaces positional CLI args —
  `server <config.json>` — so the token never shows up in `ps`. Fields:
  `bind_ip`, `port`, `token`, `project_workdir` (server `chdir`s here at
  startup instead of relying on launch cwd), `registry_path`, `log_path`,
  `max_connections`, `read_timeout_sec`, `max_line_bytes`,
  `session_max_age_days`, `max_sessions`.
- **Logging**: JSON-lines audit trail to `log_path` — connect/disconnect,
  create/delete/prompt events, peer address, session name, prompt *byte
  count* (never content), cost, ok/error. Startup and eviction events too.
- **`systemd` unit** (`remclaude.service`, template — fill in user/paths):
  `Restart=on-failure`, `WantedBy=multi-user.target`, `UMask=0077` so the
  config file's token stays unreadable to other local users.
- **Connection hygiene**: per-connection `SO_RCVTIMEO` read timeout, a
  `max_line_bytes` cap that closes a connection sending an unterminated
  line past that size, and a `max_connections` ceiling that rejects
  (`"server busy, try again"`) rather than queuing once at capacity.
- **Idle/orphan cleanup**: `session_max_age_days` evicts (registry entry +
  transcript file) sessions not used recently, checked once at startup;
  `max_sessions` caps the registry size and makes `create` fail closed
  (asking you to delete something) instead of silently evicting a session
  you might still want.
- All of the above verified live: config-driven `project_workdir` chdir,
  `@tokenfile` client auth, max-sessions rejection, age-based eviction
  actually deleting transcripts, and a real third connection getting
  rejected once `max_connections` was hit.

### Phase 3 — TLS + REST API (**implement later, not in scope now**)

Planned but deliberately deferred — current VPN-only + shared-token model is
considered sufficient for now. Revisit if:
- the server ever needs to be reachable outside the VPN, or
- multiple client devices/tools need to integrate without running the
  custom NDJSON client, or
- you want the token replaced with something revocable/rotatable per client.

Planned shape when this phase is picked up:
- Swap the raw-socket NDJSON transport for a real HTTP(S) server (e.g.
  `cpp-httplib` or similar single-header lib, to stay dependency-light) so
  the same `list` / `create` / `delete` / `prompt` operations become REST
  endpoints (`GET /sessions`, `POST /sessions`, `DELETE /sessions/{name}`,
  `POST /sessions/{name}/prompt`).
  If a native REST API is too much surface, an intermediate step is
  fronting the existing NDJSON server with `stunnel`/`nginx` for TLS
  termination only, without changing the protocol.
- TLS: server certificate (self-signed or private CA is fine for a
  single-user setup) terminated either natively (OpenSSL/BoringSSL linked
  into the server) or via a reverse proxy in front of it.
- Auth: move off the single static shared token toward per-client
  bearer tokens (so a client can be revoked individually), still checked
  over the now-encrypted channel.
- Decide at that point whether the VPN requirement is dropped (if TLS +
  per-client auth is judged sufficient on its own) or kept as defense in
  depth.

### Phase 4 — Connection profiles in the GUI (implemented, desktop-tested; Android test pending)

**Implementation status (2026-11-24)**: everything below is implemented.
It was tested headless against two real `server` instances (using a fake
`claude`) behind two throwaway sshds. The tests covered migration,
background prompts with unread counts, reply recovery after a killed
connection and after an app restart, closing out a lost prompt, and
deleting a profile. The QML screens were checked offscreen at phone
size. Still to do: an APK build and a test on the phone. Where the build
differs from the design text below, it is noted *[as built]*.

**Goal**: the app holds several named *profiles*. Each one points at one
remclaude server, with its own credentials. Switching profile switches the
app to that server's set of saved sessions and to the local chat history
kept for that profile. The servers can be on different machines, or on one
machine as several instances on different ports.

#### What a profile is

| Field        | Meaning                                                       |
|--------------|---------------------------------------------------------------|
| `id`         | random UUID, never shown; keys all per-profile storage       |
| `name`       | user-visible label, e.g. "home", "work-box :8766"             |
| `host`, `sshPort`, `user`, `keyPath` | SSH leg (as in the current settings)  |
| `remoteHost`, `remotePort` | remclaude server address as seen from the SSH host |
| `tokenPath`  | file whose first line is that server's token                 |
| `lastSession`| session to reopen when switching back to this profile        |

- *Different machines*: different `host`, plus a key and user per profile.
- *Same machine, different ports*: same `host`/`user`/key, different
  `remotePort` and token. The SSH tunnel already forwards to any
  `remoteHost:remotePort`, so the transport needs no changes.
- Two profiles that point at the same server and port see the same
  server-side sessions. Their local chat history stays separate, because
  history is keyed by profile `id`. That's allowed, but not something to
  optimise for.

#### Storage (client side)

```
<dataDir>/
  profiles.json            # {"current": "<id>", "profiles": [ {...}, ... ]}
  known_hosts              # stays shared: TOFU entries are keyed by host:port
  profiles/<id>/id_ed25519 # default key location for a new profile
  profiles/<id>/token.txt  # default token location for a new profile
  history/<id>/<session>.json
```

- Use `profiles.json` (written with `QSaveFile`) instead of `QSettings`
  arrays. It is easier to inspect or `adb pull`, and it moves cleanly
  between desktop and Android.
- `keyPath` and `tokenPath` stay editable, so profiles can share one key
  file. New profiles default to their own `profiles/<id>/` folder, so on
  Android you `adb push` the files to
  `/sdcard/Android/data/<pkg>/files/profiles/<id>/`. The editor shows that
  exact path, and offers a copy button.
- Secrets stay files, not values in `profiles.json`. That keeps
  `profiles.json` free of secrets, so it is safe to show or pull.

**Migration** (one-time, on the first start with no `profiles.json`): if
the old `conn/*` QSettings keys exist, create a profile named "default" from
them, keeping the existing key and token paths. Move `history/*.json` into
`history/<id>/` and copy `ui/lastSession` into the profile. Then delete the
old keys. On a fresh install, start with no profiles and open the
"new profile" editor.

#### Client architecture

- **New `ProfileStore`** (`gui/core/ProfileStore.{h,cpp}`, QML context
  property `profiles`). It does load/save, migration, and CRUD:
  `profiles` (QVariantList for the list view), `currentId`, `current`
  (QVariantMap), `create(name) → id`, `update(id, map)`,
  `duplicate(id)`, `remove(id)`, `setCurrent(id)`, `profileDir(id)`.
  `remove()` deletes `history/<id>/` and `pending/<id>.json`. *[as built]*
  It deletes the whole `profiles/<id>/` folder, including a key/token you
  pushed there, and the confirmation dialog says so. It never touches
  server-side sessions.
- **Background connections, one per profile.** Each profile keeps its own
  live connection. Switching profiles only changes which one the UI
  shows, so switching back and forth is instant and drops nothing.
  - **`ProfileConnection`** (new; most of today's `RemoteSession` moves
    here): one per profile, each with its own `SshWorker` on its own
    `QThread`. It holds that profile's `connected`, `busy`, `sessions`,
    `currentSession`, `messages`, `lastCost`, token, and per-profile
    `historyPath()`. Its config comes from `ProfileStore`. Its
    `lastSession` lives in the profile.
  - **`RemoteSession`** (still the QML `remote` context property) becomes
    a thin façade. It holds a map `id → ProfileConnection*`, forwards
    every existing property and invokable to the *active* connection, and
    re-emits all change signals when the active profile changes. This
    keeps the current QML (`remote.messages`, `remote.sendMessage(...)`,
    …) working unchanged. It also exposes `remote.profileStates`, a list
    of `{id, connected, busy, unread}` for the switcher.
  - **When connections open**: a profile connects the first time it is
    made active, or at app start for the last active profile. It then
    stays connected, with SSH keepalives, until you disconnect it, edit
    it, or delete it. *[as built]* The optional idle timeout was not
    implemented (it would have defaulted to off anyway), so add it only if
    open connections turn out to cost something. A 60 s heartbeat (a
    silent `results` call) keeps each open profile's status dot honest.
    Switch-time and resume-time session refreshes are silent too: they
    never mark the profile busy. Profiles you never open cost nothing.
  - **Replies for background profiles** arrive in their own
    `ProfileConnection` and go into that profile's history, exactly as
    today's "user switched sessions while waiting" path does. That
    profile's `unread` count goes up, and switching to it clears the
    count. You can have prompts running on several profiles at once.
  - **Editing a profile** that is connected: Save asks first if that
    profile is busy, then tears the connection down and reconnects with
    the new config. **Deleting** one aborts and destroys its
    `ProfileConnection` before removing any files.
  - **Errors** from a background profile don't show a toast over another
    profile's chat. They mark that profile's dot red in the switcher, and
    the message appears when you switch to it.
- **Switching profile** (`ProfileStore::setCurrent` → `RemoteSession`
  changes its active pointer): nothing is aborted or cleared. The façade
  re-emits its signals, so the chat, session list, and header redraw from
  the new profile's state. If that profile has no connection yet and its
  config is complete, it connects now.
- **Android lifecycle**: when the app is backgrounded or the phone
  sleeps, Android may kill the sockets. Each `SshWorker` already
  reconnects lazily on its next request. On `ApplicationActive`, the
  façade also tells every open connection to check itself and reconnect
  if needed, and refreshes the active profile's sessions. A prompt that
  was in flight when a socket died fails with an error. Claude still
  finishes it on the server, and the turn is in the server transcript.
  A foreground service, so replies arrive while the app is closed, is
  out of scope for this phase.
- **Cost**: one thread and one SSH session per *opened* profile. That is
  fine for the handful of profiles expected here. No pooling is planned.

#### UI (shared QML: Android first, desktop gets it too)

- **Header**: next to the session title, a small *profile chip* (the
  profile name plus a status dot for the connection). It gets a badge
  when *other* profiles have unread replies. Tap it to open the profile
  switcher. Each switcher row shows a status dot (connected / busy /
  error / not opened) and an unread count.
- **Quick back-and-forth**: a "previous profile" action jumps to the
  last profile you used, like Alt-Tab. *[as built]* This is a long-press
  on the profile chip, and the switcher shows a tip naming the profile it
  will jump to. Tap-twice and swipe were dropped: tap already opens the
  switcher, and a header swipe would fight the drawers' edge swipes.
- **Sessions drawer (left)**: a profile row at the top (current name ▾).
  Tap it for a popup list of profiles with radio selection, plus
  "Manage profiles…". Under it is the session list, which already belongs
  to the current profile.
- **Profiles screen** (new `ProfilesScreen.qml`, reached from the switcher
  and from Settings): one row per profile (`name`, `user@host:sshPort →
  remotePort`, plus a dot for active/connected). Tap a row to switch.
  Long-press or ⋮ gives Edit, Duplicate, and Delete (delete asks for
  confirmation). A "+ New profile" button sits at the bottom.
  Duplicate is the quick way to add "same machine, other port": it copies
  all fields and clears the token path to the new profile's folder.
- **Profile editor**: the current `SettingsScreen` fields plus `Name`.
  It edits whichever profile was chosen, not always the current one, and
  only writes on Save. It keeps the key/token "found / not found"
  indicators and shows that profile's own data folder. The Connect button
  appears only when editing the current profile.
- **Settings drawer (right)**: becomes "current profile" (name, status,
  Connect, Disconnect, Edit profile) plus app-level items ("Manage
  profiles", "Clear local history of this session").
- **First run**: if there are no profiles, the app opens the new-profile
  editor instead of the empty settings drawer.

#### Server side: reply store (recovering replies after a dropped connection)

Today the server always runs a prompt to completion. `claude` is never
killed on disconnect, `SIGPIPE` is ignored, and the turn is saved in the
session transcript. But if the client connection is gone, the server sends
the reply into a dead socket and then throws it away. There is no way to
ask for it again. Fix it with a reply store that is compatible with old
clients:

- **Request IDs**: `prompt` takes an optional `"req_id"` (client-generated
  UUID). If there is no `req_id`, behaviour is exactly as today.
- **Store before send**: when a prompt with a `req_id` starts, the server
  records `{req_id, session, state:"pending", started}`. When it finishes,
  it writes the whole response object (`ok/result/is_error/cost_usd` or
  `ok:false/error`) to that entry, *then* tries to send it. The store is
  one JSON file next to the registry, `results_path`, defaulting to
  `<registry_path>.results.json`. It is written atomically, and a mutex
  protects it.
- **New commands**:
  - `{"cmd":"results"}` → `{"ok":true,"results":[{"req_id":...,"session":...,
    "state":"pending"|"done","response":{...}}]}`, covering every entry.
  - `{"cmd":"ack","req_ids":[...]}` → deletes those entries.
- **Expiry**: entries that are finished but never collected are deleted
  after `results_max_age_hours` (default 72). This is checked at startup
  and on every `results` call. `pending` entries left over from a server
  restart are marked `done` with `ok:false, error:"server restarted while
  the prompt was running"`.
- **Deleting a session** also deletes its stored results.
- **Client side** (`ProfileConnection`): every prompt gets a `req_id`,
  which is saved to `<dataDir>/pending/<profileId>.json` before it is
  sent. When a reply arrives normally, the entry is removed and `ack`
  is sent. After any (re)connect, on app resume, and at startup, the
  client sends `results`. Every `done` entry whose `req_id` it is waiting
  for goes into that session's local history, raises the profile's
  unread count, and is acked. *[as built]* Entries the client doesn't
  recognise are **left alone**, not imported. Another device (desktop
  and phone on the same server) or another profile pointing at the same
  server owns them, and importing them would steal those replies. The
  store's expiry cleans up anything nobody collects. `pending` entries
  keep a "reply still owed" line under the chat, and the client polls
  every 15 s until they finish. A prompt the client is waiting on that
  the server has no record of is closed out with an error bubble in the
  chat instead of being waited on forever. Prompt errors (and recovered
  replies that failed) are now saved in history as red `error` bubbles,
  not just shown as toasts.
- **Questions Claude asks you**: with `--dangerously-skip-permissions`
  there are no permission prompts. When Claude needs input, it ends the
  turn with the question in the reply text and the process exits, so
  nothing on the server is left waiting. The reply store delivers that
  question like any other reply. Your answer is the next `prompt`, which
  runs `--resume <uuid>` with the full transcript, so the session
  continues from the same point. *Verified 2026-11-24 with Claude Code
  2.1.331*: under `claude -p`, Claude looked for `AskUserQuestion`, found
  it unavailable, and put the question in `result` (`is_error:false`, no
  permission denials). It said it would wait for the answer.

#### Server side: several instances on one host

Nothing in the protocol changes for this. To run several instances on one
host cleanly:
- Add a templated unit `remclaude@.service` that uses
  `ExecStart=.../server /etc/remclaude/%i.json`, so you run
  `systemctl enable --now remclaude@work remclaude@personal`.
  Keep `remclaude.service` for single-instance setups.
- README: each instance needs its own `port`, `token`, `registry_path`,
  and `log_path`. Give each its own `project_workdir` too. Instances
  sharing a workdir would share Claude's project transcript bucket, so
  one instance's eviction could delete another instance's transcripts.

#### Build order

1. `ProfileStore` plus migration, with a small desktop test harness: old
   QSettings → `profiles.json` and history move.
2. Split `RemoteSession` into `ProfileConnection` (one per profile, own
   worker thread, profile-backed config, per-profile history) and the
   `RemoteSession` façade (active pointer, signal re-emission,
   `profileStates`, unread counts, app-resume reconnect).
3. QML: profile chip, switcher in the sessions drawer, `ProfilesScreen`,
   editor, slimmed Settings drawer.
4. Server: `remclaude@.service` and README notes.
5. Desktop checkpoint, then Android APK (`buildapk`) and a phone test.

#### Test plan

- Two mock NDJSON servers on different ports behind one throwaway
  user-level sshd (the same setup as the Phase A/B tests), plus a second
  sshd on another port acting as a "different machine" with a different
  key and user.
- Check: session lists differ per profile. `lastSession` is restored per
  profile. History files stay separate. Start a prompt on profile A
  (slow mock server), switch to B, and prompt there too. A's reply lands
  in A's history and raises A's unread badge, without disturbing B's
  chat. Switching back is instant, with no reconnect. Killing A's sshd
  marks A red without affecting B. Delete removes only that profile's
  local data. Migration from a 4ef9f9d-era install keeps the existing history.
  A wrong token or key in one profile doesn't affect the others.
- On the phone: create a second profile with `adb push` credentials,
  switch back and forth, kill and restart the app, and confirm it reopens
  on the last profile and session.

### Phase 5 — Remote Codex sessions

Run Codex on the Linux server and use the existing Qt client on Linux or Android. Keep the SSH tunnel, shared-token authentication, connection profiles, named sessions, and reply recovery. Run separate Claude and Codex instances of `remclaude@.service` when both are needed on one host. Each instance gets its own port, token, registry, reply store, and log.

The first milestone uses the existing client protocol. The server starts an App Server subprocess per operation, uses Codex's persisted history to resume threads, and returns final replies through `prompt`, `results`, and `ack`. It uses workspace-write with approval policy `never` while the client has no approval UI. Interactive approvals, progress streaming, server-side interrupt, and recovery of unambiguously persisted results after a service crash are follow-up work.

#### 1. Verify Codex under the service account

- Use a pinned Codex CLI build and record the matching App Server JSON schema from `codex app-server generate-json-schema`. Start App Server as a supervised subprocess of remclaude over stdio. Use newline-delimited JSON-RPC with `initialize` and `initialized`. Keep stdout for protocol traffic and drain stderr separately. The installed `0.172.0` passed the handshake and `thread/start` in an isolated local smoke test without a model call.
- Give the non-root service account a persistent, private `CODEX_HOME` and authenticate Codex on the server with device login or an API key, according to the account configuration. Test a real, harmless prompt under the actual systemd environment with the intended `project_workdir`, sandbox policy, binary path, and network access. OpenAI credentials stay on the server. Bind the Codex remclaude endpoint to loopback for SSH forwarding.
- Use App Server because its protocol supports interactive approvals, streaming events, and real turn interruption. The installed `codex exec --json` offers a smaller non-interactive interface, which would leave those requirements for a second implementation.

#### 2. Add the Codex backend and recover replies

- Add a server configuration option such as `backend: "codex"`, defaulting to Claude for existing configurations. Keep the named-session registry and route provider operations through a small backend interface. Keep Claude's calibration and transcript handling inside its backend. Add an authenticated capability response so upgraded clients can detect Codex features and fall back to the current protocol for older servers.
- Keep empty named sessions in the registry and start the Codex thread on the first prompt. Persist the provider thread ID and correlate it with the remclaude request ID and Codex turn ID. In the local smoke test an empty thread could not be resumed after the child restarted, so verify first-turn persistence and crash recovery before treating the mapping as durable. Use `thread/resume` for existing persisted threads, `turn/start` for input, and `turn/completed` for final status. Keep one in-flight turn per named session. Filter events by thread and turn, and assemble replies by item ID while reconciling deltas with the completed item.
- Preserve the `prompt` / `results` / `ack` contract for final replies. Persist results before delivery, deduplicate retries by request ID, and keep a bounded completion record after acknowledgement so a delayed retry cannot rerun the prompt. A client disconnect must leave the turn running. On child or service failure, reconcile with persisted Codex history where the turn can be identified unambiguously. Otherwise report an interrupted or unknown outcome without replaying the prompt. Use the supported thread deletion RPC for Codex sessions after verifying it against the pinned schema and clean up only the associated registry entry and results.
- Return optional token usage where available. Keep the Claude cost display and show Codex dollar cost only if a reliable source is available.

#### 3. Add approvals, progress, and cancellation to the shared client

- Add a capability-gated asynchronous submit and status flow for Codex. The existing GUI worker serializes request/reply traffic, so a blocking `prompt` cannot share that channel with an approval or cancel request. Return a request ID immediately and poll for bounded, cursor-based updates while a turn is active. Reuse `results` and `ack` for final recovery. Reconnects must rediscover unresolved approval requests and render final replies once, including a disconnect between local history save and acknowledgement.
- Forward App Server's approval requests for commands and file changes with their reason, working directory, relevant details, and supported decisions. Correlate decisions with the originating turn and JSON-RPC request ID. Show them in shared QML on both platforms. Use the service's sandbox policy, start with workspace-write and on-request approval where supported, and use per-request accept, decline, or cancel. Resolve expired prompts safely and handle unsupported interactive requests explicitly. Test edge cases before enabling broader permission grants.
- Map the UI cancel action to `turn/interrupt` and wait for the terminal status. The current Claude Cancel stops the client wait, so retain the existing behavior for legacy servers. Show progress and reply deltas for the active Codex session, and keep pending status and approvals visible for background profiles. Refresh status when the Android app returns from the background.

#### 4. Verify parity before deployment

- Use a fake App Server subprocess to exercise initialization, interleaved notifications, multiple sessions, duplicate IDs, disconnect/reconnect across approval and result delivery, cancellation, malformed messages, child failure, and recovery after restart. Test registry isolation and the legacy Claude client/server combinations.
- Run a real Codex two-turn session in a disposable repo under the service account. Restart the service between turns and confirm that the second turn resumes the same thread and uses the intended working directory. Test approval allow and decline, a dropped SSH connection mid-turn, and cancellation while a turn is active.
- Test the Linux GUI first. Then build and test the Android APK on a phone, including app backgrounding, profile switching, replies recovered after reconnect, and approvals. Update `README.md` and the example config with installation, server authentication, configuration, and a two-provider setup.
- Initial scope is sessions created through remclaude. If attaching to existing Codex CLI threads is needed, add an explicit import that lists eligible threads for the configured workspace and binds a selected thread ID to a local session name.

Protocol reference [OpenAI Codex App Server](https://learn.chatgpt.com/docs/app-server).

## Non-goals (for now)

- Multi-user / multi-tenant support.
- Streaming partial output from the existing Claude backend.
- A web client.
