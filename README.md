# autoproto

[![License](https://img.shields.io/badge/license-Boost%201.0-blue.svg)](LICENSE_1_0.txt)

A stripped-down C++ MTProto library derived from [TDLib](https://github.com/tdlib/td).
Provides direct access to the Telegram MTProto protocol and raw `telegram_api::` types
without TDLib's high-level client logic.

---

- [What It Is](#what-it-is)
- [Architecture](#architecture)
- [Dependencies](#dependencies)
- [Building](#building)
- [Public API](#public-api)
- [Session Management](#session-management)
- [Code Examples](#code-examples)
- [Examples](#examples)
- [Updating the TL Schema](#updating-the-tl-schema)
- [Scope & Line Counts](#scope)
- [License](#license)

---

## What It Is

autoproto keeps TDLib's battle-tested networking, cryptography, and actor
infrastructure while removing every high-level Telegram client abstraction —
`MessagesManager`, `ContactsManager`, `UpdatesManager`, `StickersManager`,
`FileManager`, `StorageManager`, `DownloadManager`, `DialogManager`, and
approximately 150 other manager classes. The JSON, C, JNI, and CLI client
interfaces are also gone. What remains is ~88 k lines of handwritten C++
that give you a typed interface to the raw MTProto protocol.

You work directly with `telegram_api::` types (`messages_sendMessage`,
`updateNewMessage`, `inputPeerUser`, …) instead of TDLib's `td_api::`
wrappers. The library handles key exchange, encryption, session management,
DC configuration, and authentication. You handle everything else.

The public API is a single class — `mtproto::Client` — declared in
`mtproto/Client.h`. Two headers are all you need:

```cpp
#include "mtproto/Client.h"
#include "td/telegram/telegram_api.h"
```

## Architecture

```
┌──────────────────────────────────────────────────┐
│  mtproto::Client             (mtproto/Client.h)  │
│    create · auth · send<T> · on_update · run     │
├──────────────────────────────────────────────────┤
│  MtprotoClient               (root Actor)        │
│    AuthManager · ConfigManager                   │
│    ConnectionCreator · NetQueryDispatcher         │
│    StateManager · TempAuthKeyWatchdog             │
├──────────────────────────────────────────────────┤
│  MTProto transport            (td/mtproto/)      │
│    key exchange · encryption · sessions          │
├──────────────────────────────────────────────────┤
│  TL serialization             (td/tl/ + tdtl/)   │
├──────────────────────────────────────────────────┤
│  Actor framework              (tdactor/)         │
│  Utilities                    (tdutils/)         │
│  Network                      (tdnet/)           │
└──────────────────────────────────────────────────┘
```

- **`mtproto::Client`** — thread-safe public API. Creates a
  `ConcurrentScheduler` with 3 worker threads, spawns the `MtprotoClient`
  actor, runs the event loop.
- **`MtprotoClient`** — internal root actor. Wires up `Global`, `TdDb`
  (in-memory only), `NetQueryDispatcher`, `AuthManager`, `ConfigManager`,
  `ConnectionCreator`. Handles `updatesTooLong` internally by running
  `getState` → `getDifference` and delivering results through the normal
  update handler.
- **`AuthManager`** — handles `auth.importBotAuthorization` (bots) and
  `auth.sendCode` / `auth.signIn` / `auth.checkPassword` (phone auth), and
  `auth.exportLoginToken` / `auth.importLoginToken` (QR code auth).

## Dependencies

| Dependency                                      | Purpose                                 | Required   |
| ----------------------------------------------- | --------------------------------------- | ---------- |
| C++17 compiler (GCC 7+, Clang 5+, MSVC 2017.7+) | Language standard                       | Yes        |
| OpenSSL                                         | Cryptography, TLS                       | Yes        |
| zlib                                            | Compression                             | Yes        |
| CMake 3.10+                                     | Build system                            | Yes        |
| gperf                                           | MIME type lookup generation             | Build only |
| PHP                                             | `SplitSource.php` for low-memory builds | Optional   |

## Building

```bash
mkdir build && cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
cmake --build .
```

### Build targets

| Target            | Description                                                  |
| ----------------- | ------------------------------------------------------------ |
| `mtproto`         | Static library (`libmtproto.a`)                              |
| `echo_bot`        | Bot that echoes incoming PMs                                 |
| `userbot`         | Phone-auth userbot that echoes PMs                           |
| `channel_crawler` | Crawls a public channel's message history                    |
| `smoke_test`      | Verifies compile + link + actor init (no credentials needed) |

Build a single target:

```bash
cmake --build . --target echo_bot
```

On low-memory machines, split large generated sources first:

```bash
php SplitSource.php
mkdir build && cd build
cmake -DCMAKE_BUILD_TYPE=Release ..
cmake --build . --target mtproto
cd .. && php SplitSource.php --undo
```

## Public API

Everything below is declared in `mtproto/Client.h`.

### Options

```cpp
struct Options {
  int32 api_id = 0;
  string api_hash;
  int32 dc_id = 2;              // initial DC (default: DC 2)
  bool is_test_dc = false;      // connect to test DCs
  string device_model = "Server";
  string system_version = "1.0";
  string application_version = "1.0";
  string system_language_code = "en";
  string language_code = "en";
  string session_data;           // raw binary from export_session()
  bool sync_on_updates_too_long = true;  // on updatesTooLong, run updates.getState + updates.getDifference;
                                         // if false, updatesTooLong goes to the update handler
  bool use_network = true;       // false: never connect (for offline tests)
  bool without_updates = false;  // ask for no updates (below)
};
```

### Asking for no updates

Telegram pushes the account's updates, private messages among them, to every
connection that has sent a request. With `without_updates = true`:

- every request goes as `invokeWithoutUpdates(query)` (the constructor
  `0xbf9459b7` in front of it; the answer is the query's own), so the
  connection is not subscribed to updates; only `auth.bindTempAuthKey` goes
  as it is;
- whatever is pushed all the same is dropped where the transport tells an
  update from an answer (`SessionConnection`, asking `Session::wants_update`),
  before its message id is checked or it is parsed
  (`td/telegram/net/WithoutUpdates.h`): no byte of it is read past its first
  two constructors, and nothing is logged or counted, not even that it came.
  The only push still parsed is `updateShort` with `updateLoginToken`, which
  sign-in by QR code needs. `SessionProxy` and `MtprotoClient` drop the same
  once more, which also takes the `updatesTooLong` a new session makes up;
- the update handler is never called (the login token excepted), and
  `sync_on_updates_too_long` has nothing left to act on.

At `VERBOSITY(raw_mtproto)` and above the transport still dumps every packet
it receives, before it knows what the packet is: never run a session with
private chats at that level.

### Methods

| Method                                           | Description                                       |
| ------------------------------------------------ | ------------------------------------------------- |
| `static std::unique_ptr<Client> create(Options)` | Create a client instance                          |
| `void auth_with_bot_token(string)`               | Authenticate as a bot                             |
| `void auth_with_phone(string)`                   | Start phone authentication flow                   |
| `void auth_with_qr()`                            | Start QR code authentication (no code to type)    |
| `void submit_auth_code(string)`                  | Submit the verification code (thread-safe)        |
| `void submit_password(string)`                   | Submit the 2FA password (thread-safe)             |
| `void on_update(handler)`                        | Set callback for incoming `telegram_api::Updates` |
| `void on_auth_state(handler)`                    | Set callback for auth state transitions           |
| `void on_tick(double seconds, handler)`          | Call handler every `seconds` on the client thread |
| `string export_session()`                        | Export current session as raw binary              |
| `void send<T>(object_ptr<T>, callback)`          | Send a typed MTProto request                      |
| `void run()`                                     | Run the event loop (blocks until `stop()`)        |
| `void stop()`                                    | Stop the event loop                               |

### `send<T>()`

Type-safe RPC. The template parameter `T` must be a `telegram_api::Function`
subclass. The callback receives `td::Result<typename T::ReturnType>` — the
parsed response or an error.

```cpp
template <class T>
void send(td::telegram_api::object_ptr<T> function,
          std::function<void(td::Result<typename T::ReturnType>)> callback);
```

An answer that does not parse (for example when Telegram's schema is ahead
of ours) gives the callback the parser's error, code 500, and one line at
ERROR: the request's name, the answer's size, its first constructor and the
parser's error, e.g. `Can't parse the answer to updates.getChannelDifference:
28 bytes, constructor 0x0badc0de: Unknown constructor found 0x0badc0de at
byte 4`. No byte of the answer goes to the log, and neither do the request's
fields. The same holds for an update that does not parse and for a string
that is not UTF-8 (logged by its size at WARNING), and a request sent before
authorization is logged by its name only. The `raw_mtproto`
verbosity, which dumps every packet, is the exception.

### Auth states

| State | Name            | Meaning                                    |
| ----- | --------------- | ------------------------------------------ |
| 0     | WaitPhoneNumber | Waiting for phone number                   |
| 1     | WaitCode        | Verification code required — `info` is its kind: `app`, `sms`, `call`, `flash_call`, `missed_call`, `email`, `fragment_sms`, `firebase_sms`, `sms_word`, `sms_phrase` or `unknown` |
| 2     | Ok              | Authenticated                              |
| 3     | Error           | Failed — `info` contains the error message; sign-in answers that need a person start with a name and `:` (below) |
| 4     | WaitPassword    | 2FA password required                      |
| 5     | LoggedOut       | Authorization was valid and is lost — `info` gives the reason; sign in anew |
| 6     | WaitQrCode      | QR code auth: `info` is the link `tg://login?token=…` to show as a QR code; sent again with a new link each time the token is renewed |

Every code goes in through `submit_auth_code`; autoproto remembers its kind and
sends an `email` code as `email_verification`, every other one as
`phone_code`. After a wrong code (a server error such as
`[Error : 400 : PHONE_CODE_INVALID]`) the state stays WaitCode and the kind
is kept, so the next try goes the same way.

| `info` for WaitCode | Where the person finds the code                               |
| ------------------- | ------------------------------------------------------------- |
| `app`               | in a Telegram app where the account is signed in              |
| `sms`               | in an SMS                                                     |
| `call`              | read out in a phone call                                      |
| `flash_call`        | the calling number of a missed call                           |
| `missed_call`       | the last digits of a missed call's number                     |
| `email`             | in an email to the account's login address                    |
| `fragment_sms`      | in Fragment                                                   |
| `firebase_sms`      | in an SMS sent through Firebase                               |
| `sms_word`          | a word in an SMS                                              |
| `sms_phrase`        | a phrase in an SMS: several words, so read the whole line     |
| `unknown`           | a kind autoproto does not know                                |

Server errors keep the form `[Error : <code> : <TEXT>]`. A bot's
`FLOOD_WAIT: retry in Ns` is not final: the library tries again by itself.
Sign-in answers that autoproto does not follow give state 3 with `info`
starting with one of these names (compare the part before `:`); the state
goes back to waiting for a phone number:

| Name                   | Meaning                                                                    |
| ---------------------- | -------------------------------------------------------------------------- |
| `PAYMENT_REQUIRED`     | Telegram asks for a payment before it sends a code to this number          |
| `SIGN_UP_REQUIRED`     | The number has no account; autoproto does not register                     |
| `EMAIL_SETUP_REQUIRED` | No code was sent: a login email must be set up in an official app first    |

State 2 (Ok) comes only with an authorization. `auth.*` requests are logged
by their name only (the generated text hides codes and passwords, but not the
phone number, the code hash or an email code), and an answer to them that
cannot be parsed is logged by its size and first constructor, not dumped.

### Sign-in by QR code

`auth_with_qr()` signs in without a code to type: the person scans the QR
code in an official Telegram app where the account is already signed in
(Settings → Devices → Link Desktop Device). The logic is TDLib's:

- State 6 (WaitQrCode) gives the link `tg://login?token=<base64url>`
  (no padding). Show it as a QR code. Each token lives about 30 s; a new one
  is exported when it expires and at once when Telegram sends
  `updateLoginToken` (the code was scanned), and state 6 comes again with the
  new link. `updateLoginToken` reaches the sign-in also when no update
  handler is set; before authorization it is not passed to the handler.
- If the account lives in another data centre (`auth.loginTokenMigrateTo`),
  the token is imported there and that data centre becomes the main one, so
  an exported session holds it and its key.
- With 2FA, state 4 (WaitPassword) follows, as for phone auth; the password
  goes to the data centre that has the sign-in.
- An error to the first export ends the sign-in with state 3 and a name:
  the server's error name (e.g. `API_ID_INVALID: …`), `FLOOD_WAIT: …`
  (with the seconds to wait), `UNEXPECTED_ANSWER: …` or `QR_LOGIN_FAILED: …`.
  Later errors are retried after 1, 2, 4 … 60 s (a flood wait in full), as
  TDLib does; the last link stays shown meanwhile.
- The token is a secret while it lives: neither it nor the link goes to the
  log, at any verbosity of autoproto's own logs. Do not log `info` of state 6
  yourself. (The `raw_mtproto` verbosity, which dumps every packet, is the
  exception, as it is for phone numbers and codes.)

Accepting someone else's QR code (`auth.acceptLoginToken`) is not part of it.

### Threads

`send()` may only be called on the client's thread: from a callback (auth
state, update, answer) or from a tick. `run()` blocks the calling thread; work
that is not an answer to something belongs in `on_tick()`, which also runs
before sign-in and wakes an idle client. `stop()` from a tick or a callback
ends `run()` within one tick interval. Requests still in flight when `run()`
ends get their callback with an error.

## Session Management

autoproto does **not** write any files. Session state lives in memory only
(in-memory `TdDb`). The caller owns persistence:

1. Set `Options::session_data` to a previously exported binary blob before
   calling `run()`.
2. When auth state reaches `Ok` (state 2), call `export_session()` to get
   the current session as a raw binary string. Call it from a callback or a
   tick: after `run()` returns it gives an empty string, which must not
   overwrite a saved session.
3. Save that string however you like (file, database, KV store).

On the next run, pass the saved data back through `Options::session_data`
to skip re-authentication.

## Code Examples

All snippets below use only two includes:

```cpp
#include "mtproto/Client.h"
#include "td/telegram/telegram_api.h"
```

### Bot authentication

```cpp
namespace api = td::telegram_api;

mtproto::Client::Options opts;
opts.api_id  = 12345;
opts.api_hash = "your_api_hash";

auto client = mtproto::Client::create(opts);
client->auth_with_bot_token("123456:ABC-DEF...");

client->on_auth_state([](int state, const td::string &info) {
  if (state == 2) std::cout << "Authorized" << std::endl;
  if (state == 3) std::cerr << "Error: " << info << std::endl;
});

client->on_update([](td::tl_object_ptr<api::Updates> updates) {
  // handle raw MTProto updates
});

client->run();
```

### Phone authentication with 2FA

```cpp
auto client = mtproto::Client::create(opts);
client->auth_with_phone("+1234567890");

client->on_auth_state([&](int state, const td::string &info) {
  if (state == 1) {  // WaitCode
    std::cout << "Enter code: " << std::flush;
    std::string code;
    std::getline(std::cin, code);
    client->submit_auth_code(std::move(code));
  } else if (state == 4) {  // WaitPassword
    std::cout << "Enter 2FA password: " << std::flush;
    std::string pw;
    std::getline(std::cin, pw);
    client->submit_password(std::move(pw));
  } else if (state == 2) {
    std::cout << "Authorized" << std::endl;
  } else if (state == 3) {
    std::cerr << "Error: " << info << std::endl;
  }
});

client->run();
```

### QR code authentication

```cpp
auto client = mtproto::Client::create(opts);
client->auth_with_qr();

client->on_auth_state([&](int state, const td::string &info) {
  if (state == 6) {  // WaitQrCode: a new link each time the token is renewed
    show_qr_code(info);  // tg://login?token=...; e.g. qrencode -t ansiutf8
  } else if (state == 4) {  // WaitPassword
    client->submit_password(read_password());
  } else if (state == 2) {
    save(client->export_session());
  } else if (state == 3) {
    std::cerr << "Error: " << info << std::endl;
  }
});

client->run();
```

### Typed send

```cpp
namespace api = td::telegram_api;

auto req = api::make_object<api::messages_sendMessage>(
    0, false, false, false, false, false, false, false, false,
    api::make_object<api::inputPeerUser>(user_id, access_hash),
    nullptr, "Hello!", td::Random::secure_int64(),
    nullptr, std::vector<api::object_ptr<api::MessageEntity>>{},
    0, 0, nullptr, nullptr, 0, 0, nullptr);

client->send(std::move(req),
  [](td::Result<api::object_ptr<api::Updates>> result) {
    if (result.is_error()) {
      std::cerr << result.error().message().str() << std::endl;
    }
  });
```

### Session round-trip

```cpp
// Save after auth
client->on_auth_state([&](int state, const td::string &) {
  if (state == 2) {
    auto data = client->export_session();
    std::ofstream out("session.bin", std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
  }
});

// Restore on next run
std::ifstream in("session.bin", std::ios::binary);
if (in.good()) {
  opts.session_data = td::string(
      std::istreambuf_iterator<char>(in),
      std::istreambuf_iterator<char>());
}
auto client = mtproto::Client::create(opts);
```

## Examples

Four complete examples live in `examples/`.

### echo_bot

Bot that echoes back every incoming private message. Handles
`updateShortMessage`, `updateShort` + `updateNewMessage`, `updates`, and
`updatesCombined` containers. Replies via `messages.sendMessage`.

```bash
API_ID=12345 API_HASH=abc... BOT_TOKEN=123:ABC \
  [SESSION_FILE=session.bin] ./build/bin/echo_bot
```

See [examples/echo_bot.cpp](examples/echo_bot.cpp).

### userbot

Phone-authenticated userbot that echoes private messages. Supports
interactive code and 2FA password entry. Identical echo logic to `echo_bot`
but runs as a user account.

```bash
API_ID=12345 API_HASH=abc... PHONE=+1234567890 \
  [SESSION_FILE=session.bin] ./build/bin/userbot
```

See [examples/userbot.cpp](examples/userbot.cpp).

### channel_crawler

Resolves a public channel via `contacts.resolveUsername`, fetches its `pts`
through `channels.getFullChannel`, then walks the full message history using
`updates.getChannelDifference` with step=16384.

```bash
API_ID=12345 API_HASH=abc... PHONE=+1234567890 \
  CHANNEL=durov [LIMIT=100] [SESSION_FILE=session.bin] \
  ./build/bin/channel_crawler
```

See [examples/channel_crawler.cpp](examples/channel_crawler.cpp).

### smoke_test

Minimal integration test — creates a client with dummy credentials, starts
the actor system, runs the event loop for 2 seconds, and stops cleanly. No
network credentials required.

```bash
./build/bin/smoke_test
```

See [examples/smoke_test.cpp](examples/smoke_test.cpp).

## Updating the TL Schema

autoproto takes `telegram_api.tl` and `mtproto_api.tl` from upstream
[TDLib](https://github.com/tdlib/td), never from Telegram Desktop or another
client: TDLib's transport and session code is written against TDLib's copy of
the schema, so the two must come from the same upstream commit.

### 1. Merge upstream TDLib

```bash
git switch -c merge-upstream origin/master
scripts/merge-upstream.sh --dry-run   # report only, changes nothing
scripts/merge-upstream.sh             # merge without committing
```

Use a true merge (not a squash and not a copy of files), so that the next
merge starts from a fresh merge base, and merge the pull request with a merge
commit. The merge brings the new schema files in `td/generate/scheme/` and the
matching `MTPROTO_LAYER` in `td/telegram/Version.h`. See
[Keeping up with upstream](#keeping-up-with-upstream) for what the script
settles and what it leaves to you.

### 2. Rebuild

```bash
cd build && cmake .. && cmake --build .
```

CMake detects `.tl` changes and automatically runs `tl-parser` → `.tlo`,
then `generate_mtproto` and `generate_common` to produce `telegram_api.h`,
`telegram_api_*.cpp`, etc.

### 3. Fix compilation errors

A schema update may add new constructor fields. The compiler will flag every
mismatch — update your `make_object<>()` calls accordingly.

### Schema files

| File                                 | Purpose                        |
| ------------------------------------ | ------------------------------ |
| `td/generate/scheme/telegram_api.tl` | Telegram API methods and types |
| `td/generate/scheme/mtproto_api.tl`  | MTProto protocol primitives    |
| `td/generate/scheme/secret_api.tl`   | Secret chat layer              |
| `td/generate/scheme/e2e_api.tl`      | End-to-end encryption types    |

Generated C++ code goes to `td/generate/auto/td/telegram/`.

## Keeping up with upstream

Upstream raises the API layer every few weeks, so autoproto is merged with
upstream TDLib regularly.

**Weekly check.** The `Upstream check` workflow
([.github/workflows/upstream-check.yml](.github/workflows/upstream-check.yml))
runs every Monday and can be started by hand (Actions → Upstream check → Run
workflow). It runs `scripts/check-upstream.sh --issue`, which compares
`MTPROTO_LAYER` and the number of unmerged upstream commits. When the layer
differs, it opens one issue labelled `upstream-sync`, or updates the open one.
It only reports; it never merges or pushes, and it has only the rights to read
the code and write issues. Close the issue when the merge lands. To try the
script without touching GitHub, give it a made-up older layer:
`scripts/check-upstream.sh --layer 230 --print-issue`.

**If the weekly check stops.** In a public repository, GitHub disables
scheduled workflows after 60 days without repository activity, and its
documentation names no warning. You notice it in two places:

- the Actions tab shows the Upstream check as disabled;
- the open `upstream-sync` issue says "Last checked: <date>", and that date
  stops moving.

To turn it back on, use Actions → Upstream check → Enable workflow, or
`gh workflow enable upstream-check.yml -R ai-church/autoproto`, then run it
once by hand. Do not make commits only to keep it alive.

**Doing an update.** On a new branch from `master`:

1. `scripts/merge-upstream.sh --dry-run` reports what a merge would bring: the
   two layers, the commit distance, what it settles by itself, and what needs
   a person. It works in a temporary worktree and changes nothing.
2. `scripts/merge-upstream.sh` starts the merge in the checkout and leaves it
   uncommitted. It settles on its own:
   - conflicts on paths in the removed-paths list (deleted here, changed
     upstream): they stay deleted;
   - new upstream files under those paths: they are dropped.
   It lists, and leaves to you: content conflicts, files deleted on one side
   and changed on the other that are not on the list, new upstream files in
   directories autoproto keeps (keep them, or delete them and add them to the
   list), and files that merged cleanly but now include a header that is not
   in the tree, which is the sign, found without a build, that they use code
   autoproto removed.

   Both scripts fetch upstream by URL (`https://github.com/tdlib/td`, master)
   into `refs/remotes/upstream/master`. They add no remote and never push.
3. Resolve what it lists, build, run the tests, commit the merge, and open a
   pull request. Merge it with a merge commit, never a squash.

**The removed-paths list.**
[scripts/upstream-removed-paths.txt](scripts/upstream-removed-paths.txt) names
every upstream path that autoproto removed on purpose: one path per line, a
trailing `/` for a whole directory. Keep it in step with the tree, in the same
commit as the change:

- removing another upstream file: delete it and add its path;
- taking a listed file back: restore it from upstream and remove its line.

A path that is gone from the tree but not on the list shows up in the report
as "deleted here, changed upstream", so a forgotten entry is noticed at the
next merge rather than lost.

<a name="scope"></a>

## Scope & Line Counts

Handwritten C++ (excluding auto-generated TL code):

| Component         | Directory                 | Lines     |
| ----------------- | ------------------------- | --------- |
| tdutils           | `tdutils/`                | 45,568    |
| tdactor           | `tdactor/`                | 4,080     |
| tdnet             | `tdnet/`                  | 4,175     |
| tdtl              | `tdtl/`                   | 2,826     |
| MTProto transport | `td/mtproto/`             | 7,393     |
| TL runtime        | `td/tl/`                  | 1,655     |
| Core managers     | `td/telegram/`            | 12,267    |
| Code generators   | `td/generate/` (non-auto) | 7,064     |
| Public API        | `mtproto/`                | 272       |
| Examples          | `examples/`               | 781       |
| Tests             | `test/`                   | 11,037    |
| **Total**         |                           | **~97 k** |

Auto-generated TL serialization code (`td/generate/auto/`) adds ~390 k
lines on top but is not checked in.

For comparison, the full TDLib tree is ~453 k lines of handwritten code.
autoproto is roughly a fifth of that.

## License

Licensed under the Boost Software License. See [LICENSE_1_0.txt](LICENSE_1_0.txt).
